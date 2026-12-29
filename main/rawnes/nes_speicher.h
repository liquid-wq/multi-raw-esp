// NES-Adressen im Snoop-Fenster des RAW-NES-Kerns.
//
// $0000-$07FF ist der Arbeitsspeicher, $0800-$1FFF zeigt dieselben 2 KiB noch
// dreimal. Manche Achievement-Sets nennen die gespiegelte Adresse. Gelesen wird
// immer die Grundadresse; SpiegelErgaenzen traegt den Wert unter der genannten
// Adresse nach.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace nes {

constexpr uint32_t kWramOffset = 0x2000;    // Spiegel von $6000-$7FFF
constexpr uint32_t kLuecke = 0xFFFFFFFF;

inline uint32_t Grundadresse(uint32_t adresse) { return adresse <= 0x1FFF ? (adresse & 0x07FF) : adresse; }

// Stelle einer NES-Adresse im Snoop-Fenster.
inline std::optional<uint32_t> SnoopStelle(uint32_t adresse) {
    if (adresse <= 0x1FFF) return Grundadresse(adresse);
    if (adresse >= 0x6000 && adresse <= 0x7FFF) return kWramOffset + (adresse - 0x6000);
    return std::nullopt;
}

// Zusammenhaengendes Stueck des Snoop-Fensters.
struct Stueck {
    uint32_t stelle = 0, laenge = 0;
    std::vector<uint32_t> adressen;   // NES-Grundadresse je Byte, kLuecke = nicht gebraucht
};

inline std::vector<Stueck> Leseplan(const std::vector<uint32_t>& adressen) {
    std::map<uint32_t, uint32_t> nachStelle;   // Snoop-Stelle -> NES-Grundadresse
    for (uint32_t a : adressen)
        if (auto s = SnoopStelle(a)) nachStelle[*s] = Grundadresse(a);
    std::vector<Stueck> plan;
    for (const auto& kv : nachStelle) {
        if (plan.empty() || kv.first > plan.back().stelle + plan.back().laenge + 32) {
            plan.push_back({kv.first, 0, {}});
        }
        Stueck& st = plan.back();
        while (st.stelle + st.laenge < kv.first) {
            st.adressen.push_back(kLuecke);
            ++st.laenge;
        }
        st.adressen.push_back(kv.second);
        ++st.laenge;
    }
    return plan;
}

template <class Ram>
void SpiegelErgaenzen(const std::vector<uint32_t>& adressen, Ram& ram) {
    for (uint32_t a : adressen) {
        const uint32_t g = Grundadresse(a);
        if (g == a) continue;
        if (const auto it = ram.find(g); it != ram.end()) {
            const uint8_t wert = it->second;
            ram[a] = wert;
        }
    }
}

}  // namespace nes