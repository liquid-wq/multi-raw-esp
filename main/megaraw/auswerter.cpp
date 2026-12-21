#include "auswerter.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr double kGrosszahl = 1099511627776.0;   // 2^40
constexpr double kGrossfaktor = 1048576.0;       // 2^20

bool ganzzahlig(double v, double grenze) { return std::fabs(v) <= grenze && v == std::floor(v); }

uint8_t sonderCode(const std::string& s) {
    if (s.empty()) return 0;
    if (s.rfind("bit", 0) == 0) return (uint8_t)(1 + (s[3] - '0'));
    if (s == "low4") return 9;
    if (s == "up4") return 10;
    if (s == "cnt") return 11;
    return 0;
}

uint8_t vergleichCode(const std::string& op) {
    if (op.empty()) return 0;
    if (op == "=") return 1;
    if (op == "!=") return 2;
    if (op == ">") return 3;
    if (op == ">=") return 4;
    if (op == "<") return 5;
    if (op == "<=") return 6;
    return 7;   // unbekannt: nie erfuellt
}

template <class Zahl>
bool vergleiche(Zahl a, uint8_t code, Zahl b) {
    switch (code) {
        case 1: return a == b;
        case 2: return a != b;
        case 3: return a > b;
        case 4: return a >= b;
        case 5: return a < b;
        case 6: return a <= b;
        default: return false;
    }
}

}  // namespace

Auswerter::Auswerter(const std::vector<uint32_t>& adressen, const std::vector<const Bedingungen*>& bedingungen)
    : n_(adressen.size()), adressen_(adressen), aktuell_(n_ + 1, 0), vorher_(n_ + 1, 0), prior_(n_ + 1, 0),
      letzte_(n_ + 1, 0) {
    auto passt = [](const Operand& o) {
        if (o.type == Operand::Type::Const) return ganzzahlig(o.value * o.mult, kGrosszahl);
        return ganzzahlig(o.mult, kGrossfaktor);
    };
    auto seite = [&](const Operand& o, bool ganz) {
        Seite s;
        std::memset(&s, 0, sizeof(s));
        if (o.type == Operand::Type::Const) {
            if (ganz) s.ganz = (int64_t)(o.value * o.mult);
            else s.bruch = o.value * o.mult;
            return s;
        }
        s.bytes = (uint8_t)o.nbytes;
        for (int i = 0; i < 4; ++i) {
            const int p = i < o.nbytes ? platz(ra_byte_to_phys(o.ra + (uint32_t)i)) : -1;
            s.platz[i] = (uint16_t)(p < 0 ? (int)n_ : p);
        }
        s.quelle = o.mod == 'd' ? kVorher : o.mod == 'p' ? kPrior : kAktuell;
        s.sonder = sonderCode(o.special);
        s.art = (uint8_t)((o.big_endian ? 1 : 0) | (o.mod == 'b' ? 2 : 0));
        if (ganz) {
            s.faktor = (int32_t)o.mult;
        } else {
            s.faktor = (int32_t)faktoren_.size();
            faktoren_.push_back(o.mult);
        }
        return s;
    };
    size_t groesste = 0;
    for (const Bedingungen* quelle : bedingungen) {
        Satz satz{(uint32_t)gruppen_.size(), 0, true};
        const Bedingungen& gruppen = *quelle;
        if (!is_unsupported(gruppen)) {
            for (const auto& g : gruppen)
                for (const auto& c : g)
                    if (!passt(c.left) || (!c.op.empty() && !passt(c.right))) satz.ganz = false;
            for (const auto& g : gruppen) {
                Gruppe neu{(uint32_t)bedingungen_.size(), 0, false};
                for (const auto& c : g) {
                    Bedingung b;
                    b.links = seite(c.left, satz.ganz);
                    b.vergleich = vergleichCode(c.op);
                    if (b.vergleich) b.rechts = seite(c.right, satz.ganz);
                    else std::memset(&b.rechts, 0, sizeof(b.rechts));
                    b.ziel = c.target;
                    b.treffer = 0;
                    b.flag = c.has_flag ? c.flag : 0;
                    if (b.flag == 'P') neu.pause = true;
                    bedingungen_.push_back(b);
                }
                neu.bis = (uint32_t)bedingungen_.size();
                gruppen_.push_back(neu);
            }
            satz.gruppenAnzahl = (uint32_t)gruppen.size();
            groesste = std::max(groesste, gruppen.size());
        }
        sets_.push_back(satz);
    }
    pausiert_.resize(groesste);
}

int Auswerter::platz(uint32_t adresse) const {
    const auto it = std::lower_bound(adressen_.begin(), adressen_.end(), adresse);
    return it != adressen_.end() && *it == adresse ? (int)(it - adressen_.begin()) : -1;
}

bool Auswerter::beginne(const uint8_t* werte) {
    std::memcpy(aktuell_.data(), werte, n_);
    if (!hatVorher_) return false;
    if (hatLetzte_) {
        for (size_t i = 0; i < n_; ++i)
            if (letzte_[i] != aktuell_[i]) prior_[i] = letzte_[i];
    }
    std::memcpy(letzte_.data(), aktuell_.data(), n_);
    hatLetzte_ = true;
    return true;
}

void Auswerter::beende() {
    vorher_.swap(aktuell_);
    hatVorher_ = true;
}

void Auswerter::loesche(const Satz& s) {
    for (uint32_t g = s.gruppen; g < s.gruppen + s.gruppenAnzahl; ++g)
        for (uint32_t b = gruppen_[g].von; b < gruppen_[g].bis; ++b) bedingungen_[b].treffer = 0;
}

void Auswerter::trefferLoeschen() {
    for (auto& b : bedingungen_) b.treffer = 0;
}

template <class Zahl>
Zahl Auswerter::lies(const Seite& s) const {
    constexpr bool ganz = sizeof(Zahl) == sizeof(int64_t) && Zahl(0.5) == Zahl(0);
    if (!s.bytes) {
        if constexpr (ganz) return s.ganz;
        else return s.bruch;
    }
    const uint8_t* q = s.quelle == kAktuell ? aktuell_.data() : s.quelle == kVorher ? vorher_.data() : prior_.data();
    uint32_t v = q[s.platz[0]];
    if (s.art & 1) {
        for (int i = 1; i < s.bytes; ++i) v = (v << 8) | q[s.platz[i]];
    } else {
        for (int i = 1; i < s.bytes; ++i) v |= (uint32_t)q[s.platz[i]] << (8 * i);
    }
    if (s.sonder) {
        if (s.sonder <= 8) v = (v >> (s.sonder - 1)) & 1;
        else if (s.sonder == 9) v &= 0xF;
        else if (s.sonder == 10) v = (v >> 4) & 0xF;
        else v = (uint32_t)__builtin_popcount(v & 0xFF);
    }
    int64_t w = v;
    if (s.art & 2) {
        w = 0;
        for (int schub = (s.bytes * 2 - 1) * 4; schub >= 0; schub -= 4) w = w * 10 + ((v >> schub) & 0xF);
    }
    if constexpr (ganz) return s.faktor == 1 ? w : w * s.faktor;
    else return (Zahl)w * faktoren_[(size_t)s.faktor];
}

template <class Zahl>
Auswerter::Ergebnis Auswerter::gehe(const Gruppe& g, bool pauseLauf) {
    Zahl summe = 0;
    int vorrat = 0;
    int kette = -1;            // -1 = keine, sonst bisheriges Ergebnis
    bool oder = false;
    bool naechsteLoeschen = false;
    bool pause = false, erfuellt = true, zurueck = false;

    for (uint32_t i = g.von; i < g.bis; ++i) {
        Bedingung& c = bedingungen_[i];
        const Zahl wert = lies<Zahl>(c.links);
        if (c.flag == 'A') { summe += wert; continue; }
        if (c.flag == 'B') { summe -= wert; continue; }

        const bool roh = c.vergleich ? vergleiche<Zahl>(wert + summe, c.vergleich, lies<Zahl>(c.rechts)) : true;
        const bool gesamt = kette < 0 ? roh : oder ? (kette || roh) : (kette && roh);
        summe = 0;

        if (c.flag == 'N') { kette = gesamt; oder = false; continue; }
        if (c.flag == 'O') { kette = gesamt; oder = true; continue; }
        kette = -1;
        if (c.flag == 'Z') { if (gesamt) naechsteLoeschen = true; continue; }
        if (c.flag == 'C' || c.flag == 'D') {
            if (!pauseLauf) {
                if (naechsteLoeschen) c.treffer = 0;
                if (gesamt && (c.ziel == 0 || c.treffer < c.ziel)) ++c.treffer;
            }
            vorrat += c.flag == 'C' ? c.treffer : -c.treffer;
            naechsteLoeschen = false;
            continue;
        }

        const bool istPause = c.flag == 'P';
        if (pauseLauf == istPause) {
            if (naechsteLoeschen) c.treffer = 0;
            if (c.ziel > 0 && gesamt && c.treffer < c.ziel) ++c.treffer;
        }
        const bool gilt = c.ziel > 0 ? c.treffer + vorrat >= c.ziel : gesamt;
        vorrat = 0;
        naechsteLoeschen = false;

        if (istPause) { if (pauseLauf && gilt) pause = true; continue; }
        if (pauseLauf) continue;
        if (c.flag == 'R') { if (gilt) zurueck = true; continue; }
        if (!gilt) erfuellt = false;
    }
    return {pause, erfuellt, zurueck};
}

template <class Zahl>
bool Auswerter::rechne(const Satz& s) {
    // Der Pausenlauf aendert ohne PauseIf in der Gruppe nichts und entfaellt dann.
    for (uint32_t k = 0; k < s.gruppenAnzahl; ++k) {
        const Gruppe& g = gruppen_[s.gruppen + k];
        pausiert_[k] = g.pause && gehe<Zahl>(g, true).pause;
    }
    bool zurueck = false, kern = false, eine = false;
    for (uint32_t k = 0; k < s.gruppenAnzahl; ++k) {
        bool gilt = false;
        if (!pausiert_[k]) {
            const Ergebnis e = gehe<Zahl>(gruppen_[s.gruppen + k], false);
            gilt = e.erfuellt;
            zurueck |= e.zurueck;
        }
        if (k == 0) kern = gilt;
        else eine |= gilt;
    }
    if (zurueck) { loesche(s); return false; }
    return kern && (s.gruppenAnzahl == 1 || eine);
}

bool Auswerter::pruefe(size_t i) {
    const Satz& s = sets_[i];
    if (!s.gruppenAnzahl) return false;
    return s.ganz ? rechne<int64_t>(s) : rechne<double>(s);
}
