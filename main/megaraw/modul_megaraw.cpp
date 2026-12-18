// MEGA-RAW auf dem Geraet: Mega EverDrive am USB-Host-Anschluss.
//
// Ablauf: Spiel ueber den MD5 erkennen (aus der Datei auf der SD-Karte, sonst
// den der Mapper rechnet), Set holen, Wertespiegel ueberwachen, Freischaltungen
// buchen. Start durch app_main beim Anstecken, Ende beim Abziehen, Anmeldung
// gemeinsam fuer alle Module.

#include "modul.h"

#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "basis/led_rgb.h"
#include "basis/leitung.h"
#include "basis/ossc.h"
#include "core/ra.h"
#include "ed_usb.h"
#include "groessenwahl.h"
#include "md_romread_esp.h"
#include "md_snoop_esp.h"
#include "sd_md5.h"
#include "esp_timer.h"
#include "ra_cache.h"
#include "ra_client.h"
#include "ra_engine.h"
#include "ra_network_esp.h"

namespace {

const char* TAG = "MEGA-RAW";

// Der Mapper meldet sich ueber sein Build-Byte. 0 oder FF heisst: Unser Core
// laeuft nicht (Everdrive-Menue oder fremdes Spiel).
bool MapperDa(mdsnoop::MdSnoop& snoop) {
    const uint8_t b = snoop.build();
    return b != 0 && b != 0xFF;
}

class MegaRaw : public Modul {
public:
    const char* Name() const override { return "MEGA-RAW"; }

    bool PasstZu(uint16_t vid, uint16_t pid) const override {
        return vid == 0x38DF && pid == 0x0018;
    }

    bool Starten(const basis::NeuesGeraet& g, const Anmeldung& a) override {
        if (laeuft_) return false;
        geraet_ = g;
        anmeldung_ = a;
        laeuft_ = true;
        // 32 KByte: TLS und Ausnahmen.
        if (xTaskCreatePinnedToCore(&MegaRaw::Aufgabe, "megaraw", 32768, this, 5, nullptr,
                                    1) != pdPASS) {
            laeuft_ = false;
            return false;
        }
        return true;
    }

    bool Laeuft() const override { return laeuft_; }

private:
    static void Aufgabe(void* arg) {
        static_cast<MegaRaw*>(arg)->Schleife();
        vTaskDelete(nullptr);
    }

    bool Weg() const { return leitung_.Getrennt(); }
    bool ohneMapperGemeldet_ = false;
    // Einmal von der SD-Karte gerechnete MD5 (Pfad|Groesse|Vektor -> MD5)
    std::map<std::string, std::string> sdCache_;

    // Erkennung ueber die Datei auf der SD-Karte (wie MEGA-RAW am PC): Pfad der
    // gestarteten ROM vom EverDrive, Datei ueber USB lesen, MD5 hier rechnen.
    // Greift nicht in den laufenden Spielbus ein; der Hash im Mapper lieferte
    // auf dem PRO bei groesseren Spielen wechselnde Ergebnisse.
    std::string SdMd5(EdUsb& ed, uint32_t* groesse, std::string* grund) {
        try {
            std::string pfad;
            int r = ed.romPfad(&pfad);
            if (r != 0 || pfad.empty()) {
                *grund = "Pfad nicht lesbar (" + std::to_string(r) + ")";
                return std::string();
            }
            r = ed.dateiGroesse(pfad, groesse);
            if (r != 0 || *groesse < 0x200 || *groesse > 0x800000) {
                *grund = "Datei nicht lesbar (" + std::to_string(r) + ")";
                return std::string();
            }
            const std::vector<uint8_t> vek = ed.memrd(mdsnoop::kAddrSnoop + 0xB005, 4);   // Vektor $78 (Mapper)
            if (vek.size() != 4) {
                *grund = "Vektor nicht lesbar";
                return std::string();
            }
            char v[9];
            std::snprintf(v, sizeof(v), "%02x%02x%02x%02x", vek[0], vek[1], vek[2], vek[3]);
            const std::string schluessel = pfad + "|" + std::to_string(*groesse) + "|" + v;
            const auto c = sdCache_.find(schluessel);
            if (c != sdCache_.end()) return c->second;
            mdrom::DateiMd5 m(vek.data());
            const int64_t t0 = esp_timer_get_time();
            r = ed.dateiLesen(pfad, *groesse, &mdrom::DateiMd5::Rueckruf, &m);
            if (!m.passt()) {
                *grund = "Datei passt nicht zum laufenden Spiel";
                return std::string();
            }
            if (r != 0) {
                *grund = "Lesefehler (" + std::to_string(r) + ")";
                return std::string();
            }
            const std::string md5 = m.ende();
            ESP_LOGI(TAG, "Datei auf der SD-Karte gelesen: %u KB in %d ms", (unsigned)(*groesse / 1024),
                     (int)((esp_timer_get_time() - t0) / 1000));
            sdCache_[schluessel] = md5;
            return md5;
        } catch (const std::exception& e) {
            *grund = e.what();
            return std::string();
        }
    }

    void Schleife() {
        std::string fehler;
        if (!leitung_.Oeffnen(geraet_.vid, geraet_.pid, geraet_.adresse, 0, &fehler)) {
            ESP_LOGE(TAG, "Everdrive nicht nutzbar: %s", fehler.c_str());
            basis::OsscMeldung("EverDrive not usable", fehler);
            led::zeige(led::Zustand::Fehler);
            laeuft_ = false;
            return;
        }
        EdUsb ed(leitung_, false);
        mdsnoop::MdSnoop snoop(ed);
        try {
            ed.status();
            ESP_LOGI(TAG, "Mega EverDrive antwortet, Mapper-Build %u.", snoop.build());
            basis::OsscMeldung("Mega EverDrive connected", "Waiting for a game", true);
        } catch (const std::exception& e) {
            ESP_LOGE(TAG, "Everdrive antwortet nicht: %s", e.what());
            basis::OsscMeldung("EverDrive does not respond", e.what());
        }
        led::zeige(led::Zustand::WartetAufSpiel);

        RaCache cache("/spiffs/ra_cache.json");
        RaClient client(cache, make_esp_request_fn());

        while (!Weg()) {
            try {
                Game g;
                if (!SpielErkennen(ed, snoop, client, &g)) {
                    vTaskDelay(pdMS_TO_TICKS(3000));
                    continue;
                }
                ListeMelden(g);
                Ueberwachen(snoop, g);
                basis::OsscListe("", {});
                ESP_LOGI(TAG, "Ueberwachung beendet, erkenne das Spiel neu.");
                led::zeige(led::Zustand::WartetAufSpiel);
            } catch (const std::exception& e) {
                if (Weg()) break;
                ESP_LOGE(TAG, "Fehler im Ablauf: %s", e.what());
                vTaskDelay(pdMS_TO_TICKS(2000));
            }
        }
        basis::OsscListe("", {});
        ESP_LOGI(TAG, "Everdrive getrennt, Modul endet.");
        leitung_.Schliessen();
        laeuft_ = false;
    }

    bool SpielErkennen(EdUsb& ed, mdsnoop::MdSnoop& snoop, RaClient& client, Game* aus) {
        if (!MapperDa(snoop)) {
            ESP_LOGI(TAG, "Kein RA-Mapper aktiv - laeuft ein Spiel mit unserem Core?");
            if (!ohneMapperGemeldet_) {   // nur einmal, die Abfrage laeuft alle 3 s
                basis::OsscMeldung("Mega EverDrive connected", "Waiting for a game", true);
                ohneMapperGemeldet_ = true;
            }
            return false;
        }
        ohneMapperGemeldet_ = false;
        // Zuerst ueber die Datei auf der SD-Karte; nur wenn das nicht geht, der
        // Hash im Mapper (genau einmal je Spiel, belegt dabei den ROM-Bus).
        std::string sdGrund;
        uint32_t sdGroesse = 0;
        const std::string sdMd5 = SdMd5(ed, &sdGroesse, &sdGrund);
        uint32_t header = 0, groesser = 0;
        if (sdMd5.empty()) {
            ESP_LOGW(TAG, "Datei auf der SD-Karte nicht verwendbar (%s) - Erkennung ueber den Mapper.",
                     sdGrund.c_str());
            if (!mdrom::romGroessen(ed, mdsnoop::kAddrSnoop, header, groesser)) return false;
        }

        // Netzfehler sind kein "unbekannt": mehrfach versuchen und ehrlich melden.
        std::optional<long long> gid;
        std::string netzfehler;
        auto hash = [&](uint32_t size) {
            const std::string h = mdrom::md5Hex(ed, size, mdsnoop::kAddrSnoop);
            if (!h.empty()) ESP_LOGI(TAG, "Spiel erkannt, MD5 %s (%u KB)", h.c_str(), (unsigned)(size / 1024));
            return h;
        };
        auto kennt = [&](const std::string& h) {
            gid.reset();
            for (int v = 1; v <= 3; ++v) {
                try {
                    gid = client.ra_gameid(h, true);
                    netzfehler.clear();
                    return gid ? mdrom::Kennung::Bekannt : mdrom::Kennung::Unbekannt;
                } catch (const std::exception& e) {
                    netzfehler = e.what();
                    ESP_LOGW(TAG, "GameID-Abfrage fehlgeschlagen (Versuch %d von 3): %s", v, e.what());
                    if (v < 3) vTaskDelay(pdMS_TO_TICKS(3000));
                }
            }
            return mdrom::Kennung::Netzfehler;
        };
        mdrom::Wahl wahl;
        if (!sdMd5.empty()) {
            ESP_LOGI(TAG, "Spiel erkannt ueber die Datei auf der SD-Karte, MD5 %s (%u KB)", sdMd5.c_str(),
                     (unsigned)(sdGroesse / 1024));
            wahl.md5 = sdMd5;
            wahl.size = sdGroesse;
            wahl.kennung = kennt(sdMd5);
        } else {
            wahl = mdrom::GroesseWaehlen(header, groesser, hash, kennt);
        }
        if (wahl.md5.empty()) return false;
        const std::string md5 = wahl.md5;
        const uint32_t rom = wahl.size;
        // gid gehoert zum zuletzt abgefragten Hash; bei "beide unbekannt" ist er leer.
        if (wahl.kennung != mdrom::Kennung::Bekannt) gid.reset();
        if (!netzfehler.empty()) {
            ESP_LOGI(TAG, "Internes RAM frei %u, groesster Block %u",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
            const size_t p = netzfehler.find("ESP_ERR_");
            const std::string grund = (p != std::string::npos) ? netzfehler.substr(p + 8) : netzfehler;
            basis::OsscMeldung("No connection to RA", grund.substr(0, 28));
            vTaskDelay(pdMS_TO_TICKS(10000));
            return false;
        }
        if (!gid) {
            // Hash mit anzeigen: Liest das Geraet die ROM falsch, sieht man es
            // am Vergleich mit der Hash-Liste auf der RA-Seite.
            ESP_LOGW(TAG, "RetroAchievements kennt diese ROM nicht (MD5 %s, %lu Byte).", md5.c_str(),
                     (unsigned long)rom);
            basis::OsscMeldung("Game not on RetroAchievements", "ROM " + md5.substr(0, 16));
            vTaskDelay(pdMS_TO_TICKS(30000));
            return false;
        }

        // Das Set ist die groesste Antwort der Sitzung. Ein Abbruch ist
        // voruebergehend, also mehrfach versuchen statt neu zu hashen.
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
            ESP_LOGE(TAG, "Kein Achievement-Set zu GameID %lld.", *gid);
            basis::OsscMeldung("Achievement set not loaded", "Retrying");
            vTaskDelay(pdMS_TO_TICKS(30000));
            return false;
        }

        Game g = build_game_from_patch(*gid, md5, patch);
        // Das zerlegte Set belegt tausende kleine Bloecke im internen RAM; ohne
        // Freigabe fehlt danach der Platz fuer jede weitere HTTPS-Verbindung.
        patch.reset();
        ESP_LOGI(TAG, "Internes RAM frei %u, groesster Block %u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        if (!g.valid || g.addr_map.empty()) {
            ESP_LOGW(TAG, "Set zu GameID %lld nicht auswertbar.", *gid);
            basis::OsscMeldung("Achievement set not usable", "Retrying");
            vTaskDelay(pdMS_TO_TICKS(30000));
            return false;
        }
        ESP_LOGI(TAG, ">>> SPIEL: %s (GameID %lld), %d Achievements <<<", g.name.c_str(), *gid,
                 (int)g.achievements.size());

        // Sitzung starten (wie RetroArch ueber rcheevos): RA zeigt ab jetzt
        // "spielt gerade" und liefert den Freischaltstand. Bereits
        // Freigeschaltetes wird stillgelegt, sonst bucht das Geraet es erneut.
        spiel_id_ = (uint32_t)*gid;
        spiel_hash_ = md5;
        sitzung_.TokenSetzen(anmeldung_.benutzer, anmeldung_.token);
        sitzung_offen_ = true;
        sitzung_seit_ = xTaskGetTickCount();
        sitzung_versuch_ = sitzung_seit_;
        sitzung_hinweis_ = false;
        for (int v = 1; v <= 3 && sitzung_offen_; ++v) {
            if (!SitzungVersuchen(g) && v < 3) vTaskDelay(pdMS_TO_TICKS(3000));
        }
        // Klappt es nicht, versucht Ueberwachen() es weiter; ohne Fehlertext im
        // Bild, das Spiel laeuft und Buchungen werden ohnehin nachgeholt.
        *aus = std::move(g);
        return true;
    }

    // Startet die RA-Sitzung und uebernimmt den Freischaltstand. Bereits
    // Freigeschaltetes wird stillgelegt, sonst bucht das Geraet es erneut.
    bool SitzungVersuchen(Game& g) {
        core::RaSpiel rs;
        rs.id = spiel_id_;
        rs.hash = spiel_hash_;
        for (const AchievementInfo& a : g.achievements) {
            core::RaAchievement e;
            e.id = (uint32_t)a.id;
            rs.achievements.push_back(e);
        }
        std::string f;
        sitzung_versuch_ = xTaskGetTickCount();
        if (!sitzung_.SitzungStarten(&rs, false, &f)) {
            ESP_LOGW(TAG, "Sitzung nicht gestartet: %s", f.c_str());
            return false;
        }
        int n = 0;
        for (size_t i = 0; i < rs.achievements.size() && i < g.achievements.size(); ++i)
            if (rs.achievements[i].freigeschaltet) {
                g.achievements[i].owned = true;
                g.achievements[i].triggered = true;
            }
        for (const AchievementInfo& a : g.achievements) n += a.triggered ? 1 : 0;
        ESP_LOGI(TAG, "Sitzung gestartet. %d davon sind schon freigeschaltet (Server meldet %d).", n,
                 sitzung_.Gemeldet());
        basis::OsscMeldung(g.name, std::to_string(g.achievements.size()) + " achievements, " +
                                       std::to_string(n) + " unlocked");
        for (const AchievementInfo& a : g.achievements)
            if (!a.owned && !a.unsupported) ESP_LOGI(TAG, "  offen: [%lld] %s", a.id, a.title.c_str());
        sitzung_offen_ = false;
        return true;
    }

    // Achievement-Liste fuer die Anzeige per OSSC-Fernbedienung
    static void ListeMelden(const Game& g) {
        std::vector<basis::OsscEintrag> l;
        l.reserve(g.achievements.size());
        for (const AchievementInfo& a : g.achievements) l.push_back({a.title, a.points, a.triggered, a.desc});
        basis::OsscListe(g.name, l);
    }

    // Hat der Nutzer es schon (z. B. weil der Freischaltstand beim Start nicht
    // kam), ist die Buchung erledigt und nicht fehlgeschlagen.
    static bool SchonFrei(const std::string& f) {
        return f.find("already has") != std::string::npos;
    }

    // Antwort des Servers (kein Netzfehler): wiederholen hilft dann meist nicht.
    static bool Abgelehnt(const std::string& f) {
        return f.find("Verbindung fehlgeschlagen") == std::string::npos &&
               f.find("HTTP 5") == std::string::npos && f.find("HTTP 429") == std::string::npos;
    }

    // Kurzer Grund fuer die Bildzeile (28 Zeichen)
    static std::string KurzGrund(const std::string& f) {
        const size_t p = f.find("ESP_ERR_");
        return (p != std::string::npos ? f.substr(p + 8) : f).substr(0, 28);
    }

    void Buchen(AchievementInfo& ac) {
        std::string f;
        const bool ok = sitzung_.Freischalten((uint32_t)ac.id, spiel_hash_, false, &f);
        if (!ok && SchonFrei(f)) {
            ESP_LOGI(TAG, ">>> ACHIEVEMENT: %s -- war schon freigeschaltet <<<", ac.title.c_str());
        } else if (ok) {
            ESP_LOGI(TAG, ">>> ACHIEVEMENT: %s (%d Punkte) -- gebucht <<<", ac.title.c_str(),
                     ac.points);
        } else {
            offene_.push_back({ac.id, spiel_hash_});
            versuche_[ac.id] = 1;
            ESP_LOGW(TAG, ">>> ACHIEVEMENT: %s (%d Punkte) -- Buchung fehlgeschlagen (%s), %d offen <<<",
                     ac.title.c_str(), ac.points, f.c_str(), (int)offene_.size());
            led::zeige(led::Zustand::Nacharbeit);
            basis::OsscMeldung("Unlock not sent to RA yet", KurzGrund(f));
        }
    }

    // Liest laufend die Werte der beobachteten Adressen und wertet aus. Kehrt
    // zurueck bei Spielwechsel (Mapper weg) oder Trennung.
    void Ueberwachen(mdsnoop::MdSnoop& snoop, Game& g) {
        std::vector<uint32_t> addrs;
        addrs.reserve(g.addr_map.size());
        for (const auto& kv : g.addr_map) addrs.push_back(kv.first);
        try {
            const auto m = snoop.program(addrs);
            snoop.resetMarks();
            ESP_LOGI(TAG, "Blockzuordnung geschrieben: %d Adressen in %d Bloecken.",
                     (int)addrs.size(), (int)m.size());
        } catch (const mdsnoop::SnoopError& e) {
            ESP_LOGE(TAG, "Set passt nicht in den Spiegel: %s", e.what());
            vTaskDelay(pdMS_TO_TICKS(30000));
            return;
        }

        RamMap prev;
        bool prev_da = false;
        int pruef_takt = 0, nachbuch_takt = 0;
        TickType_t ping_zuletzt = xTaskGetTickCount();
        led::zeige(offene_.empty() ? led::Zustand::Bereit : led::Zustand::Nacharbeit);

        while (!Weg()) {
            if (snoop.menuActive()) {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            const std::map<int, std::vector<uint8_t>> blocks = snoop.readAll();
            RamMap ram;
            for (const auto& kv : g.addr_map) {
                const auto off = mdsnoop::wramOffset(kv.first);
                if (!off) { ram[kv.first] = 0; continue; }
                const auto it = blocks.find((int)(*off / mdsnoop::kBlockSize));
                const int idx = (int)(*off % mdsnoop::kBlockSize);
                ram[kv.first] = (it != blocks.end() && idx < (int)it->second.size())
                                    ? it->second[idx] : 0;
            }

            if (prev_da) {
                for (AchievementInfo& ac : g.achievements) {
                    if (ac.triggered || ac.unsupported) continue;
                    if (ac.rt->update(ram, prev)) {
                        ac.triggered = true;
                        led::feier();
                        basis::OsscZeigen(ac.title, ac.desc, ac.points);
                        Buchen(ac);
                        ListeMelden(g);
                    }
                }
            }
            prev = ram;
            prev_da = true;

            // Spielwechsel? Das Build-Byte faellt auf 0, sobald unser Core
            // nicht mehr laeuft; darueber laeuft jeder Spielwechsel.
            if (++pruef_takt >= 120) {
                pruef_takt = 0;
                if (!MapperDa(snoop)) {
                    ESP_LOGW(TAG, "RA-Mapper ist weg - erkenne neu.");
                    return;
                }
            }
            // Offene Buchungen etwa alle 10 s erneut, bis der Server annimmt.
            if (!offene_.empty() && ++nachbuch_takt >= 250) {
                nachbuch_takt = 0;
                const long long id = offene_.front().first;
                std::string f;
                const bool ok = sitzung_.Freischalten((uint32_t)id, offene_.front().second, false, &f);
                const int n = ++versuche_[id];
                bool weg = false;
                if (ok || SchonFrei(f)) {
                    ESP_LOGI(TAG, "Nachgebucht: %lld.", id);
                    weg = true;
                } else if (Abgelehnt(f) && n >= 5) {
                    // Der Server lehnt dauerhaft ab: nicht endlos weiter versuchen.
                    ESP_LOGE(TAG, "RA lehnt %lld ab (%s), gebe nach %d Versuchen auf.", id, f.c_str(), n);
                    basis::OsscMeldung("RA rejected the unlock", KurzGrund(f));
                    weg = true;
                } else {
                    ESP_LOGW(TAG, "Nachbuchen %lld fehlgeschlagen (Versuch %d): %s", id, n, f.c_str());
                }
                if (weg) {
                    offene_.erase(offene_.begin());
                    versuche_.erase(id);
                    if (offene_.empty()) led::zeige(led::Zustand::Bereit);
                }
            }
            // Lebenszeichen alle 2 Minuten, wie RetroArch: sonst endet die
            // Anzeige "spielt gerade" auf der RA-Seite.
            const TickType_t jetzt = xTaskGetTickCount();
            // Sitzung beim Spielstart nicht zustande gekommen: alle 15 s neu.
            if (sitzung_offen_ && jetzt - sitzung_versuch_ >= pdMS_TO_TICKS(15000)) {
                if (SitzungVersuchen(g)) {
                    ListeMelden(g);
                    ping_zuletzt = xTaskGetTickCount();
                } else if (!sitzung_hinweis_ && jetzt - sitzung_seit_ >= pdMS_TO_TICKS(120000)) {
                    sitzung_hinweis_ = true;
                    basis::OsscMeldung("RetroAchievements not reachable", "Still trying in the background");
                }
            }
            if (!sitzung_offen_ && jetzt - ping_zuletzt >= pdMS_TO_TICKS(120000)) {
                ping_zuletzt = jetzt;
                ESP_LOGI(TAG, "Internes RAM frei %u (kleinster Stand %u), groesster Block %u",
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
                if (!sitzung_.Ping(spiel_id_, spiel_hash_, false)) ESP_LOGW(TAG, "Lebenszeichen an RA fehlgeschlagen.");
            }
            vTaskDelay(pdMS_TO_TICKS(16));
        }
    }

    basis::NeuesGeraet geraet_;
    Anmeldung anmeldung_;
    basis::Leitung leitung_;
    volatile bool laeuft_ = false;
    // Bleibt ueber Spielwechsel und Abziehen hinweg bestehen.
    // Offene Buchungen mit dem Hash des Spiels, zu dem sie gehoeren.
    std::vector<std::pair<long long, std::string>> offene_;
    std::map<long long, int> versuche_;   // Buchungsversuche je offenem Achievement
    // Sitzung und Lebenszeichen ueber rcheevos (core/ra.h).
    core::RaClient sitzung_;
    uint32_t spiel_id_ = 0;
    std::string spiel_hash_;
    bool sitzung_offen_ = false;      // Sitzung noch nicht gestartet, wird nachgeholt
    bool sitzung_hinweis_ = false;    // Hinweis im Bild schon gezeigt
    TickType_t sitzung_seit_ = 0, sitzung_versuch_ = 0;
};

}  // namespace

Modul& ModulMegaRaw() {
    static MegaRaw m;
    return m;
}
