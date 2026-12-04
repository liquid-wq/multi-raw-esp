// Einrichtung ueber den eigenen Hotspot.
//
// Das Geraet oeffnet das WLAN "MULTI-RAW". Wer sich verbindet, bekommt die
// Einrichtungsseite: Heim-WLAN waehlen, RetroAchievements-Zugang eingeben.
// Nach dem Speichern startet das Geraet neu und verbindet sich. Scheitert
// das, oeffnet sich die Einrichtung wieder und nennt oben den Grund.
#pragma once

#include "zugang.h"

namespace basis {

// Startet Hotspot, DNS und Webserver und kehrt zurueck. Speichern auf der
// Seite startet das Geraet neu.
void PortalStarten(const Zugang& bisher);

}  // namespace basis
