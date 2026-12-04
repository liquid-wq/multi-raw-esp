// Hinweise an die Nutzer im Fernsehbild.
//
// Das Geraet laedt nach der Anmeldung und danach alle 6 Stunden zwei Dateien
// von liquid-wq.github.io/data:
//   multiraw_esp.json            aktuelle Firmware; ist sie neuer als diese,
//                                erscheint "Update available".
//   nachricht_multiraw_esp.json  freie Nachricht:
//     { "id": 1, "en": "Text", "ab_build": 0, "bis_build": 999 }
//     id fuer jede neue Nachricht hochzaehlen (0 oder fehlend = keine),
//     ab_build/bis_build optional, Text hoechstens 140 Zeichen.
// Beides erscheint als Popup kurz nach einem Spielstart, bei den naechsten
// drei Spielstarts, nicht beim Einschalten (der Fernseher ist dann oft aus).
#pragma once

#include <string>

namespace basis {

// Startet Abruf und Anzeige; nach der Anmeldung aufrufen (WLAN steht).
void NachrichtStarten();

// Laufendes Spiel (leer = keins). Kommt aus OsscListe, das jedes Modul beim
// Laden eines Spiels und beim Spielende aufruft.
void NachrichtSpiel(const std::string& spiel);

}  // namespace basis
