#pragma once
#include <vector>
#include <string>
#include <cstdint>

#include "ed_usb.h"

// ESP32-Portierung von md_romread.h (Original: cpp_fpga\md_romread.h).
// Das Verfahren stammt unveraendert aus dem veroeffentlichten Werkzeug und
// laeuft dort auf echter Hardware fehlerfrei - es wird hier NICHT ersetzt,
// nur uebertragen. `readRom()` (ganzes ROM ueber USB holen) fehlt bewusst,
// das braucht hier niemand.
//
// Zwei Dinge sind gegenueber dem Original angepasst, und beide betreffen
// die Uebertragung, nicht das Verfahren:
//
//  1. Jeder Zugriff auf den 8192-Byte-Puffer laeuft in 1024-Byte-Stuecken.
//     Die PC-Fassung schreibt und liest ueber die serielle Schnittstelle,
//     dort ist die Groesse unkritisch. Ueber USB war ein Transfer dieser
//     Groesse ungetestet - und der Puffer bei 0x8000 enthaelt den
//     Menuecode der Konsole. Bleibt der halb ueberschrieben, springt die
//     CPU beim Menueaufruf hinein: Bildfehler plus ILLEGAL INSTRUCTION.
//  2. Das Original hat einen stillen Kurzschluss: kommt die Sicherung des
//     Puffers unvollstaendig zurueck, wird gar nicht wiederhergestellt und
//     der zerstoerte Inhalt bleibt kommentarlos stehen. Hier wird in dem
//     Fall vorher abgebrochen - dann ist nichts angefasst.
//  3. Die Groessenprobe korrigiert die Header-Groesse nicht mehr selbst.
//     Hinter einem Spiel koennen Reste eines frueher geladenen Spiels liegen.
//     Die groessere Groesse ist Ersatzweg, wenn RA den Hash zur Header-Groesse
//     nicht kennt (groessenwahl.h).
//
// Ebenfalls wichtig, aber ausserhalb dieser Datei geloest: die Erkennung
// laeuft genau EINMAL je Spiel. Ein Fehler in der Spielwechsel-Erkennung
// hatte sie zeitweise alle paar Sekunden angestossen; das PC-Werkzeug
// ruft sie nur auf Anforderung auf.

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
