// Reihenfolge und Wiederholung der Freischaltungen, ohne Netz und ohne Aufgabe.
// Neue Freischaltungen gehen vor; was der Server nicht annimmt, wird alle 10 s
// erneut versucht, reihum, damit eine abgelehnte die anderen nicht aufhaelt.
#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <utility>

namespace basis {

struct Buchung {
    uint32_t werkzeug = 0;       // kModulMegaRaw, ...
    const char* tag = "";        // Name im Protokoll
    uint32_t id = 0;
    std::string hash;            // ROM-Hash des Spiels, zu dem sie gehoert
    std::string titel;
    int punkte = 0;
    bool aufgeben = false;       // nach 5 Absagen des Servers verwerfen
    int versuche = 0;
};

struct Lebenszeichen {
    const char* tag = "";
    uint32_t spiel = 0;
    std::string hash;
    std::string text;            // Rich Presence, leer = keiner
};

enum class Ausgang { Gebucht, Nachgebucht, Offen, WeiterOffen, Aufgegeben };

class Buchungsliste {
public:
    static constexpr int64_t kAbstandMs = 10000;
    static constexpr int kAbsagen = 5;

    void Neu(Buchung b) {
        for (const auto& l : {&neu_, &offen_})
            for (const Buchung& x : *l)
                if (x.werkzeug == b.werkzeug && x.id == b.id && x.hash == b.hash) return;
        neu_.push_back(std::move(b));
    }

    // Nur das juengste Lebenszeichen zaehlt.
    void Setze(Lebenszeichen p) {
        ping_ = std::move(p);
        ping_da_ = true;
    }

    bool NaechsteBuchung(int64_t jetzt, Buchung* aus) {
        if (!neu_.empty()) {
            *aus = std::move(neu_.front());
            neu_.pop_front();
            return true;
        }
        if (offen_.empty() || jetzt - versuch_ < kAbstandMs) return false;
        *aus = offen_.front();   // bleibt bis zum Ergebnis als offen gezaehlt
        return true;
    }

    bool NaechstesLebenszeichen(Lebenszeichen* aus) {
        if (!ping_da_) return false;
        *aus = std::move(ping_);
        ping_da_ = false;
        return true;
    }

    // abgelehnt: Der Server hat geantwortet und nein gesagt (kein Netzfehler).
    Ausgang Ergebnis(Buchung b, bool ok, bool abgelehnt, int64_t jetzt) {
        const bool erneut = b.versuche > 0;
        if (erneut) {
            for (auto it = offen_.begin(); it != offen_.end(); ++it)
                if (it->werkzeug == b.werkzeug && it->id == b.id && it->hash == b.hash) {
                    offen_.erase(it);
                    break;
                }
        }
        versuch_ = jetzt;
        if (ok) return erneut ? Ausgang::Nachgebucht : Ausgang::Gebucht;
        ++b.versuche;
        if (b.aufgeben && abgelehnt && b.versuche >= kAbsagen) return Ausgang::Aufgegeben;
        offen_.push_back(std::move(b));
        return erneut ? Ausgang::WeiterOffen : Ausgang::Offen;
    }

    // Freischaltungen, die der Server bisher nicht angenommen hat.
    int Offen(uint32_t werkzeug) const {
        int n = 0;
        for (const Buchung& b : offen_) n += b.werkzeug == werkzeug;
        return n;
    }

private:
    std::deque<Buchung> neu_, offen_;
    Lebenszeichen ping_;
    bool ping_da_ = false;
    int64_t versuch_ = 0;
};

}  // namespace basis