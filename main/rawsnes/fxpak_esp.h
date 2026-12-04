// FXPak Pro ueber die serielle Leitung des Boards.
//
// Gleicher Ablauf wie FxPakPort der PC-Fassung (raw-snes, fxpak_port.cpp):
// Befehl, Antwortblock, Datenbloecke. Die Befehle baut fxpak_protokoll.
// Zusatz fuer das Board: Die ROM-Datei wird beim Lesen gleich gehasht, statt
// sie ganz im Speicher zu halten.
//
// Harte Regel: nie einen
// Befehl senden, solange die Antwort auf den vorigen aussteht. Kommen Daten,
// waehrend das Modul beschaeftigt ist, holt seine Firmware das USB-Paket nie
// mehr ab, und der Empfang bleibt bis zum Ausschalten der Konsole verstopft.
#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "basis/leitung.h"
#include "fxpak_protokoll.h"

namespace rawsnes_esp {

struct FxPakFehler : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Befehl nicht gesendet, weil die Antwort auf den vorigen noch aussteht.
// Kein Verbindungsfehler: abwarten und spaeter erneut versuchen.
struct FxPakBeschaeftigt : FxPakFehler {
    FxPakBeschaeftigt() : FxPakFehler("FXPak beschaeftigt (Antwort steht noch aus)") {}
};

class FxPak {
public:
    explicit FxPak(basis::Leitung& l) : l_(l) {}

    fxpak::GeraeteInfo Info();
    std::vector<uint8_t> Lesen(uint32_t adresse, uint32_t laenge);
    std::vector<uint8_t> LesenMehrfach(const std::vector<fxpak::Bereich>& bereiche);
    std::optional<std::string> KonfigLesen(const std::string& schluessel);
    // RA-Hash der Datei auf der SD-Karte (Kopierer-Vorspann wie bei RA
    // uebersprungen), 32 Hexzeichen. Wirft bei Fehler.
    std::string DateiHash(const std::string& pfad, uint32_t* groesse);

private:
    // Wartet hoechstens `ms`, bis eine ausstehende Antwort ganz da ist, und
    // verwirft sie. true: es steht nichts mehr aus.
    bool Nachholen(int ms);
    // Sendet, liest Kopf und Nutzdaten (in Bloecken zu `datenBlock`). Eine
    // unvollstaendige Antwort wird vorgemerkt und vor dem naechsten Befehl
    // abgewartet.
    std::vector<uint8_t> Austausch(const fxpak::Paket& p, int datenBlock, uint8_t* kopf, int kopfMs,
                                   int datenMs, fxpak::Antwort* antwort);
    // Liest bis zu n Bytes (weniger bei Zeitablauf).
    size_t LiesBis(uint8_t* ziel, size_t n, int ms);
    void Senden(const fxpak::Paket& p);

    basis::Leitung& l_;
    bool ausstehendKopf_ = false;
    uint32_t ausstehendDaten_ = 0;
    int ausstehendBlock_ = fxpak::kBlock;
    int64_t ausstehendSeit_ = 0;
    std::vector<uint8_t> teil_;
};

}  // namespace rawsnes_esp
