// Text "spielt gerade" aus dem Rich-Presence-Skript des Spiels, ausgewertet mit
// rcheevos.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "praesenz.h"

class RichPresence {
public:
    // Liefert das Byte an einer physischen Adresse, -1 = nicht mitgelesen.
    using Lesen = int (*)(uint32_t phys, void* ud);

    // false = Skript fehlt oder ist nicht lesbar, siehe grund.
    bool laden(const std::string& skript, std::string* grund = nullptr);
    void leeren();
    bool aktiv() const { return p_.geladen(); }
    // Physische Adressen, die das Skript immer liest (ohne Verweisziele).
    const std::set<uint32_t>& adressen() const { return adressen_; }
    // Dazu die Ziele von Verweisen mit wenigen moeglichen Werten.
    const std::set<uint32_t>& mitZielen() const { return mit_zielen_; }

    // Je Bild einmal: Trefferzaehler und vorherige Werte des Skripts.
    void bild(Lesen lesen, void* ud);
    // Text zum letzten Bild. Unbekannter Wert: "?". Haengt die Auswahl des Textes
    // daran, gibt es keinen.
    std::string text(Lesen lesen, void* ud);

private:
    saturn::Praesenz p_;
    std::set<uint32_t> adressen_, mit_zielen_;
};

namespace rpwahl {

// Mehr Takte je Bild, als die Adressen des Skripts kosten duerfen, wenn das
// Kopierprogramm schon ueber seinem Ziel liegt: eine Bildzeile.
constexpr int kMehrTakte = 488;

// Nimmt die Adressen des Skripts in addrs auf, wenn das Kopierprogramm dadurch
// nicht spuerbar laenger wird, nichts verliert und der Ring gleich tief bleibt.
// baue(Adressen) liefert das Programm oder wirft.
template <class Baue>
bool aufnehmen(std::vector<uint32_t>& addrs, const std::set<uint32_t>& skript, int zielTakte, Baue baue) {
    std::set<uint32_t> alle(addrs.begin(), addrs.end());
    alle.insert(skript.begin(), skript.end());
    if (alle.size() == addrs.size()) return true;
    const std::vector<uint32_t> mit(alle.begin(), alle.end());
    try {
        const auto vorher = baue(addrs);
        const auto nachher = baue(mit);
        if (nachher.takte > std::max(zielTakte, vorher.takte + kMehrTakte)) return false;
        if (nachher.tiefe < std::min(vorher.tiefe, 16)) return false;
        if (vorher.zusatz && !nachher.zusatz) return false;
    } catch (const std::exception&) {
        return false;
    }
    addrs = mit;
    return true;
}

} // namespace rpwahl