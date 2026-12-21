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
#include "auswerter.h"
#include "testregion.h"
#include "bildpuffer.h"
#include "basis/zugang.h"
#include "interruptwahl.h"
#include "zusatz.h"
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
        // 32 KByte wie der Haupttask: TLS und Ausnahmen.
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
        // Der Mapper uebernimmt den Vektor $78 (B005) erst beim ersten
        // VBlank-Interrupt des Spiels; vorher passt der Vergleich mit der
        // Datei nicht. Manche Spiele schalten den VBlank am Anfang ab. Laeuft
        // ein Spiel ganz ohne VBlank, bleibt der Hash im Mapper wie bisher.
        const int vb = AufVblankWarten(snoop, 5000, 20000);
        if (vb < 0) return false;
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

    // Wartet, bis das Kopierprogramm-Steuerbyte (B00D) den gewuenschten Stand
    // meldet: Bit 2 = laeuft. Beim Abschalten auch Bit 7 (ausstehender Lauf).
    bool KopieStatus(mdsnoop::MdSnoop& snoop, bool wirksam) {
        const TickType_t start = xTaskGetTickCount();
        while (xTaskGetTickCount()-start < pdMS_TO_TICKS(1000)) {
            const uint8_t s = snoop.cpyStatus();
            if (wirksam ? (s & 0x04) != 0 : (s & 0x84) == 0) return true;
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        return false;
    }

    // Wartet, bis der VBlank-Zaehler sich bewegt. Manche Spiele schalten den
    // VBlank-Interrupt nach dem Start, auf dem Titelbild oder im Menue ab
    // (Thunder Force IV); ein Kopierprogramm, das in dieser Zeit
    // eingeschaltet wird, wird nie wirksam. Spiele ganz ohne VBlank-Interrupt
    // (z. B. Moonwalker) laufen dagegen mit HBlank: zaehlt nur der HBlank
    // ueber laengere Zeit (ohneVblankMs), wird nicht weiter gewartet.
    // 1: VBlank kommt, 0: Spiel laeuft ohne VBlank, 2: maxMs abgelaufen,
    // -1: Spiel verlassen/getrennt.
    // maxMs > 0: hoechstens so lange warten (Rueckgabe 2).
    int AufVblankWarten(mdsnoop::MdSnoop& snoop, int ohneVblankMs, int maxMs = 0) {
        std::vector<uint8_t> a = snoop.readReg(mdsnoop::kVblankOffset, 2);
        std::vector<uint8_t> h = snoop.readReg(mdsnoop::kHintOffset, 1);
        bool gemeldet = false;
        int nurHblankMs = 0, hStillMs = 0;
        for (int i = 0;; ++i) {
            if (Weg()) return -1;
            vTaskDelay(pdMS_TO_TICKS(100));
            const std::vector<uint8_t> b = snoop.readReg(mdsnoop::kVblankOffset, 2);
            if (b != a) return 1;
            a = b;
            const std::vector<uint8_t> h2 = snoop.readReg(mdsnoop::kHintOffset, 1);
            // Der Zaehler ist ein Byte und laeuft schnell um; ein einzelner
            // gleicher Wert heisst nicht, dass der HBlank steht. Erst nach 1 s
            // ohne jede Aenderung neu zaehlen.
            if (h2 != h) {
                nurHblankMs += 100;
                hStillMs = 0;
            } else if ((hStillMs += 100) >= 1000) {
                nurHblankMs = 0;
            }
            h = h2;
            if (nurHblankMs >= ohneVblankMs) {
                ESP_LOGI(TAG, "Spiel laeuft ohne VBlank-Interrupt.");
                return 0;
            }
            if (maxMs > 0 && (i + 1) * 100 >= maxMs) return 2;
            if (i % 20 == 19) {
                if (!MapperDa(snoop)) return -1;
                if (!gemeldet) {
                    ESP_LOGI(TAG, "Werte-Auslesung: warte, bis das Spiel laeuft ...");
                    gemeldet = true;
                }
            }
        }
    }

    bool KopieEinrichten(mdsnoop::MdSnoop& s,const std::vector<uint32_t>& addrs,
                          Bildpuffer& ring,zusatz::Steuerung& popup,std::string* grund=nullptr) {
        auto begruenden=[&](const std::string& text){if(grund)*grund=text;};
        begruenden("Kopierprogramm nicht eingerichtet");
        const int build=s.build();
        if(build<128) { begruenden("Mapper-Build unter 128"); return false; }
        const bool core=build>=132 && s.readReg(0xB003,1).at(0)==1;
        const bool historie=core && build==142;
        using IW=interruptwahl::Weg;
        interruptwahl::Wahl wahl;
        auto pause=[](int ms){vTaskDelay(pdMS_TO_TICKS(ms));};
        auto probe=[&](){
            interruptwahl::Probe p;
            const auto status=s.readReg(0xB001,1);
            const auto v=s.readReg(0xB00A,2);
            const auto h=s.readReg(0xD0F7,1);
            p.gueltig=status.size()==1 && v.size()==2 && h.size()==1 && !(status[0]&0xc0);
            if(p.gueltig){p.status=status[0]; p.h=h[0]; p.v=v[0]*256+v[1];}
            return p;
        };
        auto waehlen=[&](){
            bool da=true;
            unsigned zaehler=0;
            return interruptwahl::Warten(wahl,probe,[]{return uint64_t(esp_timer_get_time()/1000);},
                [&](){pause(100); if(++zaehler%10==0) da=s.build()==build;},
                [&](){return da && !Weg();});
        };
        auto aus=[&](){
            s.cpyEnable(false);
            if(!KopieStatus(s,false)) throw mdsnoop::SnoopError("Kopierprogramm noch aktiv");
            popup.aus();
        };
        aus();
        bool hint=false;
        if(historie){
            const auto start=esp_timer_get_time();
            auto weg=waehlen();
            if(weg==IW::Abbruch) return false;
            hint=weg==IW::HBlank;
            ESP_LOGI(TAG,"Interruptwahl B001: %s (%d ms)",hint?"H":"V",int((esp_timer_get_time()-start)/1000));
        }else if(build>=135){
            const int vb=AufVblankWarten(s,60000,60000);
            if(vb<0) return false;
            if(vb!=1){
                const auto a=probe();
                pause(300);
                const auto b=probe();
                hint=a.gueltig && b.gueltig && a.v==b.v && a.h!=b.h;
            }
        }
        // Auf CORE 142 bleibt eine einmal beobachtete VBlank-Historie erhalten.
        for(int stufe=0;stufe<3 && !Weg();++stufe){
            const bool post=!hint && stufe==0, ringAn=stufe<2;
            if((post && build<133) || (ringAn && build<131)) continue;
            const char* name=hint?"W+F+H":post?"W+F+P":ringAn?"W+F":"W";
            try {
                hookcopy::Programm p;
                bool mit=core && build>=137 && !hint && zusatz::verfuegbar();
                auto erzeuge=[&](bool an){
                    return hookcopy::erzeuge(hookcopy::Weg::W,addrs,ringAn,post,hint,an,true);
                };
                try {p=erzeuge(mit);}
                catch(const hookcopy::HookCopyError&){if(!mit)throw; p=erzeuge(false);}
                if(p.takte>(ringAn?hookcopy::kMaxTakteRing:hookcopy::kMaxTakte))
                    throw mdsnoop::SnoopError("Last zu hoch");
                if(s.build()!=build) return false;
                const auto prog=hookcopy::bytes(p);
                s.cpyUpload(prog);
                if(s.cpyRead(prog.size())!=prog || popup.hochladen(s,p))
                    throw mdsnoop::SnoopError("Ruecklesen fehlgeschlagen");
                popup.vorbereiten(s,p);
                if(ringAn) s.programRing((p.groesse+63)/64);
                else s.program(addrs);
                s.resetMarks();
                pause(50);
                if(historie){
                    const auto weg=waehlen();
                    if(weg==IW::Abbruch) return false;
                    if((weg==IW::HBlank)!=hint){
                        hint=weg==IW::HBlank;
                        popup.aus();
                        stufe=-1;
                        continue;
                    }
                }else if(hint){
                    auto h=s.readReg(0xD0F7,1);
                    while(!Weg() && s.build()==build && h==s.readReg(0xD0F7,1)) pause(100);
                }else if(AufVblankWarten(s,60000,60000)!=1) { begruenden("Kein VBlank innerhalb der Wartezeit"); break; }
                if(Weg() || s.build()!=build) return false;
                s.cpyEnable(true,ringAn,p.rsz,post,hint);
                if(!KopieStatus(s,true)) throw mdsnoop::SnoopError("Einschalten fehlgeschlagen");
                if(ringAn){
                    if((s.cpyStatus()&0x78)!=(8|(p.rsz<<4)|(post?64:0)))
                        throw mdsnoop::SnoopError("Bildpuffer nicht wirksam");
                    int a=0,b=0;
                    for(int i=0;i<3;i++){
                        pause(i?500:200);
                        a=s.ringStatus()&127;
                        pause(i?300:100);
                        b=s.ringStatus()&127;
                        if(a!=b) break;
                    }
                    const int nr=(b+127)&127;
                    auto bild=s.readRing(nr,p.abschnitt,p.groesse);
                    int stand=s.ringStatus()&127;
                    if(a==b || Bildpuffer::diff(stand,nr)>=p.tiefe || bild.size()<p.groesse ||
                       bild[p.pruefPos]*256+bild[p.pruefPos+1]!=hookcopy::kPruefwert)
                        throw mdsnoop::SnoopError("Bildzaehler oder Pruefwert ungueltig");
                    if(post || hint) ring.fehler=s.readReg(0xB004,1).at(0);
                }else{
                    pause(200);
                    auto adr=0xff0000u|p.pruefOff;
                    auto b=s.read(adr,2);
                    if(b.at(0)*256+b.at(1)!=hookcopy::kPruefwert || !s.written(adr) || !s.written(adr+1))
                        throw mdsnoop::SnoopError("Pruefwert oder Marken fehlen");
                }
                popup.aktivieren(p);
                ESP_LOGI(TAG,"Modus %s aktiv (Last %d, Tiefe %d, %u Byte)",name,p.takte,p.tiefe,unsigned(p.groesse));
                ring.p=std::move(p);
                return true;
            }catch(const std::exception& e){
                ESP_LOGW(TAG,"Modus %s: %s",name,e.what());
                begruenden(std::string(name)+": "+e.what());
                if(Weg() || s.build()!=build) return false;
                aus();
            }
            if(hint) break;
        }
        return false;
    }

    void Ueberwachen(mdsnoop::MdSnoop& snoop, Game& g) {
        std::vector<uint32_t> addrs;
        addrs.reserve(g.addr_map.size());
        for (const auto& kv : g.addr_map) addrs.push_back(kv.first);
        std::vector<const Auswerter::Bedingungen*> bedingungen;
        for (const auto& ac : g.achievements) bedingungen.push_back(&ac.rt->gruppen());
        Auswerter auswerter(addrs, bedingungen);
        const auto build=snoop.build();
        Bildpuffer ring;
        zusatz::Steuerung popup;
        popup.log=[](const std::string& msg){ ESP_LOGI(TAG,"%s",msg.c_str()); };
        led::zeige(offene_.empty() ? led::Zustand::Bereit : led::Zustand::Nacharbeit);
        ESP_LOGI(TAG,"%u Adressen in %u Bloecken",unsigned(addrs.size()),
                 unsigned(hookcopy::bloecke(hookcopy::offsets(addrs)).size()));
        const char* geraet=build>=132 ? (snoop.readReg(0xB003,1).at(0)==1 ? "CORE" : "PRO") : "unbekannt";
        ESP_LOGI(TAG,"Spielstart: Geraet %s, Mapper-Build %u, %u Adressen",geraet,unsigned(build),unsigned(addrs.size()));
        std::string kopieGrund;
        if(!KopieEinrichten(snoop,addrs,ring,popup,&kopieGrund)){
            if(Weg() || !MapperDa(snoop) || snoop.build()!=build) return;
            popup.aus();
            snoop.program(addrs);
            snoop.resetMarks();
            ESP_LOGI(TAG,"Werte-Auslesung: Standardverfahren (Mitschnitt): %s.",kopieGrund.c_str());
        }
        std::vector<uint8_t> werte(addrs.size(), 0);
        std::vector<uint32_t> lage;
        if (ring.p.ring)
            for (auto a : addrs) lage.push_back(ring.p.lage.at(a & 65535));
        const int regionsPlatz = auswerter.platz(ra_byte_to_phys(kRegionsbyte));
        uint32_t rechenBilder = 0, rechenMax = 0;
        uint64_t rechenSumme = 0;
        auto protokoll=[](const std::string& z){ESP_LOGI(TAG,"%s",z.c_str());};
        bool testNtsc = basis::TestregionNtsc();
        if (testNtsc) protokoll("Testregion NTSC: RA FFF9 Bit6 vor Auswertung geloescht.");
        TickType_t statistik=xTaskGetTickCount();
        int pruef_takt = 0, nachbuch_takt = 0;
        TickType_t ping_zuletzt = xTaskGetTickCount();
        led::zeige(offene_.empty() ? led::Zustand::Bereit : led::Zustand::Nacharbeit);

        while (!Weg()) {
            if (snoop.menuActive()) {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            popup.takt(snoop);
            auto auswerten=[&](){
                const int64_t rechenStart = esp_timer_get_time();
                bool ausgeloest = false;
                const bool neuNtsc = basis::TestregionNtsc();
                if (neuNtsc != testNtsc) {
                    testNtsc = neuNtsc;
                    auswerter.vorgaengerVergessen();
                    auswerter.trefferLoeschen();
                    protokoll(testNtsc ? "Testregion NTSC aktiv" : "Testregion Original aktiv");
                }
                TestregionAnwenden(werte.data(), regionsPlatz, testNtsc);
                if(auswerter.beginne(werte.data())){
                    for(size_t i=0;i<g.achievements.size();++i){
                        auto& ac=g.achievements[i];
                        if(ac.triggered || ac.unsupported) continue;
                        if(auswerter.pruefe(i)){
                            ac.triggered=true;
                            ausgeloest=true;
                            ESP_LOGI(TAG,"Ausgeloest [%lld] %s",ac.id,ac.title.c_str());
                            popup.freigeschaltet(ac.title);
                            led::feier();
                            basis::OsscZeigen(ac.title,ac.desc,ac.points);
                            Buchen(ac);
                            ListeMelden(g);
                        }
                    }
                }
                auswerter.beende();
                if (!ausgeloest) {
                    const uint32_t us = (uint32_t)(esp_timer_get_time() - rechenStart);
                    ++rechenBilder;
                    rechenSumme += us;
                    rechenMax = std::max(rechenMax, us);
                }
            };
            if(ring.p.ring){
                ring.lesen(snoop,esp_timer_get_time()/1000,[&](const Bytes& bild,bool luecke){
                    if(luecke) auswerter.trefferLoeschen();
                    for(size_t i=0;i<lage.size();++i) werte[i]=bild.at(lage[i]);
                    auswerten();
                });
                if(xTaskGetTickCount()-statistik>=pdMS_TO_TICKS(30000)){
                    statistik=xTaskGetTickCount();
                    ESP_LOGI(TAG,"Bildpuffer: %u gueltig, %u verworfen gesamt: alt=%u kurz=%u Marke=%u Stapel=%u Sperre=%u",
                             ring.gut,ring.verworfen,ring.alt,ring.kurz,ring.falsch,ring.stapel,ring.gesperrt);
                    ESP_LOGI(TAG,"Auswertung: %u us je Bild, laengste %u us",
                             unsigned(rechenBilder?rechenSumme/rechenBilder:0),unsigned(rechenMax));
                    rechenBilder=rechenMax=0; rechenSumme=0;
                }
            }else{
                const std::map<int, std::vector<uint8_t>> blocks = snoop.readAll();
                for (size_t i = 0; i < addrs.size(); ++i) {
                    werte[i] = 0;
                    const auto off = mdsnoop::wramOffset(addrs[i]);
                    if (!off) continue;
                    const auto it = blocks.find((int)(*off / mdsnoop::kBlockSize));
                    const size_t idx = *off % mdsnoop::kBlockSize;
                    if (it != blocks.end() && idx < it->second.size()) werte[i] = it->second[idx];
                }
                auswerten();
            }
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
            vTaskDelay(pdMS_TO_TICKS(ring.p.ring ? 8 : 16));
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