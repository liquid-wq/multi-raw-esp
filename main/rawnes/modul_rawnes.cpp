// RAW-NES auf dem Geraet: EverDrive N8 PRO am USB-Host-Anschluss.
//
// Ablauf wie in RAW-NES am PC: laeuft ein Spiel mit dem RAW-NES-Kern (Build-Kennung im
// Snoop-Fenster), die vom EverDrive gestartete Datei (EDN8/sysdata/
// registry.bin) von der SD-Karte lesen, gegen die Sprungadressen des
// laufenden Spiels pruefen und ihren RA-Hash bilden; Set holen; die
// gebrauchten Adressen aus dem Snoop-Fenster lesen und auswerten.
// Schutz gegen Fehlbuchungen wie am PC: eine Abfrage zaehlt
// nicht, wenn die Build-Kennung nicht stimmt oder alle Werte FF bzw. 00 sind,
// und ausgewertet wird erst nach drei weiteren plausiblen Abfragen.
// Rahmen, Anmeldung, Sitzung, Nachbuchen und Rich Presence wie RAW-SNES auf
// dem Geraet.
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

#include "basis/led_rgb.h"
#include "basis/ossc.h"
#include "basis/leitung.h"
#include "core/ra.h"
#include "rc_runtime.h"
#include "ra_cache.h"
#include "ra_client.h"
#include "ra_network_esp.h"
#include "rawnes/n8_esp.h"
#include "rawnes/menue_pruefung.h"
#include "rawsnes/ConditionEngine.h"

namespace {

const char* TAG = "RAW-NES";

// Snoop-Fenster des RAW-NES-Kerns
constexpr uint32_t kSnoopBase = 0x1808000;
constexpr uint32_t kSnoopBaseAlt = 0x1804000;
constexpr uint32_t kVecOffset = 0x0800;     // $FFF8-$FFFF
constexpr uint32_t kBuildOffset = 0x0810;   // Build-Kennung, dann Reset-Zaehler
constexpr uint32_t kWramOffset = 0x2000;    // Spiegel von $6000-$7FFF
constexpr int kBuildErwartet = 12;          // 11 = aeltere Kerne ohne Bildpuffer
constexpr int kBuildAlt = 11;
const char* kRegistry = "EDN8/sysdata/registry.bin";

constexpr int kAuswerteVerzoegerung = 3;    // wie RAW-NES am PC
constexpr int kUnplausibelStopp = 20;       // ca. 1 s bei 50 ms je Abfrage
constexpr int64_t kInfoAbstandMs = 2000;
constexpr int kWarmMinAktiv = 3;
constexpr int64_t kWarmMs = 5000;

int64_t JetztMs() { return esp_timer_get_time() / 1000; }

// Stelle einer NES-Adresse im Snoop-Fenster (wie RAW-NES am PC).
std::optional<uint32_t> SnoopStelle(uint32_t adresse) {
    if (adresse <= 0x07FF) return adresse;
    if (adresse >= 0x6000 && adresse <= 0x7FFF) return kWramOffset + (adresse - 0x6000);
    return std::nullopt;
}

// Wie RAW-NES am PC.
std::string UnplausibelGrund(int buildGelesen, int buildErwartet, const rawsnes::RamMap& ram) {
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
    std::unique_ptr<rawsnes::AchievementRuntime> rt;
    std::set<uint32_t> noetig;
    bool lesbar = true;     // alle Adressen im Snoop-Fenster
    bool erledigt = false;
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
        x.rt = std::make_unique<rawsnes::AchievementRuntime>(mem);
        for (uint32_t adr : rawsnes::collectAddresses({{std::to_string(x.id), mem}})) {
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
        basis::OsscMeldung("EverDrive N8 PRO connected", "Waiting for a game", true);
        led::zeige(led::Zustand::WartetAufSpiel);

        RaCache cache("/spiffs/ra_cache_nes.json");
        RaClient client(cache, make_esp_request_fn());
        std::string gesperrt;   // Spiel ohne Set oder ohne lesbare Datei: erst nach einem Wechsel erneut
        bool warten_gemeldet = true;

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
                }
                if (schluessel.empty() || schluessel == gesperrt) {
                    if (schluessel.empty()) {
                        gesperrt.clear();
                        if (!warten_gemeldet) {   // zurueck im Menue
                            warten_gemeldet = true;
                            basis::OsscListe("", {});
                            basis::OsscMeldung("EverDrive N8 PRO connected", "Waiting for a game", true);
                        }
                    }
                    led::zeige(led::Zustand::WartetAufSpiel);
                    vTaskDelay(pdMS_TO_TICKS(1000));
                    continue;
                }
                warten_gemeldet = false;
                ESP_LOGI(TAG, "Spiel mit RAW-NES-Kern (Build %d, Fenster 0x%07lx), Sprungadressen [%s].", build,
                         (unsigned long)fenster, schluessel.c_str());
                Spiel s;
                const Erkannt e = Erkennen(n8, client, fenster, schluessel, &s);
                if (e == Erkannt::Nein) {
                    gesperrt = schluessel;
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
    // Sprungadressen pruefen, RA-Hash (wie RAW-NES am PC).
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
        const int64_t t0 = JetztMs();
        const rawnes_esp::N8::Hash h = n8.InesHash(pfad, (uint32_t)groesse, vec4);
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
        const std::string md5 = DateiHash(n8, fenster, schluessel);
        if (md5.empty()) {
            // Ohne die Datei gibt es auf dem Geraet keinen anderen Weg zum Spiel
            // (am PC: die ROM-Sammlung). Z. B. Start ueber USB statt von der Karte.
            basis::OsscMeldung("Game file not readable", "Start the game from the SD card");
            return Erkannt::Nein;
        }
        std::optional<long long> gid;
        try {
            gid = client.ra_gameid(md5, true);
        } catch (const std::exception& e) {
            ESP_LOGW(TAG, "GameID-Abfrage fehlgeschlagen: %s", e.what());
            basis::OsscMeldung("No connection to RA", KurzGrund(e.what()));
            return Erkannt::SpaeterNochmal;
        }
        if (!gid) {
            ESP_LOGW(TAG, "RetroAchievements kennt diese ROM nicht.");
            basis::OsscMeldung("Game not on RetroAchievements", "ROM " + md5.substr(0, 16));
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
            basis::OsscMeldung("Achievement set not loaded", "Retrying");
            return Erkannt::SpaeterNochmal;
        }
        Spiel s = AusPatch(*gid, *patch);
        patch.reset();
        s.md5 = md5;
        if (s.achs.empty()) {
            ESP_LOGW(TAG, "Kein Achievement-Set zu GameID %lld.", *gid);
            basis::OsscMeldung(s.name.empty() ? "Game has no achievements" : s.name.substr(0, 28),
                               "No achievements yet");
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

    void SpielMelden(const Spiel& s) {
        int n = 0;
        for (const Ach& a : s.achs) n += a.erledigt ? 1 : 0;
        ESP_LOGI(TAG, "%d davon sind schon freigeschaltet.", n);
        basis::OsscMeldung(s.name, std::to_string(s.achs.size()) + " achievements, " + std::to_string(n) + " unlocked");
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
        const rawsnes::RamMap* ram = static_cast<const rawsnes::RamMap*>(ud);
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

    std::string RpText(const rawsnes::RamMap& ram) {
        if (!rp_) return {};
        char t[256] = {};
        rc_runtime_get_richpresence(rp_, t, sizeof(t), RpLesen, const_cast<rawsnes::RamMap*>(&ram), nullptr);
        return t;
    }

    static bool SchonFrei(const std::string& f) { return f.find("already has") != std::string::npos; }

    void Buchen(const Spiel& s, const Ach& a) {
        std::string f;
        const bool ok = sitzung_.Freischalten((uint32_t)a.id, s.md5, false, &f);
        if (ok || SchonFrei(f)) {
            ESP_LOGI(TAG, ">>> ACHIEVEMENT: %s (%d Punkte) -- gebucht <<<", a.titel.c_str(), a.punkte);
        } else {
            offene_.push_back({a.id, s.md5});
            ESP_LOGW(TAG, ">>> ACHIEVEMENT: %s -- Buchung fehlgeschlagen (%s), %d offen <<<", a.titel.c_str(),
                     f.c_str(), (int)offene_.size());
            led::zeige(led::Zustand::Nacharbeit);
            basis::OsscMeldung("Unlock not sent to RA yet", KurzGrund(f));
        }
    }

    // Zusammenhaengende Stuecke des Snoop-Fensters fuer die gebrauchten Adressen.
    struct Stueck {
        uint32_t stelle = 0, laenge = 0;
        std::vector<uint32_t> adressen;   // NES-Adresse je Byte, 0xFFFFFFFF = Luecke
    };
    static std::vector<Stueck> Leseplan(const std::vector<uint32_t>& adressen) {
        std::map<uint32_t, uint32_t> nachStelle;   // Snoop-Stelle -> NES-Adresse
        for (uint32_t a : adressen)
            if (auto s = SnoopStelle(a)) nachStelle[*s] = a;
        std::vector<Stueck> plan;
        for (const auto& kv : nachStelle) {
            if (plan.empty() || kv.first > plan.back().stelle + plan.back().laenge + 32) {
                plan.push_back({kv.first, 0, {}});
            }
            Stueck& st = plan.back();
            while (st.stelle + st.laenge < kv.first) {
                st.adressen.push_back(0xFFFFFFFF);
                ++st.laenge;
            }
            st.adressen.push_back(kv.second);
            ++st.laenge;
        }
        return plan;
    }

    // Kehrt zurueck, wenn das Spiel verlassen, gewechselt oder neu geladen wurde.
    void Ueberwachen(rawnes_esp::N8& n8, Spiel& s, uint32_t fenster, int buildErwartet, const std::string& schluessel) {
        std::vector<uint32_t> alle;
        for (const Ach& a : s.achs)
            if (a.lesbar) alle.insert(alle.end(), a.noetig.begin(), a.noetig.end());
        alle.insert(alle.end(), rp_adressen_.begin(), rp_adressen_.end());
        std::vector<Stueck> plan = Leseplan(alle);
        ESP_LOGI(TAG, "%d Adressen, %d Abfrage(n) je Durchgang.", (int)alle.size(), (int)plan.size());

        std::deque<rawsnes::RamMap> warte;   // Abfragefilter wie core/Plausibel
        rawsnes::RamMap prev;
        bool prevDa = false;
        std::set<uint32_t> bestaetigt;
        bool warm = false;
        int64_t warmSeit = -1;
        int64_t infoZeit = JetztMs();
        int unplausibel = 0, nachbuchTakt = 0;
        int64_t ping_zuletzt = JetztMs();
        int resetZaehler = -1;
        led::zeige(offene_.empty() ? led::Zustand::Bereit : led::Zustand::Nacharbeit);

        auto Zuruecksetzen = [&]() {
            for (Ach& a : s.achs) a.rt->reset();
            warte.clear();
            prevDa = false;
            bestaetigt.clear();
            warm = false;
            warmSeit = -1;
        };

        while (!Weg()) {
            rawsnes::RamMap ram;
            int build = -1;
            try {
                // Build-Kennung und Reset-Zaehler (0x0810, 0x0811)
                const std::vector<uint8_t> k = n8.Lesen(fenster + kBuildOffset, 2);
                build = k[0];
                if (resetZaehler >= 0 && k[1] != resetZaehler && build == buildErwartet) {
                    ESP_LOGI(TAG, "Spiel wurde neu gestartet -- Achievement-Zustand zurueckgesetzt.");
                    Zuruecksetzen();
                }
                if (build == buildErwartet) resetZaehler = k[1];
                for (const Stueck& st : plan) {
                    const std::vector<uint8_t> d = n8.Lesen(fenster + st.stelle, st.laenge);
                    for (uint32_t i = 0; i < st.laenge && i < d.size(); ++i)
                        if (st.adressen[i] != 0xFFFFFFFF) ram[st.adressen[i]] = d[i];
                }
                // Zweiter Schritt fuer AddAddress-Zeiger
                std::set<uint32_t> ziele;
                for (const Ach& a : s.achs)
                    if (!a.erledigt && a.lesbar) a.rt->zielAdressen(ram, ziele);
                std::vector<uint32_t> fehlend;
                for (uint32_t z : ziele)
                    if (!ram.count(z) && SnoopStelle(z)) fehlend.push_back(z);
                for (const Stueck& st : Leseplan(fehlend)) {
                    const std::vector<uint8_t> d = n8.Lesen(fenster + st.stelle, st.laenge);
                    for (uint32_t i = 0; i < st.laenge && i < d.size(); ++i)
                        if (st.adressen[i] != 0xFFFFFFFF) ram[st.adressen[i]] = d[i];
                }
                // Spielwechsel: andere Sprungadressen
                if (JetztMs() - infoZeit >= kInfoAbstandMs && build == buildErwartet) {
                    infoZeit = JetztMs();
                    const std::vector<uint8_t> v = n8.Lesen(fenster + kVecOffset, 8);
                    if (Hex(v.data() + 2, 6) != schluessel) {
                        ESP_LOGI(TAG, "Anderes Spiel.");
                        return;
                    }
                }
            } catch (const std::exception&) {
                build = -1;   // wie unplausibel behandeln
            }

            const std::string grund = ImMenue(n8) ? std::string("EverDrive-Menue")
                                                  : UnplausibelGrund(build, buildErwartet, ram);
            if (!grund.empty()) {
                warte.clear();
                if (++unplausibel == 1)
                    ESP_LOGW(TAG, "Unplausible Werte (%s) -- nicht ausgewertet. Konsole aus oder Spiel verlassen?",
                             grund.c_str());
                if (unplausibel >= kUnplausibelStopp) {
                    ESP_LOGI(TAG, "Kein Spiel mehr erkannt.");
                    return;
                }
                vTaskDelay(pdMS_TO_TICKS(50));
                continue;
            }
            unplausibel = 0;
            warte.push_back(std::move(ram));
            if ((int)warte.size() <= kAuswerteVerzoegerung) {
                vTaskDelay(pdMS_TO_TICKS(50));
                continue;
            }
            ram = std::move(warte.front());
            warte.pop_front();

            if (prevDa) {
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
                        ESP_LOGI(TAG, "Spiel laeuft (%d Adressen aktiv) -- alle Achievements scharf.",
                                 (int)bestaetigt.size());
                    }
                } else {
                    warmSeit = -1;
                }
            }
            if (prevDa) {
                for (Ach& a : s.achs) {
                    if (a.erledigt || !a.lesbar || a.rt->unsupported()) continue;
                    const bool frei =
                        warm || std::includes(bestaetigt.begin(), bestaetigt.end(), a.noetig.begin(), a.noetig.end());
                    if (!frei) continue;
                    if (a.rt->update(ram, &prev)) {
                        a.erledigt = true;
                        led::feier();
                        basis::OsscZeigen(a.titel, a.beschreibung, a.punkte);
                        Buchen(s, a);
                        ListeMelden(s);
                    }
                }
            }
            if (rp_) rc_runtime_do_frame(rp_, RpEreignis, RpLesen, &ram, nullptr);
            prev = ram;
            prevDa = true;

            // Offene Buchungen etwa alle 10 s erneut, bis der Server annimmt.
            if (!offene_.empty() && ++nachbuchTakt >= 200) {
                nachbuchTakt = 0;
                std::string f;
                const auto b = offene_.front();
                if (sitzung_.Freischalten((uint32_t)b.first, b.second, false, &f) || SchonFrei(f)) {
                    offene_.erase(offene_.begin());
                    ESP_LOGI(TAG, "Nachgebucht: %lld (%d noch offen).", b.first, (int)offene_.size());
                    if (offene_.empty()) led::zeige(led::Zustand::Bereit);
                }
            }
            const int64_t jetzt = JetztMs();
            if (sitzung_offen_ && jetzt - sitzung_versuch_ >= 15000) {
                if (SitzungVersuchen(s)) {
                    ping_zuletzt = JetztMs();
                } else if (!sitzung_hinweis_ && jetzt - sitzung_seit_ >= 120000) {
                    sitzung_hinweis_ = true;
                    basis::OsscMeldung("RetroAchievements not reachable", "Still trying in the background");
                }
            }
            if (!sitzung_offen_ && jetzt - ping_zuletzt >= 120000) {
                ping_zuletzt = jetzt;
                const std::string rp = RpText(ram);
                ESP_LOGI(TAG, "Lebenszeichen an RA: \"%s\"", rp.c_str());
                if (!sitzung_.Ping((uint32_t)s.gid, s.md5, false, rp)) ESP_LOGW(TAG, "Lebenszeichen an RA fehlgeschlagen.");
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }

    basis::NeuesGeraet geraet_;
    Anmeldung anmeldung_;
    basis::Leitung leitung_;
    volatile bool laeuft_ = false;
    std::vector<std::pair<long long, std::string>> offene_;   // Achievement, ROM-Hash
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
