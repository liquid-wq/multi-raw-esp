// Rich Presence: der Text zum Spiel fuer das RetroAchievements-Profil.
//
// Welcher Text gilt und wie er aussieht, bestimmt rcheevos. Hier wird geprueft,
// ob alle Werte dafuer beobachtet werden. Verweise (AddAddress) koennen auf
// Stellen zeigen, die vorher nicht feststehen: Ein solcher Wert erscheint als
// "?", und haengt die Auswahl des Textes an ihm, gibt es keinen Text.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "satz_auswertung.h"

struct rc_richpresence_t;
struct rc_modified_memref_t;

namespace saturn {

// Speicherstellen des Skripts. false: kein Skript oder nicht lesbar, siehe grund.
bool PraesenzStellen(const std::string& skript, Speicherstellen* aus, std::string* grund = nullptr);

// Woher die Werte kommen. Adressen wie bei RetroAchievements.
struct Quelle {
    uint32_t (*lesen)(uint32_t adresse, uint32_t bytes, const void* ud);
    bool (*beobachtet)(uint32_t adresse, const void* ud);      // je Byte
    const void* ud;
    uint32_t ende;      // dahinter liegt kein Speicher; ein Emulator liefert dort 0
};
Quelle QuelleAus(const SatzAuswertung& werte);

class Praesenz {
public:
    void vergessen();
    bool laden(const std::string& skript, std::string* grund = nullptr);
    bool geladen() const { return p_ != nullptr; }
    // Nach jedem Bild, damit vorherige Werte und Zaehler stimmen.
    void bild(const Quelle& q);
    void bild(const SatzAuswertung& werte) { bild(QuelleAus(werte)); }
    // false: Der Text laesst sich gerade nicht sicher bestimmen.
    bool text(const Quelle& q, std::string* aus);
    bool text(const SatzAuswertung& werte, std::string* aus) { return text(QuelleAus(werte), aus); }

private:
    struct Verweis {
        const rc_modified_memref_t* m;
        std::vector<uint32_t> ziele;    // alle moeglichen, je Byte
        bool offen;                     // ... stehen nicht vorher fest
    };
    std::vector<std::max_align_t> puffer_;
    rc_richpresence_t* p_ = nullptr;
    std::vector<Verweis> verweise_;
    friend struct Pruefung;
};

}  // namespace saturn
