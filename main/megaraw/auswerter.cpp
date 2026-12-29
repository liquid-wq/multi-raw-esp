#include "auswerter.h"

Auswerter::Auswerter(const std::vector<uint32_t>& adressen, const std::vector<AchievementRuntime*>& achievements)
    : adressen_(adressen), achievements_(achievements) {
    size_t p = 0;
    for (size_t s = 0; s < seite_.size(); ++s) {
        while (p < adressen_.size() && ((adressen_[p] >> 8) & 0xFF) < s) ++p;
        seite_[s] = (uint16_t)p;
    }
}

int Auswerter::platz(uint32_t adresse) const {
    const size_t s = (adresse >> 8) & 0xFF;
    for (size_t p = seite_[s]; p < seite_[s + 1]; ++p)
        if (adressen_[p] == adresse) return (int)p;
    return -1;
}

uint8_t Auswerter::Lesen(uint32_t adresse, void* ud) {
    const auto* a = static_cast<const Auswerter*>(ud);
    const int p = a->platz(adresse);
    return p < 0 ? 0 : a->werte_[p];
}

void Auswerter::trefferLoeschen() {
    for (auto* a : achievements_) a->treffer_loeschen();
}

void Auswerter::luecke(uint32_t fehlend) {
    for (auto* a : achievements_) a->luecke(fehlend);
}

void Auswerter::stillstand(uint32_t bilder, const uint8_t* werte) {
    werte_ = werte;
    for (auto* a : achievements_) a->stillstand(bilder, &Auswerter::Lesen, this);
}

void Auswerter::vorgaengerVergessen() {
    for (auto* a : achievements_) a->vorgaenger_vergessen();
}