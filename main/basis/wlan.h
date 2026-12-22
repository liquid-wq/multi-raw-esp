// WLAN-Verbindung, eigener Hotspot fuer die Einrichtung, Uhrzeit.
#pragma once

#include <string>
#include <vector>

namespace basis {

// Einmal beim Start: Netzwerkstapel und WLAN-Treiber.
void WlanStarten();

// Mit einem WLAN verbinden und hoechstens `timeout_ms` warten. Nach einem
// spaeteren Abbruch wird im Hintergrund ohne Ende neu verbunden.
bool WlanVerbinden(const std::string& name, const std::string& passwort, int timeout_ms);
bool WlanSteht();

// Hat der Router die Anmeldung seit WlanVerbinden() mehrfach hintereinander
// abgewiesen? Nur dann liegt es am Passwort.
bool WlanAbgewiesen();

// Laeuft der WLAN-Treiber schon? Vorher ist keine Suche moeglich.
bool WlanBereit();

// Eigener Hotspot fuer die Einrichtung, mit WPA2 und `passwort`. Die
// Verbindung zum Heim-WLAN laeuft daneben weiter (AP+STA).
void HotspotStarten(const char* name, const std::string& passwort);

struct Netz {
    std::string name;
    int rssi = 0;        // dBm
    bool offen = false;  // ohne Passwort
};

// Sichtbare Netze, staerkstes zuerst, ohne Doppelte.
// ok = false: der Treiber hat die Suche abgelehnt (nicht: keine Netze).
std::vector<Netz> WlanSuchen(bool* ok = nullptr);

// Uhrzeit per SNTP, Zeitzone Mitteleuropa. Ohne Uhrzeit scheitert TLS an der
// Gueltigkeit der Zertifikate.
void ZeitStellen();

}  // namespace basis
