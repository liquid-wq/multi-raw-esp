#include "basis/nachricht.h"

#include <mutex>

#include "core/http.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "json.h"
#include "nvs.h"

#include "basis/ossc.h"
#include "basis/popup_wahl.h"
#include "basis/zugang.h"

namespace basis {
namespace {

const char* TAG = "NACHRICHT";
const char* kHost = "raw-tools.de";
const char* kBereich = "nachricht";
constexpr int kAnzeigen = 3;                         // so viele Spielstarts lang
constexpr int64_t kNachSpielstartUs = 15 * 1000000LL;  // nach der Spielmeldung
constexpr int64_t kAbrufAbstandUs = 6LL * 3600 * 1000000LL;
constexpr int64_t kFehlerAbstandUs = 10LL * 60 * 1000000LL;

std::mutex s_m;
std::string s_spiel;            // laufendes Spiel
int64_t s_start_us = 0;         // Spielstart, 0 = schon behandelt
std::string s_text;             // freie Nachricht (leer = keine)
int s_nachricht_rest = 0;
int s_update_build = 0;         // angekuendigte Firmware (0 = keine)
int s_update_rest = 0;
bool s_abruf_laeuft = false;
int64_t s_naechster_abruf_us = 0;

int32_t Lies(nvs_handle_t h, const char* k) {
    int32_t v = 0;
    nvs_get_i32(h, k, &v);
    return v;
}

void Speichern(const char* k_id, int32_t id, const char* k_rest, int32_t rest) {
    nvs_handle_t h;
    if (nvs_open(kBereich, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i32(h, k_id, id);
    nvs_set_i32(h, k_rest, rest);
    nvs_commit(h);
    nvs_close(h);
}

// Liefert die Datei als JSON-Objekt; false bei Netzfehler, fehlender Datei
// oder kaputtem Inhalt.
bool Laden(const char* pfad, Json* j) {
    core::HttpAntwort a = core::HttpGet(kHost, pfad, 15000);
    if (!a.ok) return false;
    std::string& t = a.koerper;
    if (t.size() >= 3 && (unsigned char)t[0] == 0xEF && (unsigned char)t[1] == 0xBB &&
        (unsigned char)t[2] == 0xBF)
        t.erase(0, 3);
    try {
        *j = Json::parse(t);
    } catch (...) {
        return false;
    }
    return j->type() == Json::Type::Object;
}

int64_t Zahl(const Json& j, const char* k, int64_t vorgabe) {
    const Json* v = j.find(k);
    return (v && v->type() == Json::Type::Int) ? v->as_int() : vorgabe;
}

// Beide Dateien holen und mit dem Gemerkten im NVS abgleichen.
bool Abrufen() {
    bool netz_ok = false;
    nvs_handle_t h;
    int32_t gemerkt_id = 0, gemerkt_rest = 0, gemerkt_build = 0, gemerkt_build_rest = 0;
    if (nvs_open(kBereich, NVS_READONLY, &h) == ESP_OK) {
        gemerkt_id = Lies(h, "id");
        gemerkt_rest = Lies(h, "rest");
        gemerkt_build = Lies(h, "upd");
        gemerkt_build_rest = Lies(h, "upd_rest");
        nvs_close(h);
    }

    Json j;
    if (Laden("/data/multiraw_esp.json", &j)) {
        netz_ok = true;
        const Json* fw = j.find("firmware");
        const int64_t build = fw ? Zahl(*fw, "build", 0) : 0;
        if (build > MR_BUILD) {
            if (build != gemerkt_build) {
                gemerkt_build = (int32_t)build;
                gemerkt_build_rest = kAnzeigen;
                Speichern("upd", gemerkt_build, "upd_rest", gemerkt_build_rest);
                ESP_LOGI(TAG, "Neue Firmware %d verfuegbar.", (int)build);
            }
            std::lock_guard<std::mutex> l(s_m);
            s_update_build = gemerkt_build;
            s_update_rest = gemerkt_build_rest;
        }
    }

    if (Laden("/data/nachricht_multiraw_esp.json", &j)) {
        netz_ok = true;
        const int64_t id = Zahl(j, "id", 0);
        const Json* en = j.find("en");
        std::string text = (en && en->type() == Json::Type::String) ? en->as_string() : "";
        if (text.size() > 140) text.resize(140);
        const bool passt = MR_BUILD >= Zahl(j, "ab_build", 0) && MR_BUILD <= Zahl(j, "bis_build", 1000000);
        if (id > 0 && !text.empty() && passt) {
            if (id != gemerkt_id) {
                gemerkt_id = (int32_t)id;
                gemerkt_rest = kAnzeigen;
                Speichern("id", gemerkt_id, "rest", gemerkt_rest);
                ESP_LOGI(TAG, "Neue Nachricht %d.", (int)id);
            }
            std::lock_guard<std::mutex> l(s_m);
            s_text = text;
            s_nachricht_rest = gemerkt_rest;
        } else {
            std::lock_guard<std::mutex> l(s_m);
            s_text.clear();
            s_nachricht_rest = 0;
        }
    }
    // Fehlt die Nachrichtendatei (404), gibt es keine Nachricht; ob das Netz
    // geht, zeigt die Firmware-Datei.
    return netz_ok;
}

void AbrufAufgabe(void*) {
    const bool ok = Abrufen();
    {
        std::lock_guard<std::mutex> l(s_m);
        s_abruf_laeuft = false;
        // Ohne Netz bald wieder versuchen, sonst in 6 Stunden.
        s_naechster_abruf_us = esp_timer_get_time() + (ok ? kAbrufAbstandUs : kFehlerAbstandUs);
    }
    vTaskDelete(nullptr);
}

void AbrufStarten() {
    {
        std::lock_guard<std::mutex> l(s_m);
        if (s_abruf_laeuft) return;
        s_abruf_laeuft = true;
        s_naechster_abruf_us = esp_timer_get_time() + kAbrufAbstandUs;
    }
    // HTTPS braucht Stapel; die Aufgabe beendet sich nach dem Abruf.
    if (xTaskCreate(AbrufAufgabe, "nachricht_ab", 20480, nullptr, 2, nullptr) != pdPASS) {
        std::lock_guard<std::mutex> l(s_m);
        s_abruf_laeuft = false;
        ESP_LOGW(TAG, "Abruf-Aufgabe nicht gestartet.");
    }
}

// Wievielte Anzeige von kAnzeigen, z. B. "2/3".
std::string Zaehler(int nr) {
    if (nr < 1) nr = 1;
    if (nr > kAnzeigen) nr = kAnzeigen;
    return std::to_string(nr) + "/" + std::to_string(kAnzeigen);
}

void Aufgabe(void*) {
    while (true) {
        const int64_t jetzt = esp_timer_get_time();
        bool abrufen;
        {
            std::lock_guard<std::mutex> l(s_m);
            abrufen = jetzt >= s_naechster_abruf_us;
        }
        if (abrufen) AbrufStarten();

        bool update = false, nachricht = false;
        int build = 0, nr_update = 0, nr_nachricht = 0;
        std::string text;
        {
            std::lock_guard<std::mutex> l(s_m);
            if (s_start_us && PopupOsscErlaubt() && !s_spiel.empty() && jetzt - s_start_us >= kNachSpielstartUs) {
                s_start_us = 0;
                if (s_update_rest > 0) {
                    update = true;
                    build = s_update_build;
                    nr_update = kAnzeigen - s_update_rest + 1;   // 1/3, 2/3, 3/3
                    --s_update_rest;
                }
                if (s_nachricht_rest > 0 && !s_text.empty()) {
                    nachricht = true;
                    text = s_text;
                    nr_nachricht = kAnzeigen - s_nachricht_rest + 1;
                    --s_nachricht_rest;
                }
            }
        }
        if (update) {
            OsscZeigen("Update available " + Zaehler(nr_update), "Start the MULTI-RAW ESP setup program on your PC to install it", -1);
            nvs_handle_t h;
            if (nvs_open(kBereich, NVS_READWRITE, &h) == ESP_OK) {
                std::lock_guard<std::mutex> l(s_m);
                nvs_set_i32(h, "upd_rest", s_update_rest);
                nvs_commit(h);
                nvs_close(h);
            }
            ESP_LOGI(TAG, "Update-Hinweis %d gezeigt.", build);
        }
        if (nachricht) {
            OsscZeigen("News " + Zaehler(nr_nachricht), text, -1);
            nvs_handle_t h;
            if (nvs_open(kBereich, NVS_READWRITE, &h) == ESP_OK) {
                std::lock_guard<std::mutex> l(s_m);
                nvs_set_i32(h, "rest", s_nachricht_rest);
                nvs_commit(h);
                nvs_close(h);
            }
            ESP_LOGI(TAG, "Nachricht gezeigt.");
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

}  // namespace

void NachrichtStarten() {
    static bool gestartet = false;
    if (gestartet) return;
    gestartet = true;
    if (xTaskCreate(Aufgabe, "nachricht", 4096, nullptr, 2, nullptr) != pdPASS)
        ESP_LOGW(TAG, "Aufgabe nicht gestartet.");
}

void NachrichtSpiel(const std::string& spiel) {
    std::lock_guard<std::mutex> l(s_m);
    if (spiel == s_spiel) return;   // Liste nach einer Freischaltung, gleiches Spiel
    s_spiel = spiel;
    s_start_us = spiel.empty() ? 0 : esp_timer_get_time();
}

}  // namespace basis
