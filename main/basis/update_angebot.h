// Pruefung eines Update-Angebots, ohne ESP-Abhaengigkeit.
#pragma once

#include <cstdint>
#include <string>

namespace basis {

// Nur aus dem eigenen Release-Bereich, mit vollstaendiger Pruefsumme.
inline bool AngebotGueltig(int build, int laufend, const std::string& url, const std::string& sha256, int64_t groesse,
                           int64_t platz) {
    static const std::string kQuelle = "https://github.com/liquid-wq/multi-raw-esp/releases/download/";
    if (build <= laufend || url.compare(0, kQuelle.size(), kQuelle) != 0) return false;
    if (url.find("..") != std::string::npos || url.find_first_of(" \r\n\\@") != std::string::npos) return false;
    if (sha256.size() != 64 || sha256.find_first_not_of("0123456789abcdef") != std::string::npos) return false;
    return groesse >= 200000 && groesse <= platz;
}

// BOOT-Taste: 1 bis 8 s gehalten und losgelassen. Dauerhaft gedrueckt zaehlt
// nicht, ein angeschlossener PC kann die Leitung festhalten.
class TasteKurz {
public:
    bool Takt(bool gedrueckt, int64_t jetzt_ms) {
        if (gedrueckt) {
            if (seit_ < 0) seit_ = jetzt_ms;
            return false;
        }
        const int64_t dauer = seit_ < 0 ? 0 : jetzt_ms - seit_;
        seit_ = -1;
        return dauer >= 1000 && dauer <= 8000;
    }

private:
    int64_t seit_ = -1;
};

}  // namespace basis
