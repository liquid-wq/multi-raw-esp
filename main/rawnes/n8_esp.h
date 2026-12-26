// EverDrive N8 PRO ueber die gemeinsame USB-Leitung.
// Geschrieben wird nur in das eigene Fenster des RAW-NES-Kerns.
//
// Befehle wortgleich zu RAW-NES am PC : Rahmen 2B D4 <Code> <Code XOR FF>, Zahlen little-endian.
//   10 Status            -> 2 Byte, eines davon A5, das andere der Ergebniscode
//   19 Speicher lesen    (ueber EdUsb)
//   26 Systeminfo        -> 64 Byte; antwortet nur bei eingeschalteter Konsole
//   C9 Datei oeffnen     Modus(1) Laenge(2) Pfad, danach Status
//   CA Datei lesen       Laenge(4) -> 1 Byte Ergebnis (0 ok), dann die Daten
//   CE Datei schliessen  danach Status
//   D0 Dateiinfo         Laenge(2) Pfad -> Ergebnis(1), Groesse(4) Datum(2)
//                        Zeit(2) Attribut(1), Name als Laenge(2)+Text
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "basis/leitung.h"
#include "megaraw/ed_usb.h"

namespace rawnes_esp {

constexpr uint16_t kVid = 0x38DF;
constexpr uint16_t kPid = 0x0017;

class N8 {
public:
    explicit N8(basis::Leitung& l) : leitung_(l), ed_(l, true) {}

    bool Offen() const { return ed_.isOpen(); }
    // true, wenn die Systeminfo kommt (Konsole an).
    bool KonsoleAn();
    std::vector<uint8_t> Lesen(uint32_t adresse, uint32_t laenge) { return ed_.memrd(adresse, laenge); }

    // In Stuecken: die Sendeleitung nimmt hoechstens 512 Byte auf einmal.
    void Schreiben(uint32_t adresse, const std::vector<uint8_t>& daten) {
        for (size_t i = 0; i < daten.size(); i += 256)
            ed_.memwr(adresse + (uint32_t)i, std::vector<uint8_t>(
                daten.begin() + i, daten.begin() + std::min(daten.size(), i + 256)));
    }

    // Groesse einer Datei; -1 bei Fehler oder Ordner.
    long long DateiGroesse(const std::string& pfad);
    // Liest die ersten `laenge` Byte (hoechstens 512); leer bei Fehler.
    std::vector<uint8_t> DateiAnfang(const std::string& pfad, uint32_t laenge);

    // Liest eine iNES-Datei in 512-Byte-Bloecken und bildet dabei den RA-Hash
    // (MD5 ohne die 16 Byte des iNES-Kopfs, wie rawnes::inesMd5). Prueft
    // zugleich, ob die Sprungadressen NMI und Reset des laufenden Spiels
    // (`vec4`) am Ende eines 8-KB-Bereichs des PRG-ROM stehen (Mapper wie AxROM zeigen sie oft nicht im letzten Bereich).
    struct Hash {
        bool gelesen = false;    // Datei vollstaendig gelesen, iNES-Kopf gueltig
        bool passt = false;      // Sprungadressen gefunden
        std::string md5;         // 32 Zeichen, klein
    };
    // cfg: Mapper-Einstellung des EverDrive, fuer Spiele, deren NMI-Adresse
    // noch fehlt (InesPruefer::PasstBeimStart).
    Hash InesHash(const std::string& pfad, uint32_t groesse, const std::array<uint8_t, 4>& vec4,
                  const std::vector<uint8_t>& cfg);

private:
    std::vector<uint8_t> Befehl(uint8_t code) const { return {0x2B, 0xD4, code, (uint8_t)(code ^ 0xFF)}; }
    int Status();   // Ergebniscode, -1 keine Antwort, -2 ungueltig
    bool Senden(const std::vector<uint8_t>& p) { return leitung_.Schreiben(p.data(), p.size(), 1000); }

    basis::Leitung& leitung_;
    EdUsb ed_;
};

}  // namespace rawnes_esp
