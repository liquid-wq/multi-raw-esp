#include "basis/neustart.h"

#include <cstdio>

#include "esp_core_dump.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs.h"

namespace basis {
namespace {

const char* TAG = "NEUSTART";
constexpr const char* kBereich = "neustart";
constexpr int kAnzahl = 4;   // so viele Eintraege bleiben erhalten

const char* Grund(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_PANIC: return "Absturz";
        case ESP_RST_INT_WDT: return "Watchdog (Interrupt)";
        case ESP_RST_TASK_WDT: return "Watchdog (Aufgabe)";
        case ESP_RST_WDT: return "Watchdog";
        case ESP_RST_BROWNOUT: return "Spannungseinbruch";
        default: return nullptr;   // Einschalten, Reset-Taste, gewollter Neustart
    }
}

// Aufgabe, Adresse und Aufrufkette aus dem Core-Dump, danach loeschen.
std::string AusCoreDump() {
    if (esp_core_dump_image_check() != ESP_OK) return {};
    std::string s;
    esp_core_dump_summary_t* z = new esp_core_dump_summary_t();
    if (esp_core_dump_get_summary(z) == ESP_OK) {
        char t[64];
        std::snprintf(t, sizeof(t), " in %s bei 0x%08lx", z->exc_task, (unsigned long)z->exc_pc);
        s = t;
        if (z->exc_bt_info.corrupted) s += ", Aufrufkette beschaedigt";
        s += ", Kette";
        for (uint32_t i = 0; i < z->exc_bt_info.depth && i < 8; ++i) {
            std::snprintf(t, sizeof(t), " 0x%08lx", (unsigned long)z->exc_bt_info.bt[i]);
            s += t;
        }
    }
    delete z;
    esp_core_dump_image_erase();
    return s;
}

}  // namespace

bool NeustartPruefen() {
    const esp_reset_reason_t r = esp_reset_reason();
    const char* grund = Grund(r);
    if (!grund) {
        esp_core_dump_image_erase();   // alter Rest, gehoert zu keinem Eintrag
        return false;
    }
    std::string eintrag = std::string(grund) + " (Build " + std::to_string(MR_BUILD) + ")";
    if (r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT)
        eintrag += AusCoreDump();
    ESP_LOGE(TAG, "Letzter Neustart ungewollt: %s", eintrag.c_str());

    nvs_handle_t h;
    if (nvs_open(kBereich, NVS_READWRITE, &h) != ESP_OK) return true;
    uint32_t nr = 0;
    nvs_get_u32(h, "nr", &nr);
    char schluessel[8];
    std::snprintf(schluessel, sizeof(schluessel), "e%d", (int)(nr % kAnzahl));
    nvs_set_str(h, schluessel, eintrag.c_str());
    nvs_set_u32(h, "nr", nr + 1);
    nvs_commit(h);
    nvs_close(h);
    return true;
}

std::vector<std::string> NeustartListe() {
    std::vector<std::string> l;
    nvs_handle_t h;
    if (nvs_open(kBereich, NVS_READONLY, &h) != ESP_OK) return l;
    uint32_t nr = 0;
    nvs_get_u32(h, "nr", &nr);
    const uint32_t ab = nr > kAnzahl ? nr - kAnzahl : 0;
    for (uint32_t i = ab; i < nr; ++i) {
        char schluessel[8];
        std::snprintf(schluessel, sizeof(schluessel), "e%d", (int)(i % kAnzahl));
        char t[400];
        size_t n = sizeof(t);
        if (nvs_get_str(h, schluessel, t, &n) == ESP_OK) l.push_back(t);
    }
    nvs_close(h);
    return l;
}

}  // namespace basis
