#pragma once
#include "ra_engine.h"

// Testeinstellung wie am PC: nur den Wertespiegel vor der Auswertung aendern.
inline void TestregionAnwenden(RamMap& ram, bool ntsc) {
    if (!ntsc) return;
    auto it = ram.find(ra_byte_to_phys(0xfff9));
    if (it != ram.end()) it->second &= ~0x40;
}
