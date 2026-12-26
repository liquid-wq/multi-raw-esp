// Ab wann Achievements zaehlen.
//
// Kurz nach dem Start stehen im Arbeitsspeicher noch zufaellige Werte. Deshalb
// zaehlt erst, was ab kScharfNachMs nach dem Spielstart passiert; das liegt vor
// dem Kasten zum Spielstart (fruehestens nach 6 s). Wie bei
// rcheevos muss eine Bedingung danach einmal falsch gewesen sein, bevor sie
// ausloesen darf: Was von Anfang an erfuellt ist, gilt nicht als geschafft.
#pragma once

#include <cstdint>

namespace rawnes_esp {

constexpr int64_t kScharfNachMs = 5000;

inline bool Scharf(int64_t spielstart_ms, int64_t jetzt_ms) { return jetzt_ms - spielstart_ms >= kScharfNachMs; }

enum class Ausloesung { Nein, Verwerfen, Ja };

// war_falsch: je Achievement, beim Spielstart und nach einem Reset false.
inline Ausloesung AusloesungPruefen(bool erfuellt, bool& war_falsch) {
    if (!erfuellt) {
        war_falsch = true;
        return Ausloesung::Nein;
    }
    return war_falsch ? Ausloesung::Ja : Ausloesung::Verwerfen;
}

}  // namespace rawnes_esp