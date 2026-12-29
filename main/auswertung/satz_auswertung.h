// Auswertung eines Achievement-Satzes mit rcheevos auf den beobachteten Worten
// der Saturn.
//
// Beobachtet werden nur die Adressen, die im Satz auf der Karte stehen. Braucht
// eine Bedingung einen Wert, der nicht beobachtet wird, zaehlt sie nicht mit;
// ein fehlender Wert ist nie eine Null.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "luecke.h"

namespace saturn {

// Alle Speicherstellen (RA-Adressen, je Byte) einer Definition. ziele: was hinter
// Verweisen mit wenigen moeglichen Werten liegt (etwa einem Bit mal Abstand).
// offen: Es gibt Verweise, deren Ziel sich nicht vorher bestimmen laesst.
struct Speicherstellen {
    std::set<uint32_t> fest, ziele;
    bool offen = false;
};
bool NachRa(uint32_t saturn, uint32_t* ra);
bool StellenSammeln(const std::string& definition, Speicherstellen* aus);

// Ein Bild mit Saturn-Adressen und Werten, wie die Konsole sie liest.
struct AdressBild {
    std::shared_ptr<const std::vector<uint32_t>> adressen;      // alle beobachteten
    std::vector<std::pair<uint32_t, uint32_t>> werte;           // was sich geaendert hat
    bool neustart = false, ab_start = false;                    // siehe Bildstrom::Bild
    uint32_t fehlt = 0;
};

class SatzAuswertung {
public:
    using Definitionen = std::vector<std::pair<uint32_t, std::string>>;

    // Kein Spiel mehr: alles vergessen.
    void vergessen();
    // Diese Achievements beobachten. Wer schon dabei ist, zaehlt weiter.
    // Rueckgabe: so viele nutzen Merkmale, die sich nicht abbilden lassen.
    int angleichen(const Definitionen& soll);
    // Werte eines Bildes uebernehmen, danach bild().
    void uebernehmen(const AdressBild& b);

    // false: nutzt Merkmale, die sich nicht abbilden lassen.
    bool dazu(uint32_t id, const std::string& definition);
    // Beobachtete Worte (RA-Adressen, durch 4 teilbar).
    void beobachtet(std::vector<uint32_t> worte);
    void setzen(uint32_t wort, uint32_t wert);      // Wert little-endian
    uint32_t lesen(uint32_t adresse, uint32_t bytes) const;
    bool beobachtetWort(uint32_t wort) const { return stelle(wort) >= 0; }

    // Alles von vorn. ab_start: Das naechste Bild ist das erste des Spiels und
    // zaehlt schon, wie im Emulator. Sonst (spaeter verbunden, Speicherstand
    // geladen) liefert es nur Ausgangswerte.
    // verpasst: Bilder seit dem Spielstart, die niemand gesehen hat.
    void neu(bool ab_start = false, uint32_t verpasst = 0);
    void luecke(uint32_t bilder);       // so viele Bilder fehlen vor dem naechsten
    // Ein Bild auswerten; die Kennungen, die jetzt ausloesen.
    const std::vector<uint32_t>& bild();

    void entfernen(uint32_t id);
    // Achievements, deren Adressen der Satz auf der Karte nicht beobachtet.
    int unbeobachtet() const;
    size_t anzahl() const { return liste_.size(); }
    // Fortschritt wie bei RetroAchievements; false: keiner.
    bool messwert(uint32_t id, uint32_t* wert, uint32_t* ziel, bool* prozent) const;

    struct Eintrag {
        uint32_t id = 0;
        size_t kennzahl = 0;            // der Definition
        std::vector<std::max_align_t> puffer, merker;
        rc_trigger_t* t = nullptr;
        Lueckenschutz schutz;
        std::vector<uint32_t> fest;     // noetige Worte
        std::vector<uint32_t> ziele;    // Worte hinter kleinen Verweisen
        std::vector<uint32_t> egal;     // mitgelesene Bytes ohne Einfluss
        bool unbegrenzt = false;        // Verweisziele stehen nicht vorher fest
        bool offen = false;             // ... oder sind nicht alle beobachtet
        bool verweise = false;
        bool aus = true;
        bool anfang = true;
        // Gleiche Werte und gleicher Zustand wie im Bild davor: Dann kommt
        // wieder dasselbe heraus, und es muss nicht neu gerechnet werden.
        std::vector<uint16_t> stellen;  // der noetigen Worte
        std::vector<uint32_t*> ohne_ziel;   // Zaehler ohne Zielzahl: laufen mit, wirken nicht
        bool fertig = false;
        // Feste Vorbedingungen (Adresse gegen Zahl), ohne die nichts ausloest.
        // Zaehlt die Definition keine Treffer, darf sie schlafen, bis alle
        // erfuellt sind; dafuer genuegt dann der Wert des Bildes davor.
        struct Tor { uint32_t adresse; uint8_t groesse, vergleich; uint32_t zahl; };
        std::vector<Tor> tore;
        bool schlaeft = false;
    };
    const std::vector<Eintrag>& liste() const { return liste_; }

private:
    struct Zugriff { const SatzAuswertung* s; const Eintrag* e; bool fehlt; bool davor = false; };
    static void ToreSuchen(Eintrag& e);
    bool toreOffen(Eintrag& e) const;
    uint32_t wert(size_t i, bool davor) const { return davor && geaendert_[i] == bild_ ? vorher_[i] : werte_[i]; }
    static uint32_t Lesen(uint32_t adresse, uint32_t bytes, void* ud);
    int stelle(uint32_t wort) const;
    bool unveraendert(const Eintrag& e) const;
    bool eines(Eintrag& e);
    void einordnen(Eintrag& e) const;

    std::vector<Eintrag> liste_;
    std::vector<uint32_t> worte_, werte_, ausgeloest_;
    std::vector<uint16_t> tafel_;       // Wort -> Stelle + 1, siehe stelle()
    std::vector<uint32_t> geaendert_;   // je Wort: Nummer des Bildes
    std::vector<uint32_t> vorher_;      // Wert vor der letzten Aenderung
    uint32_t bild_ = 1;
    std::shared_ptr<const std::vector<uint32_t>> adressen_;
    uint32_t verpasst_ = 0;
};

}  // namespace saturn