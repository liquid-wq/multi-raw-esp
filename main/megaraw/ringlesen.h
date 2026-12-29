// Lesen aus dem Bildpuffer des Mappers, gegen einzelne falsch gelesene Werte
// gesichert.
#pragma once
#include <cstdint>
#include <vector>

#include "hook_copy.h"

namespace ringlesen {

constexpr int kVersuche = 6;

// Ein 7- oder 8-Bit-Zaehler, der zwischen zwei Lesungen hoechstens um "vor"
// weiterlaeuft. Erst drei zueinander passende Lesungen gelten. -1 = keine.
// Am Anfang einer Abfrage zaehlt die erste davon (Untergrenze: kein noch
// laufender Abschnitt gilt als fertig), am Ende die letzte (Obergrenze: kein
// ueberschriebener Abschnitt gilt als aktuell). So schadet eine einzelne
// falsche Lesung auch dann nicht, wenn sie zu den anderen passt.
enum class Grenze { Unten, Oben };
template <class Lies>
int zaehler(Lies lies, int modulo, int vor, Grenze grenze) {
    int davor = lies(), erste = davor, passend = 0;
    for (int i = 0; i < 2 * kVersuche; ++i) {
        const int jetzt = lies();
        const bool passt = davor >= 0 && jetzt >= 0 && (jetzt - davor + modulo) % modulo <= vor;
        passend = passt ? passend + 1 : 0;
        if (!passt) erste = jetzt;
        if (passend == 2) return grenze == Grenze::Unten ? erste : jetzt;
        davor = jetzt;
    }
    return -1;
}

// Ein Abschnitt. Er gilt erst, wenn Endmarke und Pruefsumme stimmen und eine
// zweite Lesung dasselbe ergibt. Sonst leer. Nach einer bemerkten Stoerung
// verlangt "vorsicht" fuer die naechsten Abschnitte eine dritte.
constexpr int kVorsicht = 2000;
// Warum ein Abschnitt nicht galt: Zahl der Lesungen je Grund, dazu die erste und letzte.
struct Befund {
    int ohneMarke = 0, falscheSumme = 0, ungleich = 0;
    std::vector<uint8_t> erste, letzte;
};
template <class Lies>
std::vector<uint8_t> abschnitt(Lies lies, const hookcopy::Programm& p, int& vorsicht, Befund* befund = nullptr) {
    std::vector<uint8_t> davor;
    int gleich = 0;
    if (vorsicht > 0) --vorsicht;
    for (int i = 0; i < kVersuche; ++i) {
        std::vector<uint8_t> b = lies();
        const bool stimmt = hookcopy::abschnittStimmt(p, b);
        if (befund) {
            const bool marke = b.size() >= p.groesse &&
                               ((b[p.pruefPos] << 8) | b[p.pruefPos + 1]) == hookcopy::kPruefwert;
            if (!marke) ++befund->ohneMarke;
            else if (!stimmt) ++befund->falscheSumme;
            if (i && b != davor) ++befund->ungleich;
            if (!i) befund->erste = b;
            befund->letzte = b;
        }
        if (!stimmt || (gleich && b != davor)) vorsicht = kVorsicht;
        gleich = !stimmt ? 0 : gleich && b == davor ? gleich + 1 : 1;
        if (gleich >= (vorsicht > 0 ? 3 : 2)) return b;
        davor.swap(b);
    }
    return {};
}

} // namespace ringlesen
