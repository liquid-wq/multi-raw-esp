#pragma once
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "basis/leitung.h"

// Everdrive-Protokoll ueber die gemeinsame USB-Leitung.
//
// Schnittstelle status, memrd, memwr fuer md_snoop_esp und md_romread_esp.
// Der CDC-Treiber oeffnet das Geraet als serielle Leitung.
//
// Rahmen: 2B D4 <Code> <Code XOR FF>, danach Adresse und Laenge je 4 Byte.
// Mega EverDrive: big-endian. EverDrive N8 PRO: little-endian (RAW-NES
// ed_protocol.h, aus krikzz/edlink DEV_EDN8/DeviceIO.cs).

class EdUsbError : public std::runtime_error {
public:
    explicit EdUsbError(const std::string& what) : std::runtime_error(what) {}
};

class EdUsb {
public:
    explicit EdUsb(basis::Leitung& l, bool little_endian = false)
        : leitung_(l), le_(little_endian) {}

    bool isOpen() const { return leitung_.Offen() && !leitung_.Getrennt(); }

    // Wirft EdUsbError, wenn keine 0x5A/0xA5-Antwort kommt.
    void status();
    std::vector<uint8_t> memrd(uint32_t addr, uint32_t length);
    void memwr(uint32_t addr, const std::vector<uint8_t>& data);

    // Dateizugriff des Mega EverDrive auf seine SD-Karte (nur big-endian),
    // dieselben Befehle wie MEGA-RAW am PC. Rueckgabe 0 = ok, sonst Fehler.
    // Pfad der gestarteten ROM-Datei.
    int romPfad(std::string* aus);
    // Groesse einer Datei; Ordner gelten als Fehler.
    int dateiGroesse(const std::string& pfad, uint32_t* groesse);
    // Liest die ersten `groesse` Byte in Stuecken zu 512 Byte; `teil` bekommt
    // jedes Stueck und kann mit false abbrechen.
    int dateiLesen(const std::string& pfad, uint32_t groesse,
                   bool (*teil)(const uint8_t* daten, size_t n, void* arg), void* arg);

private:
    int statusCode();
    bool senden(const std::vector<uint8_t>& p);
    void kopf(std::vector<uint8_t>& p, uint8_t code, uint32_t addr, uint32_t len) const;
    void zahl(std::vector<uint8_t>& p, uint32_t v) const;

    basis::Leitung& leitung_;
    bool le_;
};
