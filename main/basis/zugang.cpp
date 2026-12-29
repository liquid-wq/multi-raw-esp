#include "zugang.h"

#include "popup_wahl.h"

#include "esp_random.h"
#include "nvs.h"
#include <atomic>

namespace basis {
namespace {

const char* kBereich = "zugang";

std::string Lies(nvs_handle_t h, const char* schluessel) {
    size_t n = 0;
    if (nvs_get_str(h, schluessel, nullptr, &n) != ESP_OK || n == 0) return {};
    std::string s(n, '\0');
    if (nvs_get_str(h, schluessel, &s[0], &n) != ESP_OK) return {};
    s.resize(n - 1);    // Abschlussnull
    return s;
}

bool Schreib(nvs_handle_t h, const char* schluessel, const std::string& wert) {
    if (wert.empty()) {
        const esp_err_t e = nvs_erase_key(h, schluessel);
        return e == ESP_OK || e == ESP_ERR_NVS_NOT_FOUND;
    }
    return nvs_set_str(h, schluessel, wert.c_str()) == ESP_OK;
}

}  // namespace

void ZugangLaden(Zugang* z) {
    *z = Zugang();
    nvs_handle_t h;
    if (nvs_open(kBereich, NVS_READONLY, &h) != ESP_OK) return;
    z->wlan_name = Lies(h, "wlan_name");
    z->wlan_passwort = Lies(h, "wlan_pw");
    z->ra_benutzer = Lies(h, "ra_user");
    z->ra_token = Lies(h, "ra_token");
    z->ra_passwort_neu = Lies(h, "ra_pw_neu");
    z->fehler = Lies(h, "fehler");
    nvs_close(h);
}

bool ZugangSpeichern(const Zugang& z) {
    nvs_handle_t h;
    if (nvs_open(kBereich, NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = Schreib(h, "wlan_name", z.wlan_name) &&
              Schreib(h, "wlan_pw", z.wlan_passwort) &&
              Schreib(h, "ra_user", z.ra_benutzer) &&
              Schreib(h, "ra_token", z.ra_token) &&
              Schreib(h, "ra_pw_neu", z.ra_passwort_neu) &&
              Schreib(h, "fehler", z.fehler);
    ok = ok && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

std::string HotspotPasswort() {
    nvs_handle_t h;
    if (nvs_open(kBereich, NVS_READWRITE, &h) != ESP_OK) return "multiraw-einrichtung";
    std::string pw = Lies(h, "ap_pw");
    if (pw.size() < 8) {
        static const char kZeichen[] = "abcdefghjkmnpqrstuvwxyz23456789";
        pw.clear();
        for (int i = 0; i < 10; ++i) pw += kZeichen[esp_random() % (sizeof(kZeichen) - 1)];
        nvs_set_str(h, "ap_pw", pw.c_str());
        nvs_commit(h);
    }
    nvs_close(h);
    return pw;
}

#ifndef MR_MODULE_ENTHALTEN
#define MR_MODULE_ENTHALTEN 0x1F
#endif

// Kennung in der Firmware-Datei: das Einrichtungswerkzeug liest daraus, welche
// Werkzeuge eine (auch heruntergeladene) Firmware enthaelt, ohne sie zu starten.
#define MR_TEXT2(x) #x
#define MR_TEXT(x) MR_TEXT2(x)
extern "C" __attribute__((used)) const char kMrWerkzeugKennung[] =
    "MRWERKZEUGE=" MR_TEXT(MR_MODULE_ENTHALTEN) ";";

uint32_t ModuleEnthalten() {
    // Verweis, damit der Linker die Kennung nicht als unbenutzt entfernt.
    asm volatile("" ::"r"(kMrWerkzeugKennung));
    return (uint32_t)(MR_MODULE_ENTHALTEN) & kModuleAlle;
}

const WerkzeugInfo* Werkzeuge(int* anzahl) {
    static const WerkzeugInfo kListe[] = {
        {kModulMegaRaw, "MEGA-RAW", "Mega Drive", "Mega EverDrive PRO"},
        {kModulDreamRaw, "DREAM-RAW", "Dreamcast", "Coder's Cable"},
        {kModulRawTurn, "RAW-TURN", "Saturn", "SAROO"},
        {kModulRawSnes, "RAW-SNES", "SNES", "FXPak Pro"},
        {kModulRawNes, "RAW-NES", "NES", "EverDrive N8 PRO"},
    };
    *anzahl = (int)(sizeof(kListe) / sizeof(kListe[0]));
    return kListe;
}

uint32_t ModuleLaden() {
    nvs_handle_t h;
    uint32_t m = kModuleAlle;
    if (nvs_open("module", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u32(h, "aktiv", &m) != ESP_OK) m = kModuleAlle;
        nvs_close(h);
    }
    // Ein Haken fuer ein Werkzeug, das diese Firmware nicht enthaelt, zaehlt
    // nicht; er bleibt aber gespeichert und gilt nach einem Update.
    return m & ModuleEnthalten();
}

bool ModuleSpeichern(uint32_t maske) {
    nvs_handle_t h;
    if (nvs_open("module", NVS_READWRITE, &h) != ESP_OK) return false;
    const bool ok = nvs_set_u32(h, "aktiv", maske & kModuleAlle) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

namespace {
std::atomic<bool>& Testregion() {
    static std::atomic<bool> wert{[] {
        nvs_handle_t h;
        uint8_t n = 0;
        if (nvs_open("test", NVS_READONLY, &h) == ESP_OK) {
            if (nvs_get_u8(h, "ntsc", &n) != ESP_OK) n = 0;
            nvs_close(h);
        }
        return n == 1;
    }()};
    return wert;
}
}

bool TestregionNtsc() { return Testregion().load(); }

bool TestregionSpeichern(bool ntsc) {
    auto& wert = Testregion();
    if (wert.load() == ntsc) return true;
    nvs_handle_t h;
    if (nvs_open("test", NVS_READWRITE, &h) != ESP_OK) return false;
    const bool ok = nvs_set_u8(h, "ntsc", ntsc ? 1 : 0) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (ok) wert.store(ntsc);
    return ok;
}

namespace {
std::atomic<uint32_t> s_popup_konsole{0};

std::atomic<uint32_t>& Popup() {
    static std::atomic<uint32_t> wert{[] {
        nvs_handle_t h;
        uint32_t n = 0;
        if (nvs_open("popup", NVS_READONLY, &h) == ESP_OK) {
            if (nvs_get_u32(h, "konsolen", &n) != ESP_OK) n = 0;
            nvs_close(h);
        }
        return n;
    }()};
    return wert;
}
}

uint32_t PopupAlle() { return Popup().load(); }

int PopupWahl(uint32_t modul_bit) {
    for (int i = 0; i < 16; ++i)
        if (modul_bit == (1u << i)) return PopupAus(PopupAlle(), i);
    return kPopupAutomatisch;
}

bool PopupWahlSpeichern(int bitnr, int wahl) {
    if (!PopupGueltig(wahl) || bitnr < 0 || bitnr > 15) return false;
    const uint32_t alle = PopupMit(PopupAlle(), bitnr, wahl);
    if (alle == PopupAlle()) return true;
    nvs_handle_t h;
    if (nvs_open("popup", NVS_READWRITE, &h) != ESP_OK) return false;
    const bool ok = nvs_set_u32(h, "konsolen", alle) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (ok) Popup().store(alle);
    return ok;
}

void PopupKonsole(uint32_t modul_bit) { s_popup_konsole.store(modul_bit); }
uint32_t LaufendeKonsole() { return s_popup_konsole.load(); }

bool PopupOsscErlaubt() { return PopupOsscErlaubt(PopupAlle(), s_popup_konsole.load(), ModuleLaden()); }

uint32_t ModulBit(const std::string& name) {
    if (name == "MEGA-RAW") return kModulMegaRaw;
    if (name == "DREAM-RAW") return kModulDreamRaw;
    if (name == "RAW-TURN") return kModulRawTurn;
    if (name == "RAW-SNES") return kModulRawSnes;
    if (name == "RAW-NES") return kModulRawNes;
    return 0;
}

void ZugangLoeschen() {
    nvs_handle_t h;
    if (nvs_open(kBereich, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_all(h);
    nvs_commit(h);
    nvs_close(h);
}

}  // namespace basis
