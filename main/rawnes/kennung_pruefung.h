// Kennung des laufenden Spiels: Sprungadressen NMI, Reset und IRQ als Text
// "d9 c0 b0 ff 00 00". Der Kern haelt jede Adresse fest, sobald die Konsole sie
// das erste Mal liest; bis dahin steht dort 00 00. Ohne ESP-Abhaengigkeit.
#pragma once

#include <cstdint>
#include <string>

namespace rawnes_esp {

// Dasselbe Spiel, bei dem inzwischen nur weitere Sprungadressen bekannt sind?
inline bool KennungErgaenzt(const std::string& alt, const std::string& neu) {
    if (alt.size() != 17 || neu.size() != 17 || alt == neu) return false;
    // Die Reset-Adresse liest die Konsole immer zuerst: sie muss bekannt und gleich sein.
    if (alt.substr(6, 5) == "00 00" || alt.substr(6, 5) != neu.substr(6, 5)) return false;
    for (size_t p : {size_t(0), size_t(12)})
        if (alt.substr(p, 5) != neu.substr(p, 5) && alt.substr(p, 5) != "00 00") return false;
    return true;
}

// Laeuft statt eines Spiels das eigene Programm auf dem EverDrive? Seine
// Sprungadressen sind NMI FE52, Reset FE57, IRQ FE4D. NMI und IRQ stehen auf
// 00 00, solange die Konsole sie nicht gelesen hat (IRQ liest sie dort nie).
inline bool EigenesProgramm(const std::string& kennung) {
    if (kennung.size() != 17 || kennung.substr(6, 5) != "57 fe") return false;
    const std::string nmi = kennung.substr(0, 5), irq = kennung.substr(12, 5);
    return (nmi == "52 fe" || nmi == "00 00") && (irq == "4d fe" || irq == "00 00");
}

// Ist das Spiel nach `anzahl` unplausiblen Abfragen verlassen? Lauter 00 bei
// richtiger Kern-Kennung und ohne EverDrive-Menue ist ein Spiel, das gerade
// startet oder neu gestartet wurde: weiter warten.
inline bool SpielVerlassen(const std::string& grund, int anzahl, int stopp) {
    return anzahl >= stopp && grund != "00";
}

// Die gestartete Datei wird an NMI und Reset erkannt. Direkt nach dem Start ist
// die NMI-Adresse noch 00 00: warten, bis sie da ist, hoechstens 10 s (Spiele
// ohne NMI haben dort dauerhaft 00 00).
class KennungWarten {
public:
    bool Fertig(const std::string& kennung, int64_t jetzt_ms) {
        if (kennung.size() != 17 || kennung.substr(0, 5) != "00 00") {
            kennung_.clear();
            return true;
        }
        if (kennung != kennung_) {
            kennung_ = kennung;
            seit_ = jetzt_ms;
        }
        return jetzt_ms - seit_ >= 10000;
    }
    void Neu() { kennung_.clear(); }

private:
    std::string kennung_;
    int64_t seit_ = 0;
};

}  // namespace rawnes_esp