// Zugangsdaten im Flash des Geraets (NVS).
//
// Dauerhaft liegen WLAN-Name, WLAN-Passwort, RA-Benutzer und der
// RA-Sitzungsschluessel. Das RA-Passwort steht nur zwischen Einrichtung und
// erster erfolgreicher Anmeldung im Speicher und wird danach geloescht.
#pragma once

#include <string>

namespace basis {

struct Zugang {
    std::string wlan_name;
    std::string wlan_passwort;
    std::string ra_benutzer;
    std::string ra_token;
    std::string ra_passwort_neu;   // nur bis zur ersten Anmeldung
    std::string fehler;            // Grund, warum die Einrichtung wieder offen ist

    bool Einrichtbar() const {
        return !wlan_name.empty() && !ra_benutzer.empty() &&
               (!ra_token.empty() || !ra_passwort_neu.empty());
    }
};

void ZugangLaden(Zugang* z);
bool ZugangSpeichern(const Zugang& z);
void ZugangLoeschen();

// WPA2-Passwort des Einrichtungs-Hotspots, je Board zufaellig, beim ersten
// Aufruf erzeugt und gespeichert. 10 Zeichen ohne Verwechsler (0/O, 1/l/I).
std::string HotspotPasswort();

// Welche Werkzeuge auf dem Board arbeiten (ein Bit je Werkzeug). Eigener
// NVS-Bereich, bleibt beim Loeschen der Zugangsdaten erhalten. Ohne Eintrag:
// alle.
constexpr uint32_t kModulMegaRaw = 1u << 0;
constexpr uint32_t kModulDreamRaw = 1u << 1;
constexpr uint32_t kModulRawTurn = 1u << 2;
constexpr uint32_t kModulRawSnes = 1u << 3;
constexpr uint32_t kModulRawNes = 1u << 4;
constexpr uint32_t kModuleAlle = 0x1F;

// Die Bits sind ab Version 1.0 fest: neue Werkzeuge bekommen neue Bits, alte
// behalten ihres. Ein alter Einrichtungs-Installer versteht so auch neue Firmware.

// Welche Werkzeuge diese Firmware enthaelt (beim Bauen festgelegt,
// main/CMakeLists.txt MR_MODULE_ENTHALTEN).
uint32_t ModuleEnthalten();
// Installierte Werkzeuge (vom Nutzer gewaehlt) UND enthalten.
uint32_t ModuleLaden();
bool ModuleSpeichern(uint32_t maske);

// Popup-Auswahl je Konsole (basis/popup_wahl.h). Bleibt beim Loeschen der
// Zugangsdaten erhalten. Ohne Eintrag: automatisch.
uint32_t PopupAlle();
int PopupWahl(uint32_t modul_bit);
bool PopupWahlSpeichern(int bitnr, int wahl);
// Welches Werkzeug gerade laeuft (Bit), 0 = keins.
void PopupKonsole(uint32_t modul_bit);
uint32_t LaufendeKonsole();
// Duerfen Meldungen gerade ueber das OSSC erscheinen?
bool PopupOsscErlaubt();

// Nur durch die Testeinstellung der PC-Einrichtung gesetzt. Standard: aus.
bool TestregionNtsc();
bool TestregionSpeichern(bool ntsc);
// Bit zum Modulnamen ("MEGA-RAW"), 0 bei unbekanntem Namen.
uint32_t ModulBit(const std::string& name);

struct WerkzeugInfo {
    uint32_t bit;
    const char* name;      // "MEGA-RAW"
    const char* konsole;   // "Mega Drive"
    const char* geraet;    // "Mega EverDrive PRO"
};
// Alle Werkzeuge, die diese Firmware kennt (enthalten oder nicht).
const WerkzeugInfo* Werkzeuge(int* anzahl);

}  // namespace basis
