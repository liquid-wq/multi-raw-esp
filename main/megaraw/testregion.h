#pragma once
#include <cstdint>

// Regionsbyte des Mega Drive als RA-Adresse
constexpr uint32_t kRegionsbyte = 0xfff9;

// Testeinstellung wie am PC: nur den Wertespiegel vor der Auswertung aendern.
// platz: Stelle des Regionsbytes in der Werteliste, -1 = kommt nicht vor.
inline void TestregionAnwenden(uint8_t* werte, int platz, bool ntsc) {
    if (ntsc && platz >= 0) werte[platz] &= (uint8_t)~0x40;
}