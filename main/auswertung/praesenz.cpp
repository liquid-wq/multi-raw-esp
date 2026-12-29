#include "praesenz.h"

#include <algorithm>

#include "rc_error.h"
#include "rc_internal.h"
#include "verweise.h"

namespace saturn {

namespace {

constexpr uint32_t kSpeicherEnde = 0x200000;

// Arten von Textteilen, in rcheevos nur in richpresence.c benannt.
enum { RC_FORMAT_STRING = 101, RC_FORMAT_UNKNOWN_MACRO = 103, RC_FORMAT_ASCIICHAR = 104, RC_FORMAT_UNICODECHAR = 105 };

rc_richpresence_t* Einlesen(const std::string& skript, std::vector<std::max_align_t>* puffer,
                            std::string* grund) {
    if (skript.find_first_not_of(" \t\r\n") == std::string::npos) {
        if (grund) *grund = "das Set hat keinen";
        return nullptr;
    }
    const int n = rc_richpresence_size(skript.c_str());
    if (n < 0) {
        if (grund) *grund = std::string("Skript nicht lesbar: ") + rc_error_str(n);
        return nullptr;
    }
    puffer->assign((size_t)n / sizeof(std::max_align_t) + 1, std::max_align_t{});
    rc_richpresence_t* p = rc_parse_richpresence(puffer->data(), skript.c_str(), nullptr, 0);
    if (!p && grund) *grund = "Skript nicht lesbar";
    return p;
}

uint32_t Peek(uint32_t adresse, uint32_t bytes, void* ud) {
    const Quelle& q = *static_cast<const Quelle*>(ud);
    return q.lesen(adresse, bytes, q.ud);
}

template <class F> void JederVerweis(rc_memrefs_t* refs, F f) {
    if (!refs) return;
    for (const rc_modified_memref_list_t* l = &refs->modified_memrefs; l; l = l->next)
        for (int i = 0; i < l->count; ++i)
            if (l->items[i].modifier_type == RC_OPERATOR_INDIRECT_READ) f(l->items[i]);
}

}  // namespace

Quelle QuelleAus(const SatzAuswertung& werte) {
    return {[](uint32_t a, uint32_t n, const void* ud) { return static_cast<const SatzAuswertung*>(ud)->lesen(a, n); },
            [](uint32_t a, const void* ud) { return static_cast<const SatzAuswertung*>(ud)->beobachtetWort(a & ~3u); },
            &werte, kSpeicherEnde};
}

bool PraesenzStellen(const std::string& skript, Speicherstellen* aus, std::string* grund) {
    std::vector<std::max_align_t> puffer;
    rc_richpresence_t* p = Einlesen(skript, &puffer, grund);
    if (!p) return false;
    rc_memrefs_t* refs = rc_richpresence_get_memrefs(p);
    if (!refs) return true;
    for (const rc_memref_list_t* l = &refs->memrefs; l; l = l->next)
        for (int i = 0; i < l->count; ++i) {
            const rc_memref_t& r = l->items[i];
            if (r.value.type == RC_VALUE_TYPE_NONE) continue;
            for (uint32_t k = 0; k < GelesenBytes(r.value.size); ++k) aus->fest.insert(r.address + k);
        }
    JederVerweis(refs, [&](const rc_modified_memref_t& m) {
        if (!VerweisZiele(m, &aus->ziele)) aus->offen = true;
    });
    return true;
}

void Praesenz::vergessen() {
    p_ = nullptr;
    verweise_.clear();
    puffer_.clear();
}

bool Praesenz::laden(const std::string& skript, std::string* grund) {
    vergessen();
    p_ = Einlesen(skript, &puffer_, grund);
    if (!p_) return false;
    JederVerweis(rc_richpresence_get_memrefs(p_), [&](const rc_modified_memref_t& m) {
        std::set<uint32_t> ziele;
        Verweis v{&m, {}, !VerweisZiele(m, &ziele)};
        v.ziele.assign(ziele.begin(), ziele.end());
        verweise_.push_back(std::move(v));
    });
    return true;
}

void Praesenz::bild(const Quelle& q) {
    if (p_) rc_update_richpresence(p_, &Peek, (void*)&q, nullptr);
}

// Stehen alle Werte fest, die in ein Ergebnis eingehen?
struct Pruefung {
    const Praesenz& p;
    const Quelle& q;

    bool da(uint32_t a) const { return a >= q.ende || q.beobachtet(a, q.ud); }
    bool stelle(uint32_t a, uint8_t groesse) const {
        for (uint32_t k = 0; k < GelesenBytes(groesse); ++k) if (!da(a + k)) return false;
        return true;
    }

    bool ziel(const rc_modified_memref_t& m, bool jetzt) const {
        for (const Praesenz::Verweis& v : p.verweise_) {
            if (v.m != &m) continue;
            if (!v.offen && std::all_of(v.ziele.begin(), v.ziele.end(), [this](uint32_t x) { return da(x); }))
                return true;
            break;
        }
        // Sonst zaehlt nur, wohin er gerade zeigt; ein frueherer Wert ist unbekannt.
        if (!jetzt) return false;
        rc_typed_value_t a, b;
        rc_evaluate_operand(&a, &m.parent, nullptr);
        rc_evaluate_operand(&b, &m.modifier, nullptr);
        rc_typed_value_add(&a, &b);
        rc_typed_value_convert(&a, RC_VALUE_TYPE_UNSIGNED);
        return stelle(a.value.u32, m.memref.value.size);
    }

    bool operand(const rc_operand_t& o, bool jetzt = true, int tiefe = 0) const {
        if (!rc_operand_type_is_memref(o.type)) return true;
        const rc_memref_t* r = o.value.memref;
        if (!r || tiefe > 32) return false;
        jetzt = jetzt && o.type != RC_OPERAND_DELTA && o.type != RC_OPERAND_PRIOR;
        if (r->value.memref_type == RC_MEMREF_TYPE_VALUE) {
            const rc_value_t* v = (const rc_value_t*)r;
            for (const rc_condset_t* s = v->conditions; s; s = s->next)
                if (!bedingungen(s, jetzt, tiefe + 1)) return false;
            return true;
        }
        if (r->value.memref_type != RC_MEMREF_TYPE_MODIFIED_MEMREF) return stelle(r->address, r->value.size);
        const rc_modified_memref_t& m = *(const rc_modified_memref_t*)r;
        if (!operand(m.parent, jetzt, tiefe + 1) || !operand(m.modifier, jetzt, tiefe + 1)) return false;
        return m.modifier_type != RC_OPERATOR_INDIRECT_READ || ziel(m, jetzt);
    }

    bool bedingungen(const rc_condset_t* s, bool jetzt, int tiefe = 0) const {
        // Trefferzaehler enthalten auch die Bilder davor.
        for (const rc_condition_t* c = s->conditions; c; c = c->next) jetzt = jetzt && !c->required_hits;
        for (const rc_condition_t* c = s->conditions; c; c = c->next)
            if (!operand(c->operand1, jetzt, tiefe) ||
                (c->oper != RC_OPERATOR_NONE && !operand(c->operand2, jetzt, tiefe))) return false;
        return true;
    }

    bool trigger(const rc_trigger_t& t) const {
        if (t.requirement && !bedingungen(t.requirement, true)) return false;
        for (const rc_condset_t* s = t.alternative; s; s = s->next)
            if (!bedingungen(s, true)) return false;
        return true;
    }

    // Eine einzelne feste Bedingung ist nicht erfuellt: Dann gilt der Text nicht,
    // gleich was der Rest ergibt.
    bool sicherFalsch(const rc_trigger_t& t) const {
        bool kette = false;
        for (const rc_condition_t* c = t.requirement ? t.requirement->conditions : nullptr; c; c = c->next) {
            const bool allein = !kette && c->type == RC_CONDITION_STANDARD;
            kette = rc_condition_is_combining(c) != 0;
            if (!allein || c->required_hits || c->oper > RC_OPERATOR_NE ||
                !operand(c->operand1) || !operand(c->operand2)) continue;
            rc_typed_value_t a, b;
            rc_evaluate_operand(&a, &c->operand1, nullptr);
            rc_evaluate_operand(&b, &c->operand2, nullptr);
            if (!rc_typed_value_compare(&a, &b, (char)c->oper)) return true;
        }
        return false;
    }
};

bool Praesenz::text(const Quelle& q, std::string* aus) {
    if (!p_) return false;
    const Pruefung pruefung{*this, q};
    for (rc_richpresence_display_t* d = p_->first_display; d; d = d->next) {
        if (d->next) {
            if (!pruefung.trigger(d->trigger)) {
                if (pruefung.sicherFalsch(d->trigger)) continue;
                return false;
            }
            if (!d->has_required_hits) rc_test_trigger(&d->trigger, &Peek, (void*)&q, nullptr);
            if (d->trigger.state != RC_TRIGGER_STATE_TRIGGERED) continue;
        }
        // Unbekannte Werte fuer die Ausgabe durch "?" ersetzen, ein Wort aus
        // mehreren Zeichen als Ganzes.
        struct Alt { rc_richpresence_display_part_t* teil; const char* text; uint8_t art; };
        std::vector<Alt> alt;
        auto ersetzen = [&](rc_richpresence_display_part_t* t, const char* neu) {
            alt.push_back({t, t->text, t->display_type});
            t->text = neu;
            t->display_type = RC_FORMAT_STRING;
        };
        for (rc_richpresence_display_part_t* t = d->display; t;) {
            const uint8_t art = t->display_type;
            rc_richpresence_display_part_t* ende = t->next;
            bool bekannt = art == RC_FORMAT_STRING || art == RC_FORMAT_UNKNOWN_MACRO || pruefung.operand(t->value);
            if (art == RC_FORMAT_ASCIICHAR || art == RC_FORMAT_UNICODECHAR)
                for (; ende && ende->display_type == art; ende = ende->next)
                    bekannt = pruefung.operand(ende->value) && bekannt;
            if (!bekannt)
                for (rc_richpresence_display_part_t* x = t; x != ende; x = x->next) ersetzen(x, x == t ? "?" : "");
            t = ende;
        }
        rc_richpresence_display_t einer = *d;
        einer.next = nullptr;
        rc_richpresence_t nur = *p_;
        nur.first_display = &einer;
        char t[256] = "";
        rc_get_richpresence_display_string(&nur, t, sizeof(t), &Peek, (void*)&q, nullptr);
        for (const Alt& a : alt) { a.teil->text = a.text; a.teil->display_type = a.art; }
        *aus = t;
        return true;
    }
    return false;
}

}  // namespace saturn
