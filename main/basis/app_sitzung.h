// Verbindung zum Programm "MULTI-RAW" auf dem EverDrive.
#pragma once

#include <cstdint>
#include <string>

#include "basis/geraete.h"
#include "basis/leitung.h"
#include "basis/zugang.h"

namespace basis {

// Wartet bis zu `ms` und hoert dabei, ob sich das Programm meldet.
bool AppHoeren(Leitung& l, int ms);
// Bedient das Programm, bis es beendet oder das EverDrive getrennt wird.
// little_endian: EverDrive N8 PRO; sonst Mega EverDrive.
void AppBedienen(Leitung& l, bool little_endian, uint32_t modul_bit);
// Fuer ein Board ohne Zugang: bedient nur das Programm, sonst nichts. Kehrt
// zurueck, wenn das Geraet weg ist oder das gespeicherte WLAN wieder steht.
void AppEinrichtung(const NeuesGeraet& g, const Zugang& z);

}  // namespace basis
