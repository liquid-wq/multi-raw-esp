#include "konsole.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "krypto.h"
#include "led_rgb.h"
#include "neustart.h"
#include "ossc.h"
#include "popup_wahl.h"
#include "wlan.h"
#include "zugang.h"

#ifndef MR_BUILD
#define MR_BUILD 0
#endif
#ifndef MR_FINGERABDRUCK
#define MR_FINGERABDRUCK "unbekannt"
#endif

namespace basis {
namespace {

const char* TAG = "KONSOLE";
constexpr uart_port_t kUart = UART_NUM_0;
SemaphoreHandle_t s_ausgabe = nullptr;
// Letztes Ereignis (KonsoleMelden), fuer MRSTATUS: so sieht das Werkzeug auch
// nach dem Verbinden, ob das Board noch startet oder schon bereit ist.
char s_phase[24] = "START";

std::string Hex(const uint8_t* d, size_t n) {
    static const char* z = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) { s += z[d[i] >> 4]; s += z[d[i] & 15]; }
    return s;
}
std::string Hex(const std::string& s) { return Hex((const uint8_t*)s.data(), s.size()); }
std::string Hex(const std::vector<uint8_t>& v) { return Hex(v.data(), v.size()); }

bool AusHex(const std::string& h, std::vector<uint8_t>* aus) {
    if (h.size() % 2) return false;
    aus->clear();
    for (size_t i = 0; i < h.size(); i += 2) {
        char t[3] = {h[i], h[i + 1], 0};
        char* ende = nullptr;
        const long v = std::strtol(t, &ende, 16);
        if (ende != t + 2) return false;
        aus->push_back((uint8_t)v);
    }
    return true;
}

std::vector<std::string> Teile(const std::string& zeile) {
    std::vector<std::string> t;
    size_t pos = 0;
    while (pos < zeile.size()) {
        while (pos < zeile.size() && zeile[pos] == ' ') ++pos;
        size_t ende = zeile.find(' ', pos);
        if (ende == std::string::npos) ende = zeile.size();
        if (ende > pos) t.push_back(zeile.substr(pos, ende - pos));
        pos = ende;
    }
    return t;
}

// Antwort fuer das Werkzeug. printf statt ESP_LOG: ohne Zeitstempel und
// Farbe, und als ganze Zeile, damit sie nicht in eine Protokollzeile geraet.
void Antwort(const std::string& text) {
    if (s_ausgabe) xSemaphoreTake(s_ausgabe, portMAX_DELAY);
    std::printf("\nMR %s\n", text.c_str());
    std::fflush(stdout);
    if (s_ausgabe) xSemaphoreGive(s_ausgabe);
}

std::string Phase() {
    if (s_ausgabe) xSemaphoreTake(s_ausgabe, portMAX_DELAY);
    const std::string p = s_phase;
    if (s_ausgabe) xSemaphoreGive(s_ausgabe);
    return p;
}

void Loeschen(std::string& s) {
    if (!s.empty()) std::memset(&s[0], 0, s.size());
    s.clear();
}

// wlan \0 wlan-passwort \0 ra-benutzer \0 ra-passwort
bool Aufteilen(const std::string& klar, std::vector<std::string>* teile) {
    teile->clear();
    size_t pos = 0;
    for (int i = 0; i < 4; ++i) {
        const size_t ende = (i < 3) ? klar.find('\0', pos) : klar.size();
        if (ende == std::string::npos) return false;
        teile->push_back(klar.substr(pos, ende - pos));
        pos = ende + 1;
    }
    return true;
}

void Einrichten(const std::vector<std::string>& t) {
    if (!KryptoBereit()) { Antwort("FEHLER keine verschluesselte Sitzung"); return; }
    std::vector<uint8_t> n, g, tag;
    if (t.size() != 4 || !AusHex(t[1], &n) || !AusHex(t[2], &g) || !AusHex(t[3], &tag)) {
        Antwort("FEHLER Format");
        return;
    }
    std::string klar;
    if (!KryptoEntschluesseln(n, g, tag, &klar)) {
        Antwort("FEHLER Entschluesseln fehlgeschlagen");
        return;
    }
    std::vector<std::string> f;
    const bool ok = Aufteilen(klar, &f);
    Loeschen(klar);
    if (!ok) {
        for (std::string& s : f) Loeschen(s);
        Antwort("FEHLER Format");
        return;
    }
    // Leere Felder behalten den gespeicherten Wert:
    //   WLAN-Name leer             -> gespeichertes WLAN samt Passwort bleibt
    //   gleicher Name, Passwort leer -> gespeichertes WLAN-Passwort bleibt
    //   RA-Benutzer leer           -> gespeicherter Benutzer bleibt
    //   RA-Passwort leer           -> gespeicherter Sitzungsschluessel bleibt
    Zugang z;
    ZugangLaden(&z);
    if (!f[0].empty()) {
        const bool gleiches_netz = (f[0] == z.wlan_name);
        z.wlan_name = f[0];
        if (!f[1].empty() || !gleiches_netz) z.wlan_passwort = f[1];
    }
    if (!f[2].empty()) {
        if (f[2] != z.ra_benutzer) z.ra_token.clear();
        z.ra_benutzer = f[2];
    }
    if (!f[3].empty()) z.ra_passwort_neu = f[3];
    for (std::string& s : f) Loeschen(s);
    if (z.wlan_name.empty() || z.ra_benutzer.empty() ||
        (z.ra_passwort_neu.empty() && z.ra_token.empty())) {
        Loeschen(z.wlan_passwort);
        Loeschen(z.ra_passwort_neu);
        Antwort("FEHLER WLAN, RA-Benutzer und RA-Passwort fehlen noch");
        return;
    }
    z.fehler.clear();
    const bool gespeichert = ZugangSpeichern(z);
    Loeschen(z.wlan_passwort);
    Loeschen(z.ra_passwort_neu);
    if (!gespeichert) { Antwort("FEHLER Speichern im Flash fehlgeschlagen"); return; }
    ESP_LOGI(TAG, "Zugang gespeichert: WLAN \"%s\", RA-Benutzer %s.", z.wlan_name.c_str(),
             z.ra_benutzer.c_str());
    Antwort("OK");
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
}

void Befehl(const std::string& zeile) {
    const std::vector<std::string> t = Teile(zeile);
    if (t.empty()) return;
    const std::string& b = t[0];

    if (b == "MRHELLO") {
        std::vector<uint8_t> pub;
        if (!KryptoNeu(&pub)) { Antwort("FEHLER Schluesselpaar"); return; }
        char kopf[64];
        std::snprintf(kopf, sizeof(kopf), "HELLO %d %s ", MR_BUILD, MR_FINGERABDRUCK);
        Antwort(kopf + Hex(pub));
    } else if (b == "MRKEY") {
        std::vector<uint8_t> pub;
        if (t.size() != 2 || !AusHex(t[1], &pub) || !KryptoSchluessel(pub))
            Antwort("FEHLER Schluesselaustausch");
        else
            Antwort("KEY OK");
    } else if (b == "MRSTATUS") {
        Zugang z;
        ZugangLaden(&z);
        Antwort("STATUS " + (z.wlan_name.empty() ? std::string("-") : Hex(z.wlan_name)) + " " +
                (z.ra_benutzer.empty() ? std::string("-") : Hex(z.ra_benutzer)) + " " +
                (z.ra_token.empty() ? "nein" : "ja") + " " + (WlanSteht() ? "ja" : "nein") + " " +
                Phase());
        Loeschen(z.wlan_passwort);
        Loeschen(z.ra_passwort_neu);
    } else if (b == "MRSCAN") {
        if (!WlanBereit()) { Antwort("FEHLER WLAN startet noch"); return; }
        bool ok = false;
        const std::vector<Netz> netze = WlanSuchen(&ok);
        if (!ok) { Antwort("FEHLER WLAN-Suche gerade nicht moeglich"); return; }
        for (const Netz& n : netze)
            Antwort("NETZ " + std::to_string(n.rssi) + " " + (n.offen ? "1 " : "0 ") + Hex(n.name));
        Antwort("NETZENDE " + std::to_string(netze.size()));
    } else if (b == "MRSETUPX") {
        Einrichten(t);
    } else if (b == "MRAPPW") {
        std::vector<uint8_t> n, g, tag;
        if (!KryptoVerschluesseln(HotspotPasswort(), &n, &g, &tag))
            Antwort("FEHLER keine verschluesselte Sitzung");
        else
            Antwort("APPW " + Hex(n) + " " + Hex(g) + " " + Hex(tag));
    } else if (b == "MRTESTREGION") {
        if (t.size() != 2 || (t[1] != "0" && t[1] != "1")) {
            Antwort("FEHLER TESTREGION 0/1"); return;
        }
        if (!TestregionSpeichern(t[1] == "1")) {
            Antwort("FEHLER Speichern im Flash fehlgeschlagen"); return;
        }
        ESP_LOGI(TAG, "Testregion: %s", TestregionNtsc() ? "NTSC" : "Original");
        Antwort(std::string("TESTREGION ") + (TestregionNtsc() ? "1" : "0"));
    } else if (b == "MRMODULE") {
        // ohne Wert: abfragen; mit Wert (Bitmaske, dezimal): speichern
        if (t.size() >= 2) {
            const unsigned long m = std::strtoul(t[1].c_str(), nullptr, 10);
            if (!ModuleSpeichern((uint32_t)m)) { Antwort("FEHLER Speichern im Flash fehlgeschlagen"); return; }
            ESP_LOGI(TAG, "Aktive Werkzeuge: Maske %lu.", (unsigned long)ModuleLaden());
        }
        // MODULE <installiert> <enthalten>; aeltere Werkzeuge lesen nur die erste Zahl.
        Antwort("MODULE " + std::to_string(ModuleLaden()) + " " + std::to_string(ModuleEnthalten()));
    } else if (b == "MRPOPUP") {
        // MRPOPUP: abfragen. MRPOPUP <Bitnummer> <Wahl>: speichern (basis/popup_wahl.h).
        if (t.size() >= 3) {
            const bool vorher = PopupOsscErlaubt();
            const int bitnr = std::atoi(t[1].c_str()), wahl = std::atoi(t[2].c_str());
            if (!PopupWahlSpeichern(bitnr, wahl)) { Antwort("FEHLER Speichern im Flash fehlgeschlagen"); return; }
            // Eine stehende Meldung darf nach dem Abschalten nicht im Bild bleiben.
            if (vorher && !PopupOsscErlaubt()) OsscAbloesen(wahl == kPopupAus ? "Popups off" : "Popups in the game");
            ESP_LOGI(TAG, "Popups: Werkzeug %d, Auswahl %d.", bitnr, wahl);
        }
        Antwort("POPUP " + std::to_string(PopupAlle()));
    } else if (b == "MRWERKZEUGE") {
        // Namen aller bekannten Werkzeuge, fuer Einrichtungs-Installer, die sie
        // noch nicht kennen und gerade keine Online-Liste haben.
        int n = 0;
        const WerkzeugInfo* w = Werkzeuge(&n);
        for (int i = 0; i < n; ++i) {
            int bitnr = 0;
            while (bitnr < 31 && !(w[i].bit & (1u << bitnr))) ++bitnr;
            Antwort("WERKZEUG " + std::to_string(bitnr) + " " + Hex(std::string(w[i].name)) + " " +
                    Hex(std::string(w[i].konsole)) + " " + Hex(std::string(w[i].geraet)) + " " +
                    ((ModuleEnthalten() & w[i].bit) ? "1" : "0"));
        }
        Antwort("WERKZEUGENDE " + std::to_string(n));
    } else if (b == "MRFEIER") {
        // Regenbogen wie bei einer Freischaltung, z. B. fuer Vorfuehrungen
        led::feier();
        Antwort("OK");
    } else if (b == "MRNEUSTARTS") {
        // Ungewollte Neustarts (basis/neustart.h), der neueste zuletzt
        const std::vector<std::string> l = NeustartListe();
        for (const std::string& e : l) Antwort("NEUSTART " + Hex(e));
        Antwort("NEUSTARTENDE " + std::to_string(l.size()));
    } else if (b == "MRRESET") {
        ZugangLoeschen();
        Antwort("OK");
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
}

void Aufgabe(void*) {
    std::string zeile;
    uint8_t b;
    while (true) {
        if (uart_read_bytes(kUart, &b, 1, portMAX_DELAY) != 1) continue;
        if (b == '\r') continue;
        if (b == '\n') {
            if (zeile.rfind("MR", 0) == 0) Befehl(zeile);
            Loeschen(zeile);
            continue;
        }
        if (zeile.size() < 2048) zeile += (char)b;
    }
}

}  // namespace

void KonsoleStarten() {
    s_ausgabe = xSemaphoreCreateMutex();
    if (!uart_is_driver_installed(kUart)) {
        if (uart_driver_install(kUart, 4096, 0, 0, nullptr, 0) != ESP_OK) {
            ESP_LOGW(TAG, "Konsole nicht lesbar - Einrichtung nur ueber den Hotspot.");
            return;
        }
    }
    // Eigene Aufgabe mit Platz fuer die Schluesselrechnung (ECDH, SHA-256).
    xTaskCreate(Aufgabe, "konsole", 12288, nullptr, 3, nullptr);
}

void KonsoleMelden(const char* art, const std::string& text) {
    if (s_ausgabe) xSemaphoreTake(s_ausgabe, portMAX_DELAY);
    std::snprintf(s_phase, sizeof(s_phase), "%s", art);
    if (s_ausgabe) xSemaphoreGive(s_ausgabe);
    Antwort(std::string("EREIGNIS ") + art + (text.empty() ? "" : " " + text));
}

}  // namespace basis
