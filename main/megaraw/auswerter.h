#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "ra_engine.h"

// Auswertung aller Achievements eines Spiels auf dichten Wertelisten.
//
// Die Bedingungen rechnet AchievementRuntime (rcheevos). Hier liegt nur der
// schnelle Weg von der Adresse zum Platz in der Werteliste.
//
// Ablauf je Bild: beginne(werte), danach pruefe(i) fuer jedes noch offene
// Achievement.
class Auswerter {
public:
    // adressen: physische Adressen, aufsteigend; ihre Position ist der
    // Listenplatz. Die Achievements muessen laenger leben als der Auswerter.
    Auswerter(const std::vector<uint32_t>& adressen, const std::vector<AchievementRuntime*>& achievements);

    int platz(uint32_t adresse) const;      // -1 = nicht in der Liste

    // werte muss bis zum letzten pruefe() dieses Bilds gueltig bleiben.
    void beginne(const uint8_t* werte) { werte_ = werte; }
    bool pruefe(size_t i) { return achievements_[i]->update(&Auswerter::Lesen, this); }

    void trefferLoeschen();                 // Trefferzaehler aller Achievements auf 0
    // Vor dem naechsten Bild fehlen so viele Bilder (luecke.h).
    void luecke(uint32_t fehlend);
    // Das Spiel stand so viele Bilder lang, werte = letztes Bild (luecke.h).
    void stillstand(uint32_t bilder, const uint8_t* werte);
    void vorgaengerVergessen();             // naechstes Bild ist nur Ausgangswert

private:
    static uint8_t Lesen(uint32_t adresse, void* ud);

    std::vector<uint32_t> adressen_;
    std::array<uint16_t, 257> seite_{};     // erster Platz je 256 Byte
    std::vector<AchievementRuntime*> achievements_;
    const uint8_t* werte_ = nullptr;
};