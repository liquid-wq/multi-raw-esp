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

namespace {
std::vector<uint8_t> Befehl(uint8_t c) { return {0x2B, 0xD4, c, (uint8_t)(c ^ 0xFF)}; }
void Be16(std::vector<uint8_t>& v, uint32_t x) { v.push_back((uint8_t)(x >> 8)); v.push_back((uint8_t)x); }
void Be32(std::vector<uint8_t>& v, uint32_t x) { Be16(v, x >> 16); Be16(v, x & 0xFFFF); }
void Text(std::vector<uint8_t>& v, const std::string& s) {
    Be16(v, (uint32_t)s.size());
    v.insert(v.end(), s.begin(), s.end());
}
}  // namespace

bool EdUsb::senden(const std::vector<uint8_t>& p) { return leitung_.Schreiben(p.data(), p.size(), 1000); }

int EdUsb::statusCode() {
    if (!senden(Befehl(CMD_STATUS))) return -1;
    uint8_t r[2] = {};
    if (!leitung_.LiesGenau(r, 2, 1500)) return -1;
    if (r[0] == 0xA5) return r[1];
    if (r[1] == 0xA5) return r[0];
    return -2;
}

int EdUsb::romPfad(std::string* aus) {
    aus->clear();
    if (!isOpen() || le_) return -1;
    leitung_.Leeren();
    std::vector<uint8_t> c = Befehl(0x31);
    c.push_back(0x00);   // Pfadart 0 = ROM
    if (!senden(c)) return -1;
    uint8_t l[2] = {};
    if (!leitung_.LiesGenau(l, 2, 1500)) return -3;
    const int n = (l[0] << 8) | l[1];
    if (n <= 0 || n > 1024) return -5;
    std::string s((size_t)n, '\0');
    if (!leitung_.LiesGenau(reinterpret_cast<uint8_t*>(&s[0]), (size_t)n, 1500)) return -4;
    *aus = s;
    return statusCode();
}

int EdUsb::dateiGroesse(const std::string& pfad, uint32_t* groesse) {
    *groesse = 0;
    if (!isOpen() || le_) return -1;
    leitung_.Leeren();
    std::vector<uint8_t> c = Befehl(0xD0);
    Text(c, pfad);
    if (!senden(c)) return -1;
    uint8_t e = 0;
    if (!leitung_.LiesGenau(&e, 1, 1500)) return -3;
    if (e != 0) return e;
    uint8_t info[9] = {}, nl[2] = {};
    if (!leitung_.LiesGenau(info, 9, 1500) || !leitung_.LiesGenau(nl, 2, 1500)) return -5;
    const size_t n = (size_t)((nl[0] << 8) | nl[1]);
    std::vector<uint8_t> name(n);
    if (n && !leitung_.LiesGenau(name.data(), n, 1500)) return -5;
    if (info[8] & 0x10) return -6;   // Ordner
    *groesse = ((uint32_t)info[0] << 24) | ((uint32_t)info[1] << 16) | ((uint32_t)info[2] << 8) | info[3];
    return 0;
}

int EdUsb::dateiLesen(const std::string& pfad, uint32_t groesse,
                      bool (*teil)(const uint8_t* daten, size_t n, void* arg), void* arg) {
    if (!isOpen() || le_) return -1;
    leitung_.Leeren();
    std::vector<uint8_t> c = Befehl(0xC9);
    c.push_back(0x01);   // nur lesen
    Text(c, pfad);
    if (!senden(c)) return -1;
    int st = statusCode();
    if (st != 0) return st;
    int fehler = 0;
    uint8_t puffer[512];
    uint32_t gelesen = 0;
    while (gelesen < groesse) {
        const uint32_t n = groesse - gelesen < 512 ? groesse - gelesen : 512;
        std::vector<uint8_t> r = Befehl(0xCA);
        Be32(r, n);
        if (!senden(r)) { fehler = -1; break; }
        uint8_t e = 0;
        if (!leitung_.LiesGenau(&e, 1, 2000)) { fehler = -4; break; }
        if (e != 0) { fehler = e; break; }
        if (!leitung_.LiesGenau(puffer, n, 3000)) { fehler = -6; break; }
        if (!teil(puffer, n, arg)) { fehler = -7; break; }
        gelesen += n;
    }
    senden(Befehl(0xCE));   // Datei schliessen
    st = statusCode();
    return fehler != 0 ? fehler : st;
}

void EdUsb::memwr(uint32_t addr, const std::vector<uint8_t>& data) {
    if (!isOpen()) throw EdUsbError("Leitung nicht offen");
    std::vector<uint8_t> p;
    kopf(p, CMD_MEM_WR, addr, (uint32_t)data.size());
    p.insert(p.end(), data.begin(), data.end());
    if (!leitung_.Schreiben(p.data(), p.size(), 1000))
        throw EdUsbError("memwr: Senden fehlgeschlagen");
}
