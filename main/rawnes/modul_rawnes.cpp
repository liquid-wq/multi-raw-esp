// RAW-NES auf dem Geraet: EverDrive N8 PRO am USB-Host-Anschluss.
//
// Ablauf wie MonitorWorker der PC-Fassung (raw-nes-exe worker.cpp, Release
// 3.0.0): laeuft ein Spiel mit dem RAW-NES-Kern (Build-Kennung im
// Snoop-Fenster), die vom EverDrive gestartete Datei (EDN8/sysdata/
// registry.bin) von der SD-Karte lesen, gegen die Sprungadressen des
// laufenden Spiels pruefen und ihren RA-Hash bilden; Set holen; die
// gebrauchten Adressen aus dem Snoop-Fenster lesen und auswerten.
// Ausgewertet wird jedes Bild genau einmal aus dem Bildpuffer des Kerns; fehlt
// eins, gilt danach der unguenstigste Fall (luecke.h). Aeltere Kerne: laufende Abfrage.
// Schutz gegen Fehlbuchungen wie am PC: jeder Wert wird doppelt gelesen
// (ring_leser.h), eine Abfrage zaehlt nicht, wenn die Build-Kennung nicht
// stimmt, und ausgewertet wird erst nach drei weiteren plausiblen.
// Rahmen, Anmeldung, Sitzung, Nachbuchen und Rich Presence wie RAW-SNES auf
// dem Geraet (modul_rawsnes.cpp).
//
// Auf dem Geraet nur Softcore, wie MEGA-RAW und RAW-SNES.

#include "modul.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "basis/app_sitzung.h"
#include "basis/buchung.h"
#include "basis/led_rgb.h"
#include "basis/ossc.h"
#include "basis/popup_wahl.h"
#include "basis/zugang.h"
#include "basis/leitung.h"
#include "core/ra.h"
#include "rc_runtime.h"
#include "ra_cache.h"
#include "ra_client.h"
#include "ra_network_esp.h"
#include "rawnes/n8_esp.h"
#include "rawnes/menue_pruefung.h"
#include "rawnes/kennung_pruefung.h"
#include "rawnes/einblendung.h"
#include "rawnes/fassung.h"
#include "rawnes/nes_speicher.h"
#include "rawnes/scharf.h"
#include "rawnes/ConditionEngine.h"
#include "rawnes/ring_leser.h"
#include "rawnes/bildfolge.h"
#include "rawnes/ring_form.h"
#include "rawnes/setauswahl.h"
#include "rawnes/speicherstand.h"
#include "rawnes/wram_bank.h"

namespace {

const char* TAG = "RAW-NES";

// Snoop-Fenster des RAW-NES-Kerns (rawnes_snoop.sv, raw-nes-exe rawnes_addr.h)
constexpr uint32_t kSnoopBase = 0x1808000;
constexpr uint32_t kSnoopBaseAlt = 0x1804000;
constexpr uint32_t kVecOffset = 0x0800;     // $FFF8-$FFFF
constexpr uint32_t kBuildOffset = 0x0810;   // Build-Kennung, dann Reset-Zaehler
constexpr uint32_t kWramMarken = 0x4000;    // je Byte von $6000-$7FFF: Bit 0 = beschrieben
constexpr int kBuildErwartet = 12;          // 11 = aeltere Kerne ohne Bildpuffer
constexpr int kBuildAlt = 11;
const char* kRegistry = "EDN8/sysdata/registry.bin";

constexpr int kAuswerteVerzoegerung = 3;    // wie raw-nes-exe core/Plausibel.h
constexpr int kUnplausibelStopp = 20;       // ca. 1 s bei 50 ms je Abfrage
constexpr int64_t kInfoAbstandMs = 2000;
constexpr int kWarmMinAktiv = 3;
constexpr int64_t kWarmMs = 5000;

int64_t JetztMs() { return esp_timer_get_time() / 1000; }

using nes::Leseplan;
using nes::SnoopStelle;
using nes::Stueck;

// Wie raw-nes-exe core/Plausibel.cpp unplausibelGrund.
std::string UnplausibelGrund(int buildGelesen, int buildErwartet, const rawnes::RamMap& ram) {
    if (buildGelesen < 0) return "build ?";
    if (buildErwartet >= 0 && buildGelesen != buildErwartet) {
        char t[16];
        std::snprintf(t, sizeof(t), "build %02x", (unsigned)buildGelesen & 0xFF);
        return t;
    }
    if (ram.size() >= 4) {
        bool alleFF = true, alle00 = true;
        for (const auto& kv : ram) {
            if (kv.second != 0xFF) alleFF = false;
            if (kv.second != 0x00) alle00 = false;
        }
        if (alleFF) return "FF";
        if (alle00) return "00";
    }
    return std::string();
}

struct Ach {
    long long id = 0;
    std::string titel;
    std::string beschreibung;
    int punkte = 0;
    std::unique_ptr<rawnes::AchievementRuntime> rt;
    std::set<uint32_t> noetig;
    bool lesbar = true;     // alle Adressen im Snoop-Fenster
    bool erledigt = false;
    bool wartet = false;    // braucht Stellen im Modulspeicher, die noch unbekannt sind
};

struct Spiel {
    long long gid = 0;
    std::string name;
    std::string md5;
    std::string rp_skript;
    std::vector<Ach> achs;
};

enum class Erkannt { Ja, Nein, SpaeterNochmal };

std::string KurzGrund(const std::string& f) {
    const size_t p = f.find("ESP_ERR_");
    return (p != std::string::npos ? f.substr(p + 8) : f).substr(0, 28);
}

std::string Hex(const uint8_t* b, size_t n) {
    std::string s;
    char t[4];
    for (size_t i = 0; i < n; ++i) {
        std::snprintf(t, sizeof(t), i ? " %02x" : "%02x", b[i]);
        s += t;
    }
    return s;
}

// Achievement-Set aus der Patch-Antwort (wie RAW-SNES auf dem Geraet).
Spiel AusPatch(long long gid, const Json& patch) {
    Spiel s;
    s.gid = gid;
    if (const Json* t = patch.find("Title"); t && t->type() == Json::Type::String) s.name = t->as_string();
    if (const Json* r = patch.find("RichPresencePatch"); r && r->type() == Json::Type::String)
        s.rp_skript = r->as_string();
    const Json* achs = patch.find("Achievements");
    if (!achs || achs->type() != Json::Type::Array) return s;
    for (const Json& a : achs->items()) {
        const Json* flags = a.find("Flags");
        const Json* id = a.find("ID");
        if (!id || id->type() != Json::Type::Int) continue;
        if (!flags || flags->type() != Json::Type::Int || flags->as_int() != 3) continue;
        if (id->as_int() >= 101000000) continue;
        auto str = [&](const char* k) {
            const Json* v = a.find(k);
            return (v && v->type() == Json::Type::String) ? v->as_string() : std::string();
        };
        Ach x;
        x.id = id->as_int();
        x.titel = str("Title");
        x.beschreibung = str("Description");
        if (const Json* p = a.find("Points"); p && p->type() == Json::Type::Int) x.punkte = (int)p->as_int();
        const std::string mem = str("MemAddr");
        x.rt = std::make_unique<rawnes::AchievementRuntime>(mem);
        for (uint32_t adr : rawnes::collectAddresses({{std::to_string(x.id), mem}})) {
            x.noetig.insert(adr);
            if (!SnoopStelle(adr)) x.lesbar = false;
        }
        s.achs.push_back(std::move(x));
    }
    return s;
}

class RawNes : public Modul {
public:
    const char* Name() const override { return "RAW-NES"; }

    bool PasstZu(uint16_t vid, uint16_t pid) const override {
        return vid == rawnes_esp::kVid && pid == rawnes_esp::kPid;
    }

    bool Starten(const basis::NeuesGeraet& g, const Anmeldung& a) override {
        if (laeuft_) return false;
        geraet_ = g;
        anmeldung_ = a;
        laeuft_ = true;
        basis::BuchungAnmelden(a.benutzer, a.token);
        // Wie RAW-SNES: TLS und Ausnahmen brauchen Platz.
        if (xTaskCreatePinnedToCore(&RawNes::Aufgabe, "rawnes", 32768, this, 5, nullptr, 1) != pdPASS) {
            laeuft_ = false;
            return false;
        }
        return true;
    }

    bool Laeuft() const override { return laeuft_; }

private:
    static void Aufgabe(void* arg) {
        static_cast<RawNes*>(arg)->Schleife();
        vTaskDelete(nullptr);
    }

    bool Weg() const { return leitung_.Getrennt(); }

    // EverDrive-Menue statt Spiel? false auch, wenn nicht lesbar.
    static bool ImMenue(rawnes_esp::N8& n8) {
        try {
            return rawnes_esp::EverDriveMenue(n8.Lesen(rawnes_esp::kCfgBase, 8));
        } catch (const std::exception&) {
            return false;
        }
    }

    // Laeuft ein Spiel mit dem RAW-NES-Kern? Liefert die Lage des
    // Snoop-Fensters und die Build-Kennung (wie connectToDevice am PC).
    // Im EverDrive-Menue blockiert der Bus, das Lesen schlaegt dann fehl.
    bool SpielMitKern(rawnes_esp::N8& n8, uint32_t* fenster, int* build) {
        for (uint32_t kandidat : {kSnoopBase, kSnoopBaseAlt}) {
            try {
                const std::vector<uint8_t> b = n8.Lesen(kandidat + kBuildOffset, 1);
                if (!b.empty() && (b[0] == kBuildErwartet || b[0] == kBuildAlt)) {
                    if (ImMenue(n8)) return false;   // Kern geladen, aber Menue (Exit Game)
                    *fenster = kandidat;
                    *build = b[0];
                    return true;
                }
            } catch (const std::exception&) {
            }
        }
        return false;
    }

    void Schleife() {
        std::string fehler;
        if (!leitung_.Oeffnen(geraet_.vid, geraet_.pid, geraet_.adresse, 0, &fehler)) {
            ESP_LOGE(TAG, "EverDrive N8 PRO nicht nutzbar: %s", fehler.c_str());
            basis::OsscMeldung("EverDrive N8 PRO not usable", fehler.substr(0, 28));
            led::zeige(led::Zustand::Fehler);
            laeuft_ = false;
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
        rawnes_esp::N8 n8(leitung_);
        ESP_LOGI(TAG, "EverDrive N8 PRO verbunden.");
        // Beim Einschalten der Konsole meldet sich das EverDrive zweimal kurz
        // hintereinander an: erst melden, wenn die Verbindung steht.
        const int64_t melden_ab = JetztMs() + 1500;
        led::zeige(led::Zustand::WartetAufSpiel);

        // Bleibt ueber das Aus- und Einschalten der Konsole erhalten; begrenzt
        // auf wenige Sets (Speicher) und 12 Stunden (neue Achievements).
        if (!cache_ || cache_sets_ >= 4 || JetztMs() - cache_seit_ > 12LL * 3600 * 1000) {
            cache_ = std::make_unique<RaCache>("/spiffs/ra_cache_nes.json");
            cache_sets_ = 0;
            cache_seit_ = JetztMs();
        }
        RaClient client(*cache_, make_esp_request_fn(true));
        std::string gesperrt;   // Spiel ohne Set oder ohne lesbare Datei: erst nach einem Wechsel erneut
        bool warten_gemeldet = false;
        rawnes_esp::KennungWarten kennung_warten;

        while (!Weg()) {
            try {
                uint32_t fenster = 0;
                int build = -1;
                std::string schluessel;
                if (SpielMitKern(n8, &fenster, &build)) {
                    const std::vector<uint8_t> v = n8.Lesen(fenster + kVecOffset, 8);
                    bool alleFF = true, alle00 = true;
                    for (int i = 2; i < 8; ++i) {
                        if (v[i] != 0xFF) alleFF = false;
                        if (v[i] != 0x00) alle00 = false;
                    }
                    if (!alleFF && !alle00) schluessel = Hex(v.data() + 2, 6);
                    if (rawnes_esp::EigenesProgramm(schluessel)) schluessel.clear();   // Programm MULTI-RAW, kein Spiel
                }
                if (schluessel.empty() || schluessel == gesperrt) {
                    if (schluessel.empty()) {
                        gesperrt.clear();
                        kennung_warten.Neu();
                        if (!warten_gemeldet && JetztMs() >= melden_ab) {   // auch zurueck im Menue
                            warten_gemeldet = true;
                            basis::OsscListe("", {});
                            basis::OsscMeldung("EverDrive N8 PRO connected", "Waiting for a game", true);
                        }
                    }
                    led::zeige(led::Zustand::WartetAufSpiel);
                    if (basis::AppHoeren(leitung_, 1000)) basis::AppBedienen(leitung_, true, basis::kModulRawNes);
                    continue;
                }
                if (!kennung_warten.Fertig(schluessel, JetztMs())) {
                    vTaskDelay(pdMS_TO_TICKS(200));
                    continue;
                }
                warten_gemeldet = false;
                spiel_seit_ = JetztMs();
                ESP_LOGI(TAG, "Spiel mit RAW-NES-Kern (Build %d, Fenster 0x%07lx), Sprungadressen [%s].", build,
                         (unsigned long)fenster, schluessel.c_str());
                Spiel s;
                const Erkannt e = Erkennen(n8, client, fenster, schluessel, &s);
                if (e == Erkannt::Nein) {
                    gesperrt = schluessel;
                    led::zeige(led::Zustand::WartetAufSpiel);
                    continue;
                }
                if (e == Erkannt::SpaeterNochmal) {
                    vTaskDelay(pdMS_TO_TICKS(5000));
                    continue;
                }
                Ueberwachen(n8, s, fenster, build, schluessel);
                RpAbbauen();
                basis::OsscListe("", {});
                ESP_LOGI(TAG, "Ueberwachung beendet.");
                led::zeige(led::Zustand::WartetAufSpiel);
            } catch (const std::exception& e) {
                if (Weg()) break;
                ESP_LOGE(TAG, "Fehler im Ablauf: %s", e.what());
                vTaskDelay(pdMS_TO_TICKS(2000));
            }
        }
        ESP_LOGI(TAG, "EverDrive N8 PRO getrennt, Modul endet.");
        RpAbbauen();
        basis::OsscListe("", {});
        leitung_.Schliessen();
        laeuft_ = false;
    }

    // Gestartete Datei vom EverDrive: Pfad aus registry.bin, Datei lesen,
    // Sprungadressen pruefen, RA-Hash (wie worker.cpp:347-393 am PC).
    std::string DateiHash(rawnes_esp::N8& n8, uint32_t fenster, const std::string& schluessel) {
        const std::vector<uint8_t> reg = n8.DateiAnfang(kRegistry, 256);
        std::string pfad;
        for (uint8_t c : reg) {
            if (c == 0) break;
            pfad.push_back((char)c);
        }
        if (pfad.size() < 2 || pfad[0] != '/') {
            ESP_LOGW(TAG, "Gestartetes ROM vom EverDrive nicht lesbar.");
            return {};
        }
        ESP_LOGI(TAG, "Gestartet laut EverDrive: %s", pfad.c_str());
        const std::string merk = pfad + "|" + schluessel;
        if (auto it = hashes_.find(merk); it != hashes_.end()) return it->second;
        const long long groesse = n8.DateiGroesse(pfad);
        if (groesse < 16 + 8192 || groesse > 8 * 1024 * 1024) {
            ESP_LOGW(TAG, "Gestartete Datei nicht lesbar (Groesse %lld).", groesse);
            return {};
        }
        const std::vector<uint8_t> v = n8.Lesen(fenster + kVecOffset, 8);
        const std::array<uint8_t, 4> vec4 = {v[2], v[3], v[4], v[5]};   // NMI und Reset
        const std::vector<uint8_t> cfg = n8.Lesen(rawnes_esp::kCfgBase, 8);
        const int64_t t0 = JetztMs();
        const rawnes_esp::N8::Hash h = n8.InesHash(pfad, (uint32_t)groesse, vec4, cfg);
        if (!h.gelesen) {
            ESP_LOGW(TAG, "Gestartete Datei nicht lesbar.");
            return {};
        }
        if (!h.passt) {
            ESP_LOGW(TAG, "Die gestartete Datei passt nicht zum laufenden Spiel.");
            return {};
        }
        ESP_LOGI(TAG, "Hash %s (%lld KiB in %lld ms)", h.md5.c_str(), groesse / 1024, JetztMs() - t0);
        hashes_[merk] = h.md5;
        return h.md5;
    }

    Erkannt Erkennen(rawnes_esp::N8& n8, RaClient& client, uint32_t fenster, const std::string& schluessel,
                     Spiel* aus) {
        RpAbbauen();
        einblendung_.Leeren();
        const std::string md5 = DateiHash(n8, fenster, schluessel);
        if (md5.empty()) {
            // Ohne die Datei gibt es auf dem Geraet keinen anderen Weg zum Spiel
            // (am PC: die ROM-Sammlung). Z. B. Start ueber USB statt von der Karte.
            Status("Game file not readable", "Start the game from the SD card");
            return Erkannt::Nein;
        }
        std::optional<long long> gid;
        try {
            gid = client.ra_gameid(md5, true);
        } catch (const std::exception& e) {
            ESP_LOGW(TAG, "GameID-Abfrage fehlgeschlagen: %s", e.what());
            Status("No connection to RA", KurzGrund(e.what()));
            return Erkannt::SpaeterNochmal;
        }
        if (!gid) {
            ESP_LOGW(TAG, "RetroAchievements kennt diese ROM nicht.");
            Status("Game not on RetroAchievements", "ROM " + md5.substr(0, 16));
            return Erkannt::Nein;
        }
        std::optional<Json> patch;
        for (int v = 1; v <= 3 && !patch; ++v) {
            try {
                patch = client.ra_patch(*gid, anmeldung_.benutzer, anmeldung_.token);
            } catch (const std::exception& e) {
                ESP_LOGW(TAG, "Set holen fehlgeschlagen (Versuch %d von 3): %s", v, e.what());
            }
            if (!patch) vTaskDelay(pdMS_TO_TICKS(3000));
        }
        if (!patch) {
            Status("Achievement set not loaded", "Retrying");
            return Erkannt::SpaeterNochmal;
        }
        if (*gid != cache_letztes_) { cache_letztes_ = *gid; ++cache_sets_; }
        Spiel s = AusPatch(*gid, *patch);
        patch.reset();
        s.md5 = md5;
        if (s.achs.empty()) {
            ESP_LOGW(TAG, "Kein Achievement-Set zu GameID %lld.", *gid);
            if (rawnes_esp::FassungNichtUnterstuetzt(&s.name)) {
                ESP_LOGW(TAG, "RetroAchievements unterstuetzt diese Fassung des Spiels nicht.");
                Status(s.name.empty() ? "This game" : s.name.substr(0, 28), "ROM version not supported",
                       s.name.empty() ? "MULTI-RAW" : s.name, "ROM version not supported");
                return Erkannt::Nein;
            }
            Status(s.name.empty() ? "Game has no achievements" : s.name.substr(0, 28), "No achievements yet",
                   s.name, "MULTI-RAW: no achievements yet");
            return Erkannt::Nein;
        }
        int nichtLesbar = 0;
        for (const Ach& a : s.achs) if (a.rt->unsupported() || !a.lesbar) ++nichtLesbar;
        ESP_LOGI(TAG, ">>> SPIEL: %s (GameID %lld), %d Achievements, %d nicht auswertbar <<<", s.name.c_str(),
                 *gid, (int)s.achs.size(), nichtLesbar);

        sitzung_.TokenSetzen(anmeldung_.benutzer, anmeldung_.token);
        sitzung_offen_ = true;
        sitzung_seit_ = sitzung_versuch_ = JetztMs();
        sitzung_hinweis_ = false;
        for (int v = 1; v <= 3 && sitzung_offen_; ++v)
            if (!SitzungVersuchen(s) && v < 3) vTaskDelay(pdMS_TO_TICKS(3000));
        if (sitzung_offen_) {
            try {
                const std::set<long long> owned = client.ra_unlocks(*gid, anmeldung_.benutzer, anmeldung_.token, false);
                for (Ach& a : s.achs) if (owned.count(a.id)) a.erledigt = true;
            } catch (const std::exception& e) {
                ESP_LOGW(TAG, "Freischaltstand nicht abrufbar (%s).", e.what());
            }
            SpielMelden(s);
        }
        RpAufbauen(s);
        *aus = std::move(s);
        return Erkannt::Ja;
    }

    // Statusmeldung zu einem Spiel, das nicht ueberwacht wird.
    void Status(const std::string& oben, const std::string& unten, const std::string& bild_oben = {},
                const std::string& bild_unten = {}) {
        basis::OsscMeldung(oben, unten);
        einblendung_.Status(bild_oben.empty() ? oben : bild_oben, bild_unten.empty() ? unten : bild_unten);
    }

    void SpielMelden(const Spiel& s) {
        int n = 0;
        for (const Ach& a : s.achs) n += a.erledigt ? 1 : 0;
        ESP_LOGI(TAG, "%d davon sind schon freigeschaltet.", n);
        basis::OsscMeldung(s.name, std::to_string(s.achs.size()) + " achievements, " + std::to_string(n) + " unlocked");
        // nur der neueste Stand
        const std::string stand = std::to_string(n) + "/" + std::to_string(s.achs.size()) + " unlocked";
        einblendung_.Spielstart(s.name, stand);
        ListeMelden(s);
    }

    bool SitzungVersuchen(Spiel& s) {
        core::RaSpiel rs;
        rs.id = (uint32_t)s.gid;
        rs.hash = s.md5;
        for (const Ach& a : s.achs) {
            core::RaAchievement e;
            e.id = (uint32_t)a.id;
            rs.achievements.push_back(e);
        }
        std::string f;
        sitzung_versuch_ = JetztMs();
        if (!sitzung_.SitzungStarten(&rs, false, &f)) {
            ESP_LOGW(TAG, "Sitzung nicht gestartet: %s", f.c_str());
            return false;
        }
        for (size_t i = 0; i < rs.achievements.size() && i < s.achs.size(); ++i)
            if (rs.achievements[i].freigeschaltet) s.achs[i].erledigt = true;
        sitzung_offen_ = false;
        ESP_LOGI(TAG, "Sitzung gestartet.");
        SpielMelden(s);
        return true;
    }

    static void ListeMelden(const Spiel& s) {
        std::vector<basis::OsscEintrag> l;
        l.reserve(s.achs.size());
        for (const Ach& a : s.achs) l.push_back({a.titel, a.punkte, a.erledigt, a.beschreibung});
        basis::OsscListe(s.name, l);
    }

    // ---- Rich Presence (wie RAW-SNES auf dem Geraet) ------------------------
    static uint32_t RC_CCONV AdresseSammeln(uint32_t adresse, uint32_t anzahl, void* ud) {
        auto* menge = static_cast<std::set<uint32_t>*>(ud);
        for (uint32_t i = 0; i < anzahl; ++i) menge->insert(adresse + i);
        return 0;
    }
    static uint32_t RC_CCONV RpLesen(uint32_t adresse, uint32_t anzahl, void* ud) {
        const rawnes::RamMap* ram = static_cast<const rawnes::RamMap*>(ud);
        uint32_t w = 0;
        for (uint32_t i = 0; i < anzahl && i < 4; ++i) {
            const auto it = ram->find(adresse + i);
            if (it != ram->end()) w |= (uint32_t)it->second << (8 * i);
        }
        return w;
    }
    static void RC_CCONV RpEreignis(const rc_runtime_event_t*) {}

    void RpAufbauen(const Spiel& s) {
        RpAbbauen();
        rp_adressen_.clear();
        if (s.rp_skript.empty()) return;
        rp_ = new rc_runtime_t();
        rc_runtime_init(rp_);
        if (rc_runtime_activate_richpresence(rp_, s.rp_skript.c_str(), nullptr, 0) != RC_OK) {
            ESP_LOGW(TAG, "Rich Presence nicht auswertbar.");
            RpAbbauen();
            return;
        }
        std::set<uint32_t> menge;
        rc_runtime_do_frame(rp_, RpEreignis, AdresseSammeln, &menge, nullptr);
        rc_runtime_reset(rp_);
        for (uint32_t a : menge)
            if (SnoopStelle(a)) rp_adressen_.push_back(a);
        ESP_LOGI(TAG, "Rich Presence: %d Adressen.", (int)rp_adressen_.size());
    }

    void RpAbbauen() {
        if (!rp_) return;
        rc_runtime_destroy(rp_);
        delete rp_;
        rp_ = nullptr;
    }

    std::string RpText(const rawnes::RamMap& ram) {
        if (!rp_) return {};
        char t[256] = {};
        rc_runtime_get_richpresence(rp_, t, sizeof(t), RpLesen, const_cast<rawnes::RamMap*>(&ram), nullptr);
        return t;
    }

    void Buchen(const Spiel& s, const Ach& a) {
        basis::Buchung b;
        b.werkzeug = basis::kModulRawNes;
        b.tag = TAG;
        b.id = (uint32_t)a.id;
        b.hash = s.md5;
        b.titel = a.titel;
        b.punkte = a.punkte;
        basis::Buchen(std::move(b));
    }

    // Bildpuffer des Kerns: Er kopiert bei jedem Bild die Werte dieser Adressen
    // in einen Ring (ring_form.h).
    struct Ring {
        bool an = false;
        rawnes::RingForm form;
        std::vector<uint32_t> adressen;   // Grundadressen in Listenreihenfolge
        size_t vorher = 0;                // Laenge vor der letzten Erweiterung
        uint8_t gen = 0;                  // naechstes auszuwertendes Bild
        int64_t abfrage = 0, bild = 0;    // letzte gueltige Abfrage, letztes neue Bild
        long bilder = 0, luecken = 0, gestoert = 0;
        rawnes::Bildfolge folge;          // fehlende Bilder und Bilder ohne NMI
    };

    static constexpr int kRingVersuche = 5;

    bool RingEinrichten(rawnes_esp::N8& n8, uint32_t fenster, int stand, const std::vector<uint32_t>& alle, Ring* r) {
        r->an = false;
        std::set<uint32_t> menge;
        for (uint32_t a : alle) menge.insert(nes::Grundadresse(a));
        r->adressen.assign(menge.begin(), menge.end());
        r->vorher = 0;
        if (r->adressen.empty() || r->adressen.size() > rawnes::ringPlatz(stand)) return false;
        r->form = rawnes::ringForm(stand, r->adressen.size());
        try {
            const int g = rawnes::ringStarten(
                [&](uint32_t stelle, uint32_t laenge) { return n8.Lesen(fenster + stelle, laenge); },
                [&](uint32_t stelle, const std::vector<uint8_t>& d) { n8.Schreiben(fenster + stelle, d); },
                [](int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }, r->form, r->adressen);
            if (g < 0) throw std::runtime_error("kam nicht richtig an");
            r->gen = (uint8_t)g;
            r->abfrage = r->bild = JetztMs();
            r->folge.ohneBezug();
            r->folge.mitZeit(r->form.zeit);
            r->an = true;
            ESP_LOGI(TAG, "Bildgenaue Auswertung: %d Adressen%s.", (int)r->adressen.size(), r->form.gross ? ", grosser Bildpuffer" : "");
            return true;
        } catch (const std::exception& e) {
            ESP_LOGW(TAG, "Bildpuffer: %s -- wird wiederholt.", e.what());
            return false;
        }
    }

    // Passen nicht alle Adressen in den Bildpuffer: so viele offene Achievements
    // wie moeglich. true = einige bleiben unbeachtet.
    static bool SetAuswaehlen(Spiel& s, size_t platz) {
        std::set<uint32_t> alle;
        std::vector<std::vector<uint32_t>> je;
        std::vector<Ach*> offen;
        for (Ach& a : s.achs) {
            if (!a.lesbar) continue;
            std::set<uint32_t> g;
            for (uint32_t x : a.noetig) g.insert(nes::Grundadresse(x));
            alle.insert(g.begin(), g.end());
            if (a.erledigt || a.rt->unsupported()) continue;
            je.emplace_back(g.begin(), g.end());
            offen.push_back(&a);
        }
        if (alle.size() <= platz) return false;
        // Etwas Platz bleibt fuer Verweisziele, die erst im Spiel feststehen.
        const auto wahl = setauswahl::waehle(je, [&](const std::vector<uint32_t>& a) { return a.size() + 16 <= platz; });
        for (Ach& a : s.achs) a.lesbar = false;
        for (size_t i : wahl) offen[i]->lesbar = true;
        ESP_LOGW(TAG, "Sehr grosses Set: %d von %d offenen Achievements werden ueberwacht.", (int)wahl.size(), (int)offen.size());
        return wahl.size() < offen.size();
    }

    // Kehrt zurueck, wenn das Spiel verlassen, gewechselt oder neu geladen wurde.
    void Ueberwachen(rawnes_esp::N8& n8, Spiel& s, uint32_t fenster, int buildErwartet, std::string schluessel) {
        auto lesen = [&](uint32_t stelle, uint32_t laenge) { return n8.Lesen(fenster + stelle, laenge); };
        const bool ringKern = buildErwartet >= kBuildErwartet && fenster == kSnoopBase;
        int stand = 0;
        if (ringKern) {
            try {
                stand = rawnes::kernStandLesen(lesen);
            } catch (const std::exception&) {
            }
        }
        const size_t platz = rawnes::ringPlatz(stand);
        const bool gekuerzt = SetAuswaehlen(s, platz);
        std::vector<uint32_t> alle;
        for (const Ach& a : s.achs)
            if (a.lesbar) alle.insert(alle.end(), a.noetig.begin(), a.noetig.end());
        if (rp_) {
            // Rich Presence darf ein grosses Set nicht aus dem Bildpuffer draengen.
            std::set<uint32_t> mit;
            for (uint32_t a : alle) mit.insert(nes::Grundadresse(a));
            for (uint32_t a : rp_adressen_) mit.insert(nes::Grundadresse(a));
            if (mit.size() > platz) {
                ESP_LOGW(TAG, "Rich Presence: Set zu gross, Achievements gehen vor.");
                RpAbbauen();
                rp_adressen_.clear();
            }
        }
        alle.insert(alle.end(), rp_adressen_.begin(), rp_adressen_.end());
        std::sort(alle.begin(), alle.end());
        alle.erase(std::unique(alle.begin(), alle.end()), alle.end());
        std::vector<Stueck> plan = Leseplan(alle);
        std::vector<std::vector<uint8_t>> letzte;   // je Stueck die letzte sichere Lesung
        std::set<uint32_t> ziele;
        ESP_LOGI(TAG, "%d Adressen, %d Abfrage(n) je Durchgang.", (int)alle.size(), (int)plan.size());

        // Der Kern sieht nur, was das Spiel schreibt. Ein gespeicherter Stand im
        // Modulspeicher ist unbekannt, bis das Spiel die Stelle selbst beschreibt.
        std::set<uint32_t> unbekannt;
        auto UnbekanntNeu = [&]() {
            unbekannt.clear();
            for (const Ach& a : s.achs)
                if (a.lesbar && !a.erledigt)
                    for (uint32_t x : a.noetig)
                        if (x >= 0x6000) unbekannt.insert(x);
        };
        auto WartendeNeu = [&]() {
            for (Ach& a : s.achs)
                a.wartet = !unbekannt.empty() && std::any_of(a.noetig.begin(), a.noetig.end(),
                                                             [&](uint32_t x) { return unbekannt.count(x) > 0; });
        };
        UnbekanntNeu();
        WartendeNeu();
        int64_t markenZeit = 0;
        uint32_t markenAb = 0;

        struct Wartend { rawnes::RamMap ram; rawnes::Vorher vorher; };
        std::deque<Wartend> warte;   // Abfragefilter wie core/Plausibel
        rawnes::RamMap prev;
        bool prevDa = false;
        std::set<uint32_t> bestaetigt;
        bool warm = false;
        int64_t warmSeit = -1;
        int64_t startZeit = spiel_seit_;
        bool scharf = false;
        int64_t infoZeit = JetztMs();
        int unplausibel = 0;
        // Erstes Lebenszeichen mit Rich Presence nach 30 s, danach alle 2 Minuten.
        int64_t ping_zuletzt = JetztMs() - 90000;
        int resetZaehler = -1;
        einblendung_.Vorbereiten(n8, fenster);
        bool offen = basis::BuchungenOffen(basis::kModulRawNes) > 0;
        led::zeige(offen ? led::Zustand::Nacharbeit : led::Zustand::Bereit);

        rawnes::Ladewache wache;   // geladene Speicherstaende
        if (fenster == kSnoopBase) {
            try {
                wache.start(lesen);
            } catch (const std::exception&) {
            }
        }
        rawnes::Bankwache bank;
        try {
            bank.start(stand, stand >= rawnes::kStandBank ? 0 : n8.Lesen(rawnes_esp::kCfgBase + 1, 1)[0]);
        } catch (const std::exception&) {
            bank.start(stand, 0xF0);
        }
        const bool modulspeicher = std::any_of(alle.begin(), alle.end(), [](uint32_t a) { return a >= 0x6000; });
        bool bankGemeldet = false;
        Ring ring;
        // Ausgewertet wird nur, was aus dem Bildpuffer kommt: Einzeln gelesene
        // Werte gehoeren nicht sicher zum selben Bild. Sie dienen nur der Anzeige.
        if (ringKern) RingEinrichten(n8, fenster, stand, alle, &ring);
        rawnes::RamMap anzeige;
        const int64_t ringSeit = JetztMs();
        bool kernHinweis = false;
        int ringVersuche = 0;
        int64_t ringNochmal = 0;
        struct RingAus {   // Kern laeuft noch: Bildpuffer abschalten
            rawnes_esp::N8& n8;
            Ring& r;
            uint32_t fenster;
            int build;
            ~RingAus() {
                if (!r.an || !n8.Offen()) return;
                try {
                    if (n8.Lesen(fenster + kBuildOffset, 1)[0] == build) n8.Schreiben(fenster + rawnes::kRingSteuerung, {0});
                } catch (const std::exception&) {
                }
            }
        } ringAus{n8, ring, fenster, buildErwartet};
        int64_t ringBericht = JetztMs(), dauerMax = 0;

        auto Zuruecksetzen = [&]() {
            for (Ach& a : s.achs) a.rt->neustart();
            wache.neu();
            bank.neustart();
            startZeit = JetztMs();
            scharf = false;
            warte.clear();
            ring.folge.neu();
            prevDa = false;
            bestaetigt.clear();
            warm = false;
            warmSeit = -1;
            UnbekanntNeu();
            WartendeNeu();
        };
        // Vor dem naechsten Bild wurde ein Speicherstand geladen: Wie bei
        // RetroAchievements vorgesehen beginnt ohne gespeicherten Fortschritt
        // alles neu; was schon erfuellt ist, muss erst wieder unerfuellt sein.
        auto StandGeladen = [&](uint32_t fehlt) {
            ESP_LOGI(TAG, "Speicherstand geladen -- alle Trefferzaehler beginnen neu.");
            for (Ach& a : s.achs) a.rt->reset(fehlt);
            if (rp_) rc_runtime_reset(rp_);
            // Bei Modulspeicher mit mehreren Baenken nimmt der Kern die Markierung weg.
            UnbekanntNeu();
            WartendeNeu();
        };
        // Fehlt ein Bild, gilt fuer alles danach der unguenstigste Fall: eine
        // Luecke kann nur verzoegern, nie ausloesen (luecke.h). Bilder, die noch
        // auf ihre Freigabe warten, zaehlen ebenfalls als fehlend.
        auto Luecke = [&](const char* grund, long long bilder) {
            if (++ring.luecken <= 5) ESP_LOGW(TAG, "Bildluecke (%s) -- unsichere Trefferzaehler beginnen neu.", grund);
            ring.folge.fehlen(bilder);
            for (const Wartend& w : warte) {
                ring.folge.fehlen(1 + w.vorher.fehlt + w.vorher.still);
                wache.zurueck(w.vorher.geladen);
            }
            warte.clear();
        };
        auto MarkenLesen = [&]() {
            if (unbekannt.empty() || JetztMs() - markenZeit < 200) return;
            markenZeit = JetztMs();
            auto von = unbekannt.lower_bound(markenAb);
            if (von == unbekannt.end()) von = unbekannt.begin();
            const uint32_t ab = *von;
            uint32_t bis = ab;
            for (auto it = von; it != unbekannt.end() && *it < ab + 256; ++it) bis = *it;
            markenAb = bis + 1;
            std::vector<uint8_t> marken;
            if (!rawnes::ruhigLesen(lesen, kWramMarken + (ab - 0x6000), bis - ab + 1, {}, marken)) return;
            for (uint32_t x = ab; x <= bis; ++x)
                if (marken[x - ab] & 1) unbekannt.erase(x);
            WartendeNeu();
        };

        // Ein Bild auswerten.
        std::set<uint32_t> neueZiele;
        auto Auswerten = [&](rawnes::RamMap ram, rawnes::Vorher vorher) {
            bank.entfernen(ram);
            if (vorher.geladen) StandGeladen((uint32_t)(vorher.fehlt + vorher.still));
            else if (prevDa && (vorher.fehlt || vorher.still)) {
                for (Ach& a : s.achs) {
                    if (a.erledigt || !a.lesbar || a.rt->unsupported()) continue;
                    if (vorher.fehlt) a.rt->luecke((uint32_t)vorher.fehlt);
                    else a.rt->stillstand((uint32_t)vorher.still, prev);
                }
            }
            if (prevDa && !vorher.geladen) {
                for (const auto& kv : ram) {
                    auto p = prev.find(kv.first);
                    if (p != prev.end() && p->second != kv.second) bestaetigt.insert(kv.first);
                }
            }
            if (!warm) {
                if ((int)bestaetigt.size() >= kWarmMinAktiv) {
                    if (warmSeit < 0) warmSeit = JetztMs();
                    else if (JetztMs() - warmSeit >= kWarmMs) {
                        warm = true;
                        ESP_LOGI(TAG, "Spiel laeuft (%d Adressen aktiv).", (int)bestaetigt.size());
                    }
                } else {
                    warmSeit = -1;
                }
            }
            if (!scharf && prevDa && rawnes_esp::Scharf(startZeit, JetztMs())) {
                scharf = true;
                ESP_LOGI(TAG, "Alle Achievements scharf, %lld ms nach dem Spielstart.", JetztMs() - startZeit);
            }
            if (scharf && prevDa) {
                // Ziele von Verweisen (AddAddress) stehen erst zur Laufzeit fest:
                // was eine Bedingung vermisst, wird ab der naechsten Abfrage gelesen.
                for (Ach& a : s.achs) {
                    if (a.erledigt || !a.lesbar || a.rt->unsupported()) continue;
                    if (a.wartet) {
                        a.rt->vorlauf(ram);
                        continue;
                    }
                    const bool ausgeloest = a.rt->update(ram, &prev);
                    for (uint32_t z : a.rt->fehlende())
                        if (SnoopStelle(z) && !ziele.count(z)) neueZiele.insert(z);
                    if (ausgeloest) {
                        a.erledigt = true;
                        led::feier();
                        basis::OsscZeigen(a.titel, a.beschreibung, a.punkte);
                        einblendung_.Zeigen(a.titel, "Achievement - " + std::to_string(a.punkte) + (a.punkte == 1 ? " point" : " points"), 260);
                        try {
                            einblendung_.Pflegen(n8, fenster, buildErwartet, warm);
                        } catch (const std::exception&) {
                        }
                        Buchen(s, a);
                        ListeMelden(s);
                    }
                }
            }
            prev = std::move(ram);
            prevDa = true;
        };

        // Neue Eintraege hinter die Liste schreiben, erst danach die Anzahl
        // erhoehen: der Bildpuffer laeuft dabei weiter. Reicht der kleine
        // Bildpuffer nicht mehr, wird der grosse eingerichtet.
        auto ZieleErgaenzen = [&]() {
            std::vector<uint32_t> neu;
            for (uint32_t z : neueZiele) {
                if (z >= 0x6000) {   // nie beschrieben: kein echter Wert
                    std::vector<uint8_t> m;
                    try {
                        if (!rawnes::ruhigLesen(lesen, kWramMarken + (z - 0x6000), 1, {}, m) || !(m[0] & 1)) continue;
                    } catch (const std::exception&) {
                        break;
                    }
                }
                if (neu.size() < 16) neu.push_back(z);
            }
            neueZiele.clear();   // was noch fehlt, meldet das naechste Bild wieder
            const size_t ab = ring.adressen.size();
            if (ab + neu.size() > platz) neu.resize(platz - ab);
            if (neu.empty()) return;
            if (ab + neu.size() > ring.form.hoechstens()) {
                ring.an = false;      // die Schleife richtet ihn mit allen Adressen neu ein
                ringNochmal = 0;
            } else {
                try {
                    auto schreiben = [&](uint32_t stelle, const std::vector<uint8_t>& d) { n8.Schreiben(fenster + stelle, d); };
                    if (!rawnes::ringListeSchreiben(lesen, schreiben, neu, ab)) return;
                    rawnes::ringAnzahlSchreiben(schreiben, ring.form, ab + neu.size());
                    ring.vorher = ab;
                    ring.adressen.insert(ring.adressen.end(), neu.begin(), neu.end());
                } catch (const std::exception&) {
                    return;
                }
            }
            ziele.insert(neu.begin(), neu.end());
            alle.insert(alle.end(), neu.begin(), neu.end());
            plan = Leseplan(alle);
            letzte.clear();
            ESP_LOGI(TAG, "%d Verweisziele dazu.", (int)neu.size());
        };

        while (!Weg()) {
            std::vector<Wartend> bilder;
            int build = -1;
            bool menue = false, neuerStart = false;
            std::string grund;
            try {
                // Build-Kennung und Reset-Zaehler (0x0810, 0x0811)
                const std::vector<uint8_t> k = n8.Lesen(fenster + kBuildOffset, 2);
                build = k[0];
                // Eine einzelne falsche Lesung heisst nicht, dass der Kern weg ist.
                if (build != buildErwartet) build = n8.Lesen(fenster + kBuildOffset, 1)[0];
                if (resetZaehler >= 0 && k[1] != resetZaehler && build == buildErwartet &&
                    n8.Lesen(fenster + kBuildOffset, 2) == k) {
                    ESP_LOGI(TAG, "Spiel wurde neu gestartet -- Achievement-Zustand zurueckgesetzt.");
                    Zuruecksetzen();
                    neuerStart = true;
                    resetZaehler = k[1];
                }
                if (build == buildErwartet && resetZaehler < 0) resetZaehler = k[1];
                menue = ImMenue(n8);
                const bool ringGeht = ringKern && !ring.adressen.empty() && ring.adressen.size() <= platz;
                if (!ring.an && ringGeht && build == buildErwartet && !menue && JetztMs() >= ringNochmal) {
                    const int64_t seit = ring.abfrage;
                    if (RingEinrichten(n8, fenster, stand, alle, &ring)) {
                        ringVersuche = 0;
                        wache.uebernehmen();
                        Luecke("Bildpuffer neu eingerichtet", (JetztMs() - seit) / 16 + 1);
                    } else {
                        ringNochmal = JetztMs() + (++ringVersuche < kRingVersuche ? 300 : 2000);
                    }
                }
                if (ring.an && build == buildErwartet && !menue) {
                    const double zeitVor = esp_timer_get_time() / 1000.0;
                    const int nummer = rawnes::ringNummerLesen(lesen, rawnes::kRingSteuerung, ring.gen);
                    const double zeitNach = esp_timer_get_time() / 1000.0;
                    if (nummer < 0 || !rawnes::ringNummerMoeglich((uint8_t)(nummer - ring.gen), JetztMs() - ring.abfrage)) {   // kein sicherer Stand: dieselben Bilder gleich noch einmal
                        ++ring.gestoert;
                        vTaskDelay(pdMS_TO_TICKS(5));
                        continue;
                    }
                    std::vector<uint8_t> ersatz{0};
                    if (!wache.abfragen(lesen) || !bank.abfragen(lesen) || (ring.form.zeit && !rawnes::ruhigLesen(lesen, rawnes::kRingErsatz, 1, {}, ersatz))) {
                        ++ring.gestoert;
                        vTaskDelay(pdMS_TO_TICKS(5));
                        continue;
                    }
                    if (ring.form.zeit) ring.folge.ersatz(ersatz[0]);
                    const uint8_t gen = (uint8_t)nummer;
                    const int64_t pause = JetztMs() - ring.abfrage;
                    if (pause >= rawnes::kRingPauseMs) ring.folge.ohneBezug();
                    // Waehrend das Menue des EverDrive offen ist, steht das Spiel: Es fehlt nichts.
                    if (wache.pause()) ring.folge.ohneBezug();
                    else ring.folge.nummer(zeitVor, zeitNach, gen);
                    uint8_t neu = (uint8_t)(gen - ring.gen);
                    if (neuerStart) {   // Bilder aus der Zeit vor dem Neustart zaehlen nicht
                        neu = 0;
                        ring.gen = gen;
                    } else if (neu >= ring.form.bilder() || pause >= rawnes::kRingPauseMs) {
                        wache.uebernehmen();
                        Luecke("Ring uebergelaufen", pause >= rawnes::kRingPauseMs ? pause / 16 : neu);
                        neu = 0;
                        ring.gen = gen;
                        ring.bild = JetztMs();
                    }
                    ring.abfrage = JetztMs();
                    if (neu) ring.bild = JetztMs();
                    for (; neu; --neu, ++ring.gen) {
                        if (!wache.bild(ring.gen)) {
                            ring.folge.fehlen(1);
                            continue;
                        }
                        std::vector<uint8_t> w;
                        uint16_t zeit = 0;
                        rawnes::BildLage lage = rawnes::ringBildLesen(
                            lesen, ring.form.abschnitt(ring.gen), ring.gen,
                            {(uint32_t)ring.adressen.size(), (uint32_t)ring.vorher}, w,
                            ring.form.zeit ? &zeit : nullptr);
                        // Nach 256 Bildern kehrt dieselbe Bildnummer wieder.
                        if (lage == rawnes::BildLage::Gut && JetztMs() - ring.abfrage >= rawnes::kRingPauseMs)
                            lage = rawnes::BildLage::Weg;
                        if (lage != rawnes::BildLage::Gut) {
                            if (lage == rawnes::BildLage::Gestoert) ++ring.gestoert;
                            for (const Wartend& b : bilder) {
                                ring.folge.fehlen(1 + b.vorher.fehlt + b.vorher.still);
                                wache.zurueck(b.vorher.geladen);
                            }
                            bilder.clear();
                            Luecke(lage == rawnes::BildLage::Gestoert ? "Lesefehler" : "Bild ueberschrieben", 1);
                            continue;
                        }
                        if (ring.form.zeit) ring.folge.zeit(zeit);
                        rawnes::RamMap ram;
                        for (size_t i = 0; i < w.size(); ++i) ram[ring.adressen[i]] = w[i];
                        nes::SpiegelErgaenzen(alle, ram);
                        bilder.push_back({std::move(ram), ring.folge.naechstes()});
                        bilder.back().vorher.geladen = wache.nimm();
                        ++ring.bilder;
                    }
                    if (JetztMs() - ring.bild > 2000) {
                        // Seit 2 s kein Bild: Ladebild ohne NMI, oder der Kern wurde neu geladen.
                        ring.bild = JetztMs();
                        if (!(n8.Lesen(fenster + rawnes::kRingZustand, 1)[0] & 1)) {
                            Luecke("Bildpuffer war aus", 120);
                            ringVersuche = 0;
                            ringNochmal = 0;
                            RingEinrichten(n8, fenster, stand, alle, &ring);
                        }
                    }
                } else if (!ring.an && !menue && (!ringGeht || ringVersuche >= kRingVersuche)) {
                    // Nur fuer Rich Presence und um das Ende des Spiels zu erkennen.
                    rawnes::RamMap ram;
                    letzte.resize(plan.size());
                    // Laeuft dabei die Savestate-Routine, steht ihr Inhalt im Speicher.
                    bool sicher = wache.abfragen(lesen) && !wache.pause();
                    for (size_t n = 0; sicher && n < plan.size(); ++n) {
                        const Stueck& st = plan[n];
                        std::vector<uint8_t> d;
                        if (!rawnes::ruhigLesen(lesen, st.stelle, st.laenge, letzte[n], d)) { sicher = false; break; }
                        for (uint32_t i = 0; i < st.laenge; ++i)
                            if (st.adressen[i] != nes::kLuecke) ram[st.adressen[i]] = d[i];
                        letzte[n] = std::move(d);
                    }
                    nes::SpiegelErgaenzen(alle, ram);
                    grund = UnplausibelGrund(build, buildErwartet, ram);
                    if (sicher && (!wache.abfragen(lesen) || wache.pause())) sicher = false;
                    if (sicher) anzeige = std::move(ram);
                    else grund.clear();   // Abfrage zaehlt nicht
                }
                if (build == buildErwartet && !menue) MarkenLesen();
                // Spielwechsel: andere Sprungadressen
                if (JetztMs() - infoZeit >= kInfoAbstandMs && build == buildErwartet) {
                    infoZeit = JetztMs();
                    const std::vector<uint8_t> v = n8.Lesen(fenster + kVecOffset, 8);
                    const std::string jetzt_da = Hex(v.data() + 2, 6);
                    if (rawnes_esp::KennungErgaenzt(schluessel, jetzt_da)) {
                        ESP_LOGI(TAG, "Sprungadressen vollstaendig: [%s].", jetzt_da.c_str());
                        schluessel = jetzt_da;
                    } else if (jetzt_da != schluessel && n8.Lesen(fenster + kVecOffset, 8) == v) {
                        ESP_LOGI(TAG, "Anderes Spiel.");
                        return;
                    }
                }
            } catch (const std::exception&) {
                build = -1;   // wie unplausibel behandeln
            }

            if (menue) grund = "EverDrive-Menue";
            else if (grund.empty()) grund = UnplausibelGrund(build, buildErwartet, rawnes::RamMap());
            if (!grund.empty()) {
                // Schon geholte Bilder zaehlen nicht mehr.
                for (const Wartend& b : bilder) {
                    ring.folge.fehlen(1 + b.vorher.fehlt + b.vorher.still);
                    wache.zurueck(b.vorher.geladen);
                }
                if (ring.an && (!bilder.empty() || !warte.empty())) Luecke(grund.c_str(), 0);
                warte.clear();
                if (++unplausibel == 1)
                    ESP_LOGW(TAG, "Unplausible Werte (%s) -- nicht ausgewertet. Konsole aus oder Spiel verlassen?",
                             grund.c_str());
                if (unplausibel == kUnplausibelStopp && grund == "00") Zuruecksetzen();
                if (rawnes_esp::SpielVerlassen(grund, unplausibel, kUnplausibelStopp)) {
                    ESP_LOGI(TAG, "Kein Spiel mehr erkannt.");
                    return;
                }
                vTaskDelay(pdMS_TO_TICKS(50));
                continue;
            }
            unplausibel = 0;
            const int64_t t0 = JetztMs();
            for (Wartend& b : bilder) {
                warte.push_back(std::move(b));
                if ((int)warte.size() <= kAuswerteVerzoegerung) continue;
                Wartend reif = std::move(warte.front());
                warte.pop_front();
                Auswerten(std::move(reif.ram), reif.vorher);
            }
            dauerMax = std::max(dauerMax, JetztMs() - t0);
            if (!neueZiele.empty()) ZieleErgaenzen();
            if (ring.an && JetztMs() - ringBericht >= 60000) {
                ESP_LOGI(TAG, "Bildpuffer: %ld Bilder, %ld Luecken, %ld gestoert, %lld ohne NMI, Auswertung hoechstens %lld ms je Durchgang.",
                         ring.bilder, ring.luecken, ring.gestoert, ring.folge.stillGesamt(), dauerMax);
                ringBericht = JetztMs();
                dauerMax = 0;
            }
            try {
                einblendung_.Pflegen(n8, fenster, build, warm);
            } catch (const std::exception& e) {
                ESP_LOGW(TAG, "Einblendung nicht gesendet: %s", e.what());
            }
            const rawnes::RamMap& rpRam = prevDa ? prev : anzeige;
            if (rp_ && !rpRam.empty()) rc_runtime_do_frame(rp_, RpEreignis, RpLesen, const_cast<rawnes::RamMap*>(&rpRam), nullptr);

            // Dieser Kern reicht fuer das Spiel nicht: einmal darauf hinweisen.
            if (bank.mehrere() && modulspeicher && !bankGemeldet) {
                bankGemeldet = true;
                ESP_LOGW(TAG, "Mehrere Baenke im Modulspeicher -- Achievements mit Adressen ab $6000 werden nicht ausgewertet.");
            }
            if (!kernHinweis &&
                ((stand < rawnes::kStandGross &&
                  (!ringKern || gekuerzt || (!ring.bilder && JetztMs() - ringSeit > 10000))) ||
                 (stand < rawnes::kStandBank && bank.mehrere() && modulspeicher))) {
                kernHinweis = true;
                ESP_LOGW(TAG, "Der NES-Kern auf der SD-Karte ist zu alt fuer dieses Spiel -- %s.",
                         gekuerzt || bank.mehrere() ? "nicht alle Achievements werden ueberwacht" : "es wird nicht ausgewertet");
                basis::OsscMeldung("NES mapper update needed", "Use the MULTI-RAW setup tool");
                einblendung_.Zeigen("NES mapper update needed", "Use the MULTI-RAW setup tool", 260);
            }

            // Gebucht wird im Hintergrund; hier nur die Anzeige.
            if (const int n = basis::BuchungenOffen(basis::kModulRawNes); (n > 0) != offen) {
                offen = n > 0;
                led::zeige(offen ? led::Zustand::Nacharbeit : led::Zustand::Bereit);
                if (offen) einblendung_.Zeigen("Unlock not sent to RA yet", "Will retry", 200);
            }
            const int64_t jetzt = JetztMs();
            if (sitzung_offen_ && jetzt - sitzung_versuch_ >= 15000) {
                if (SitzungVersuchen(s)) {
                    ping_zuletzt = JetztMs();
                } else if (!sitzung_hinweis_ && jetzt - sitzung_seit_ >= 120000) {
                    sitzung_hinweis_ = true;
                    basis::OsscMeldung("RetroAchievements not reachable", "Still trying in the background");
                    einblendung_.Zeigen("RetroAchievements not reachable", "Still trying in the background", 200);
                }
            }
            if (!sitzung_offen_ && jetzt - ping_zuletzt >= 120000) {
                ping_zuletzt = jetzt;
                const std::string rp = rpRam.empty() ? std::string() : RpText(rpRam);
                ESP_LOGI(TAG, "Lebenszeichen an RA: \"%s\"", rp.c_str());
                basis::LebenszeichenSenden({TAG, (uint32_t)s.gid, s.md5, rp});
            }
            vTaskDelay(pdMS_TO_TICKS(ring.an ? 20 : 50));
        }
    }

    rawnes_esp::Einblendung einblendung_;
    int64_t spiel_seit_ = 0;
    std::unique_ptr<RaCache> cache_;
    int cache_sets_ = 0;
    int64_t cache_seit_ = 0;
    long long cache_letztes_ = 0;
    basis::NeuesGeraet geraet_;
    Anmeldung anmeldung_;
    basis::Leitung leitung_;
    volatile bool laeuft_ = false;
    std::map<std::string, std::string> hashes_;               // Pfad|Sprungadressen -> Hash
    core::RaClient sitzung_;
    bool sitzung_offen_ = false;
    bool sitzung_hinweis_ = false;
    int64_t sitzung_seit_ = 0, sitzung_versuch_ = 0;
    rc_runtime_t* rp_ = nullptr;
    std::vector<uint32_t> rp_adressen_;
};

}  // namespace

Modul& ModulRawNes() {
    static RawNes m;
    return m;
}
