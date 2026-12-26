// Wo Popups erscheinen. Ohne ESP-Abhaengigkeit, am PC pruefbar.
#pragma once

#include <cstdint>

namespace basis {

// Die Zahlen stehen im Flash und in der PC-Einrichtung: nicht aendern.
constexpr int kPopupAutomatisch = 0;   // OSSC am Board: darueber, sonst im Spiel
constexpr int kPopupOssc = 1;
constexpr int kPopupImSpiel = 2;
constexpr int kPopupAus = 3;

inline bool PopupGueltig(int w) { return w >= kPopupAutomatisch && w <= kPopupAus; }
inline bool PopupUeberOssc(int w) { return w == kPopupAutomatisch || w == kPopupOssc; }
inline bool PopupImSpiel(int w, bool ossc_da) {
    return w == kPopupImSpiel || (w == kPopupAutomatisch && !ossc_da);
}


// Alle Konsolen in einer Zahl: 2 Bit je Werkzeug, Stelle = Bitnummer aus
// zugang.h (kModul...). Ohne Eintrag ueberall 0 = automatisch.
inline int PopupAus(uint32_t alle, int bitnr) { return (int)((alle >> (bitnr * 2)) & 3u); }
inline uint32_t PopupMit(uint32_t alle, int bitnr, int wahl) {
    return (alle & ~(3u << (bitnr * 2))) | ((uint32_t)wahl << (bitnr * 2));
}
// Darf etwas ueber das OSSC erscheinen? konsole = Bit des laufenden Werkzeugs.
// Laeuft keins (Start, WLAN, Anmeldung), genuegt eine installierte Konsole,
// die das OSSC nutzt.
inline bool PopupOsscErlaubt(uint32_t alle, uint32_t konsole, uint32_t installiert) {
    const uint32_t maske = konsole ? konsole : installiert;
    for (int i = 0; i < 16; ++i)
        if ((maske & (1u << i)) && PopupUeberOssc(PopupAus(alle, i))) return true;
    return false;
}

}  // namespace basis
