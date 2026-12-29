#include "satz_auswertung.h"

#include <algorithm>
#include <cstring>
#include <functional>

#include "rc_adressen.h"
#include "rc_consoles.h"
#include "rc_internal.h"
#include "verweise.h"

namespace saturn {

uint32_t GelesenBytes(uint8_t groesse) {
    switch (rc_memref_shared_size(groesse)) {
        case RC_MEMSIZE_8_BITS:  return 1;
        case RC_MEMSIZE_16_BITS: return 2;
        default:                 return 4;
    }
}
namespace {

// Dahinter liegt fuer RetroAchievements kein Speicher; ein Emulator liefert dort 0.
constexpr uint32_t kSpeicherEnde = 0x200000;
// So viele Ziele eines Verweises werden hoechstens einzeln beobachtet.
constexpr size_t kMaxZiele = 64;
constexpr uint32_t kTafel = 2048;       // Zweierpotenz, mehr als doppelt so viele wie Worte

uint32_t TafelPlatz(uint32_t wort) { return ((wort >> 2) * 2654435761u) >> 21; }

using Menge = std::set<uint32_t>;


bool MoeglicheWerte(const rc_operand_t& o, Menge* aus, int tiefe);

bool Verknuepfen(const rc_modified_memref_t& m, Menge* aus, int tiefe) {
    if (tiefe > 6 || m.modifier_type == RC_OPERATOR_INDIRECT_READ) return false;
    Menge a, b;
    const bool ga = MoeglicheWerte(m.parent, &a, tiefe + 1);
    if (!MoeglicheWerte(m.modifier, &b, tiefe + 1)) return false;
    if (!ga) {
        // Beliebiger Wert mit einer Maske aus wenigen Bits.
        if (m.modifier_type != RC_OPERATOR_AND || b.size() != 1) return false;
        const uint32_t maske = *b.begin();
        int bits = 0;
        for (uint32_t x = maske; x; x &= x - 1) ++bits;
        if (bits > 6) return false;
        uint32_t teil = maske;
        for (;; teil = (teil - 1) & maske) { aus->insert(teil); if (!teil) break; }
        return true;
    }
    for (uint32_t x : a)
        for (uint32_t y : b) {
            switch (m.modifier_type) {
                case RC_OPERATOR_MULT: aus->insert(x * y); break;
                case RC_OPERATOR_DIV:  aus->insert(y ? x / y : 0); break;
                case RC_OPERATOR_AND:  aus->insert(x & y); break;
                case RC_OPERATOR_XOR:  aus->insert(x ^ y); break;
                case RC_OPERATOR_MOD:  aus->insert(y ? x % y : 0); break;
                case RC_OPERATOR_ADD:  aus->insert(x + y); break;
                case RC_OPERATOR_SUB:  aus->insert(x - y); break;
                case RC_OPERATOR_SUB_PARENT: aus->insert(y - x); break;
                default: return false;
            }
            if (aus->size() > kMaxZiele) return false;
        }
    return true;
}

bool MoeglicheWerte(const rc_operand_t& o, Menge* aus, int tiefe) {
    if (o.type == RC_OPERAND_CONST) { aus->insert(o.value.num); return true; }
    if (o.type != RC_OPERAND_ADDRESS && o.type != RC_OPERAND_DELTA && o.type != RC_OPERAND_PRIOR) return false;
    switch (o.size) {
        case RC_MEMSIZE_BIT_0: case RC_MEMSIZE_BIT_1: case RC_MEMSIZE_BIT_2: case RC_MEMSIZE_BIT_3:
        case RC_MEMSIZE_BIT_4: case RC_MEMSIZE_BIT_5: case RC_MEMSIZE_BIT_6: case RC_MEMSIZE_BIT_7:
            aus->insert(0); aus->insert(1);
            return true;
        case RC_MEMSIZE_LOW: case RC_MEMSIZE_HIGH:
            for (uint32_t i = 0; i < 16; ++i) aus->insert(i);
            return true;
        case RC_MEMSIZE_BITCOUNT:
            for (uint32_t i = 0; i <= 8; ++i) aus->insert(i);
            return true;
        default: break;
    }
    if (o.value.memref->value.memref_type != RC_MEMREF_TYPE_MODIFIED_MEMREF) return false;
    // Vor der ersten Berechnung steht dort 0.
    aus->insert(0);
    return Verknuepfen(*(const rc_modified_memref_t*)o.value.memref, aus, tiefe);
}

}  // namespace

bool VerweisZiele(const rc_modified_memref_t& m, std::set<uint32_t>* ziele) {
    Menge basis, abstand;
    if (!MoeglicheWerte(m.parent, &basis, 0) || !MoeglicheWerte(m.modifier, &abstand, 0) ||
        basis.size() * abstand.size() > kMaxZiele) return false;
    const uint32_t n = GelesenBytes(m.memref.value.size);
    for (uint32_t b : basis)
        for (uint32_t d : abstand)
            for (uint32_t k = 0; k < n; ++k)
                if (b + d + k < kSpeicherEnde) ziele->insert(b + d + k);
    return true;
}

namespace {

struct Sammler { Menge noetig, gelesen; };

void Sammeln(uint32_t adresse, uint32_t bytes, uint32_t gelesen, void* ud) {
    auto* s = static_cast<Sammler*>(ud);
    for (uint32_t i = 0; i < gelesen; ++i) {
        if (i < bytes) s->noetig.insert(adresse + i);
        s->gelesen.insert(adresse + i);
    }
}

rc_trigger_t* TriggerLesen(const std::string& def, std::vector<std::max_align_t>* puffer) {
    if (def.find_first_not_of(" \t\r\n") == std::string::npos) return nullptr;
    const int n = rc_trigger_size(def.c_str());
    if (n < 0) return nullptr;
    puffer->assign((size_t)n / sizeof(std::max_align_t) + 1, std::max_align_t{});
    return rc_parse_trigger(puffer->data(), def.c_str(), nullptr, 0);
}

void Stellen(rc_trigger_t* t, Speicherstellen* aus, Menge* egal) {
    Sammler s;
    rawnes_trigger_adressen(t, &Sammeln, &s);
    aus->fest = s.noetig;
    if (egal)
        for (uint32_t a : s.gelesen) if (!s.noetig.count(a)) egal->insert(a);
    if (!t->has_memrefs) return;
    const rc_modified_memref_list_t* l = &((const rc_trigger_with_memrefs_t*)t)->memrefs.modified_memrefs;
    for (; l; l = l->next)
        for (int i = 0; i < l->count; ++i) {
            const rc_modified_memref_t& m = l->items[i];
            if (m.modifier_type != RC_OPERATOR_INDIRECT_READ) continue;
            if (!VerweisZiele(m, &aus->ziele)) aus->offen = true;
        }
}

void WertLoeschen(rc_memref_value_t* w) {
    w->value = w->prior = 0;
    w->changed = 0;
}

// SubHits zieht Bilder ab. Ob die verpassten dazugehoerten, ist nicht bekannt;
// gerechnet wird mit allen.
void AbzugSetzen(rc_trigger_t* t, uint32_t bilder) {
    auto satz = [bilder](rc_condset_t* s) {
        for (; s; s = s->next)
            for (rc_condition_t* c = s->conditions; c; c = c->next)
                if (c->type == RC_CONDITION_SUB_HITS) c->current_hits += bilder;
    };
    satz(t->requirement);
    satz(t->alternative);
}

// Wie frisch geladen: vor dem ersten Bild sind alle Werte 0.
void WerteLoeschen(rc_trigger_t* t) {
    if (!t->has_memrefs) return;
    rc_memrefs_t& m = ((rc_trigger_with_memrefs_t*)t)->memrefs;
    for (rc_memref_list_t* l = &m.memrefs; l; l = l->next)
        for (int i = 0; i < l->count; ++i) WertLoeschen(&l->items[i].value);
    for (rc_modified_memref_list_t* l = &m.modified_memrefs; l; l = l->next)
        for (int i = 0; i < l->count; ++i) WertLoeschen(&l->items[i].memref.value);
}

std::vector<uint32_t> Worte(const Menge& bytes) {
    std::vector<uint32_t> w;
    for (uint32_t a : bytes) if (w.empty() || w.back() != (a & ~3u)) w.push_back(a & ~3u);
    return w;
}

}  // namespace

bool StellenSammeln(const std::string& definition, Speicherstellen* aus) {
    std::vector<std::max_align_t> puffer;
    rc_trigger_t* t = TriggerLesen(definition, &puffer);
    if (!t) return false;
    Stellen(t, aus, nullptr);
    return true;
}

void SatzAuswertung::vergessen() {
    liste_.clear();
    worte_.clear();
    werte_.clear();
    geaendert_.clear();
    vorher_.clear();
    tafel_.clear();
    ausgeloest_.clear();
    adressen_.reset();
}

int SatzAuswertung::angleichen(const Definitionen& soll) {
    std::vector<Eintrag> alt;
    alt.swap(liste_);
    int abgelehnt = 0;
    liste_.reserve(soll.size());
    for (const auto& d : soll) {
        const size_t kennzahl = std::hash<std::string>{}(d.second);
        const auto it = std::find_if(alt.begin(), alt.end(), [&](const Eintrag& e) {
            return e.t && e.id == d.first && e.kennzahl == kennzahl;
        });
        if (it != alt.end()) {
            liste_.push_back(std::move(*it));
            it->t = nullptr;
        } else if (!dazu(d.first, d.second)) {
            ++abgelehnt;
        }
    }
    return abgelehnt;
}

bool NachRa(uint32_t saturn, uint32_t* ra) {
    const rc_memory_regions_t* mr = rc_console_memory_regions(RC_CONSOLE_SATURN);
    for (uint32_t i = 0; mr && i < mr->num_regions; ++i) {
        const rc_memory_region_t& r = mr->region[i];
        if (saturn >= r.real_address && saturn - r.real_address <= r.end_address - r.start_address) {
            *ra = r.start_address + (saturn - r.real_address);
            return true;
        }
    }
    return false;
}

void SatzAuswertung::uebernehmen(const AdressBild& b) {
    if (b.adressen && b.adressen != adressen_) {
        if (!adressen_ || *adressen_ != *b.adressen) {
            std::vector<uint32_t> worte;
            uint32_t ra = 0;
            for (uint32_t a : *b.adressen) if (NachRa(a, &ra)) worte.push_back(ra);
            beobachtet(std::move(worte));
        }
        adressen_ = b.adressen;
    }
    // RetroAchievements sieht den Saturn-Speicher mit vertauschten Bytes in jedem
    // 16-Bit-Wort: Saturn-Wort b0 b1 b2 b3 (b0 hoechstwertig) -> b1 b0 b3 b2.
    // Little-endian gelesen sind das die beiden Haelften getauscht. Beispiel Sonic
    // Jam: verlangt 0xX102ff8 = 0x813C0603, auf der Konsole steht 0x0603813C.
    uint32_t ra = 0;
    for (const auto& w : b.werte)
        if (NachRa(w.first, &ra)) setzen(ra, (w.second << 16) | (w.second >> 16));
    if (b.neustart) neu(b.ab_start, b.fehlt);
    else luecke(b.fehlt);
}

bool SatzAuswertung::dazu(uint32_t id, const std::string& definition) {
    Eintrag e;
    e.id = id;
    e.kennzahl = std::hash<std::string>{}(definition);
    e.t = TriggerLesen(definition, &e.puffer);
    if (!e.t) return false;
    Speicherstellen s;
    Menge egal;
    Stellen(e.t, &s, &egal);
    e.fest = Worte(s.fest);
    e.ziele = Worte(s.ziele);
    e.egal.assign(egal.begin(), egal.end());
    e.unbegrenzt = s.offen;
    e.verweise = s.offen || !s.ziele.empty();
    e.schutz.einrichten(e.t);
    // AddHits und SubHits wirken auf die folgenden Bedingungen, auch auf
    // solche ohne Zielzahl. Dort zaehlt jeder Treffer mit.
    bool verrechnet = false;
    auto zaehler = [&](rc_condset_t* s) {
        for (; s; s = s->next)
            for (rc_condition_t* c = s->conditions; c; c = c->next) {
                verrechnet |= c->type == RC_CONDITION_ADD_HITS || c->type == RC_CONDITION_SUB_HITS;
                if (!c->required_hits) e.ohne_ziel.push_back(&c->current_hits);
            }
    };
    zaehler(e.t->requirement);
    zaehler(e.t->alternative);
    if (verrechnet) e.ohne_ziel.clear();
    else ToreSuchen(e);
    einordnen(e);
    liste_.push_back(std::move(e));     // der Speicher hinter e.t bleibt, wo er ist
    return true;
}

void SatzAuswertung::ToreSuchen(Eintrag& e) {
    e.tore.clear();
    if (e.unbegrenzt || e.t->measured_target || !e.t->requirement || !e.t->has_memrefs) return;
    auto alt = [](const rc_operand_t& o) { return o.type == RC_OPERAND_DELTA || o.type == RC_OPERAND_PRIOR; };
    bool geht = true;
    auto satz = [&](const rc_condset_t* s) {
        for (; s; s = s->next)
            for (const rc_condition_t* c = s->conditions; c; c = c->next)
                geht &= !c->required_hits && c->operand1.type != RC_OPERAND_PRIOR && c->operand2.type != RC_OPERAND_PRIOR &&
                        c->type != RC_CONDITION_MEASURED && c->type != RC_CONDITION_MEASURED_IF;
    };
    satz(e.t->requirement);
    satz(e.t->alternative);
    const rc_modified_memref_list_t* l = &((const rc_trigger_with_memrefs_t*)e.t)->memrefs.modified_memrefs;
    for (; l; l = l->next)
        for (int i = 0; i < l->count; ++i) geht &= !alt(l->items[i].parent) && !alt(l->items[i].modifier);
    if (!geht) return;
    bool kette = false;
    for (const rc_condition_t* c = e.t->requirement->conditions; c; c = c->next) {
        const bool verkettet = c->type >= RC_CONDITION_ADD_SOURCE;
        const rc_operand_t &a = c->operand1, &b = c->operand2;
        if (!kette && c->type == RC_CONDITION_STANDARD && a.type == RC_OPERAND_ADDRESS && b.type == RC_OPERAND_CONST &&
            a.value.memref->value.memref_type == RC_MEMREF_TYPE_MEMREF &&
            a.value.memref->value.type == RC_VALUE_TYPE_UNSIGNED && c->oper <= RC_OPERATOR_NE)
            e.tore.push_back({a.value.memref->address, a.size, c->oper, b.value.num});
        kette = verkettet;
    }
}

bool SatzAuswertung::toreOffen(Eintrag& e) const {
    Zugriff z{this, &e, false};
    for (Eintrag::Tor& t : e.tore) {
        rc_typed_value_t v;
        v.type = RC_VALUE_TYPE_UNSIGNED;
        v.value.u32 = rc_peek_value(t.adresse, rc_memref_shared_size(t.groesse), &Lesen, &z);
        rc_transform_memref_value(&v, t.groesse);
        const uint32_t w = v.value.u32;
        bool ja = true;
        switch (t.vergleich) {
            case RC_OPERATOR_EQ: ja = w == t.zahl; break;
            case RC_OPERATOR_LT: ja = w < t.zahl; break;
            case RC_OPERATOR_LE: ja = w <= t.zahl; break;
            case RC_OPERATOR_GT: ja = w > t.zahl; break;
            case RC_OPERATOR_GE: ja = w >= t.zahl; break;
            case RC_OPERATOR_NE: ja = w != t.zahl; break;
            default: break;
        }
        if (ja) continue;
        std::swap(t, e.tore.front());       // sperrt meist auch im naechsten Bild
        return false;
    }
    return true;
}

int SatzAuswertung::stelle(uint32_t wort) const {
    if (tafel_.empty()) return -1;
    for (uint32_t p = TafelPlatz(wort);; p = (p + 1) & (kTafel - 1)) {
        const uint16_t s = tafel_[p];
        if (!s) return -1;
        if (worte_[s - 1u] == wort) return s - 1;
    }
}

void SatzAuswertung::beobachtet(std::vector<uint32_t> worte) {
    std::sort(worte.begin(), worte.end());
    worte.erase(std::unique(worte.begin(), worte.end()), worte.end());
    if (worte.size() > kTafel / 2) worte.resize(kTafel / 2);
    worte_.swap(worte);
    werte_.assign(worte_.size(), 0);
    vorher_.assign(worte_.size(), 0);
    geaendert_.assign(worte_.size(), bild_);
    tafel_.assign(kTafel, 0);
    for (size_t i = 0; i < worte_.size(); ++i) {
        uint32_t p = TafelPlatz(worte_[i]);
        while (tafel_[p]) p = (p + 1) & (kTafel - 1);
        tafel_[p] = (uint16_t)(i + 1);
    }
    for (Eintrag& e : liste_) einordnen(e);
    neu();
}

void SatzAuswertung::einordnen(Eintrag& e) const {
    auto da = [this](uint32_t w) { return stelle(w) >= 0; };
    e.aus = !std::all_of(e.fest.begin(), e.fest.end(), da);
    e.offen = e.unbegrenzt || !std::all_of(e.ziele.begin(), e.ziele.end(), da);
    e.fertig = e.schlaeft = false;
    e.stellen.clear();
    for (const std::vector<uint32_t>* l : {&e.fest, &e.ziele})
        for (uint32_t w : *l) if (da(w)) e.stellen.push_back((uint16_t)stelle(w));
}

void SatzAuswertung::setzen(uint32_t wort, uint32_t wert) {
    const int i = stelle(wort);
    if (i < 0 || werte_[(size_t)i] == wert) return;
    if (geaendert_[(size_t)i] != bild_) vorher_[(size_t)i] = werte_[(size_t)i];
    werte_[(size_t)i] = wert;
    geaendert_[(size_t)i] = bild_;
}

uint32_t SatzAuswertung::lesen(uint32_t adresse, uint32_t bytes) const {
    Zugriff z{this, nullptr, false};
    return Lesen(adresse, bytes, &z);
}

uint32_t SatzAuswertung::Lesen(uint32_t adresse, uint32_t bytes, void* ud) {
    auto* z = static_cast<Zugriff*>(ud);
    const SatzAuswertung& s = *z->s;
    const uint32_t versatz = adresse & 3;
    const int i = s.stelle(adresse & ~3u);
    if (i >= 0 && versatz + bytes <= 4) {
        const uint32_t w = s.wert((size_t)i, z->davor) >> (8 * versatz);
        return bytes >= 4 ? w : w & ((1u << (8 * bytes)) - 1);
    }
    uint32_t wert = 0;
    for (uint32_t k = 0; k < bytes && k < 4; ++k) {
        const uint32_t a = adresse + k;
        if (a >= kSpeicherEnde) {
            if (z->e && !z->e->verweise) z->fehlt = true;
            continue;
        }
        const int j = s.stelle(a & ~3u);
        if (j >= 0) wert |= ((s.wert((size_t)j, z->davor) >> (8 * (a & 3))) & 0xFF) << (8 * k);
        else if (!z->e || !std::binary_search(z->e->egal.begin(), z->e->egal.end(), a)) z->fehlt = true;
    }
    return wert;
}

void SatzAuswertung::neu(bool ab_start, uint32_t verpasst) {
    verpasst_ = ab_start ? 0 : verpasst;
    for (Eintrag& e : liste_) {
        rc_reset_trigger(e.t);
        e.schutz.neu();
        e.fertig = e.schlaeft = false;
        e.anfang = !ab_start;
        if (ab_start) WerteLoeschen(e.t);
    }
}

void SatzAuswertung::luecke(uint32_t bilder) {
    if (!bilder) return;
    for (Eintrag& e : liste_) {
        if (e.aus || e.anfang) continue;
        e.schutz.luecke(bilder);
        e.fertig = e.schlaeft = false;
    }
}

bool SatzAuswertung::eines(Eintrag& e) {
    Zugriff z{this, &e, false};
    if (e.anfang) {
        // Werte erst uebernehmen, sonst gilt der erste Wert als Aenderung.
        // Danach nur feststellen, ob die Bedingung schon erfuellt ist.
        const auto vorher = e.t->state;
        rc_evaluate_trigger(e.t, &Lesen, &z, nullptr);
        rawnes_treffer_loeschen(e.t);
        e.t->state = vorher;
        z.fehlt = false;
        const bool erfuellt = rc_evaluate_trigger(e.t, &Lesen, &z, nullptr) == RC_TRIGGER_STATE_TRIGGERED;
        rawnes_treffer_loeschen(e.t);
        if (z.fehlt && vorher == RC_TRIGGER_STATE_WAITING) e.t->state = RC_TRIGGER_STATE_WAITING;
        else if (erfuellt) e.t->state = RC_TRIGGER_STATE_ACTIVE;
        e.schutz.neu();
        e.anfang = z.fehlt;
        if (!e.anfang) AbzugSetzen(e.t, verpasst_);
        return false;
    }
    if (!e.offen) {
        const bool gleich = unveraendert(e);
        if (gleich && (e.fertig || e.schlaeft)) return false;
        if (!e.tore.empty() && e.t->state == RC_TRIGGER_STATE_ACTIVE && e.schutz.stetig() && !e.schutz.ruht()) {
            if (!toreOffen(e)) {
                e.schlaeft = true;
                e.fertig = false;
                return false;
            }
            if (e.schlaeft) {
                Zugriff davor{this, &e, false, true};
                rc_update_memref_values(&((rc_trigger_with_memrefs_t*)e.t)->memrefs, &Lesen, &davor);
            }
        }
        e.schlaeft = false;
        const bool pruefen = gleich && e.schutz.stetig();
        if (pruefen) {
            for (uint32_t* n : e.ohne_ziel) *n = 0;
            e.merker = e.puffer;
        }
        const bool a = e.schutz.bild(&Lesen, &z);
        if (pruefen) for (uint32_t* n : e.ohne_ziel) *n = 0;
        e.fertig = pruefen && !a && !z.fehlt &&
                   !std::memcmp(e.merker.data(), e.puffer.data(), e.puffer.size() * sizeof(e.puffer[0]));
        if (!z.fehlt) return a;
        e.anfang = true;
        return false;
    }
    // Zeigt ein Verweis auf eine nicht beobachtete Stelle, darf dieses Bild
    // nichts veraendern: Es zaehlt als fehlend.
    e.merker = e.puffer;
    const Lueckenschutz davor = e.schutz;
    const bool a = e.schutz.bild(&Lesen, &z);
    if (!z.fehlt) return a;
    std::copy(e.merker.begin(), e.merker.end(), e.puffer.begin());
    e.schutz = davor;
    e.schutz.luecke(1);
    return false;
}

bool SatzAuswertung::unveraendert(const Eintrag& e) const {
    for (uint16_t i : e.stellen) if (geaendert_[i] == bild_) return false;
    return true;
}

const std::vector<uint32_t>& SatzAuswertung::bild() {
    ausgeloest_.clear();
    for (Eintrag& e : liste_)
        if (!e.aus && eines(e)) ausgeloest_.push_back(e.id);
    for (uint32_t id : ausgeloest_) entfernen(id);
    ++bild_;
    return ausgeloest_;
}

void SatzAuswertung::entfernen(uint32_t id) {
    liste_.erase(std::remove_if(liste_.begin(), liste_.end(),
                                [id](const Eintrag& e) { return e.id == id; }), liste_.end());
}

int SatzAuswertung::unbeobachtet() const {
    int n = 0;
    for (const Eintrag& e : liste_) n += e.aus;
    return n;
}

bool SatzAuswertung::messwert(uint32_t id, uint32_t* wert, uint32_t* ziel, bool* prozent) const {
    for (const Eintrag& e : liste_) {
        if (e.id != id) continue;
        if (e.aus || !e.t->measured_target) return false;
        *wert = e.t->measured_value == 0xFFFFFFFFu ? 0 : std::min(e.t->measured_value, e.t->measured_target);
        *ziel = e.t->measured_target;
        *prozent = e.t->measured_as_percent != 0;
        return true;
    }
    return false;
}

}  // namespace saturn