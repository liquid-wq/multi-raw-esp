// Ein Werkzeug der Familie als Modul auf dem Geraet.
//
// Gleiche Idee wie der Rahmen von MULTI-RAW am PC: app_main kennt die Module
// nur ueber diese Schnittstelle, erkennt sie an der USB-Kennung und startet
// immer genau eines. Jedes Modul arbeitet in eigenen Aufgaben und beendet
// sich selbst, sobald sein Geraet abgezogen wird.
#pragma once

#include <cstdint>
#include <string>

#include "basis/geraete.h"

struct Anmeldung {
    std::string benutzer;
    std::string token;
};

class Modul {
public:
    virtual ~Modul() = default;

    virtual const char* Name() const = 0;          // "RAW-TURN"
    virtual bool PasstZu(uint16_t vid, uint16_t pid) const = 0;

    // Startet die Arbeit mit diesem Geraet und kehrt sofort zurueck.
    virtual bool Starten(const basis::NeuesGeraet& g, const Anmeldung& a) = 0;
    // Laeuft das Modul noch? false, sobald es sich nach dem Abziehen
    // vollstaendig beendet und alles freigegeben hat.
    virtual bool Laeuft() const = 0;
    // Dasselbe Geraet ist nach einem kurzen Abriss wieder da. true: Das Modul
    // macht damit weiter, statt neu gestartet zu werden.
    virtual bool Uebernimmt(const basis::NeuesGeraet&) { return false; }
};

Modul& ModulRawTurn();
Modul& ModulMegaRaw();
Modul& ModulRawNes();
Modul& ModulRawSnes();
Modul& ModulDreamRaw();

// CP210x (10C4:EA60) nutzen sowohl die SAROO als auch das Coder's Cable der
// Dreamcast. WandlerZuordnen hoert mit, bis sich eines der Geraete meldet, und
// liefert das passende Modul; nullptr, wenn der Wandler vorher abgezogen wird.
bool WandlerMehrdeutig(uint16_t vid, uint16_t pid);
Modul* WandlerZuordnen(const basis::NeuesGeraet& g);
