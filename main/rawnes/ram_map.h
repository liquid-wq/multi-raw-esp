// Speicherwerte eines Bildes, nach Adresse sortiert, in einem Block. Je Sekunde
// entstehen bis zu 60 davon; eine Kopie ist hier eine einzige Anforderung.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace rawnes {

class RamMap {
public:
    using Eintrag = std::pair<uint32_t, uint8_t>;
    using Stelle = std::vector<Eintrag>::const_iterator;

    Stelle begin() const { return d_.begin(); }
    Stelle end() const { return d_.end(); }
    size_t size() const { return d_.size(); }
    bool empty() const { return d_.empty(); }

    Stelle find(uint32_t adresse) const {
        const Stelle i = std::lower_bound(d_.begin(), d_.end(), adresse, Vor);
        return i != d_.end() && i->first == adresse ? i : d_.end();
    }

    // Alle Werte ab dieser Adresse entfernen.
    void entfernenAb(uint32_t adresse) {
        d_.erase(std::lower_bound(d_.begin(), d_.end(), adresse, Vor), d_.end());
    }

    uint8_t& operator[](uint32_t adresse) {
        if (d_.empty() || d_.back().first < adresse) {
            d_.push_back({adresse, 0});
            return d_.back().second;
        }
        auto i = std::lower_bound(d_.begin(), d_.end(), adresse, Vor);
        if (i->first != adresse) i = d_.insert(i, {adresse, 0});
        return i->second;
    }

private:
    static bool Vor(const Eintrag& e, uint32_t adresse) { return e.first < adresse; }
    std::vector<Eintrag> d_;
};

}  // namespace rawnes
