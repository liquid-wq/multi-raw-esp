#include "n8_esp.h"

#include <algorithm>
#include <cstdio>

#include "esp_rom_md5.h"
#include "rawnes/ines_pruefer.h"

namespace rawnes_esp {

namespace {
constexpr int kTimeoutMs = 1000;
constexpr uint32_t kBlock = 512;
}  // namespace

int N8::Status() {
    if (!Senden(Befehl(0x10))) return -1;
    uint8_t r[2] = {};
    if (!leitung_.LiesGenau(r, 2, kTimeoutMs)) return -1;
    if (r[1] == 0xA5) return r[0];
    if (r[0] == 0xA5) return r[1];
    return -2;
}

bool N8::KonsoleAn() {
    if (!Offen()) return false;
    leitung_.Leeren();
    if (!Senden(Befehl(0x26))) return false;
    uint8_t si[64];
    return leitung_.LiesGenau(si, sizeof(si), kTimeoutMs);
}

long long N8::DateiGroesse(const std::string& pfad) {
    if (!Offen() || pfad.empty() || pfad.size() > 255) return -1;
    leitung_.Leeren();
    std::vector<uint8_t> p = Befehl(0xD0);
    p.push_back((uint8_t)(pfad.size() & 0xFF));
    p.push_back((uint8_t)(pfad.size() >> 8));
    p.insert(p.end(), pfad.begin(), pfad.end());
    if (!Senden(p)) return -1;
    uint8_t ergebnis = 0xFF;
    if (!leitung_.LiesGenau(&ergebnis, 1, kTimeoutMs) || ergebnis != 0) return -1;
    uint8_t kopf[9];
    if (!leitung_.LiesGenau(kopf, sizeof(kopf), kTimeoutMs)) return -1;
    uint8_t nl[2];
    if (leitung_.LiesGenau(nl, 2, kTimeoutMs)) {
        std::vector<uint8_t> name((size_t)(nl[0] | (nl[1] << 8)));
        if (!name.empty()) leitung_.LiesGenau(name.data(), name.size(), kTimeoutMs);   // Name verwerfen
    }
    if (kopf[8] & 0x10) return -1;   // Ordner
    return (long long)kopf[0] | ((long long)kopf[1] << 8) | ((long long)kopf[2] << 16) | ((long long)kopf[3] << 24);
}

std::vector<uint8_t> N8::DateiAnfang(const std::string& pfad, uint32_t laenge) {
    if (!Offen() || pfad.empty() || pfad.size() > 255 || laenge == 0 || laenge > kBlock) return {};
    leitung_.Leeren();
    std::vector<uint8_t> p = Befehl(0xC9);
    p.push_back(0x01);   // FA_READ
    p.push_back((uint8_t)(pfad.size() & 0xFF));
    p.push_back((uint8_t)(pfad.size() >> 8));
    p.insert(p.end(), pfad.begin(), pfad.end());
    if (!Senden(p) || Status() != 0) return {};
    std::vector<uint8_t> l = Befehl(0xCA);
    for (int i = 0; i < 4; ++i) l.push_back((uint8_t)(laenge >> (8 * i)));
    std::vector<uint8_t> daten;
    uint8_t antwort = 0xFF;
    if (Senden(l) && leitung_.LiesGenau(&antwort, 1, kTimeoutMs) && antwort == 0) {
        daten.resize(laenge);
        if (!leitung_.LiesGenau(daten.data(), laenge, 2000)) daten.clear();
    }
    Senden(Befehl(0xCE));
    Status();
    return daten;
}

N8::Hash N8::InesHash(const std::string& pfad, uint32_t groesse, const std::array<uint8_t, 4>& vec4,
                      const std::vector<uint8_t>& cfg) {
    Hash h;
    if (!Offen() || pfad.empty() || pfad.size() > 255 || groesse < 16) return h;
    leitung_.Leeren();
    std::vector<uint8_t> p = Befehl(0xC9);
    p.push_back(0x01);   // FA_READ
    p.push_back((uint8_t)(pfad.size() & 0xFF));
    p.push_back((uint8_t)(pfad.size() >> 8));
    p.insert(p.end(), pfad.begin(), pfad.end());
    if (!Senden(p) || Status() != 0) return h;

    md5_context_t md5;
    esp_rom_md5_init(&md5);
    InesPruefer pruefer(groesse, vec4, [&md5](const uint8_t* b, uint32_t n) { esp_rom_md5_update(&md5, b, n); });
    bool ok = true;
    std::vector<uint8_t> block(kBlock);
    uint32_t pos = 0;
    while (pos < groesse) {
        const uint32_t n = std::min<uint32_t>(kBlock, groesse - pos);
        std::vector<uint8_t> l = Befehl(0xCA);
        for (int i = 0; i < 4; ++i) l.push_back((uint8_t)(n >> (8 * i)));
        uint8_t antwort = 0xFF;
        if (!Senden(l) || !leitung_.LiesGenau(&antwort, 1, kTimeoutMs) || antwort != 0 ||
            !leitung_.LiesGenau(block.data(), n, 2000)) {
            ok = false;
            break;
        }
        pruefer.Block(block.data(), n);
        pos += n;
    }
    Senden(Befehl(0xCE));
    Status();
    h.passt = pruefer.Passt() || pruefer.PasstBeimStart(cfg);
    if (!ok || !pruefer.Ines()) return h;
    uint8_t digest[16];
    esp_rom_md5_final(digest, &md5);
    char hex[33];
    for (int i = 0; i < 16; ++i) std::snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    h.md5 = hex;
    h.gelesen = true;
    return h;
}

}  // namespace rawnes_esp
