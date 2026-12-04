// Einrichtung ueber die serielle Konsole (USB-Kabel am PC).
//
// Gegenstueck: das Einrichtungswerkzeug (pc-einrichtung). Eine Zeile je
// Befehl; Antworten beginnen mit "MR ", damit das Werkzeug sie aus den
// Protokollzeilen des Boards heraussucht. Binaeres als Hex.
//
//   MRHELLO                 -> MR HELLO <build> <fingerabdruck> <oeffentl. Schluessel>
//   MRKEY <oeffentl.>       -> MR KEY OK           (Sitzung steht, siehe krypto.h)
//   MRSTATUS                -> MR STATUS <wlan> <benutzer> <schluessel ja|nein> <verbunden ja|nein>
//   MRSCAN                  -> MR NETZ <rssi> <offen 0|1> <name>  ... MR NETZENDE <anzahl>
//   MRSETUPX <n> <g> <t>    -> MR OK | MR FEHLER <text>   (verschluesselt: wlan\0pw\0user\0rapw)
//   MRAPPW                  -> MR APPW <n> <g> <t>        (Hotspot-Passwort, verschluesselt)
//   MRNEUSTARTS             -> MR NEUSTART <text>  ... MR NEUSTARTENDE <anzahl>  (ungewollte Neustarts)
//   MRRESET                 -> MR OK, Zugangsdaten geloescht, Neustart
//
// Unaufgefordert waehrend des Starts:  MR EREIGNIS <ART> [text]
#pragma once

#include <string>

namespace basis {

// Startet die lesende Aufgabe. Frueh aufrufen, die Einrichtung muss auch
// gehen, solange das WLAN noch nicht steht.
void KonsoleStarten();

// Fortschritt fuer das Einrichtungswerkzeug, z. B. ("WLAN_OK").
void KonsoleMelden(const char* art, const std::string& text = std::string());

}  // namespace basis
