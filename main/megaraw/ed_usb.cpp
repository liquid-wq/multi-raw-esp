#include "ed_usb.h"

namespace {
constexpr uint8_t CMD_STATUS = 0x10;
constexpr uint8_t CMD_MEM_RD = 0x19;
constexpr uint8_t CMD_MEM_WR = 0x1A;
constexpr int kTimeoutMs = 500;
}  // namespace

void EdUsb::zahl(std::vector<uint8_t>& p, uint32_t v) const {
    if (le_) {
        for (int i = 0; i < 4; ++i) p.push_back((uint8_t)(v >> (8 * i)));
    } else {
        for (int i = 3; i >= 0; --i) p.push_back((uint8_t)(v >> (8 * i)));
    }
}

void EdUsb::kopf(std::vector<uint8_t>& p, uint8_t code, uint32_t addr, uint32_t len) const {
    p = {0x2B, 0xD4, code, (uint8_t)(code ^ 0xFF)};
    zahl(p, addr);
    zahl(p, len);
    p.push_back(0x00);
}

void EdUsb::status() {
    if (!isOpen()) throw EdUsbError("Leitung nicht offen");
    // Wie die PC-Fassung: vor jedem Kommando den Empfang leeren, damit kein
    // Rest einer vorigen Antwort in diese gerät.
    leitung_.Leeren();
    const uint8_t pkt[4] = {0x2B, 0xD4, CMD_STATUS, (uint8_t)(CMD_STATUS ^ 0xFF)};
    if (!leitung_.Schreiben(pkt, sizeof(pkt))) throw EdUsbError("STATUS: Senden fehlgeschlagen");
    uint8_t antwort[2] = {};
    if (!leitung_.LiesGenau(antwort, sizeof(antwort), kTimeoutMs))
        throw EdUsbError("STATUS: keine Antwort vom Everdrive");
    if (antwort[0] != 0x5A && antwort[0] != 0xA5 && antwort[1] != 0x5A && antwort[1] != 0xA5)
        throw EdUsbError("STATUS: keine gueltige Antwort (0x5A/0xA5 fehlt)");
}

std::vector<uint8_t> EdUsb::memrd(uint32_t addr, uint32_t length) {
    if (!isOpen()) throw EdUsbError("Leitung nicht offen");
    leitung_.Leeren();
    std::vector<uint8_t> p;
    kopf(p, CMD_MEM_RD, addr, length);
    if (!leitung_.Schreiben(p.data(), p.size())) throw EdUsbError("memrd: Senden fehlgeschlagen");
    std::vector<uint8_t> d(length);
    if (length && !leitung_.LiesGenau(d.data(), length, kTimeoutMs + (int)(length / 64)))
        throw EdUsbError("memrd: Antwort unvollstaendig");
    return d;
}

void EdUsb::memwr(uint32_t addr, const std::vector<uint8_t>& data) {
    if (!isOpen()) throw EdUsbError("Leitung nicht offen");
    std::vector<uint8_t> p;
    kopf(p, CMD_MEM_WR, addr, (uint32_t)data.size());
    p.insert(p.end(), data.begin(), data.end());
    if (!leitung_.Schreiben(p.data(), p.size(), 1000))
        throw EdUsbError("memwr: Senden fehlgeschlagen");
}
