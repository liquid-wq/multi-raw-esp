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

using Bytes = std::vector<uint8_t>;
namespace mdsnoop {
constexpr uint32_t kRingStatOffset = 0xB002;


constexpr uint32_t kAddrSnoop  = 0x1830000;

constexpr uint32_t kValOffset  = 0x0000;
constexpr uint32_t kMarkOffset = 0x2000;
constexpr uint32_t kPmapOffset = 0x3000;
constexpr uint32_t kCtlOffset  = 0x4000;
constexpr uint32_t kCtrlStatOffset = 0xB009;
constexpr uint32_t kStatOffset = 0xB001;
// Kopierprogramm (Mapper ab Build 128): Programmspeicher und Steuerbyte
constexpr uint32_t kCpyOffset    = 0xE000;
constexpr uint32_t kCpyCtlOffset = 0xB00D;
// VBlank-Vektorabrufe (B00A-B, nur solange der Hook aktiv ist)
constexpr uint32_t kVblankOffset = 0xB00A;
// HBlank-Interrupts (D0F7, 1 Byte)
constexpr uint32_t kHintOffset   = 0xD0F7;
constexpr uint32_t kHintCntOffset = kHintOffset;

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
    // Kopierprogramm: Freigabe (B00D Bit 0, wirksam beim naechsten
    // VBlank-Vektor), Status (Bit 2 = laeuft), Programm hochladen/zuruecklesen
    void cpyEnable(bool on, bool ring = false, int rsz = 0, bool post = false, bool hint = false);
    void programRing(int bloecke);
    uint8_t ringStatus();
    Bytes readRing(int lauf, int abschnittBytes, int laenge);
    void schreibeReg(uint32_t offset, const Bytes& daten) {
        for (size_t i=0; i<daten.size(); i+=512) {
            size_t n = daten.size()-i > 512 ? 512 : daten.size()-i;
            ed_.memwr(base_+offset+i, Bytes(daten.begin()+i, daten.begin()+i+n));
        }
    }
    uint8_t cpyStatus();
    void cpyUpload(const std::vector<uint8_t>& programm);
    std::vector<uint8_t> cpyRead(uint32_t laenge);
    std::vector<uint8_t> readReg(uint32_t offset, uint32_t laenge);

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
