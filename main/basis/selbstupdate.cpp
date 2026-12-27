#include "basis/selbstupdate.h"

#include <cstring>
#include <mutex>
#include <vector>

#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/md.h"
#include "nvs.h"

#include "basis/konsole.h"
#include "basis/led_rgb.h"
#include "basis/ossc.h"
#include "basis/update_angebot.h"

namespace basis {
namespace {

const char* TAG = "UPDATE";
const char* kBereich = "update";
constexpr gpio_num_t kBootTaste = GPIO_NUM_0;

std::mutex s_m;
UpdateAngebot s_angebot;

bool Text(nvs_handle_t h, const char* k, std::string* aus) {
    char t[400];
    size_t n = sizeof(t);
    if (nvs_get_str(h, k, t, &n) != ESP_OK) return false;
    *aus = t;
    return true;
}

// Liest den Auftrag und loescht ihn: Ein gescheiterter Versuch wiederholt sich
// nicht bei jedem Start.
bool AuftragHolen(UpdateAngebot* a) {
    nvs_handle_t h;
    if (nvs_open(kBereich, NVS_READWRITE, &h) != ESP_OK) return false;
    int32_t build = 0;
    int64_t groesse = 0;
    const bool da = nvs_get_i32(h, "build", &build) == ESP_OK && nvs_get_i64(h, "groesse", &groesse) == ESP_OK &&
                    Text(h, "url", &a->url) && Text(h, "sha", &a->sha256) && Text(h, "version", &a->version);
    if (da) {
        nvs_erase_all(h);
        nvs_commit(h);
    }
    nvs_close(h);
    a->build = build;
    a->groesse = groesse;
    return da;
}

// GitHub leitet auf einen langen, zeitlich begrenzten Link um.
esp_http_client_handle_t Oeffnen(const std::string& url, std::string* fehler) {
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.timeout_ms = 20000;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.buffer_size = 8192;
    cfg.buffer_size_tx = 4096;
    cfg.user_agent = "MULTI-RAW-ESP";
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { *fehler = "no memory"; return nullptr; }
    for (int i = 0; i < 5; ++i) {
        if (esp_http_client_open(c, 0) != ESP_OK || esp_http_client_fetch_headers(c) < 0) break;
        const int status = esp_http_client_get_status_code(c);
        if (status == 200) return c;
        if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308) {
            *fehler = "HTTP " + std::to_string(status);
            esp_http_client_cleanup(c);
            return nullptr;
        }
        if (esp_http_client_set_redirection(c) != ESP_OK) break;
        esp_http_client_close(c);
    }
    *fehler = "no connection";
    esp_http_client_cleanup(c);
    return nullptr;
}

bool Laden(const UpdateAngebot& a, const esp_partition_t* ziel, std::string* fehler) {
    esp_http_client_handle_t c = Oeffnen(a.url, fehler);
    if (!c) return false;
    esp_ota_handle_t ota = 0;
    bool ok = esp_ota_begin(ziel, OTA_WITH_SEQUENTIAL_WRITES, &ota) == ESP_OK;
    if (!ok) *fehler = "flash not ready";
    mbedtls_md_context_t md;
    mbedtls_md_init(&md);
    ok = ok && mbedtls_md_setup(&md, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0) == 0 && mbedtls_md_starts(&md) == 0;
    std::vector<char> puffer(4096);
    int64_t fertig = 0;
    int zuletzt = -1;
    while (ok) {
        const int n = esp_http_client_read(c, puffer.data(), (int)puffer.size());
        if (n < 0) { ok = false; *fehler = "download interrupted"; break; }
        if (n == 0) break;
        fertig += n;
        if (fertig > a.groesse) { ok = false; *fehler = "wrong size"; break; }
        mbedtls_md_update(&md, (const unsigned char*)puffer.data(), (size_t)n);
        if (esp_ota_write(ota, puffer.data(), (size_t)n) != ESP_OK) { ok = false; *fehler = "flash write failed"; break; }
        const int p = (int)(fertig * 100 / a.groesse);
        if (p / 5 != zuletzt / 5) {
            zuletzt = p;
            ESP_LOGI(TAG, "%d %%", p);
            OsscFortschritt(p, "Installing update - do not unplug");
        }
    }
    unsigned char h[32] = {};
    mbedtls_md_finish(&md, h);
    mbedtls_md_free(&md);
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    if (ok && fertig != a.groesse) { ok = false; *fehler = "download incomplete"; }
    if (ok) {
        static const char* hex = "0123456789abcdef";
        std::string s;
        for (unsigned char b : h) { s += hex[b >> 4]; s += hex[b & 15]; }
        if (s != a.sha256) { ok = false; *fehler = "checksum mismatch"; }
    }
    if (!ok) {
        if (ota) esp_ota_abort(ota);
        return false;
    }
    if (esp_ota_end(ota) != ESP_OK) { *fehler = "image not valid"; return false; }
    esp_app_desc_t d = {};
    if (esp_ota_get_partition_description(ziel, &d) != ESP_OK || std::to_string(a.build) != d.version) {
        *fehler = "wrong version";
        return false;
    }
    if (esp_ota_set_boot_partition(ziel) != ESP_OK) { *fehler = "could not switch"; return false; }
    return true;
}

void Taste(void*) {
    TasteKurz taste;
    while (true) {
        if (taste.Takt(gpio_get_level(kBootTaste) == 0, esp_timer_get_time() / 1000)) {
            if (UpdateBereit().build) UpdateAusloesen();
            else ESP_LOGI(TAG, "BOOT-Taste: kein Update bereit.");
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

}  // namespace

bool UpdatePlatz() { return esp_ota_get_next_update_partition(nullptr) != nullptr; }

void UpdateAnbieten(const UpdateAngebot& a) {
    const esp_partition_t* ziel = esp_ota_get_next_update_partition(nullptr);
    const bool ok = ziel && AngebotGueltig(a.build, MR_BUILD, a.url, a.sha256, a.groesse, ziel->size);
    std::lock_guard<std::mutex> l(s_m);
    s_angebot = ok ? a : UpdateAngebot();
}

UpdateAngebot UpdateBereit() {
    std::lock_guard<std::mutex> l(s_m);
    return s_angebot;
}

bool UpdateAusloesen() {
    const UpdateAngebot a = UpdateBereit();
    if (!a.build) return false;
    nvs_handle_t h;
    if (nvs_open(kBereich, NVS_READWRITE, &h) != ESP_OK) return false;
    const bool ok = nvs_set_i32(h, "build", a.build) == ESP_OK && nvs_set_i64(h, "groesse", a.groesse) == ESP_OK &&
                    nvs_set_str(h, "url", a.url.c_str()) == ESP_OK && nvs_set_str(h, "sha", a.sha256.c_str()) == ESP_OK &&
                    nvs_set_str(h, "version", a.version.c_str()) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (!ok) return false;
    ESP_LOGI(TAG, "Update auf Build %d ausgeloest, Neustart.", a.build);
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
    return true;
}

void UpdateAusfuehren() {
    UpdateAngebot a;
    if (!AuftragHolen(&a)) return;
    const esp_partition_t* ziel = esp_ota_get_next_update_partition(nullptr);
    if (!ziel || !AngebotGueltig(a.build, MR_BUILD, a.url, a.sha256, a.groesse, ziel->size)) {
        ESP_LOGW(TAG, "Auftrag unbrauchbar, verworfen.");
        return;
    }
    ESP_LOGI(TAG, "Lade Build %d (%lld Byte) nach %s.", a.build, a.groesse, ziel->label);
    KonsoleMelden("UPDATE_START", std::to_string(a.build));
    led::zeige(led::Zustand::Nacharbeit);
    OsscFortschritt(0, "Installing update - do not unplug");
    std::string fehler;
    bool ok = false;
    for (int v = 0; v < 2 && !ok; ++v) ok = Laden(a, ziel, &fehler);
    if (!ok) {
        ESP_LOGE(TAG, "Update nicht installiert: %s", fehler.c_str());
        KonsoleMelden("UPDATE_FEHLER", fehler);
        OsscMeldung("Update failed", fehler + " - nothing was changed");
        vTaskDelay(pdMS_TO_TICKS(4000));
        return;
    }
    ESP_LOGI(TAG, "Build %d geschrieben und geprueft, Neustart.", a.build);
    KonsoleMelden("UPDATE_OK", std::to_string(a.build));
    OsscFortschritt(100, "Update installed - restarting");
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

void UpdateBestaetigen() {
    esp_ota_img_states_t s;
    const esp_partition_t* p = esp_ota_get_running_partition();
    if (!p || esp_ota_get_state_partition(p, &s) != ESP_OK || s != ESP_OTA_IMG_PENDING_VERIFY) return;
    const bool ok = esp_ota_mark_app_valid_cancel_rollback() == ESP_OK;
    ESP_LOGI(TAG, "Neue Firmware %s (%s).", ok ? "bestaetigt" : "NICHT bestaetigt", p->label);
}

void UpdateTasteStarten() {
    if (!UpdatePlatz()) return;
    if (xTaskCreate(Taste, "updatetaste", 4096, nullptr, 2, nullptr) != pdPASS)
        ESP_LOGW(TAG, "Aufgabe fuer die BOOT-Taste nicht gestartet.");
}

}  // namespace basis
