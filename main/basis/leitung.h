// Serielle Leitung ueber den USB-Host-Anschluss.
//
// Alle drei Geraete sprechen ueber dieselbe Art Verbindung: Die Everdrives
// melden sich als CDC-Geraet (Interface 0 Steuerung, Interface 1 Daten), die
// SAROO haengt an einem USB-Seriell-Wandler. Beides oeffnet der
// CDC-ACM-Treiber von Espressif; fuer CH34x, CP210x und FTDI kommen deren
// Herstellertreiber dazu, die Baudrate und Steuerleitungen setzen.
//
// Empfangene Bytes landen in einem Strompuffer. Lesen() holt sie dort ab,
// unabhaengig davon, in welchen Stuecken der USB sie geliefert hat.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "usb/cdc_acm_host.h"

namespace basis {

class Leitung {
public:
    Leitung() = default;
    ~Leitung() { Schliessen(); }
    Leitung(const Leitung&) = delete;
    Leitung& operator=(const Leitung&) = delete;

    // `baud` 0 laesst die Leitungseinstellung unangetastet (Everdrive).
    bool Oeffnen(uint16_t vid, uint16_t pid, uint8_t adresse, uint32_t baud,
                 std::string* fehler);
    void Schliessen();
    bool Offen() const { return hdl_ != nullptr; }
    // DTR/RTS setzen. Das FXPak Pro wertet DTR als "PC hoert zu" und
    // bedient die Leitung erst danach.
    bool SteuerleitungenSetzen(bool dtr, bool rts);
    // Baudrate der offenen Leitung umstellen (8N1).
    bool BaudSetzen(uint32_t baud);
    // CP210x: RTS/CTS-Flusssteuerung einschalten (Herstellerbefehl SET_FLOW,
    // die Komponente von Espressif kennt keine Flusssteuerung). DREAM-RAW.
    // `vorher` (16 Byte, optional) erhaelt die bisherige Einstellung.
    bool Cp210xFlusssteuerung(uint8_t* vorher = nullptr);
    // CP210x: mit Cp210xFlusssteuerung gesicherte Einstellung zurueckschreiben.
    bool Cp210xFlussSetzen(const uint8_t* einstellung);
    // Das Geraet wurde abgezogen. Bleibt gesetzt bis zum naechsten Oeffnen.
    bool Getrennt() const { return getrennt_; }

    // Wartet hoechstens `timeout_ms` auf das erste Byte. Liefert die Anzahl
    // gelesener Bytes, 0 bei Zeitablauf, -1 wenn die Leitung weg ist.
    int Lesen(uint8_t* ziel, size_t max, int timeout_ms);
    // Genau `n` Bytes oder false nach `timeout_ms` insgesamt.
    bool LiesGenau(uint8_t* ziel, size_t n, int timeout_ms);
    bool Schreiben(const uint8_t* daten, size_t n, int timeout_ms = 500);
    // Alles verwerfen, was noch im Empfang steht.
    void Leeren();

    // Bytes, die wegen vollem Strompuffer verloren gingen.
    uint32_t Verloren() const { return verloren_; }

private:
    static bool DatenRueckruf(const uint8_t* data, size_t len, void* arg);
    static void EreignisRueckruf(const cdc_acm_host_dev_event_data_t* e, void* arg);

    // Weitere Empfangsauftraege neben dem des CDC-Treibers.
    static void ZusatzRueckruf(usb_transfer_t* t);
    void ZusatzStarten();
    void ZusatzBeenden();
    static constexpr int kZusatz = 3;
    usb_transfer_t* zusatz_[kZusatz] = {};
    volatile int zusatz_offen_ = 0;       // nur die Treiberaufgabe zaehlt herunter
    volatile bool zusatz_ende_ = false;

    cdc_acm_dev_hdl_t hdl_ = nullptr;
    StreamBufferHandle_t strom_ = nullptr;
    volatile bool getrennt_ = false;
    volatile uint32_t verloren_ = 0;
};

}  // namespace basis
