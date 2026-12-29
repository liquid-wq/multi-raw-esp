#include "wlan.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

namespace basis {
namespace {

const char* TAG = "WLAN";
constexpr EventBits_t kVerbunden = BIT0;
constexpr EventBits_t kSucheFertig = BIT1;
// Nur eine Suche zur Zeit: Die Startsuche des Hotspots und die Suche des
// Einrichtungsprogramms duerfen nicht gleichzeitig laufen.
SemaphoreHandle_t s_such_sperre = nullptr;
EventGroupHandle_t s_ereignisse = nullptr;
int s_versuche = 0;
int s_abweisungen = 0;      // in Folge
bool s_soll_verbinden = false;
bool s_hotspot = false;
esp_netif_t* s_ap_netif = nullptr;
// Muss gueltig bleiben: esp_netif merkt sich nur den Zeiger.
const char kPortalAdresse[] = "http://192.168.4.1";

void Ereignis(void*, esp_event_base_t basis, int32_t id, void* daten) {
    if (basis == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_soll_verbinden) esp_wifi_connect();
    } else if (basis == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_ereignisse, kVerbunden);
        if (!s_soll_verbinden) return;
        ++s_versuche;
        const wifi_event_sta_disconnected_t* g = static_cast<const wifi_event_sta_disconnected_t*>(daten);
        const int grund = g ? (int)g->reason : 0;
        const bool abgewiesen = grund == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
                                grund == WIFI_REASON_HANDSHAKE_TIMEOUT ||
                                grund == WIFI_REASON_MIC_FAILURE || grund == WIFI_REASON_AUTH_FAIL;
        s_abweisungen = abgewiesen ? s_abweisungen + 1 : 0;
        // Nicht aufgeben: Am Geraet sitzt niemand, der neu startet.
        if (s_versuche <= 5 || s_versuche % 10 == 0)
            ESP_LOGI(TAG, "Verbindung weg (Grund %d), neuer Versuch (%d).", grund, s_versuche);
        esp_wifi_connect();
    } else if (basis == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        const wifi_event_sta_scan_done_t* s = static_cast<const wifi_event_sta_scan_done_t*>(daten);
        if (s && s->status != 0) ESP_LOGW(TAG, "Suche vom Treiber abgebrochen.");
        xEventGroupSetBits(s_ereignisse, kSucheFertig);
    } else if (basis == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        ESP_LOGI(TAG, "Ein Geraet hat sich mit dem Hotspot verbunden.");
    } else if (basis == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        ESP_LOGI(TAG, "Ein Geraet hat den Hotspot verlassen.");
    } else if (basis == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t* e = static_cast<const ip_event_got_ip_t*>(daten);
        ESP_LOGI(TAG, "IP erhalten: " IPSTR, IP2STR(&e->ip_info.ip));
        s_versuche = 0;
        s_abweisungen = 0;
        xEventGroupSetBits(s_ereignisse, kVerbunden);
    }
}

}  // namespace

void WlanStarten() {
    s_ereignisse = xEventGroupCreate();
    s_such_sperre = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        &Ereignis, nullptr, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                        &Ereignis, nullptr, nullptr));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    // Kein Modem-Schlaf: Das Geraet haengt ohnehin am Strom.
    esp_wifi_set_ps(WIFI_PS_NONE);
}

bool WlanVerbinden(const std::string& name, const std::string& passwort, int timeout_ms) {
    wifi_config_t cfg = {};
    std::strncpy((char*)cfg.sta.ssid, name.c_str(), sizeof(cfg.sta.ssid) - 1);
    std::strncpy((char*)cfg.sta.password, passwort.c_str(), sizeof(cfg.sta.password) - 1);
    cfg.sta.threshold.authmode = passwort.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;

    // Mehrere Sender mit demselben Namen (Repeater, Mesh): alle Kanaele
    // absuchen und den staerksten nehmen, nicht den zuerst gefundenen.
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    cfg.sta.failure_retry_cnt = 3;

    s_soll_verbinden = false;
    esp_wifi_disconnect();
    xEventGroupClearBits(s_ereignisse, kVerbunden);
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    s_soll_verbinden = true;
    s_versuche = 0;
    s_abweisungen = 0;
    ESP_LOGI(TAG, "Verbinde mit \"%s\" ...", name.c_str());
    esp_wifi_connect();
    const EventBits_t b = xEventGroupWaitBits(s_ereignisse, kVerbunden, pdFALSE, pdFALSE,
                                              pdMS_TO_TICKS(timeout_ms));
    return (b & kVerbunden) != 0;
}

bool WlanSteht() {
    return s_ereignisse && (xEventGroupGetBits(s_ereignisse) & kVerbunden);
}

bool WlanAbgewiesen() { return s_abweisungen >= 3; }

bool WlanBereit() { return s_ereignisse != nullptr; }

void HotspotStarten(const char* name, const std::string& passwort) {
    if (s_hotspot) return;
    wifi_config_t ap = {};
    std::strncpy((char*)ap.ap.ssid, name, sizeof(ap.ap.ssid) - 1);
    ap.ap.ssid_len = (uint8_t)std::strlen((const char*)ap.ap.ssid);
    std::strncpy((char*)ap.ap.password, passwort.c_str(), sizeof(ap.ap.password) - 1);
    ap.ap.channel = 1;
    ap.ap.max_connection = 4;
    // Verschluesselte Funkstrecke: Ueber den Hotspot gehen Passwoerter.
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.pmf_cfg.required = false;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    // DHCP-Option 114 (RFC 8910): nennt Handys die Adresse der
    // Einrichtungsseite, damit sie sie beim Verbinden selbst oeffnen.
    // Vorgehen aus dem Captive-Portal-Beispiel von ESP-IDF.
    if (s_ap_netif) {
        esp_netif_dhcps_stop(s_ap_netif);
        esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI,
                               (void*)kPortalAdresse, sizeof(kPortalAdresse) - 1);
        esp_netif_dhcps_start(s_ap_netif);
    }
    s_hotspot = true;
    ESP_LOGI(TAG, "Hotspot \"%s\" offen (WPA2), Einrichtung unter http://192.168.4.1", name);
}

namespace {

// Eine Suche ueber alle Kanaele mit fester Verweildauer. Rueckgabe: Fehler
// des Treibers; *anzahl = gefundene Netze.
esp_err_t EinmalSuchen(uint16_t* anzahl) {
    wifi_scan_config_t sc = {};
    sc.show_hidden = false;
    sc.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    sc.scan_time.active.min = 120;
    sc.scan_time.active.max = 300;
    // Waehrend die Station sich gerade verbindet, lehnt der Treiber die Suche
    // ab (ESP_ERR_WIFI_STATE). Dann kurz warten und noch einmal.
    esp_err_t e = ESP_FAIL;
    for (int i = 0; i < 4; ++i) {
        const int64_t start = esp_timer_get_time();
        // Ohne Blockieren starten und selbst auf SCAN_DONE warten.
        xEventGroupClearBits(s_ereignisse, kSucheFertig);
        e = esp_wifi_scan_start(&sc, false);
        if (e == ESP_OK &&
            !(xEventGroupWaitBits(s_ereignisse, kSucheFertig, pdTRUE, pdFALSE, pdMS_TO_TICKS(10000)) & kSucheFertig)) {
            esp_wifi_scan_stop();
            e = ESP_ERR_TIMEOUT;
        }
        *anzahl = 0;
        if (e == ESP_OK) esp_wifi_scan_get_ap_num(anzahl);
        ESP_LOGI(TAG, "WLAN-Suche: %s, %u Netze, %d ms%s", esp_err_to_name(e), (unsigned)*anzahl,
                 (int)((esp_timer_get_time() - start) / 1000), s_hotspot ? " (Hotspot an)" : "");
        if (e == ESP_OK) break;
        vTaskDelay(pdMS_TO_TICKS(1500));
    }
    return e;
}

}  // namespace

std::vector<Netz> WlanSuchenGesperrt(bool* ok);

std::vector<Netz> WlanSuchen(bool* ok) {
    if (ok) *ok = false;
    if (!WlanBereit()) return {};
    xSemaphoreTake(s_such_sperre, portMAX_DELAY);
    std::vector<Netz> netze = WlanSuchenGesperrt(ok);
    xSemaphoreGive(s_such_sperre);
    return netze;
}

std::vector<Netz> WlanSuchenGesperrt(bool* ok) {
    std::vector<Netz> netze;
    uint16_t n = 0;
    esp_err_t e = ESP_OK;
    // Mit offenem Hotspot (STA+AP) den Hotspot fuer die Suche kurz anhalten
    // und danach wieder oeffnen.
    if (s_hotspot) {
        esp_wifi_set_mode(WIFI_MODE_STA);
        vTaskDelay(pdMS_TO_TICKS(200));
        e = EinmalSuchen(&n);
        // Liste vor dem Moduswechsel abholen (unten), Hotspot danach wieder an
        std::vector<wifi_ap_record_t> liste(n > 30 ? 30 : n);
        uint16_t m = (uint16_t)liste.size();
        if (e == ESP_OK && m && esp_wifi_scan_get_ap_records(&m, liste.data()) != ESP_OK) m = 0;
        esp_wifi_set_mode(WIFI_MODE_APSTA);
        ESP_LOGI(TAG, "Hotspot wieder offen.");
        if (e != ESP_OK) return netze;
        if (ok) *ok = true;
        std::sort(liste.begin(), liste.begin() + m,
                  [](const wifi_ap_record_t& a, const wifi_ap_record_t& b) { return a.rssi > b.rssi; });
        for (uint16_t i = 0; i < m; ++i) {
            Netz z;
            z.name = (const char*)liste[i].ssid;
            z.rssi = liste[i].rssi;
            z.offen = liste[i].authmode == WIFI_AUTH_OPEN;
            if (z.name.empty()) continue;
            bool doppelt = false;
            for (const Netz& v : netze) doppelt = doppelt || v.name == z.name;
            if (!doppelt) netze.push_back(z);
        }
        return netze;
    }
    e = EinmalSuchen(&n);
    if (e != ESP_OK) return netze;
    if (ok) *ok = true;
    if (n > 30) n = 30;
    std::vector<wifi_ap_record_t> liste(n);
    if (n && esp_wifi_scan_get_ap_records(&n, liste.data()) == ESP_OK) {
        std::sort(liste.begin(), liste.begin() + n,
                  [](const wifi_ap_record_t& a, const wifi_ap_record_t& b) { return a.rssi > b.rssi; });
        for (uint16_t i = 0; i < n; ++i) {
            Netz z;
            z.name = (const char*)liste[i].ssid;
            z.rssi = liste[i].rssi;
            z.offen = liste[i].authmode == WIFI_AUTH_OPEN;
            if (z.name.empty()) continue;
            bool doppelt = false;
            for (const Netz& v : netze) doppelt = doppelt || v.name == z.name;
            if (!doppelt) netze.push_back(z);
        }
    } else {
        esp_wifi_clear_ap_list();
    }
    return netze;
}

void ZeitStellen() {
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    static bool gestartet = false;
    if (!gestartet) {
        esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
        esp_netif_sntp_init(&cfg);
        gestartet = true;
    }
    for (int i = 0; i < 15; ++i) {
        if (esp_netif_sntp_sync_wait(pdMS_TO_TICKS(2000)) == ESP_OK) break;
        ESP_LOGI(TAG, "Warte auf die Uhrzeit (%d/15) ...", i + 1);
    }
    const time_t jetzt = time(nullptr);
    struct tm t = {};
    localtime_r(&jetzt, &t);
    char text[32];
    strftime(text, sizeof(text), "%d.%m.%Y %H:%M:%S", &t);
    ESP_LOGI(TAG, "Uhrzeit: %s", text);
}

}  // namespace basis
