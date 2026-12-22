// RetroAchievements-Anbindung.
//
// Nutzt die Anfrage- und Antwortfunktionen von rcheevos (rc_api_*). Damit
// entfallen URL-Bau und JSON-Parser vollstaendig, und das Verhalten bleibt
// automatisch mit dem gleich, was RetroAchievements selbst pflegt.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace core {

struct RaAchievement {
    uint32_t id = 0;
    std::string titel;
    std::string beschreibung;
    std::string definition;    // MemAddr, wird an die Laufzeit gegeben
    std::string badge;         // Bildname, https://media.retroachievements.org/Badge/<badge>.png
    int punkte = 0;
    bool freigeschaltet = false;
};

struct RaSpiel {
    uint32_t id = 0;
    std::string titel;
    std::string hash;
    std::vector<RaAchievement> achievements;
    std::string praesenz;      // Rich-Presence-Skript
    // Wie viele RetroAchievements insgesamt geliefert hat, und wie viele davon
    // nicht im Kernsatz stehen. Ohne diese beiden Zahlen sieht ein Spiel ohne
    // Achievements genauso aus wie eines, dessen Satz nur inoffiziell ist.
    int geliefert = 0;
    int inoffiziell = 0;
};

class RaClient {
public:
    // Leeres Passwort: Anmeldung mit dem Schluessel aus TokenSetzen().
    bool Anmelden(const std::string& benutzer, const std::string& passwort,
                  std::string* fehler);
    void Abmelden() { benutzer_.clear(); token_.clear(); }
    // Anmeldung von aussen (gemeinsamer Login in MULTI-RAW): Benutzer und
    // Sitzungsschluessel liegen schon vor.
    void TokenSetzen(const std::string& benutzer, const std::string& token) {
        benutzer_ = benutzer;
        token_ = token;
    }
    bool Angemeldet() const { return !token_.empty(); }
    const std::string& Benutzer() const { return benutzer_; }
    // Fuer die gemeinsame Anmeldung aller Module auf dem Geraet.
    const std::string& Token() const { return token_; }
    // Nach einem gescheiterten Anmelden: Hat der Server geantwortet und
    // abgelehnt (falsche Daten), oder kam keine Antwort (Netz)?
    bool AnmeldungAbgelehnt() const { return abgelehnt_; }

    // MD5 -> Spielkennung. 0 und kein Fehler heisst: RA kennt den Abzug nicht.
    bool SpielAusHash(const std::string& md5, uint32_t* spielkennung,
                      std::string* fehler);

    bool SpielLaden(uint32_t spielkennung, const std::string& hash,
                    RaSpiel* aus, std::string* fehler);

    // Markiert in `spiel` die bereits freigeschalteten Achievements.
    bool SitzungStarten(RaSpiel* spiel, bool hardcore, std::string* fehler);

    bool Freischalten(uint32_t achievement_id, const std::string& hash,
                      bool hardcore, std::string* fehler);

    // rp: Rich-Presence-Text fuer die RA-Seite ("spielt gerade ..."), leer = keiner.
    bool Ping(uint32_t spielkennung, const std::string& hash, bool hardcore,
              const std::string& rp = std::string());

    // Anzahl Freischaltungen laut letzter Sitzungsantwort (fuer das Protokoll).
    int Gemeldet() const { return gemeldet_; }

private:
    int gemeldet_ = 0;
    std::string benutzer_;
    std::string token_;
    bool abgelehnt_ = false;
};

}  // namespace core
