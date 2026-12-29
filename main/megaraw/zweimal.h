// Zweimal gleich gelesene Werte.
//
// Fuer Lesewege ohne Pruefsumme: Weichen die Werte vom letzten gueltigen Stand
// ab, zaehlen sie erst, wenn zwei Lesungen nacheinander dasselbe ergeben.
#pragma once
#include <cstdint>
#include <utility>
#include <vector>

constexpr int kLeseVersuche = 5;

// lesen() liefert die ueberwachten Werte. false = kein verlaesslicher Stand.
template <class Lesen>
bool zweimalGleich(Lesen&& lesen, const std::vector<uint8_t>& letzte, std::vector<uint8_t>& aus) {
    aus = lesen();
    if (aus == letzte) return true;
    for (int v = 1; v < kLeseVersuche; ++v) {
        std::vector<uint8_t> b = lesen();
        const bool gleich = b == aus;
        aus = std::move(b);
        if (gleich) return true;
    }
    return false;
}

// Alle Werte 00 oder alle FF: toter Bus oder noch leerer Spiegel.
inline bool unplausibel(const std::vector<uint8_t>& w) {
    if (w.size() < 4) return false;
    for (uint8_t b : w)
        if (b != w[0]) return false;
    return w[0] == 0x00 || w[0] == 0xFF;
}
