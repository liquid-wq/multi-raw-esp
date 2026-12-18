// Laeuft auf dem EverDrive N8 PRO statt des Spiels das EverDrive-Menue?
// Ohne ESP-Abhaengigkeit, damit es auch am PC geprueft werden kann.
// Gleiche Regel wie RAW-NES am PC.
#pragma once

#include <cstdint>
#include <vector>

namespace rawnes_esp {

// Mapper-Einstellung ab 0x1800020. Nach "Exit Game" im
// Ingame-Menue bleibt der Kern geladen; das Menue laeuft darin als Mapper 255
// (oder ohne Freigabe-Bit), der Mitleser steht
// still, die Build-Kennung antwortet aber weiter.
// Weniger als 8 Byte = unbekannt = false.
inline bool EverDriveMenue(const std::vector<uint8_t>& cfg) {
    if (cfg.size() < 8) return false;
    const int mapper = cfg[0] | ((cfg[2] >> 4) << 8);
    const bool freigabe = (cfg[7] & 0x80) != 0;   // ctrl Bit 7 = ct_unlock
    return mapper == 255 || !freigabe;
}

constexpr uint32_t kCfgBase = 0x1800020;

}  // namespace rawnes_esp
