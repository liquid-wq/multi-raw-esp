// MD5 einer ROM-Datei von der SD-Karte, in Stuecken gelesen.
//
// Die Datei muss zum laufenden Spiel passen: Ihr VBlank-Vektor bei $78 muss
// dem gleichen, den der Mapper beim Spielstart festgehalten hat (wie MEGA-RAW
// am PC). Passt er nicht, bricht das Lesen beim ersten Stueck ab.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "md5.h"

namespace mdrom {

class DateiMd5 {
public:
    explicit DateiMd5(const uint8_t vektor[4]) {
        std::memcpy(vektor_, vektor, 4);
        md5_init(&md5_);
    }

    // false: Datei passt nicht zum laufenden Spiel.
    bool teil(const uint8_t* d, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            const uint32_t a = pos_ + (uint32_t)i;
            if (a >= 0x78 && a < 0x7C && d[i] != vektor_[a - 0x78]) {
                passt_ = false;
                return false;
            }
        }
        md5_append(&md5_, d, (int)n);
        pos_ += (uint32_t)n;
        return true;
    }

    bool passt() const { return passt_ && pos_ >= 0x7C; }

    std::string ende() {
        md5_byte_t dig[16];
        md5_finish(&md5_, dig);
        char hex[33];
        for (int i = 0; i < 16; ++i) std::snprintf(hex + 2 * i, 3, "%02x", dig[i]);
        return std::string(hex, 32);
    }

    static bool Rueckruf(const uint8_t* d, size_t n, void* arg) {
        return static_cast<DateiMd5*>(arg)->teil(d, n);
    }

private:
    md5_state_t md5_;
    uint8_t vektor_[4];
    uint32_t pos_ = 0;
    bool passt_ = true;
};

}  // namespace mdrom
