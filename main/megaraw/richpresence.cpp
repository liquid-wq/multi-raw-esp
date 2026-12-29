#include "richpresence.h"

#include "ra_engine.h"

namespace {

// 64 KB Arbeitsspeicher; dahinter fuehrt RetroAchievements den Speicher des
// Moduls, der hier nicht mitgelesen wird.
constexpr uint32_t kRam = 0x10000, kEnde = 0x20000;

struct Zugriff {
    RichPresence::Lesen lesen;
    void* ud;
};

int Byte(uint32_t a, const void* ud) {
    const auto* z = static_cast<const Zugriff*>(ud);
    return a < kRam ? z->lesen(ra_byte_to_phys(a), z->ud) : -1;
}

uint32_t Wert(uint32_t adresse, uint32_t bytes, const void* ud) {
    uint32_t wert = 0;
    for (uint32_t i = 0; i < bytes; ++i) {
        const int b = Byte(adresse + i, ud);
        if (b > 0) wert |= (uint32_t)b << (8 * i);
    }
    return wert;
}

saturn::Quelle Aus(const Zugriff& z) {
    return {&Wert, [](uint32_t a, const void* ud) { return Byte(a, ud) >= 0; }, &z, kEnde};
}

} // namespace

bool RichPresence::laden(const std::string& skript, std::string* grund) {
    leeren();
    saturn::Speicherstellen s;
    if (!saturn::PraesenzStellen(skript, &s, grund) || !p_.laden(skript, grund)) return false;
    for (uint32_t a : s.fest) if (a < kRam) adressen_.insert(ra_byte_to_phys(a));
    mit_zielen_ = adressen_;
    for (uint32_t a : s.ziele) if (a < kRam) mit_zielen_.insert(ra_byte_to_phys(a));
    return true;
}

void RichPresence::leeren() {
    p_.vergessen();
    adressen_.clear();
    mit_zielen_.clear();
}

void RichPresence::bild(Lesen lesen, void* ud) {
    const Zugriff z{lesen, ud};
    p_.bild(Aus(z));
}

std::string RichPresence::text(Lesen lesen, void* ud) {
    const Zugriff z{lesen, ud};
    std::string t;
    p_.text(Aus(z), &t);
    return t;
}
