#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "ra_engine.h"

// Auswertung aller Achievements eines Spiels auf dichten Wertelisten.
//
// Gleiche Regeln wie AchievementRuntime (ra_engine), aber die Adressen sind
// beim Laden in Listenplaetze uebersetzt, und die Vorwerte ("prior") werden
// einmal je Bild fuer das ganze Spiel gefuehrt statt je Achievement.
//
// Ablauf je Bild: beginne(werte); wenn das true liefert, pruefe(i) fuer jedes
// noch offene Achievement; danach beende().
class Auswerter {
public:
    // adressen: physische Adressen, aufsteigend; ihre Position ist der
    // Listenplatz. bedingungen: zerlegte MemAddr je Achievement.
    using Bedingungen = std::vector<std::vector<Condition>>;
    Auswerter(const std::vector<uint32_t>& adressen, const std::vector<const Bedingungen*>& bedingungen);

    size_t anzahlWerte() const { return n_; }
    int platz(uint32_t adresse) const;      // -1 = nicht in der Liste
    bool unterstuetzt(size_t i) const { return sets_[i].gruppenAnzahl != 0; }

    // Liefert false beim ersten Bild: ohne Vorgaenger keine Auswertung.
    bool beginne(const uint8_t* werte);
    bool pruefe(size_t i);
    void beende();

    void trefferLoeschen();                 // Trefferzaehler aller Achievements auf 0
    void vorgaengerVergessen() { hatVorher_ = false; }

private:
    enum Quelle : uint8_t { kAktuell, kVorher, kPrior };

    struct Seite {
        union {
            uint16_t platz[4];              // Speicherwert: ein Listenplatz je Byte
            int64_t ganz;                   // feste Zahl, ganzzahlig gerechnet
            double bruch;                   // feste Zahl, mit Nachkommastellen gerechnet
        };
        int32_t faktor;                     // ganzzahlig: Faktor, sonst Index in faktoren_
        uint8_t bytes;                      // 0 = feste Zahl
        uint8_t quelle;
        uint8_t sonder;                     // 0, 1-8 = Bit 0-7, 9 = low4, 10 = up4, 11 = Bitzahl
        uint8_t art;                        // Bit 0 = hoeherwertiges Byte zuerst, Bit 1 = BCD
    };
    struct Bedingung {
        Seite links, rechts;
        int32_t ziel, treffer;
        char flag;                          // 0 = keins
        uint8_t vergleich;                  // 0 = keiner, sonst Vergleich + 1
    };
    struct Gruppe { uint32_t von, bis; bool pause; };
    struct Satz { uint32_t gruppen; uint32_t gruppenAnzahl; bool ganz; };
    struct Ergebnis { bool pause, erfuellt, zurueck; };

    template <class Zahl> Zahl lies(const Seite& s) const;
    template <class Zahl> Ergebnis gehe(const Gruppe& g, bool pauseLauf);
    template <class Zahl> bool rechne(const Satz& s);
    void loesche(const Satz& s);

    size_t n_;
    std::vector<uint32_t> adressen_;
    std::vector<uint8_t> aktuell_, vorher_, prior_, letzte_;   // je n_ + 1, letzter Platz immer 0
    bool hatVorher_ = false, hatLetzte_ = false;
    std::vector<Bedingung> bedingungen_;
    std::vector<Gruppe> gruppen_;
    std::vector<Satz> sets_;
    std::vector<double> faktoren_;
    std::vector<uint8_t> pausiert_;
};
