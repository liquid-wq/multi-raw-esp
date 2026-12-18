// Liest eine iNES-Datei Block fuer Block mit: liefert die Bytes fuer den
// RA-Hash (alles ausser den 16 Byte des iNES-Kopfs, wie rawnes::inesMd5) und
// prueft, ob die Sprungadressen NMI und Reset des laufenden Spiels am Ende
// eines 8-KB-Bereichs des PRG-ROM stehen (wie RAW-NES am PC). Ohne
// ESP-Abhaengigkeit, damit es am PC gegen RAW-NES geprueft werden kann.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace rawnes_esp {

class InesPruefer {
public:
    // `hash` bekommt die Bytes fuer den RA-Hash in Dateireihenfolge.
    InesPruefer(uint32_t groesse, const std::array<uint8_t, 4>& vec4,
                std::function<void(const uint8_t*, uint32_t)> hash)
        : groesse_(groesse), vec4_(vec4), hash_(std::move(hash)) {}

    // Naechster Block der Datei (Laenge > 0, in Reihenfolge; der erste Block
    // mindestens 16 Byte, damit der iNES-Kopf darin liegt).
    void Block(const uint8_t* b, uint32_t n) {
        if (pos_ == 0) Kopf(b, n);
        const uint32_t ab = (ines_ && pos_ < 16) ? std::min<uint32_t>(16 - pos_, n) : 0;
        if (ab < n) hash_(b + ab, n - ab);
        while (!passt_ && nr_ < ziele_.size() && ziele_[nr_] + 4 <= pos_ + n) {
            const uint32_t t = ziele_[nr_++];
            bool gleich = true;
            for (uint32_t j = 0; j < 4 && gleich; ++j) {
                const uint32_t a = t + j;
                if (a < pos_) {
                    if (pos_ - a > rest_.size()) { gleich = false; break; }
                    gleich = rest_[rest_.size() - (pos_ - a)] == vec4_[j];
                } else {
                    gleich = b[a - pos_] == vec4_[j];
                }
            }
            passt_ = gleich;
        }
        // Die letzten 4 Byte fuer den naechsten Block
        for (uint32_t j = n > 4 ? n - 4 : 0; j < n; ++j) {
            rest_.push_back(b[j]);
            if (rest_.size() > 4) rest_.erase(rest_.begin());
        }
        pos_ += n;
    }

    bool Ines() const { return ines_; }
    bool Passt() const { return passt_; }
    uint32_t Gelesen() const { return pos_; }

private:
    void Kopf(const uint8_t* b, uint32_t n) {
        ines_ = n >= 16 && b[0] == 'N' && b[1] == 'E' && b[2] == 'S' && b[3] == 0x1A;
        if (!ines_) return;
        const uint32_t start = 16 + ((b[6] & 0x04) ? 512 : 0);
        const uint32_t prg = (uint32_t)b[4] * 16384;
        for (uint32_t ende = 8192; ende <= prg && start + ende <= groesse_; ende += 8192)
            ziele_.push_back(start + ende - 6);
    }

    uint32_t groesse_;
    std::array<uint8_t, 4> vec4_;
    std::function<void(const uint8_t*, uint32_t)> hash_;
    bool ines_ = false, passt_ = false;
    uint32_t pos_ = 0;
    size_t nr_ = 0;
    std::vector<uint32_t> ziele_;
    std::vector<uint8_t> rest_;
};

}  // namespace rawnes_esp
