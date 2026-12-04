// Verschluesselte Sitzung zwischen Einrichtungswerkzeug und Board.
//
// Verfahren (auf beiden Seiten gleich, PC: Windows CNG, Board: PSA/mbedTLS):
//   1. Das Board erzeugt je Sitzung ein ECDH-Schluesselpaar P-256 und schickt
//      seinen oeffentlichen Schluessel (65 Byte, 04 || X || Y).
//   2. Das Werkzeug erzeugt ebenfalls eines und schickt seinen.
//   3. Beide rechnen das gemeinsame Geheimnis Z (32 Byte, big-endian) und
//      daraus den Sitzungsschluessel K = SHA-256(Z || "MULTI-RAW").
//   4. Jede geheime Nachricht: AES-256-GCM mit K, 12 Byte Nonce, 16 Byte Tag.
//      Die Nonce kommt aus dem Zufallsgenerator und geht mit.
//
// Gegen jemanden, der sich in das USB-Kabel haengt und beide Seiten
// vortaeuscht, schuetzt das nicht; dafuer muesste er zwischen PC und Board
// sitzen. Es schuetzt davor, dass Passwoerter lesbar ueber die Leitung gehen
// und in Mitschnitten oder Protokollen landen.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace basis {

constexpr int kOeffentlichLaenge = 65;
constexpr int kNonceLaenge = 12;
constexpr int kTagLaenge = 16;

// Neues Schluesselpaar fuer eine Sitzung. Verwirft eine laufende Sitzung.
bool KryptoNeu(std::vector<uint8_t>* oeffentlich);

// Oeffentlichen Schluessel der Gegenseite uebernehmen und den
// Sitzungsschluessel ableiten.
bool KryptoSchluessel(const std::vector<uint8_t>& gegenseite);
bool KryptoBereit();

bool KryptoEntschluesseln(const std::vector<uint8_t>& nonce,
                          const std::vector<uint8_t>& geheim,
                          const std::vector<uint8_t>& tag, std::string* klar);
bool KryptoVerschluesseln(const std::string& klar, std::vector<uint8_t>* nonce,
                          std::vector<uint8_t>* geheim, std::vector<uint8_t>* tag);

}  // namespace basis
