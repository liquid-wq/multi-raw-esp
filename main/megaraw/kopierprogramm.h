// Kopierprogramm fuer den Hook (Mapper ab Build 128), Weg W ohne Bildpuffer.
//
// Laeuft bei jedem VBlank vor dem Hook bei $3FFF00 und kopiert die
// ueberwachten Work-RAM-Werte mit move.b/.w/.l ($FFxxxx).l,($1Fxxxx).l. Der
// Mapper nimmt die Schreibzugriffe nach $1F0000-$1FFFFF als Werte in den
// Spiegel (Blockzuordnung wie beim Mitschnitt). Am Ende steht ein Pruefwert
// (A55A) an einer freien Stelle, danach jmp $3FFF00.
// Gleiche Befehlsfolge wie MEGA-RAW am PC (Weg W ohne Bildpuffer).
#pragma once

#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace kopie {

constexpr uint32_t kZielBasis = 0x1F0000;
constexpr uint32_t kHook      = 0x3FFF00;
constexpr uint16_t kPruefwert = 0xA55A;
constexpr int      kMaxWorte  = 1024;
constexpr int      kBlock     = 64;
// Obergrenze je Bild: das Programm laeuft vor dem VBlank-Handler des Spiels
constexpr int      kMaxTakte  = 4000;

struct Programm {
    std::vector<uint16_t> worte;
    int      takte    = 0;
    uint32_t pruefOff = 0;   // Work-RAM-Offset der Pruefstelle (gerade)
};

class Fehler : public std::runtime_error {
public:
    explicit Fehler(const std::string& w) : std::runtime_error(w) {}
};

inline std::vector<uint32_t> Offsets(const std::vector<uint32_t>& adressen) {
    std::set<uint32_t> s;
    for (uint32_t a : adressen) {
        if (a < 0x10000) s.insert(a);
        else if ((a & 0xE00000) == 0xE00000) s.insert(a & 0xFFFF);
        else throw Fehler("Adresse ausserhalb des Work-RAM");
    }
    return std::vector<uint32_t>(s.begin(), s.end());
}

inline uint32_t Pruefstelle(const std::vector<uint32_t>& offs) {
    std::set<uint32_t> belegt(offs.begin(), offs.end());
    std::set<int> bl;
    for (uint32_t o : offs) bl.insert((int)(o / kBlock));
    for (int b : bl)
        for (int o = b * kBlock + kBlock - 2; o >= b * kBlock; o -= 2)
            if (!belegt.count((uint32_t)o) && !belegt.count((uint32_t)o + 1)) return (uint32_t)o;
    throw Fehler("kein freier Platz fuer den Pruefwert");
}

inline void Lang(std::vector<uint16_t>& w, uint32_t v) {
    w.push_back((uint16_t)(v >> 16));
    w.push_back((uint16_t)(v & 0xFFFF));
}

// Zusammenhaengende Bytes als .l/.w/.b - .w/.l nur auf geraden Adressen,
// sonst loest der 68000 bei jedem Bild einen Adressfehler aus.
inline Programm Erzeuge(const std::vector<uint32_t>& adressen) {
    Programm p;
    const std::vector<uint32_t> offs = Offsets(adressen);
    if (offs.empty()) throw Fehler("keine Adressen");
    p.pruefOff = Pruefstelle(offs);
    size_t i = 0;
    while (i < offs.size()) {
        const uint32_t start = offs[i];
        size_t n = 1;
        while (i + n < offs.size() && offs[i + n] == start + n) ++n;
        uint32_t o = start;
        while (n > 0) {
            uint16_t opc;
            int laenge;
            if (o % 2 == 0 && n >= 4)      { opc = 0x23F9; laenge = 4; p.takte += 36; }
            else if (o % 2 == 0 && n >= 2) { opc = 0x33F9; laenge = 2; p.takte += 28; }
            else                           { opc = 0x13F9; laenge = 1; p.takte += 28; }
            p.worte.push_back(opc);                     // move.x (abs).l,(abs).l
            Lang(p.worte, 0xFF0000u | o);
            Lang(p.worte, kZielBasis | o);
            o += (uint32_t)laenge;
            n -= (size_t)laenge;
        }
        i += (o - start);
    }
    p.worte.push_back(0x33FC);                          // move.w #imm,(abs).l
    p.worte.push_back(kPruefwert);
    Lang(p.worte, kZielBasis | p.pruefOff);
    p.takte += 20;
    p.worte.push_back(0x4EF9);                          // jmp (abs).l
    Lang(p.worte, kHook);
    p.takte += 12;
    if ((int)p.worte.size() > kMaxWorte) throw Fehler("Programm zu gross");
    return p;
}

inline std::vector<uint8_t> Bytes(const Programm& p) {
    std::vector<uint8_t> b;
    b.reserve(p.worte.size() * 2);
    for (uint16_t w : p.worte) {
        b.push_back((uint8_t)(w >> 8));
        b.push_back((uint8_t)(w & 0xFF));
    }
    return b;
}

}  // namespace kopie
