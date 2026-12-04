// USB-Protokoll des FXPak: Befehle bauen, Antworten auswerten.
//
// Ohne jeden Betriebssystem-Bezug.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace fxpak {

constexpr uint16_t kVid = 0x1209;
constexpr uint16_t kPid = 0x5A22;

constexpr int kBlock = 512;       // Befehle, Antworten, normale Datenbloecke
constexpr int kKleinBlock = 64;   // Mehrbereichs-Befehle, kleine Datenbloecke
constexpr int kMaxBereiche = 8;   // je Mehrbereichs-Befehl
constexpr int kMaxBereichLaenge = 255;

enum class Befehl : uint8_t {
    Lesen = 0,
    Schreiben = 1,
    LesenMehrfach = 2,
    SchreibenMehrfach = 3,
    Info = 11,
    Antwort = 15,
};

enum class Raum : uint8_t {
    Datei = 0,
    Snes = 1,
    Konfiguration = 5,   // Werte aus der config.yml der SD-Karte, als Text
};

enum Schalter : uint8_t {
    kKeineAntwort = 64,
    kKleineBloecke = 128,
};

// Adressen im Raum Snes.
constexpr uint32_t kRom = 0x000000;
constexpr uint32_t kSram = 0xE00000;
constexpr uint32_t kWram = 0xF50000;
constexpr uint32_t kWramGroesse = 0x20000;

struct Bereich {
    uint32_t adresse = 0;  // 24 Bit
    uint8_t laenge = 0;    // 1..255
};

// Ein Befehl, fertig zum Senden (512 bzw. 64 Byte).
using Paket = std::vector<uint8_t>;

Paket BaueInfo();
Paket BaueLesen(Raum raum, uint32_t adresse, uint32_t laenge);
// Hoechstens kMaxBereiche Eintraege; die Daten kommen in 64-Byte-Bloecken.
Paket BaueLesenMehrfach(Raum raum, const std::vector<Bereich>& bereiche);
// Ganze Datei von der SD-Karte; die Antwort nennt ihre Groesse.
Paket BaueDateiLesen(const std::string& pfad);
// Ein Wert der Modul-Konfiguration, z. B. "EnableCheats".
Paket BaueKonfigLesen(const std::string& schluessel);

// Laeuft gerade das Menue des Moduls statt eines Spiels?
bool IstMenue(const std::string& romPfad);
// Endung einer SNES-ROM (.sfc .smc .swc .fig .bs)?
bool IstSnesRom(const std::string& romPfad);

struct Antwort {
    bool gueltig = false;   // Kennung und Antwort-Befehl stimmen
    uint8_t fehler = 0;     // 0 = in Ordnung
    uint32_t laenge = 0;    // Nutzdaten, die noch folgen
};
// `block` muss kBlock Byte lang sein.
Antwort DeuteAntwort(const uint8_t* block);

// Byte-Zahl, die nach der Antwort tatsaechlich ueber die Leitung kommt.
uint32_t GesendeteBytes(uint32_t nutzLaenge, int blockGroesse);

struct GeraeteInfo {
    uint32_t firmwareNr = 0;
    std::string version;
    std::string geraet;
    std::string rom;          // laufende ROM laut Modul
    uint32_t funktionen = 0;
    uint16_t einstellungen = 0;
};
GeraeteInfo DeuteInfo(const uint8_t* block);

}  // namespace fxpak
