// Achievement-Einblendung ueber das OSSC.
//
// Der ESP32 steuert die JTAG-Buchse des OSSC direkt ueber vier GPIO an und
// schreibt in den Text-Empfang der angepassten OSSC-Firmware. Ohne OSSC oder
// ohne passende Firmware passiert nichts; die Module rufen Zeigen() trotzdem.
//
// Verkabelung (OSSC-JTAG 2x5, Altera-Belegung):
//   Pin 1 TCK -> GPIO 4    Pin 3 TDO -> GPIO 5    Pin 5 TMS -> GPIO 6
//   Pin 9 TDI -> GPIO 7    Pin 2/10 GND -> GND    Pin 4 VCC nicht anschliessen
#pragma once

#include <string>
#include <vector>

namespace basis {

struct OsscEintrag {
    std::string titel;
    int punkte = 0;
    bool frei = false;
    std::string beschreibung;   // was fuer die Freischaltung noetig ist
};

// Achievement-Liste des laufenden Spiels. OK auf der OSSC-Fernbedienung zeigt
// sie im Bild, hoch/runter waehlt einen Eintrag, OK zeigt seine Einzelheiten,
// BACK schliesst. Leerer Name = kein Spiel (OK zeigt dann nichts).
void OsscListe(const std::string& spiel, const std::vector<OsscEintrag>& eintraege);

// Haengt ein OSSC mit passender Firmware am Board? (letzte Abfrage)
bool OsscDa();

// Startet die Sendeaufgabe und prueft einmal, ob ein OSSC erreichbar ist.
void OsscStarten();

// Reiht eine Einblendung ein (kehrt sofort zurueck). punkte < 0: Hinweis ohne
// Punkteangabe (Nachrichten, Update).
void OsscZeigen(const std::string& titel, const std::string& beschreibung, int punkte);

// Statusfenster (3 Zeilen: MULTI-RAW / Zustand / Balken oder Detail).
// Startbalken: bleibt stehen und wird an Ort und Stelle aktualisiert.
void OsscFortschritt(int prozent, const std::string& schritt);

// Statusmeldung; stehend = bleibt, bis die naechste Meldung kommt (z. B. Warten
// auf ein Geraet), sonst 5 s.
void OsscMeldung(const std::string& zustand, const std::string& detail, bool stehend = false);

// Ersetzt eine stehende Meldung durch eine kurze, die von selbst verschwindet.
// Gilt auch, wenn Popups ueber das OSSC abgewaehlt sind.
void OsscAbloesen(const std::string& detail);

}  // namespace basis
