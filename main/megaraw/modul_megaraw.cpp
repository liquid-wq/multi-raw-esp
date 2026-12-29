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

#include "basis/app_sitzung.h"
#include "basis/buchung.h"
#include "basis/led_rgb.h"
#include "basis/leitung.h"
#include "basis/ossc.h"
#include "basis/popup_wahl.h"
#include "core/ra.h"
#include "ed_usb.h"
#include "groessenwahl.h"
#include "auswerter.h"
#include "testregion.h"
#include "bildpuffer.h"
#include "setauswahl.h"
#include "wertepruefung.h"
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
#include "richpresence.h"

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
        basis::BuchungAnmelden(a.benutzer, a.token);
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
    // Greift nicht in den laufenden Spielbus ein.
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
                    if (basis::AppHoeren(leitung_, 3000)) basis::AppBedienen(leitung_, false, basis::kModulMegaRaw);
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
        // Das eigene Programm MULTI-RAW ist kein Spiel.
        std::string pfad;
        if (ed.romPfad(&pfad) == 0 && pfad.find("MULTI-RAW.") != std::string::npos) return false;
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

        // Netzfehler sind kein "unbekannt": mehrfach versuchen und melden.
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

    void Buchen(const AchievementInfo& ac) {
        basis::Buchung b;
        b.werkzeug = basis::kModulMegaRaw;
        b.tag = TAG;
        b.id = (uint32_t)ac.id;
        b.hash = spiel_hash_;
        b.titel = ac.title;
        b.punkte = ac.points;
        b.aufgeben = true;
        basis::Buchen(std::move(b));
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
        const bool historie=core && build>=142;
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
        // Auf dem CORE ab 142 bleibt eine einmal beobachtete VBlank-Historie erhalten.
        // Ausgewertet wird nur mit Bildpuffer und Pruefsumme je Bild.
        for(int stufe=0;stufe<2 && !Weg();++stufe){
            const bool post=!hint && stufe==0;
            if((post && build<133) || build<131) continue;
            const char* name=hint?"W+F+H":post?"W+F+P":"W+F";
            try {
                const bool mit=core && build>=137 && !hint && zusatz::verfuegbar();
                hookcopy::Programm p=hookcopy::erzeugeGesichert(hookcopy::Weg::W,addrs,post,hint,mit,build>=137);
                if(s.build()!=build) return false;
                const auto prog=hookcopy::bytes(p), prog2=hookcopy::bytes2(p);
                s.cpyUpload(prog);
                if(!prog2.empty()) s.cpyUpload(prog2,2*hookcopy::kMaxWorte);
                if(s.cpyRead(prog.size())!=prog || popup.hochladen(s,p) ||
                   (!prog2.empty() && s.cpyRead(prog2.size(),2*hookcopy::kMaxWorte)!=prog2))
                    throw mdsnoop::SnoopError("Ruecklesen fehlgeschlagen");
                popup.vorbereiten(s,p);
                s.programRing((p.groesse+63)/64);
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
                s.cpyEnable(true,true,p.rsz,post,hint);
                if(!KopieStatus(s,true)) throw mdsnoop::SnoopError("Einschalten fehlgeschlagen");
                {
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
                    if(a==b || Bildpuffer::diff(stand,nr)>=p.tiefe || !hookcopy::abschnittStimmt(p,bild))
                        throw mdsnoop::SnoopError("Bildzaehler oder Pruefwert ungueltig");
                    if(post || hint) ring.fehler=s.readReg(0xB004,1).at(0);
                }
                popup.aktivieren(p);
                ESP_LOGI(TAG,"Modus %s aktiv (Last %d, Tiefe %d, %u Byte, Pruefsumme %s)",name,p.takte,p.tiefe,unsigned(p.groesse),p.summe?"an":"aus");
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

    // Sehr grosse Sets: nur so viele Achievements, wie zusammen in ein
    // Kopierprogramm mit Pruefsumme passen.
    void SetBegrenzen(Game& g, std::vector<uint32_t>& addrs, bool zweiteBank) {
        auto passt = [&](const std::vector<uint32_t>& a) {
            try {
                hookcopy::erzeugeGesichert(hookcopy::Weg::W, a, true, false, false, zweiteBank);
                return true;
            } catch (const std::exception&) { return false; }
        };
        if (addrs.empty() || passt(addrs)) return;
        std::vector<size_t> nummer;
        std::vector<std::vector<uint32_t>> je;
        for (size_t i = 0; i < g.achievements.size(); ++i) {
            const auto& ac = g.achievements[i];
            if (ac.triggered || ac.unsupported) continue;
            nummer.push_back(i);
            je.push_back(collect_addresses({ac.mem}));
        }
        const auto drin = setauswahl::waehle(je, passt);
        std::set<uint32_t> s;
        size_t k = 0;
        for (size_t i = 0; i < nummer.size(); ++i) {
            if (k < drin.size() && drin[k] == i) { ++k; s.insert(je[i].begin(), je[i].end()); }
            else g.achievements[nummer[i]].unsupported = true;
        }
        ESP_LOGW(TAG, "Set sehr gross: %u von %u Achievements werden ueberwacht.", unsigned(drin.size()), unsigned(je.size()));
        addrs.assign(s.begin(), s.end());
    }

    void Ueberwachen(mdsnoop::MdSnoop& snoop, Game& g) {
        std::vector<uint32_t> addrs;
        addrs.reserve(g.addr_map.size());
        for (const auto& kv : g.addr_map) addrs.push_back(kv.first);
        SetBegrenzen(g, addrs, snoop.build() >= 137);
        RichPresence praesenz;
        std::string rpGrund;
        if (praesenz.laden(g.rp_skript, &rpGrund)) {
            const bool zweite = snoop.build() >= 137;
            const bool mit = zweite && zusatz::verfuegbar();
            auto baue = [&](const std::vector<uint32_t>& a) {
                return hookcopy::erzeugeGesichert(hookcopy::Weg::W, a, true, false, mit, zweite);
            };
            if (rpwahl::aufnehmen(addrs, praesenz.mitZielen(), hookcopy::kZielTakte, baue) ||
                rpwahl::aufnehmen(addrs, praesenz.adressen(), hookcopy::kZielTakte, baue)) {
                ESP_LOGI(TAG, "Rich Presence: %u Adressen.", unsigned(praesenz.adressen().size()));
            } else {
                ESP_LOGW(TAG, "Rich Presence: Set zu gross, Achievements gehen vor.");
                praesenz.leeren();
            }
        } else {
            ESP_LOGW(TAG, "Rich Presence: kein Text, %s.", rpGrund.c_str());
        }
        std::vector<AchievementRuntime*> laufzeiten;
        for (const auto& ac : g.achievements) laufzeiten.push_back(ac.rt.get());
        Auswerter auswerter(addrs, laufzeiten);
        const auto build=snoop.build();
        Bildpuffer ring;
        zusatz::Steuerung popup;
        popup.log=[](const std::string& msg){ ESP_LOGI(TAG,"%s",msg.c_str()); };
        bool offen = basis::BuchungenOffen(basis::kModulMegaRaw) > 0;
        led::zeige(offen ? led::Zustand::Nacharbeit : led::Zustand::Bereit);
        ESP_LOGI(TAG,"%u Adressen in %u Bloecken",unsigned(addrs.size()),
                 unsigned(hookcopy::bloecke(hookcopy::offsets(addrs)).size()));
        const char* geraet=build>=132 ? (snoop.readReg(0xB003,1).at(0)==1 ? "CORE" : "PRO") : "unbekannt";
        ESP_LOGI(TAG,"Spielstart: Geraet %s, Mapper-Build %u, %u Adressen",geraet,unsigned(build),unsigned(addrs.size()));
        std::string kopieGrund;
        // Ohne Bildpuffer mit Pruefsumme wird nichts ausgewertet. Der Grund kann
        // voruebergehend sein (Titelbild, Ladephase), deshalb immer wieder neu.
        for (int versuch = 0; !KopieEinrichten(snoop, addrs, ring, popup, &kopieGrund); ++versuch) {
            if (Weg() || !MapperDa(snoop) || snoop.build() != build) return;
            popup.aus();
            if (versuch == 0)
                ESP_LOGW(TAG, "Noch keine gesicherten Werte - keine Auswertung, neuer Versuch folgt: %s", kopieGrund.c_str());
            for (int i = 0; i < std::min(15 * (versuch + 1), 60); ++i) {
                vTaskDelay(pdMS_TO_TICKS(1000));
                if (Weg() || !MapperDa(snoop)) return;
            }
        }
        std::vector<uint8_t> werte(addrs.size(), 0);
        std::vector<uint32_t> lage;
        for (auto a : addrs) lage.push_back(ring.p.lage.at(a & 65535));
        const int regionsPlatz = auswerter.platz(ra_byte_to_phys(kRegionsbyte));
        uint32_t rechenBilder = 0, rechenMax = 0;
        uint64_t rechenSumme = 0;
        auto protokoll=[](const std::string& z){ESP_LOGI(TAG,"%s",z.c_str());};
        bool testNtsc = basis::TestregionNtsc();
        if (testNtsc) protokoll("Testregion NTSC: RA FFF9 Bit6 vor Auswertung geloescht.");
        TickType_t statistik=xTaskGetTickCount();
        unsigned luecken=0;
        size_t musterGezeigt=0;
        {
            std::string z;
            for(const auto& t:ring.p.summenteile) z+=" "+std::to_string(t.pos)+"/"+std::to_string(t.laenge);
            ESP_LOGI(TAG,"Abschnitt: Stapel %u, Summe %u, Marke %u, gesichert %d, Teile%s",unsigned(ring.p.spPos),
                     unsigned(ring.p.summePos),unsigned(ring.p.pruefPos),int(ring.p.gesichert),z.c_str());
        }
        int pruef_takt = 0;
        Wertepruefung pruefung(addrs.size());
        std::vector<uint8_t> davor(addrs.size(), 0);
        struct RpZugriff { const Auswerter* auswerter; const std::vector<uint8_t>* werte; } rpZugriff{&auswerter, &werte};
        auto rpLesen = [](uint32_t phys, void* ud) -> int {
            const auto* z = static_cast<const RpZugriff*>(ud);
            const int p = z->auswerter->platz(phys);
            return p < 0 ? -1 : (*z->werte)[p];
        };
        std::string rpZuletzt;
        unsigned einzelne = 0, gemeldet = 0;
        // Zweite Lesung desselben Abschnitts: weicht sie ab, lag es an der
        // Uebertragung, sonst stand der Wert so im Puffer.
        auto nochmal = [&](int nr, size_t platz) -> int {
            const Bytes b = snoop.readRing(nr, ring.p.abschnitt, ring.p.groesse);
            return lage[platz] < b.size() ? int(b[lage[platz]]) : -1;
        };
        // Erstes Lebenszeichen mit Rich Presence nach 30 s, danach alle 2 Minuten.
        TickType_t ping_zuletzt = xTaskGetTickCount() - pdMS_TO_TICKS(90000);
        led::zeige(offen ? led::Zustand::Nacharbeit : led::Zustand::Bereit);

        while (!Weg()) {
            if (snoop.menuActive()) {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            popup.takt(snoop);
            std::vector<size_t> ausgeloeste;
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
                auswerter.beginne(werte.data());
                praesenz.bild(rpLesen, &rpZugriff);
                for(size_t i=0;i<g.achievements.size();++i){
                    auto& ac=g.achievements[i];
                    if(ac.triggered || ac.unsupported) continue;
                    if(auswerter.pruefe(i)){
                        ac.triggered=true;
                        ausgeloest=true;
                        ESP_LOGI(TAG,"Ausgeloest [%lld] %s",ac.id,ac.title.c_str());
                        ausgeloeste.push_back(i);
                        // Ob hier oder ueber das OSSC, waehlt der Nutzer.
                        if (basis::PopupImSpiel(basis::PopupWahl(basis::kModulMegaRaw), basis::OsscDa()))
                            popup.freigeschaltet(ac.title);
                        led::feier();
                        basis::OsscZeigen(ac.title,ac.desc,ac.points);
                        Buchen(ac);
                        ListeMelden(g);
                    }
                }
                if (!ausgeloest) {
                    const uint32_t us = (uint32_t)(esp_timer_get_time() - rechenStart);
                    ++rechenBilder;
                    rechenSumme += us;
                    rechenMax = std::max(rechenMax, us);
                }
            };
            {
                ring.lesen(snoop,[]{return esp_timer_get_time()/1000.0;},popup.beschaeftigt(),[&](const Bytes& bild,int fehlend,int still){
                    if(fehlend){
                        auswerter.luecke(fehlend);
                        ++luecken;
                    }
                    if(still) auswerter.stillstand(still,davor.data());
                    for(size_t i=0;i<lage.size();++i) werte[i]=bild.at(lage[i]);
                    auswerten();
                    for (size_t n : ausgeloeste) {
                        std::string z;
                        int anzahl = 0;
                        for (uint32_t a : collect_addresses({g.achievements[n].mem})) {
                            const int pl = auswerter.platz(a);
                            if (pl < 0 || ++anzahl > 16) continue;
                            char teil[40];
                            std::snprintf(teil, sizeof(teil), " %04X=%02X/%02X/%02X", unsigned(a & 65535),
                                          unsigned(davor[pl]), unsigned(werte[pl]), unsigned(nochmal(ring.zuletzt, pl) & 0xFF));
                            z += teil;
                        }
                        ESP_LOGI(TAG, "Werte [%lld] (davor/jetzt/zweite Lesung):%s", g.achievements[n].id, z.c_str());
                    }
                    ausgeloeste.clear();
                    if (fehlend) pruefung.neuBeginnen();
                    for (const auto& f : pruefung.bild(werte)) {
                        ++einzelne;
                        if (++gemeldet > 40) continue;
                        ESP_LOGW(TAG, "Einzelwert %04X: %02X, ein Bild lang %02X, zweite Lesung %02X",
                                 unsigned(addrs[f.platz] & 65535), unsigned(f.ruhig), unsigned(f.abweichend),
                                 unsigned(nochmal((ring.zuletzt + 127) & 127, f.platz) & 0xFF));
                    }
                    davor = werte;
                });
                if(xTaskGetTickCount()-statistik>=pdMS_TO_TICKS(30000)){
                    statistik=xTaskGetTickCount();
                    ESP_LOGI(TAG,"Bildpuffer: %u gueltig, %u verworfen gesamt: alt=%u Summe=%u Stapel=%u Sperre=%u unklar=%u",
                             ring.gut,ring.verworfen,ring.alt,ring.summe,ring.stapel,ring.gesperrt,ring.unklar);
                    ESP_LOGI(TAG,"Auswertung: %u us je Bild, laengste %u us",
                             unsigned(rechenBilder?rechenSumme/rechenBilder:0),unsigned(rechenMax));
                    ESP_LOGI(TAG,"Pausen: laengste %u ms, Luecken: %u, Ueberlast: %u Bilder",
                             unsigned(ring.pauseMax),luecken,ring.ueberlast);
                    ESP_LOGI(TAG,"Einzelwerte: %u",einzelne);
                    ESP_LOGI(TAG,"Verworfen: %u ohne Marke, %u falsche Summe, %u uneinig",
                             ring.ohneMarke,ring.falscheSumme,ring.uneinig);
                    for(;musterGezeigt<ring.muster.size();++musterGezeigt){
                        const auto& m=ring.muster[musterGezeigt];
                        auto hex=[](const Bytes& b){
                            std::string z; char t[3];
                            for(uint8_t x:b){std::snprintf(t,sizeof(t),"%02X",unsigned(x)); z+=t;}
                            return z;
                        };
                        ESP_LOGI(TAG,"Muster %u: Marke fehlt %d, Summe falsch %d, ungleich %d",unsigned(musterGezeigt),
                                 m.ohneMarke,m.falscheSumme,m.ungleich);
                        ESP_LOGI(TAG,"  erste  %s",hex(m.erste).c_str());
                        ESP_LOGI(TAG,"  letzte %s",hex(m.letzte).c_str());
                    }
                    ring.pauseMax=0;
                    rechenBilder=rechenMax=0; rechenSumme=0;
                }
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
            // Gebucht wird im Hintergrund; hier nur die Anzeige am Board.
            if (const int n = basis::BuchungenOffen(basis::kModulMegaRaw); (n > 0) != offen) {
                offen = n > 0;
                led::zeige(offen ? led::Zustand::Nacharbeit : led::Zustand::Bereit);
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
                const std::string rp = praesenz.text(rpLesen, &rpZugriff);
                if (!rp.empty() && rp != rpZuletzt) ESP_LOGI(TAG, "Rich Presence: %s", rp.c_str());
                rpZuletzt = rp;
                basis::LebenszeichenSenden({TAG, spiel_id_, spiel_hash_, rp});
            }
            vTaskDelay(pdMS_TO_TICKS(8));
        }
    }

    basis::NeuesGeraet geraet_;
    Anmeldung anmeldung_;
    basis::Leitung leitung_;
    volatile bool laeuft_ = false;
    // Sitzung ueber rcheevos (core/ra.h).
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