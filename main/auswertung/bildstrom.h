// Aenderungsprotokoll der Saturn zu vollstaendigen Bildern.
//
// Die Saturn nummeriert jedes Bild. Fehlt eines, geht es erst weiter, wenn
// seither jeder Eintrag einmal neu gekommen ist (die Saturn frischt acht je Bild
// auf). Wie viele Bilder bis dahin fehlen, ist genau bekannt.
//
// Welche Adresse zu Eintrag i gehoert, sagt die Adressliste. Sie muss nach jedem
// Spielstart neu eintreffen, denn ein anderer Satz auf der Karte ordnet die
// Eintraege anders. Bis dahin warten die Bilder hier und werden danach alle
// nachgeholt. Bild 1 enthaelt jeden Eintrag; eine Liste, der ein Teil fehlt,
// passt nicht zu dessen Anzahl.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

namespace saturn {

class Bildstrom {
public:
    using Werte = std::vector<std::pair<uint16_t, uint32_t>>;   // Eintrag, Wert
    struct Bild {
        uint32_t nummer = 0;
        bool neustart = false;      // alles von vorn, nichts von vorher zaehlt
        bool ab_start = false;      // dazu: Das ist das erste Bild des Spiels
        uint32_t fehlt = 0;         // Bilder zwischen dem vorigen (oder dem Start) und diesem
        Werte werte;                // was sich geaendert haben kann
    };
    static constexpr size_t kMaxEintraege = 1024;
    // So viel wartet hoechstens auf die Adressliste.
    static constexpr size_t kMaxBilder = 600, kMaxWartend = 24000;

    // Neues Spiel oder neue Verbindung.
    void neu() { *this = Bildstrom(); }

    // Adressliste aus einem Bericht. status: Adresse des Statusworts, letzter
    // Eintrag jedes Satzes.
    void liste(const std::vector<uint32_t>& adressen, uint32_t status) {
        if (adressen.empty() || adressen.back() != status) return;
        if (anzahl_ && adressen.size() != anzahl_) return;
        if (hoechster_ >= (int)adressen.size()) return;
        if (listeDa_ && adressen == adressen_) return;
        // Andere Zuordnung als bisher: Nichts Gezaehltes gilt weiter.
        if (listeDa_) vonVorn();
        adressen_ = adressen;
        listeDa_ = true;
    }

    // Davor fehlen Datensaetze, oder die Pruefsumme des Bildes stimmt nicht.
    void bruch() { offen_.clear(); bruch_ = true; }

    void satz(uint16_t eintrag, uint32_t wert) {
        if (eintrag >= kMaxEintraege || offen_.size() >= 2 * kMaxEintraege) { bruch(); return; }
        offen_.push_back({eintrag, wert});
    }

    // Ein Speicherstand wurde geladen: Das naechste Bild ist ein Anfang.
    void geladen() { neustart_ = true; }

    void ende(uint32_t bild) {
        const bool start = bild == 1 || (bekannt_ && bild <= letztes_);
        if (start) {
            // Der Bericht mit der Liste dieses Laufs kommt erst noch.
            listeDa_ = statusDa_ = false;
            anzahl_ = 0;
            hoechster_ = -1;
        }
        if (!bekannt_ || start) {
            nichtsGesehen();
            vonVorn();
        } else {
            if (bruch_ || bild != letztes_ + 1) nichtsGesehen();
            fehlt_ += bild - letztes_ - 1;
        }
        const bool ganz = bild == 1 && !bruch_;
        letztes_ = bild;
        bekannt_ = true;
        bruch_ = false;

        for (const auto& s : offen_) {
            if (s.first >= stand_.size()) { stand_.resize(s.first + 1u, 0); gesehen_.resize(s.first + 1u, 0); }
            stand_[s.first] = s.second;
            if (!gesehen_[s.first]) { gesehen_[s.first] = 1; ++gesehenZahl_; }
            hoechster_ = std::max(hoechster_, (int)s.first);
        }
        if (ganz) anzahl_ = (size_t)(hoechster_ + 1);
        if (!anzahl_ && listeDa_) anzahl_ = adressen_.size();
        if (anzahl_ && hoechster_ >= (int)anzahl_) {        // passt nicht zusammen
            anzahl_ = 0;
            listeDa_ = false;
            vonVorn();
        }
        if (!anzahl_ || gesehenZahl_ != anzahl_ || hoechster_ + 1 != (int)anzahl_) {
            offen_.clear();
            alles_ = true;
            ++fehlt_;
            return;
        }

        // Das Statuswort steht im selben Bild wie die geladenen Werte.
        const uint32_t status = stand_[anzahl_ - 1];
        if (statusDa_ && ((status ^ status_) & 0xFFFEu)) neustart_ = true;
        status_ = status;
        statusDa_ = true;

        if (fertig_.size() >= kMaxBilder || wartend_ >= kMaxWartend) vonVorn();
        Bild b;
        b.nummer = bild;
        b.neustart = neustart_;
        b.ab_start = ganz;
        b.fehlt = neustart_ ? bild - 1 : fehlt_;
        if (alles_ || neustart_) {
            b.werte.reserve(anzahl_);
            for (size_t i = 0; i < anzahl_; ++i) b.werte.push_back({(uint16_t)i, stand_[i]});
            offen_.clear();
        } else {
            b.werte.swap(offen_);
        }
        wartend_ += b.werte.size();
        fertig_.push_back(std::move(b));
        neustart_ = alles_ = false;
        fehlt_ = 0;
    }

    // Das naechste auswertbare Bild; false: keines da.
    bool naechstes(Bild* aus) {
        if (!listeDa_ || adressen_.size() != anzahl_ || fertig_.empty()) return false;
        *aus = std::move(fertig_.front());
        fertig_.pop_front();
        wartend_ -= aus->werte.size();
        return true;
    }

    bool listeDa() const { return listeDa_; }
    const std::vector<uint32_t>& adressen() const { return adressen_; }

private:
    void nichtsGesehen() {
        std::fill(gesehen_.begin(), gesehen_.end(), (uint8_t)0);
        gesehenZahl_ = 0;
    }
    void vonVorn() {
        fertig_.clear();
        wartend_ = 0;
        fehlt_ = 0;
        neustart_ = alles_ = true;
    }

    std::vector<uint32_t> adressen_, stand_;
    std::vector<uint8_t> gesehen_;
    Werte offen_;
    std::deque<Bild> fertig_;
    size_t gesehenZahl_ = 0, anzahl_ = 0, wartend_ = 0;
    int hoechster_ = -1;
    uint32_t letztes_ = 0, fehlt_ = 0, status_ = 0;
    bool listeDa_ = false, bekannt_ = false, bruch_ = false;
    bool neustart_ = true, alles_ = true, statusDa_ = false;
};

}  // namespace saturn