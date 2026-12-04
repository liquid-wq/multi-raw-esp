// Was haengt am USB-Host-Anschluss?
//
// Startet die USB-Host-Bibliothek und den CDC-ACM-Treiber. Jedes neu
// angesteckte Geraet wird mit seiner Kennung gemeldet; welches Modul dazu
// passt, entscheidet app_main. Das Abziehen meldet die Leitung des Moduls
// selbst (Leitung::Getrennt), weil nur ein geoeffnetes Geraet ein
// Trennungsereignis bekommt.
#pragma once

#include <cstdint>

namespace basis {

struct NeuesGeraet {
    uint16_t vid = 0;
    uint16_t pid = 0;
    uint8_t adresse = 0;
};

// Einmal beim Start. false, wenn der USB-Host nicht hochkommt.
bool GeraeteStarten();

// Wartet hoechstens `timeout_ms` auf ein neu angestecktes Geraet.
bool NaechstesGeraet(NeuesGeraet* aus, int timeout_ms);

}  // namespace basis
