// Freischaltungen und Lebenszeichen an RetroAchievements in einer eigenen
// Aufgabe. Eine Anfrage dauert rund 3 s; in dieser Zeit lesen die Module das
// Spiel weiter. Gilt fuer Mega Drive, NES und SNES.
#pragma once

#include <string>

#include "basis/buchungsliste.h"

namespace basis {

// Beim Start eines Moduls aufrufen.
void BuchungAnmelden(const std::string& benutzer, const std::string& token);

// Beide kehren sofort zurueck. Was nicht ankommt, wird wiederholt, auch ueber
// Spielwechsel und Abziehen hinweg.
void Buchen(Buchung b);
void LebenszeichenSenden(Lebenszeichen p);

// Freischaltungen dieses Werkzeugs, die der Server noch nicht angenommen hat.
int BuchungenOffen(uint32_t werkzeug);

}  // namespace basis