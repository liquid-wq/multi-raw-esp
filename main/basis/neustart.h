// Grund des letzten Neustarts festhalten.
//
// Beim Start einmal NeustartPruefen() aufrufen. War der letzte Neustart
// ungewollt (Absturz, Watchdog, Spannungseinbruch), steht danach eine kurze
// Beschreibung im Flash: Grund, bei Abstuerzen Aufgabe, Adresse und
// Aufrufkette aus dem Core-Dump. Die letzten Eintraege bleiben erhalten und
// lassen sich ueber die Konsole abfragen (MRNEUSTARTS), auch wenn beim
// Absturz kein PC angeschlossen war.
#pragma once

#include <string>
#include <vector>

namespace basis {

// true, wenn der letzte Neustart ungewollt war.
bool NeustartPruefen();

// Gespeicherte Eintraege, der neueste zuletzt.
std::vector<std::string> NeustartListe();

}  // namespace basis
