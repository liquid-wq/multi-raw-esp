#pragma once
#include <vector>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

#include "ed_usb.h"

// ESP32-Portierung von md_snoop.h (Original: cpp_fpga\md_snoop.h, Qt-Fassung).
// Logik unveraendert 1:1 uebernommen -- einzige Aenderungen: QByteArray ->
// std::vector<uint8_t>, EdSerial -> EdUsb (siehe ed_usb.h), QString-Format
// in einer Fehlermeldung -> snprintf.

namespace mdsnoop {

constexpr uint32_t kAddrSnoop  = 0x1830000;

constexpr uint32_t kValOffset  = 0x0000;
constexpr uint32_t kMarkOffset = 0x2000;
constexpr uint32_t kPmapOffset = 0x3000;
constexpr uint32_t kCtlOffset  = 0x4000;
constexpr uint32_t kCtrlStatOffset = 0xB009;
constexpr uint32_t kStatOffset = 0xB001;

constexpr int kBlockSize  = 64;
constexpr int kSlotCount  = 128;
constexpr int kBlockCount = 1024;

constexpr uint32_t kWramBase = 0xFF0000;
constexpr uint32_t kWramSize = 0x10000;

class SnoopError : public std::runtime_error {
public:
    explicit SnoopError(const std::string& what) : std::runtime_error(what) {}
};

std::optional<uint32_t> wramOffset(uint32_t addr);

class MdSnoop {
public:
    explicit MdSnoop(EdUsb& ed, uint32_t base = kAddrSnoop);

    uint8_t build();
    uint8_t ctrlStatus();
    bool menuActive();
    void resetMarks();

    void clearMap();
    std::map<int, int> program(const std::vector<uint32_t>& addrs);

    std::optional<uint32_t> valueOffset(uint32_t addr) const;
    std::optional<uint32_t> markOffset(uint32_t addr) const;

    std::vector<uint8_t> read(uint32_t addr, uint32_t length = 1);
    std::vector<uint8_t> readSlot(int slot);
    std::map<int, std::vector<uint8_t>> readAll();

    bool written(uint32_t addr);

    const std::map<int, int>& slotMap() const { return slots_; }

private:
    EdUsb& ed_;
    uint32_t base_;
    std::map<int, int> slots_;
};

} // namespace mdsnoop
