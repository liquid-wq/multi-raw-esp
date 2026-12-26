// Auswertung der Achievement- und Leaderboard-Bedingungen mit rcheevos, der
// offiziellen Bibliothek von RetroAchievements.
//
// Der Speicher kommt als RamMap (ein Bild). Fehlt ein Wert, den eine Bedingung
// gerade braucht, wird dieses Bild fuer sie nicht gewertet; fehlende() nennt
// die Adressen. Das betrifft die Ziele von Verweisen (AddAddress), die erst
// zur Laufzeit feststehen; zielAdressen() nennt sie vorab.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

struct rc_trigger_t;
struct rc_lboard_t;

namespace rawsnes {

using RamMap = std::map<uint32_t, uint8_t>;

// Ende des RA-Adressraums SNES: WRAM, Modul-RAM, I-RAM des SA-1. Der Schluessel
// der RamMap ist die RA-Adresse selbst, die Geraeteadressen kennt snes_speicher.h.
constexpr uint32_t kRaEnde = 0x0A0800;

// Alle festen Adressen, die diese Achievements brauchen (ohne Verweisziele).
std::vector<uint32_t> collectAddresses(
    const std::vector<std::pair<std::string, std::string>>& idAndMem);

class AchievementRuntime {
public:
    explicit AchievementRuntime(const std::string& memaddr);
    AchievementRuntime(AchievementRuntime&&) = default;
    AchievementRuntime& operator=(AchievementRuntime&&) = default;

    bool unsupported() const { return trigger_ == nullptr; }

    // Spielneustart: alles von vorn. Eine Bedingung, die schon erfuellt ist,
    // muss danach erst einmal nicht erfuellt sein.
    void reset();
    // Bilder verpasst: Trefferzaehler loeschen und nicht ueber die Luecke
    // hinweg vergleichen.
    void luecke();

    // Je Bild einmal. true = Achievement loest jetzt aus. prev == nullptr:
    // das Bild dient nur als Ausgangswert.
    bool update(const RamMap& ram, const RamMap* prev);
    // Bild uebernehmen, solange noch nicht alle Adressen bestaetigt sind.
    void vorlauf(const RamMap& ram);

    const std::set<uint32_t>& fehlende() const { return fehlend_; }

    // Adressen, auf die Verweise mit den Werten in `ram` gerade zeigen. Aendert
    // nichts am Zustand. Zeigt ein Verweis auf einen weiteren, sind dessen Ziele
    // erst bekannt, wenn `ram` das erste Ziel enthaelt: dann erneut fragen.
    void zielAdressen(const RamMap& ram, std::set<uint32_t>& aus);

    // Fortschritt nur fuer Measured (M:), wie bei RetroAchievements.
    struct ProgressInfo { int current = 0; int target = 0; bool hasProgress = false; };
    ProgressInfo progress() const;

private:
    int auswerten(const RamMap& ram);

    std::vector<std::max_align_t> puffer_;
    rc_trigger_t* trigger_ = nullptr;
    std::set<uint32_t> fest_;      // feste Adressen
    std::set<uint32_t> egal_;      // mitgelesen, aber ohne Einfluss
    bool verweise_ = false;
    std::set<uint32_t> fehlend_;
    bool anfang_ = true;
};

class LeaderboardRuntime {
public:
    LeaderboardRuntime(long long id, std::string title, std::string format,
                       const std::string& startMem, const std::string& cancelMem,
                       const std::string& submitMem, const std::string& valueMem);
    LeaderboardRuntime(LeaderboardRuntime&&) = default;
    LeaderboardRuntime& operator=(LeaderboardRuntime&&) = default;

    long long id() const { return id_; }
    const std::string& title() const { return title_; }
    const std::string& format() const { return format_; }
    bool unsupported() const { return lboard_ == nullptr; }
    const std::set<uint32_t>& adressen() const { return adressen_; }
    const std::set<uint32_t>& fehlende() const { return fehlend_; }
    void reset();
    void luecke() { anfang_ = true; }

    enum class Event { None, Start, Cancel, Submit };
    Event update(const RamMap& ram, const RamMap* prev, double* outValue);
    void vorlauf(const RamMap& ram);

private:
    int auswerten(const RamMap& ram, int32_t* wert);
    void trefferLoeschen();

    long long id_;
    std::string title_;
    std::string format_;
    std::vector<std::max_align_t> puffer_;
    rc_lboard_t* lboard_ = nullptr;
    std::set<uint32_t> adressen_;
    std::set<uint32_t> egal_;
    std::set<uint32_t> fehlend_;
    bool anfang_ = true;
};

} // namespace rawsnes