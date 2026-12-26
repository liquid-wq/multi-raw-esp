// Einblendung im NES-Bild: Platzhalter ohne Wirkung. Meldungen ueber das OSSC
// laufen getrennt davon (basis/ossc.h).
#pragma once

#include <cstdint>
#include <string>

#include "rawnes/n8_esp.h"

namespace rawnes_esp {

class Einblendung {
public:
    void Leeren() {}
    void Vorbereiten(N8&, uint32_t) {}
    void Spielstart(const std::string&, const std::string&) {}
    void Status(const std::string&, const std::string&) {}
    void Zeigen(const std::string&, const std::string&, int) {}
    void Pflegen(N8&, uint32_t, int, bool) {}
};

}  // namespace rawnes_esp
