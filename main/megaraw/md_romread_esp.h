#pragma once
#include <vector>
#include <string>
#include <cstdint>

#include "ed_usb.h"

// Hash des laufenden Spiels ueber den Mapper, Verfahren wie MEGA-RAW am PC.
//
//  1. Jeder Zugriff auf den 8192-Byte-Puffer laeuft in 1024-Byte-Stuecken.
//     Der Puffer bei 0x8000 enthaelt den Menuecode der Konsole.
//  2. Kommt die Sicherung des Puffers unvollstaendig zurueck, wird vorher
//     abgebrochen und nichts angefasst.
//  3. Die Groessenprobe aendert die Header-Groesse nicht. Hinter einem Spiel
//     koennen Reste eines frueher geladenen Spiels liegen. Die groessere
//     Groesse ist Ersatzweg, wenn RA den Hash zur Header-Groesse nicht kennt
//     (groessenwahl.h).
//
// Die Erkennung laeuft genau EINMAL je Spiel.

namespace mdrom {

constexpr uint32_t kFcmOffset = 0x7000;
constexpr uint32_t kHshOffset = 0xA000;   // Groesse schreiben, Status lesen
constexpr uint32_t kDigOffset = 0xA010;   // 16 Byte Ergebnis
constexpr uint32_t kBufOffset = 0x8000;   // 8 KB Puffer - haelt den Menuecode
constexpr int kBlockSize = 8192;

struct Stats {
    int blocks = 0;
    int rereadNeeded = 0;
    int giveUp = 0;
    uint32_t rejected = 0;
};

bool startBlock(EdUsb& ed, uint32_t byteAddr, uint32_t base, int retries = 4000);

std::vector<uint8_t> fetchBuffer(EdUsb& ed, uint32_t base);

std::vector<uint8_t> readBlockVerified(EdUsb& ed, uint32_t byteAddr, uint32_t base, Stats& st);

std::vector<uint8_t> readHeaderSafe(EdUsb& ed, uint32_t base);

uint32_t romSizeFromHeader(const std::vector<uint8_t>& headerBlock);

uint32_t romSizeProbe(EdUsb& ed, uint32_t base, uint32_t hdrSize);

// Laesst den Mapper den MD5 rechnen und holt die 16 Byte ab. Fasst den
// Menuepuffer nicht an - nur 0xA000 und 0xA010.
std::vector<uint8_t> romMd5(EdUsb& ed, uint32_t size, uint32_t base);

// MD5 ueber die ersten `size` Byte als Hex-Zeichenkette, leer bei Fehler.
std::string md5Hex(EdUsb& ed, uint32_t size, uint32_t base);

// Kopfblock -> Groesse aus dem Header (`header`) und Groessenprobe. Liegen
// hinter dem Spiel Daten, steht in `groesser` die verdoppelte Groesse
// (sonst 0). Welche zaehlt, entscheidet groessenwahl.h. false: Header nicht lesbar.
bool romGroessen(EdUsb& ed, uint32_t base, uint32_t& header, uint32_t& groesser);

} // namespace mdrom
