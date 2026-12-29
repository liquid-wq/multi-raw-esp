// Hook-Satz fuer das laufende Spiel, ohne Abbilddatei und ohne SD-Karte.
//
// Teilmenge von core/setup.h aus RAW-TURN. Auf dem Geraet gibt es keinen
// ROM-Ordner und keine saroocfg.txt: Kennung und Pruefsumme meldet die
// Konsole selbst (GAME_INFO), den Hook-Satz schreibt die SAROO auf ihre
// eigene Karte. Gleich geblieben sind Deutung des Disc-Kopfs, Watch-Adressen
// und der Aufbau der M_-Zeilen.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/ra.h"

namespace core {

// Felder des Saturn-Disc-Kopfes, Layout nach yaul-org/libyaul.
struct DiscKopf {
    std::string produktnummer;   // 0x20, 10 Byte
    std::string version;         // 0x2A, 6 Byte
    std::string kennung;         // beide zusammen, 16 Byte am Stueck
    std::string titel;           // 0x60, 112 Byte
    std::string hersteller;      // 0x10, 16 Byte
    std::string datum;           // 0x30, 8 Byte
    std::string gebiete;         // 0x40, ausgeschrieben
};

// Deutung von 512 Byte Disc-Kopf, wie die Firmware sie als GAME_INFO sendet.
// Prueft „SEGA SEGASATURN " als Pruefstein und meldet false, wenn der fehlt.
bool DeuteDiscKopf(const uint8_t* roh512, DiscKopf* aus);

// RA-Pruefsumme aus 512 Byte Disc-Kopf: MD5 ueber genau diese Bytes.
std::string HashAusKopf(const uint8_t* roh512);

// Alle 4-Byte-ausgerichteten Watch-Adressen aus einem Achievement-Satz.
//
// Ermittelt ueber die rcheevos-Laufzeit, nicht ueber eigenes Zerlegen der
// Bedingungstexte. Die Ausrichtung ist Pflicht: Der Hook liest jeden Eintrag
// als ganzes 32-Bit-Wort, eine unausgerichtete Adresse waere auf dem SH-2
// kein falscher Wert, sondern ein Busfehler.
std::vector<uint32_t> WatchAdressen(const std::vector<RaAchievement>& achievements,
                                    int* nicht_abbildbar,
                                    std::vector<uint32_t>* ziele = nullptr);

// Dasselbe fuer das Rich-Presence-Skript. lesbar: Es gibt eines, und es laesst
// sich auswerten; auch ein Text ohne eine einzige Adresse ist ein Text.
std::vector<uint32_t> PraesenzAdressen(const std::string& skript, std::vector<uint32_t>* ziele = nullptr,
                                       bool* lesbar = nullptr);

struct SetupErgebnis {
    bool praesenz = false;     // die Adressen des Rich-Presence-Skripts sind dabei
    std::vector<uint32_t> praesenz_worte;   // ... und zwar diese
    std::string kennung;
    std::string name;          // RA-Klarname, sonst Kopf-Titel
    std::string md5;
    uint32_t gameid = 0;
    int achievements = 0;
    int watch = 0;
    int paare = 0;
    std::vector<uint32_t> beobachtet;   // Saturn-Adressen, ohne das Statuswort
    int ausgelassen = 0;                // Achievements, deren Adressen nicht mehr passten
    bool installierbar = false;
    std::string status;
    std::string hinweis;
    std::vector<std::string> zeilen;
};

// Hook-Zeilen fuer ein Spiel, das GERADE LAEUFT. Wirksam wird der Satz beim
// naechsten Start dieses Spiels, weil die SAROO die M_-Zeilen nur beim Laden
// ausfuehrt. `sperre`: SAVE und LOAD im Ingame-Menue sperren (Hardcore).
SetupErgebnis HookFuerSpiel(const std::string& kennung, const std::string& name,
                            const std::string& md5, uint32_t gameid,
                            const std::vector<RaAchievement>& achievements,
                            bool sperre, const std::string& praesenz = {});

// Inhalt der Hook-Datei, die die Kartusche selbst ablegt. Vor den M_-Zeilen
// steht "; <Spieltitel>", auf 60 Byte gekuerzt, ohne ein UTF-8-Zeichen zu
// zerschneiden.
std::string HookDateiInhalt(const SetupErgebnis& e);

}  // namespace core
