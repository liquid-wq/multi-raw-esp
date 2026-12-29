#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

// Sucht einzelne falsche Werte: Ein Byte, das lange unveraendert war, weicht
// genau ein Bild lang ab und hat danach wieder den alten Wert.
class Wertepruefung {
public:
    struct Fund {
        size_t platz;       // Platz in der Werteliste
        uint8_t ruhig;      // Wert davor und danach
        uint8_t abweichend; // Wert in dem einen Bild
    };
    static constexpr uint16_t kRuhig = 100;   // Bilder ohne Aenderung

    explicit Wertepruefung(size_t n) : stand_(n), zahl_(n, 0), offen_(n, 0), neu_(n, 0) {}

    // Nach fehlenden Bildern gilt nichts mehr als aufeinanderfolgend.
    void neuBeginnen() {
        beginn_ = true;
    }

    // Liefert die Abweichungen des vorigen Bilds.
    std::vector<Fund> bild(const std::vector<uint8_t>& w) {
        std::vector<Fund> f;
        if (beginn_) {
            for (size_t i = 0; i < stand_.size(); ++i) { stand_[i] = w[i]; zahl_[i] = 0; offen_[i] = 0; }
            beginn_ = false;
            return f;
        }
        for (size_t i = 0; i < stand_.size(); ++i) {
            if (offen_[i]) {
                offen_[i] = 0;
                if (w[i] == stand_[i]) { f.push_back({i, stand_[i], neu_[i]}); continue; }
                stand_[i] = w[i];
                zahl_[i] = 0;
            } else if (w[i] == stand_[i]) {
                if (zahl_[i] < kRuhig) ++zahl_[i];
            } else if (zahl_[i] >= kRuhig) {
                offen_[i] = 1;
                neu_[i] = w[i];
            } else {
                stand_[i] = w[i];
                zahl_[i] = 0;
            }
        }
        return f;
    }

private:
    std::vector<uint8_t> stand_;
    std::vector<uint16_t> zahl_;
    std::vector<uint8_t> offen_, neu_;
    bool beginn_ = true;
};