// RAW-SNES auf dem Geraet: FXPak Pro am USB-Host-Anschluss.
//
// Ablauf wie MonitorWorker der PC-Fassung (raw-snes, worker.cpp): laufende
// ROM beim Modul erfragen, ihre Datei von der SD-Karte hashen, Set holen,
// den WRAM-Spiegel des Moduls gebuendelt lesen und auswerten. Schutz gegen
// Fehlbuchungen wie dort: eine Adresse zaehlt erst, wenn sie sich geaendert
// hat, oder nach dem Warmlauf. Rahmen, Anmeldung und Nachbuchen wie
// MEGA-RAW auf dem Geraet (modul_megaraw.cpp).
//
// Auf dem Geraet nur Softcore, wie MEGA-RAW: es gibt keine Anzeige, die einen
// Wechsel nach Softcore melden koennte.

#include "modul.h"

#include <algorithm>
#include <cstdio>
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

#include "basis/buchung.h"
#include "basis/led_rgb.h"
#include "basis/ossc.h"
#include "basis/zugang.h"
#include "basis/leitung.h"
#include "core/ra.h"
#include "rc_runtime.h"
#include "ra_cache.h"
#include "ra_client.h"
#include "ra_network_esp.h"
#include "rawsnes/ConditionEngine.h"
#include "rawsnes/fxpak_esp.h"
#include "rawsnes/fxpak_protokoll.h"
#include "rawsnes/snes_kopf.h"
#include "rawsnes/snes_speicher.h"

namespace {

const char* TAG = "RAW-SNES";

constexpr int64_t kInfoAbstandMs = 2000;
constexpr int kWarmMinAktiv = 3;
constexpr int64_t kWarmMs = 5000;

int64_t JetztMs() { return esp_timer_get_time() / 1000; }

struct Ach {
    long long id = 0;
    std::string titel;
    std::string beschreibung;
    int punkte = 0;
    std::unique_ptr<rawsnes::AchievementRuntime> rt;
    std::set<uint32_t> noetig;
    bool lesbar = true;     // alle Adressen ueber USB erreichbar
    bool erledigt = false;
};

struct Spiel {
    long long gid = 0;
    std::string name;
    std::string md5;
    std::string rp_skript;          // Rich Presence aus dem Set
    std::vector<Ach> achs;
};

// Ergebnis der Erkennung
enum class Erkannt { Ja, Nein, SpaeterNochmal };

// Kurzer Grund fuer die Bildzeile (28 Zeichen)
std::string KurzGrund(const std::string& f) {
    const size_t p = f.find("ESP_ERR_");
    return (p != std::string::npos ? f.substr(p + 8) : f).substr(0, 28);
}

// Achievement-Set aus der Patch-Antwort; Regeln wie RaClient::build_game am PC
// (nur Flags 3, keine inoffiziellen IDs).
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
            if (!snes::RaLesbar(adr)) x.lesbar = false;
        }
        s.achs.push_back(std::move(x));
    }
    return s;
}

class RawSnes : public Modul {
public:
    const char* Name() const override { return "RAW-SNES"; }

    bool PasstZu(uint16_t vid, uint16_t pid) const override {
        return vid == fxpak::kVid && pid == fxpak::kPid;
    }

    bool Starten(const basis::NeuesGeraet& g, const Anmeldung& a) override {
        if (laeuft_) return false;
        geraet_ = g;
        anmeldung_ = a;
        laeuft_ = true;
        basis::BuchungAnmelden(a.benutzer, a.token);
        // Wie MEGA-RAW: TLS und Ausnahmen brauchen Platz.
        if (xTaskCreatePinnedToCore(&RawSnes::Aufgabe, "rawsnes", 32768, this, 5, nullptr, 1) != pdPASS) {
            laeuft_ = false;
            return false;
        }
        return true;
    }

    bool Laeuft() const override { return laeuft_; }

private:
    static void Aufgabe(void* arg) {
        static_cast<RawSnes*>(arg)->Schleife();
        vTaskDelete(nullptr);
    }

    bool Weg() const { return leitung_.Getrennt(); }

    // Pfad der laufenden ROM; leer = Menue oder kein SNES-Spiel.
    std::string LaufendeRom(rawsnes_esp::FxPak& fx) {
        const fxpak::GeraeteInfo info = fx.Info();
        if (fxpak::IstMenue(info.rom) || !fxpak::IstSnesRom(info.rom)) return {};
        return info.rom;
    }

    void Schleife() {
        std::string fehler;
        if (!leitung_.Oeffnen(geraet_.vid, geraet_.pid, geraet_.adresse, 0, &fehler)) {
            ESP_LOGE(TAG, "FXPak nicht nutzbar: %s", fehler.c_str());
            basis::OsscMeldung("FXPak Pro not usable", fehler.substr(0, 28));
            led::zeige(led::Zustand::Fehler);
            laeuft_ = false;
            return;
        }
        if (!leitung_.SteuerleitungenSetzen(true, true)) ESP_LOGW(TAG, "DTR nicht setzbar.");
        vTaskDelay(pdMS_TO_TICKS(100));
        rawsnes_esp::FxPak fx(leitung_);
        try {
            const fxpak::GeraeteInfo info = fx.Info();
            ESP_LOGI(TAG, "%s antwortet, Firmware %s.", info.geraet.c_str(), info.version.c_str());
            basis::OsscMeldung("FXPak Pro connected", "Waiting for a game", true);
        } catch (const std::exception& e) {
            ESP_LOGE(TAG, "FXPak antwortet nicht: %s", e.what());
            basis::OsscMeldung("FXPak Pro does not respond", KurzGrund(e.what()));
        }
        led::zeige(led::Zustand::WartetAufSpiel);

        RaCache cache("/spiffs/ra_cache_snes.json");
        RaClient client(cache, make_esp_request_fn());
        std::string gesperrt;  // ROM ohne Set: erst nach einem Wechsel erneut versuchen
        bool warten_gemeldet = true;

        while (!Weg()) {
            try {
                const std::string rom = LaufendeRom(fx);
                if (rom.empty() || rom == gesperrt) {
                    if (rom.empty()) {
                        gesperrt.clear();
                        if (!warten_gemeldet) {   // zurueck im Menue
                            warten_gemeldet = true;
                            basis::OsscListe("", {});
                            basis::OsscMeldung("FXPak Pro connected", "Waiting for a game", true);
                        }
                    }
                    led::zeige(led::Zustand::WartetAufSpiel);
                    vTaskDelay(pdMS_TO_TICKS(1000));
                    continue;
                }
                warten_gemeldet = false;
                Spiel s;
                const Erkannt e = Erkennen(fx, client, rom, &s);
                if (e == Erkannt::Nein) {
                    gesperrt = rom;
                    continue;
                }
                if (e == Erkannt::SpaeterNochmal) {
                    vTaskDelay(pdMS_TO_TICKS(5000));
                    continue;
                }
                Ueberwachen(fx, s, rom);
                RpAbbauen();
                basis::OsscListe("", {});
                ESP_LOGI(TAG, "Ueberwachung beendet.");
                led::zeige(led::Zustand::WartetAufSpiel);
            } catch (const rawsnes_esp::FxPakBeschaeftigt&) {
                // Antwort steht noch aus: nichts senden, nur abwarten.
                vTaskDelay(pdMS_TO_TICKS(200));
            } catch (const std::exception& e) {
                if (Weg()) break;
                ESP_LOGE(TAG, "Fehler im Ablauf: %s", e.what());
                vTaskDelay(pdMS_TO_TICKS(2000));
            }
        }
        ESP_LOGI(TAG, "FXPak getrennt, Modul endet.");
        RpAbbauen();
        basis::OsscListe("", {});
        leitung_.Schliessen();
        laeuft_ = false;
    }

    Erkannt Erkennen(rawsnes_esp::FxPak& fx, RaClient& client, const std::string& rom, Spiel* aus) {
        RpAbbauen();
        // Schluessel wie am PC: Pfad plus Pruefsumme aus dem Header.
        std::vector<std::vector<uint8_t>> kandidaten;
        for (uint32_t lage : snes::kLagen) {
            try { kandidaten.push_back(fx.Lesen(fxpak::kRom + lage, snes::kKopfLaenge)); }
            catch (const std::exception&) { kandidaten.emplace_back(); }
        }
        const snes::Kopf kopf = snes::Waehle(kandidaten);
        std::string schluessel = rom;
        if (kopf.gefunden) {
            char t[16];
            std::snprintf(t, sizeof(t), "|%04x%04x", kopf.pruefsumme, kopf.komplement);
            schluessel += t;
            ESP_LOGI(TAG, "ROM-Header: \"%s\", %s", kopf.titel.c_str(), snes::Name(kopf.abbildung));
        }

        std::string md5;
        if (auto it = hashes_.find(schluessel); it != hashes_.end()) {
            md5 = it->second;
        } else {
            ESP_LOGI(TAG, "Lese %s von der SD-Karte...", rom.c_str());
            uint32_t groesse = 0;
            md5 = fx.DateiHash(rom, &groesse);
            ESP_LOGI(TAG, "Hash %s (%lu KiB)", md5.c_str(), (unsigned long)(groesse / 1024));
            hashes_[schluessel] = md5;
        }

        // Netzfehler sind kein "unbekannt": bald erneut versuchen und ehrlich melden.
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
        ESP_LOGI(TAG, ">>> SPIEL: %s (GameID %lld), %d Achievements, %d nicht auswertbar <<<",
                 s.name.c_str(), *gid, (int)s.achs.size(), nichtLesbar);

        // Sitzung starten (wie MEGA-RAW): RA zeigt "spielt gerade" und liefert
        // den Freischaltstand. Klappt es nicht, wird sie in Ueberwachen nachgeholt.
        sitzung_.TokenSetzen(anmeldung_.benutzer, anmeldung_.token);
        sitzung_offen_ = true;
        sitzung_seit_ = sitzung_versuch_ = JetztMs();
        sitzung_hinweis_ = false;
        for (int v = 1; v <= 3 && sitzung_offen_; ++v)
            if (!SitzungVersuchen(s) && v < 3) vTaskDelay(pdMS_TO_TICKS(3000));
        if (sitzung_offen_) {
            // Freischaltstand wenigstens ueber die alte Abfrage
            try {
                const std::set<long long> owned =
                    client.ra_unlocks(*gid, anmeldung_.benutzer, anmeldung_.token, false);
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
        basis::OsscMeldung(s.name, std::to_string(s.achs.size()) + " achievements, " + std::to_string(n) +
                                       " unlocked");
        ListeMelden(s);
    }

    // Startet die RA-Sitzung und uebernimmt den Freischaltstand.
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

    // Achievement-Liste fuer die Anzeige per OSSC-Fernbedienung
    static void ListeMelden(const Spiel& s) {
        std::vector<basis::OsscEintrag> l;
        l.reserve(s.achs.size());
        for (const Ach& a : s.achs) l.push_back({a.titel, a.punkte, a.erledigt, a.beschreibung});
        basis::OsscListe(s.name, l);
    }

    // ---- Rich Presence ----------------------------------------------------
    // Das Skript aus dem Set laeuft in einer eigenen rcheevos-Laufzeit. Seine
    // Adressen werden mitgelesen; der Text geht mit jedem Lebenszeichen an RA.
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
            if (snes::RaLesbar(a)) rp_adressen_.push_back(a);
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

    void Buchen(const Spiel& s, const Ach& a) {
        basis::Buchung b;
        b.werkzeug = basis::kModulRawSnes;
        b.tag = TAG;
        b.id = (uint32_t)a.id;
        b.hash = s.md5;
        b.titel = a.titel;
        b.punkte = a.punkte;
        basis::Buchen(std::move(b));
    }

    // Kehrt zurueck bei Spielwechsel, Menue oder Trennung.
    void Ueberwachen(rawsnes_esp::FxPak& fx, Spiel& s, const std::string& rom) {
        std::vector<uint32_t> alle;
        for (const Ach& a : s.achs) alle.insert(alle.end(), a.noetig.begin(), a.noetig.end());
        alle.insert(alle.end(), rp_adressen_.begin(), rp_adressen_.end());
        const snes::Leseplan plan(alle);
        ESP_LOGI(TAG, "%d Adressen, %d Abfrage(n) je Durchgang.", (int)plan.AnzahlAdressen(),
                 (int)plan.Lesungen().size());

        rawsnes::RamMap prev;
        bool prevDa = false;
        std::set<uint32_t> bestaetigt;
        bool warm = false;
        int64_t warmSeit = -1;
        int64_t infoZeit = JetztMs();
        int64_t ping_zuletzt = JetztMs();
        bool offen = basis::BuchungenOffen(basis::kModulRawSnes) > 0;
        led::zeige(offen ? led::Zustand::Nacharbeit : led::Zustand::Bereit);

        int aussetzer = 0;
        int64_t messZeit = JetztMs(), rechenSumme = 0;
        int durchgaenge = 0;
        while (!Weg()) {
            rawsnes::RamMap ram;
            try {
                if (JetztMs() - infoZeit >= kInfoAbstandMs) {
                    infoZeit = JetztMs();
                    if (LaufendeRom(fx) != rom) {
                        ESP_LOGI(TAG, "Spiel gewechselt oder Menue.");
                        return;
                    }
                }
                std::vector<std::vector<uint8_t>> antworten;
                for (const auto& l : plan.Lesungen()) antworten.push_back(fx.LesenMehrfach(l.bereiche));
                ram = plan.Verteile(antworten);

                // Zweiter Schritt fuer AddAddress-Zeiger: wohin sie gerade
                // zeigen, steht erst mit den eben gelesenen Werten fest.
                // Zeigt ein Zeiger auf einen weiteren, braucht es eine zweite Runde.
                for (int runde = 0; runde < 3; ++runde) {
                    std::set<uint32_t> ziele;
                    for (const Ach& a : s.achs)
                        if (!a.erledigt && a.lesbar) a.rt->zielAdressen(ram, ziele);
                    std::vector<uint32_t> fehlend;
                    for (uint32_t z : ziele)
                        if (!ram.count(z) && snes::RaLesbar(z)) fehlend.push_back(z);
                    if (fehlend.empty()) break;
                    const snes::Leseplan zusatz(fehlend);
                    std::vector<std::vector<uint8_t>> a2;
                    for (const auto& l : zusatz.Lesungen()) a2.push_back(fx.LesenMehrfach(l.bereiche));
                    for (const auto& kv : zusatz.Verteile(a2)) ram[kv.first] = kv.second;
                }                aussetzer = 0;
            } catch (const rawsnes_esp::FxPakBeschaeftigt&) {
                vTaskDelay(pdMS_TO_TICKS(50));  // Antwort steht aus: abwarten, nichts senden
                continue;
            } catch (const rawsnes_esp::FxPakFehler& e) {
                // Einzelne Aussetzer hinnehmen, erst beim dritten in Folge aufgeben.
                if (++aussetzer >= 3) throw;
                ESP_LOGW(TAG, "FXPak antwortet nicht (Versuch %d/3): %s", aussetzer, e.what());
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }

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

            const int64_t rechenStart = esp_timer_get_time();
            bool ausgeloest = false;
            if (!prevDa) {   // erstes Bild: nur Ausgangswert
                for (Ach& a : s.achs)
                    if (!a.erledigt && a.lesbar) a.rt->vorlauf(ram);
            } else {
                for (Ach& a : s.achs) {
                    if (a.erledigt || !a.lesbar || a.rt->unsupported()) continue;
                    const bool frei = warm || std::includes(bestaetigt.begin(), bestaetigt.end(),
                                                            a.noetig.begin(), a.noetig.end());
                    if (!frei) {
                        a.rt->vorlauf(ram);
                        continue;
                    }
                    if (a.rt->update(ram, &prev)) {
                        a.erledigt = true;
                        ausgeloest = true;
                        led::feier();
                        basis::OsscZeigen(a.titel, a.beschreibung, a.punkte);
                        Buchen(s, a);
                        ListeMelden(s);
                    }
                }
            }
            if (!ausgeloest) rechenSumme += esp_timer_get_time() - rechenStart;
            ++durchgaenge;
            if (JetztMs() - messZeit >= 30000) {
                ESP_LOGI(TAG, "Auswertung: %d Durchgaenge je Sekunde, %d us je Durchgang.",
                         (int)(durchgaenge * 1000LL / (JetztMs() - messZeit)), (int)(rechenSumme / durchgaenge));
                messZeit = JetztMs();
                rechenSumme = 0;
                durchgaenge = 0;
            }
            if (rp_) rc_runtime_do_frame(rp_, RpEreignis, RpLesen, &ram, nullptr);
            prev = ram;
            prevDa = true;

            // Gebucht wird im Hintergrund; hier nur die Anzeige.
            if (const int n = basis::BuchungenOffen(basis::kModulRawSnes); (n > 0) != offen) {
                offen = n > 0;
                led::zeige(offen ? led::Zustand::Nacharbeit : led::Zustand::Bereit);
            }
            const int64_t jetzt = JetztMs();
            // Sitzung beim Spielstart nicht zustande gekommen: alle 15 s neu.
            if (sitzung_offen_ && jetzt - sitzung_versuch_ >= 15000) {
                if (SitzungVersuchen(s)) {
                    ping_zuletzt = JetztMs();
                } else if (!sitzung_hinweis_ && jetzt - sitzung_seit_ >= 120000) {
                    sitzung_hinweis_ = true;
                    basis::OsscMeldung("RetroAchievements not reachable", "Still trying in the background");
                }
            }
            // Lebenszeichen alle 2 Minuten mit Rich Presence, wie RetroArch:
            // sonst endet die Anzeige "spielt gerade" auf der RA-Seite.
            if (!sitzung_offen_ && jetzt - ping_zuletzt >= 120000) {
                ping_zuletzt = jetzt;
                const std::string rp = RpText(ram);
                ESP_LOGI(TAG, "Lebenszeichen an RA: \"%s\"", rp.c_str());
                basis::LebenszeichenSenden({TAG, (uint32_t)s.gid, s.md5, rp});
            }
            vTaskDelay(pdMS_TO_TICKS(16));
        }
    }

    basis::NeuesGeraet geraet_;
    Anmeldung anmeldung_;
    basis::Leitung leitung_;
    volatile bool laeuft_ = false;
    std::map<std::string, std::string> hashes_;
    core::RaClient sitzung_;
    bool sitzung_offen_ = false;      // Sitzung noch nicht gestartet, wird nachgeholt
    bool sitzung_hinweis_ = false;    // Hinweis im Bild schon gezeigt
    int64_t sitzung_seit_ = 0, sitzung_versuch_ = 0;
    rc_runtime_t* rp_ = nullptr;
    std::vector<uint32_t> rp_adressen_;
};

}  // namespace

Modul& ModulRawSnes() {
    static RawSnes m;
    return m;
}
