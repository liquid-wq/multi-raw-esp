// Protokoll zwischen dem Board und dem RAM-Haken auf der Dreamcast.
//
//   PC -> DC  Bereichsliste:  'R' 'Q' id n  n x (Adresse u32, Laenge u16)  summe8
//             Hash-Anfrage:   'R' 'H' summe8
//   DC -> PC  Daten pro Bild: 'D' 'C' 'R' 'D' bild u32 id u8 laenge u16 daten summe16
//             Aenderungen:    'D' 'C' 'R' 'A' bild u32 id u8 n u16 n x (index u16, wert u8) summe16
//             (index = Position im Datenblock der Liste; Vollpaket ab und zu)
//             Spielkennung:   'D' 'C' 'R' 'H' n hash[n][32] titel[64] summe8
//             Menue:          'D' 'C' 'R' 'M' fassung summe8 (DC-RAW, jede Sekunde)
//             (Hash 0 = Abbild wie auf der Karte, danach ungepatchte
//             Region/VGA-Varianten)
//
// Little Endian. summe8 = Summe aller vorherigen Bytes, summe16 = Summe der
// Datenbytes. Adressen sind RetroAchievements-Adressen (0x000000-0xFFFFFF).
// Ohne Plattform-Bezug, vom Selbsttest abgedeckt.
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace core {

constexpr size_t kMaxBereiche = 255;    // Grenzen des Hooks (n ist ein Byte; vorher 64)
constexpr size_t kMaxDaten = 2048;

struct Bereich {
    uint32_t adresse = 0;
    uint16_t laenge = 0;
};

std::vector<uint8_t> AnfrageBereiche(uint8_t id, const std::vector<Bereich>& bereiche);
std::vector<uint8_t> AnfrageHash();

// Fasst Einzeladressen zu hoechstens `max_bereiche` Bereichen zusammen
// (Luecken bis `luecke` Byte werden mitgelesen; reicht das nicht, werden die
// kleinsten Luecken geschlossen). Liefert false, wenn mehr als `max_daten`
// Byte noetig waeren; `ergebnis` enthaelt dann die ersten Bereiche bis zur Grenze.
bool BereicheBilden(const std::set<uint32_t>& adressen, std::vector<Bereich>& ergebnis,
                    size_t max_bereiche = kMaxBereiche, size_t max_daten = kMaxDaten,
                    uint32_t luecke = 2);

struct DatenPaket {
    uint32_t bild = 0;
    uint8_t id = 0;
    bool aenderung = false;          // true: daten = n × (index u16, wert u8) bzw. Läufe
    bool laeufe = false;             // Paket 'L': daten = Folge (lücke u8, anzahl u8, Werte)
    std::vector<uint8_t> daten;
};

// Änderungspaket auf den Stand einer Liste anwenden ('A' und 'L'); false bei kaputtem Inhalt.
// laeufe_gezaehlt/bytes_gezaehlt (optional): Anzahl Läufe und geänderter Bytes.
bool AenderungAnwenden(const DatenPaket& p, std::vector<uint8_t>& stand, size_t* laeufe_gezaehlt = nullptr,
                       size_t* bytes_gezaehlt = nullptr);

struct HashPaket {
    std::vector<std::string> hashes;   // je 32 Zeichen hex, [0] = Abbild wie auf der Karte
    std::string titel;
};

// Zerlegt den Bytestrom in Pakete. Pakete mit falscher Pruefsumme werden
// verworfen und gezaehlt.
class Paketleser {
public:
    void Einlesen(const uint8_t* daten, size_t anzahl);
    bool NaechstesDatenpaket(DatenPaket& p);
    bool NaechstesHashpaket(HashPaket& p);
    uint64_t Fehler() const { return fehler_; }
    // Zahl der empfangenen Menü-Lebenszeichen seit dem letzten Aufruf
    uint32_t MenueZeichen() { const uint32_t n = menue_; menue_ = 0; return n; }
    // Kabeltest ('D' 'C' 'R' 'K' typ len daten summe8, vom DC-RAW-Menue)
    struct KabelPaket { uint8_t typ = 0; std::vector<uint8_t> daten; };
    bool NaechstesKabelpaket(KabelPaket& k) {
        if (kabel_.empty()) return false;
        k = kabel_.front();
        kabel_.erase(kabel_.begin());
        return true;
    }
    // Diagnose des Hooks ('D' 'C' 'R' 'X', kDiagWorte Wörter), true wenn neu
    static constexpr size_t kDiagWorte = 10;
    bool NaechsteZaehler(uint32_t (&w)[kDiagWorte]) {
        if (!diag_neu_) return false;
        for (size_t i = 0; i < kDiagWorte; ++i) w[i] = diag_[i];
        diag_neu_ = false;
        return true;
    }

    // Laufwerksprotokoll des hohen Hooks (Windows-CE-Diagnose): 'D' 'C' 'R' 'G'
    struct GdPaket { uint8_t funktion = 0; uint32_t befehl = 0, ergebnis = 0, st0 = 0, st1 = 0; };
    bool NaechstesGdPaket(GdPaket& g) {
        if (gd_.empty()) return false;
        g = gd_.front();
        gd_.erase(gd_.begin());
        return true;
    }

    // Bildrate des Hooks ('D' 'C' 'R' 'B' 3 × u32 summe8): [0] V-Blanks, [1] vom
    // Spiel gezeigte Bilder (Wechsel der Bildspeicher-Adresse), [2] Zeilen, die der
    // Hook gerechnet hat – Zählerstände, true wenn neu
    bool NaechsteBildrate(uint32_t (&w)[3]) {
        if (!bildrate_neu_) return false;
        for (int i = 0; i < 3; ++i) w[i] = bildrate_[i];
        bildrate_neu_ = false;
        return true;
    }
    // Meldungen 'D' 'C' 'R' 'W' seit dem letzten Aufruf: das Windows-CE-Zwischenstück
    // fand den Hook-Code im Speicher überschrieben und ruft ihn nicht mehr auf
    uint32_t UeberschriebenMeldungen() { const uint32_t n = ueberschrieben_; ueberschrieben_ = 0; return n; }

private:
    uint32_t ueberschrieben_ = 0;
    uint32_t bildrate_[3] = {};
    bool bildrate_neu_ = false;
    std::vector<GdPaket> gd_;
    void Zerlegen();
    std::vector<uint8_t> puffer_;
    std::vector<DatenPaket> daten_;
    std::vector<HashPaket> hashes_;
    uint64_t fehler_ = 0;
    uint32_t menue_ = 0;
    uint32_t diag_[kDiagWorte] = {};
    std::vector<KabelPaket> kabel_;
    bool diag_neu_ = false;
};

}  // namespace core
