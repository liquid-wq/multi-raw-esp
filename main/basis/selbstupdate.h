// Update ohne PC: laedt die neue Firmware ueber WLAN in einen freien
// Programmplatz und startet sie. Kommt sie nicht bis zum WLAN, laeuft beim
// naechsten Start wieder die alte Version.
//
// Ausgeloest wird mit der BOOT-Taste (1 bis 8 s halten, dann loslassen) oder
// von einem Modul. Nie von selbst.
#pragma once

#include <cstdint>
#include <string>

namespace basis {

struct UpdateAngebot {
    int build = 0;            // 0 = keins
    std::string version;      // "1.2.1"
    std::string url;
    std::string sha256;       // 64 Zeichen, klein
    int64_t groesse = 0;
};

// Aus der Online-Liste. Unbrauchbare Angaben werden verworfen.
void UpdateAnbieten(const UpdateAngebot& a);
UpdateAngebot UpdateBereit();
// Hat das Board Platz fuer Updates ueber WLAN (Speicheraufteilung ab Build 108)?
bool UpdatePlatz();

// Merkt den Auftrag und startet das Board neu. Geladen wird direkt nach dem
// WLAN, bevor ein Modul laeuft. false: nichts bereit oder kein Platz.
bool UpdateAusloesen();
// Beim Start, sobald das WLAN steht: fuehrt einen gemerkten Auftrag aus und
// startet neu. Ohne Auftrag kehrt der Aufruf sofort zurueck.
void UpdateAusfuehren();
// Diese Firmware laeuft: nicht mehr zur alten zurueckkehren.
void UpdateBestaetigen();
// Aufgabe, die auf die BOOT-Taste achtet.
void UpdateTasteStarten();

}  // namespace basis
