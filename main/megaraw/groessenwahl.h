// Welche ROM-Groesse fuer den Hash zaehlt.
//
// Zuerst die Groesse aus dem Header. Die groessere Groesse aus der
// Groessenprobe nur, wenn RA den ersten Hash nicht kennt: Hinter einem Spiel
// koennen Reste eines frueher geladenen Spiels liegen. Zero Wing (Europe)
// meldet 512 KB bei 1 MB und braucht den Ersatzweg.
#pragma once

#include <cstdint>
#include <string>

namespace mdrom {

enum class Kennung { Bekannt, Unbekannt, Netzfehler };

struct Wahl {
    std::string md5;     // leer: Hash nicht rechenbar
    uint32_t size = 0;
    Kennung kennung = Kennung::Unbekannt;
};

// hash(size) -> MD5 als Hex (leer bei Fehler); kennt(md5) -> Kennung.
template <class HashFn, class KenntFn>
Wahl GroesseWaehlen(uint32_t header, uint32_t groesser, HashFn hash, KenntFn kennt) {
    Wahl w;
    w.size = header;
    w.md5 = hash(header);
    if (w.md5.empty()) return w;
    w.kennung = kennt(w.md5);
    if (w.kennung != Kennung::Unbekannt || groesser <= header) return w;
    const std::string g = hash(groesser);
    if (g.empty()) return w;
    const Kennung k = kennt(g);
    if (k == Kennung::Unbekannt) return w;   // beide unbekannt: Header-Hash melden
    w.md5 = g;
    w.size = groesser;
    w.kennung = k;
    return w;
}

}  // namespace mdrom
