// RAW-TURN auf dem Geraet: SAROO ueber einen USB-Seriell-Wandler an J2.
//
// Ablauf wie im Werkzeug am PC (main.cpp Logik(), connection.cpp,
// ra_session.cpp), ohne Oberflaeche:
//  1. Die SAROO schickt den Disc-Kopf (GAME_INFO). Daraus Kennung, Titel und
//     RA-Pruefsumme (MD5 ueber die 512 Byte).
//  2. RetroAchievements liefert Spiel, Set und Freischaltstand.
//  3. Liefert der Hook keine Werte, geht ein Hook-Satz an die SAROO. Sie legt
//     ihn auf ihrer Karte ab; wirksam ab dem naechsten Start des Spiels.
//  4. Das Aenderungsprotokoll (TYPE_PROT) bringt jedes Bild der Konsole; die
//     rcheevos-Laufzeit wertet Bild fuer Bild aus.
//  5. Freischaltungen gehen ueber eine eigene Aufgabe ans Netz, mit
//     Warteschlange, falls das WLAN gerade weg ist.
//
// Zwei Aufgaben: "rt_leitung" besitzt Leitung, Zustand und Laufzeit; "rt_netz"
// macht alles, was auf RetroAchievements wartet. So stauen sich waehrend
// einer langsamen Anfrage keine Daten der Konsole.

#include "modul.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "basis/led_rgb.h"
#include "basis/ossc.h"
#include "basis/leitung.h"
#include "core/mailbox.h"
#include "core/protocol.h"
#include "core/ra.h"
#include "core/setup.h"

extern "C" {
#include "rc_consoles.h"
#include "rc_runtime.h"
#include "rc_runtime_types.h"
}

#ifndef CONFIG_RA_HARDCORE
#define CONFIG_RA_HARDCORE 0
#endif

namespace {

const char* TAG = "RAW-TURN";

constexpr uint32_t kBaud = 1000000;   // 1 000 000, 8N1

uint32_t JetztMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

// Physische SH-2-Adresse -> RA-Adresse, aus rcheevos' eigener Tabelle.
bool NachRaAdresse(uint32_t phys, uint32_t* ra) {
    const rc_memory_regions_t* mr = rc_console_memory_regions(RC_CONSOLE_SATURN);
    if (!mr) return false;
    for (uint32_t i = 0; i < mr->num_regions; ++i) {
        const rc_memory_region_t& r = mr->region[i];
        const uint32_t laenge = r.end_address - r.start_address + 1;
        if (phys >= r.real_address && phys < r.real_address + laenge) {
            *ra = r.start_address + (phys - r.real_address);
            return true;
        }
    }
    return false;
}

enum class NetzArt : uint8_t { SpielLaden, Freischalten, Ende };

struct NetzAuftrag {
    NetzArt art;
    uint32_t id;
    bool hardcore;
    char md5[33];
    char kennung[17];
};

struct OffeneBuchung {
    uint32_t id;
    std::string hash;
    bool hardcore;
};

class RawTurn : public Modul {
public:
    const char* Name() const override { return "RAW-TURN"; }

    bool PasstZu(uint16_t vid, uint16_t pid) const override {
        // Dieselben Wandler, die RAW-TURN am PC kennt (main.cpp PasstZu).
        static const uint16_t kWandler[][2] = {
            {0x1A86, 0x7523}, {0x1A86, 0x5523}, {0x1A86, 0x55D4}, {0x0403, 0x6001},
            {0x0403, 0x6015}, {0x10C4, 0xEA60},
        };
        for (const auto& w : kWandler)
            if (w[0] == vid && w[1] == pid) return true;
        return false;
    }

    bool Starten(const basis::NeuesGeraet& g, const Anmeldung& a) override {
        if (laeuft_) return false;
        geraet_ = g;
        anmeldung_ = a;
        if (!netz_auftraege_) netz_auftraege_ = xQueueCreate(16, sizeof(NetzAuftrag));
        if (!sperre_) sperre_ = xSemaphoreCreateMutex();
        if (!netz_fertig_) netz_fertig_ = xSemaphoreCreateBinary();
        xQueueReset(netz_auftraege_);
        laeuft_ = true;
        if (xTaskCreatePinnedToCore(&RawTurn::LeitungAufgabe, "rt_leitung", 12288, this, 6,
                                    nullptr, 1) != pdPASS) {
            laeuft_ = false;
            return false;
        }
        return true;
    }

    bool Laeuft() const override { return laeuft_; }

    bool Uebernimmt(const basis::NeuesGeraet& g) override {
        if (!wartet_wieder_ || g.vid != geraet_.vid || g.pid != geraet_.pid) return false;
        wieder_ = g;
        wieder_da_ = true;
        return true;
    }

private:
    // --- Aufgabe Leitung ----------------------------------------------------

    static void LeitungAufgabe(void* arg) {
        static_cast<RawTurn*>(arg)->LeitungSchleife();
        vTaskDelete(nullptr);
    }

    void LeitungSchleife() {
        std::string fehler;
        if (!leitung_.Oeffnen(geraet_.vid, geraet_.pid, geraet_.adresse, kBaud, &fehler)) {
            ESP_LOGE(TAG, "Wandler nicht nutzbar: %s", fehler.c_str());
            basis::OsscMeldung("SAROO not usable", fehler.substr(0, 28));
            led::zeige(led::Zustand::Fehler);
            laeuft_ = false;
            return;
        }
        ESP_LOGI(TAG, "Verbunden mit der SAROO (%04X:%04X @ %lu).", geraet_.vid, geraet_.pid,
                 (unsigned long)kBaud);
        basis::OsscMeldung("SAROO connected", "Waiting for a game", true);
        led::zeige(led::Zustand::WartetAufSpiel);

        ZustandZuruecksetzen();
        netz_ende_ = false;
        xSemaphoreTake(netz_fertig_, 0);
        if (xTaskCreatePinnedToCore(&RawTurn::NetzAufgabe, "rt_netz", 20480, this, 4,
                                    nullptr, 0) != pdPASS) {
            ESP_LOGE(TAG, "Netz-Aufgabe nicht startbar.");
            leitung_.Schliessen();
            laeuft_ = false;
            return;
        }

        static uint8_t puffer[2048];
        uint32_t uhr_zuletzt = 0;
        bool stumm_gemeldet = false;
        const uint32_t begonnen = JetztMs();

        while (true) {
            const int n = leitung_.Lesen(puffer, sizeof(puffer), 20);
            if (n < 0) {
                if (WiederVerbinden()) continue;
                break;
            }
            if (n > 0) {
                std::vector<core::Frame> frames = parser_.Fuettern(puffer, (size_t)n);
                if (!parser_.klartext.empty()) {
                    Klartext(parser_.klartext);
                    parser_.klartext.clear();
                }
                parser_.crc_proben.clear();
                for (const core::Frame& f : frames) RahmenBehandeln(f);
            }

            SpielUebernehmen();
            HookPruefen();
            LedSetzen();

            const uint32_t jetzt = JetztMs();
            MessungMelden(jetzt);
            // Uhrzeit an das Geraet, alle zehn Sekunden. Die Saturn nimmt sie
            // fuer Datum und Uhrzeit eines Speicherstands.
            if (uhr_zuletzt == 0 || jetzt - uhr_zuletzt >= 10000) {
                const std::vector<uint8_t> r = core::BaueUhrJetzt();
                if (leitung_.Schreiben(r.data(), r.size())) uhr_zuletzt = jetzt | 1u;
            }
            if (!stumm_gemeldet && parser_.frames_ok == 0 && jetzt - begonnen > 10000) {
                stumm_gemeldet = true;
                ESP_LOGW(TAG, "Seit 10 s kein gueltiger Rahmen. Laeuft die gepatchte "
                              "Firmware, und ist der Wandler an J2 (T/R/G) angeschlossen?");
            }
        }

        ESP_LOGI(TAG, "SAROO getrennt, Modul endet.");
        basis::OsscListe("", {});
        NetzAuftrag e = {};
        e.art = NetzArt::Ende;
        netz_ende_ = true;
        xQueueSend(netz_auftraege_, &e, pdMS_TO_TICKS(100));
        xSemaphoreTake(netz_fertig_, pdMS_TO_TICKS(60000));
        leitung_.Schliessen();
        LaufzeitAbbauen();
        laeuft_ = false;
    }

    // Kurzer Abriss, etwa durch einen Wackler am Kabel: Der Wandler meldet sich
    // nach Bruchteilen einer Sekunde neu. Spiel und Freischaltstand bleiben,
    // nur die Uebertragung beginnt neu.
    bool WiederVerbinden() {
        const uint32_t t0 = JetztMs();
        wieder_da_ = false;
        wartet_wieder_ = true;
        leitung_.Schliessen();
        while (!wieder_da_ && JetztMs() - t0 < 4000) vTaskDelay(pdMS_TO_TICKS(20));
        wartet_wieder_ = false;
        if (!wieder_da_) return false;
        geraet_ = wieder_;
        std::string fehler;
        if (!leitung_.Oeffnen(geraet_.vid, geraet_.pid, geraet_.adresse, kBaud, &fehler)) {
            ESP_LOGW(TAG, "Wiederverbinden ging nicht: %s", fehler.c_str());
            return false;
        }
        const auto gut = parser_.frames_ok;
        const auto kaputt = parser_.frames_crc_fehler;
        parser_ = core::FrameParser();
        parser_.frames_ok = gut;
        parser_.frames_crc_fehler = kaputt;
        kopf_.Zuruecksetzen();
        sammler_.clear();
        sammel_bekannt_ = false;
        prot_offen_.clear();
        prot_luecke_ = true;
        hook_sendet_ = false;
        klartext_zeile_.clear();
        klartext_rest_ = false;
        ++abrisse_;
        ESP_LOGW(TAG, "Verbindung war kurz weg, nach %lu ms wieder da (Abriss %d). Das Spiel laeuft weiter.",
                 (unsigned long)(JetztMs() - t0), abrisse_);
        return true;
    }

    void ZustandZuruecksetzen() {
        abrisse_ = 0;
        parser_ = core::FrameParser();
        kopf_.Zuruecksetzen();
        kennung_.clear();
        titel_.clear();
        md5_.clear();
        SpielZustandVergessen();
    }

    // Alles, was zum laufenden Spiel gehoert. Bei Spielwechsel und Trennung.
    void SpielZustandVergessen() {
        LaufzeitAbbauen();
        spiel_ = core::RaSpiel();
        spiel_geladen_ = false;
        sammler_.clear();
        sammel_bekannt_ = false;
        letzte_.clear();
        zaehler_bekannt_ = false;
        nach_wechsel_ = true;
        wechsel_zaehler_bekannt_ = false;
        hook_je_geliefert_ = false;
        hook_zuletzt_ = 0;
        hook_wartet_seit_ = 0;
        hook_angenommen_ = false;
        gesendete_sperre_ = false;
        status_da_ = false;
        saturn_status_ = 0;
        prot_offen_.clear();
        prot_luecke_ = true;
        prot_bild_bekannt_ = false;
        prot_zuletzt_ = 0;
        sperr_bilder_ = 0;
        kleiner_folge_ = 0;
        praesenz_nachgetragen_ = false;
        TextSetzen("");
    }

    void Klartext(const std::string& roh) {
        for (char c : roh) {
            if (c == '\r') continue;
            if (c == '\n') {
                // Reste zerrissener Rahmen sind kein Text der SAROO.
                if (!klartext_zeile_.empty() && !klartext_rest_)
                    ESP_LOGI(TAG, "SAROO: %s", klartext_zeile_.c_str());
                klartext_zeile_.clear();
                klartext_rest_ = false;
                continue;
            }
            if ((unsigned char)c >= 0x7F) klartext_rest_ = true;
            if ((unsigned char)c < 0x20) continue;
            if (klartext_zeile_.size() < 160) klartext_zeile_ += c;
        }
    }

    void RahmenBehandeln(const core::Frame& f) {
        switch (f.type) {
            case core::kTypeGameInfo: {
                int off = 0;
                std::vector<uint8_t> d;
                if (f.LiesGameInfo(&off, &d)) GameInfoTeil(off, d);
                return;
            }
            case core::kTypeWatchReport:
                WatchBericht(f);
                return;
            case core::kTypeProt: {
                bool luecke = false;
                std::vector<core::ProtSatz> saetze;
                if (core::LiesProt(f, &luecke, &saetze)) ProtSaetze(luecke, saetze);
                return;
            }
            case core::kTypeHookAck: {
                uint8_t auf = 0, status = 0;
                if (!core::LiesHookAck(f, &auf, &status)) return;
                if (auf == core::kTypeHookEnd) {
                    hook_sendet_ = false;
                    if (status == 0 && hook_je_geliefert_) {
                        // Das Spiel zaehlt schon; nachgetragen wurde nur etwas
                        // fuer den naechsten Start. Kein Hinweis im Bild.
                        hook_angenommen_ = true;
                        ESP_LOGI(TAG, "SAROO hat den ergaenzten Hook-Satz angenommen, wirksam ab dem "
                                      "naechsten Start dieses Spiels.");
                    } else if (status == 0) {
                        hook_angenommen_ = true;
                        basis::OsscMeldung("Achievements prepared", "Restart the game once", true);
                        ESP_LOGI(TAG, "SAROO hat den Hook-Satz angenommen. Er ist ab dem "
                                      "naechsten Start dieses Spiels aktiv: einmal zurueck "
                                      "ins Menue und das Spiel neu starten.");
                    } else {
                        ESP_LOGW(TAG, "SAROO hat den Hook-Satz abgelehnt: %s.",
                                 core::AckGrundText(status));
                    }
                } else if (auf == core::kTypeHookBegin && status != 0) {
                    hook_sendet_ = false;
                    ESP_LOGW(TAG, "SAROO lehnt den Hook-Satz ab: %s.", core::AckGrundText(status));
                }
                return;
            }
            case core::kTypeStandAntw: {
                core::StandAntwort a;
                if (!core::LiesStandAntwort(f, &a)) return;
                if (a.vorgang == core::kStandSpeichern && a.ergebnis == core::kStandErgOk)
                    ESP_LOGI(TAG, "Schnellstand gespeichert.");
                else if (a.vorgang == core::kStandSpeichern)
                    ESP_LOGW(TAG, "Speichern ging nicht (Ergebnis %u).", a.ergebnis);
                return;
            }
            case core::kTypeProtZeit: {
                uint32_t d = 0, m = 0;
                if (core::LiesProtZeit(f, &d, &m)) {
                    prot_dauer_us_ = d;
                    prot_max_us_ = m;
                }
                return;
            }
            default:
                return;
        }
    }

    // --- Spielerkennung ----------------------------------------------------

    void GameInfoTeil(int offset, const std::vector<uint8_t>& daten) {
        if (!kopf_.Fuettern(offset, daten)) return;
        if (!kopf_.Vollstaendig()) return;

        core::DiscKopf dk;
        if (!core::DeuteDiscKopf(kopf_.Bytes(), &dk)) return;
        const std::string md5 = core::HashAusKopf(kopf_.Bytes());
        if (dk.kennung == kennung_ && md5 == md5_) return;

        // Anderes Spiel: Werte und Hook-Zustand des vorigen verwerfen. Die
        // Mailbox haelt den Satz des vorigen Spiels, die STM32 meldet dessen
        // eingefrorene Werte weiter.
        SpielZustandVergessen();
        basis::OsscListe("", {});
        kennung_ = dk.kennung;
        titel_ = dk.titel;
        md5_ = md5;
        spiel_erkannt_ms_ = JetztMs();
        ESP_LOGI(TAG, "Spiel laeuft: %s  [%s]  Gebiet %s  Pruefsumme %s", dk.titel.c_str(),
                 dk.kennung.c_str(), dk.gebiete.empty() ? "?" : dk.gebiete.c_str(), md5.c_str());
        SpielLadenBeauftragen();
    }

    void SpielLadenBeauftragen() {
        NetzAuftrag a = {};
        a.art = NetzArt::SpielLaden;
        a.hardcore = CONFIG_RA_HARDCORE;
        std::snprintf(a.md5, sizeof(a.md5), "%s", md5_.c_str());
        std::snprintf(a.kennung, sizeof(a.kennung), "%s", kennung_.c_str());
        geladen_fuer_md5_ = md5_;
        xQueueSend(netz_auftraege_, &a, pdMS_TO_TICKS(100));
    }

    // Ergebnis der Netz-Aufgabe abholen.
    void SpielUebernehmen() {
        if (!spiel_bereit_) return;
        xSemaphoreTake(sperre_, portMAX_DELAY);
        core::RaSpiel s = std::move(spiel_netz_);
        std::string fuer = spiel_netz_md5_;
        spiel_bereit_ = false;
        xSemaphoreGive(sperre_);
        if (fuer != md5_) return;          // inzwischen ein anderes Spiel

        spiel_ = std::move(s);
        spiel_geladen_ = true;
        LaufzeitAufbauen();
        if (!spiel_.achievements.empty()) {
            int frei = 0;
            for (const core::RaAchievement& a : spiel_.achievements) frei += a.freigeschaltet ? 1 : 0;
            basis::OsscMeldung(spiel_.titel, std::to_string(spiel_.achievements.size()) + " achievements, " +
                                                 std::to_string(frei) + " unlocked");
        }
        ListeMelden();
    }

    // Achievement-Liste fuer die Anzeige per OSSC-Fernbedienung
    void ListeMelden() {
        if (!spiel_geladen_ || spiel_.achievements.empty()) { basis::OsscListe("", {}); return; }
        std::vector<basis::OsscEintrag> l;
        l.reserve(spiel_.achievements.size());
        for (const core::RaAchievement& a : spiel_.achievements)
            l.push_back({a.titel, a.punkte, a.freigeschaltet, a.beschreibung});
        basis::OsscListe(spiel_.titel, l);
    }

    // --- Watch-Berichte ----------------------------------------------------

    void WatchBericht(const core::Frame& f) {
        uint32_t zaehler = 0;
        std::vector<core::WatchEntry> teil;
        if (!f.LiesWatchReport(&zaehler, &teil)) return;

        // Ein Bericht kann aus mehreren Rahmen bestehen, alle mit demselben
        // FRAME_COUNT. Zusammengesetzt wird nach FRAME_COUNT; wiederholt die
        // Firmware einen Schnappschuss, faengt sie beim ersten Eintrag an.
        const bool neuer_zaehler = !sammel_bekannt_ || zaehler != sammel_zaehler_;
        const bool wiederholung = !neuer_zaehler && !sammler_.empty() && !teil.empty() &&
                                  teil.front().addr == sammler_.front().addr;
        if (neuer_zaehler || wiederholung) {
            if (!sammler_.empty()) GruppeUebernehmen();
            sammler_.clear();
            sammel_zaehler_ = zaehler;
            sammel_bekannt_ = true;
        }
        if ((int)sammler_.size() + (int)teil.size() <= core::kFirmwareMaxEintraege)
            sammler_.insert(sammler_.end(), teil.begin(), teil.end());
    }

    void GruppeUebernehmen() {
        // Nach einem Spielwechsel zaehlen Berichte erst, wenn sich ihr
        // Bildzaehler bewegt.
        if (nach_wechsel_) {
            if (!wechsel_zaehler_bekannt_) {
                wechsel_zaehler_ = sammel_zaehler_;
                wechsel_zaehler_bekannt_ = true;
                return;
            }
            if (sammel_zaehler_ == wechsel_zaehler_) return;
            nach_wechsel_ = false;
        }
        // Kleiner als der vorige heisst fast immer: ein Teilrahmen ging
        // verloren. Erst beim dritten Mal in Folge ist es der neue Stand.
        if (!letzte_.empty() && sammler_.size() < letzte_.size()) {
            if (++kleiner_folge_ < 3) return;
        }
        kleiner_folge_ = 0;
        letzte_ = sammler_;

        if (!hook_je_geliefert_) {
            hook_je_geliefert_ = true;
            ESP_LOGI(TAG, "Hook liefert Daten: %d Eintraege.", (int)letzte_.size());
        }

        // Statuswort der Hardcore-Sperre, letzter Eintrag des Hook-Satzes.
        const uint32_t status_adr = core::MailboxBasis() + core::kStatusOffset;
        for (const core::WatchEntry& e : letzte_)
            if (e.addr == status_adr) {
                saturn_status_ = e.value;
                status_da_ = true;
            }

        // Neustart desselben Spiels: Der Bildzaehler faengt wieder klein an.
        // Dann den Freischaltstand neu holen (Zuruecksetzen auf der Webseite).
        if (zaehler_bekannt_ && sammel_zaehler_ + 64 < letzter_zaehler_ && spiel_geladen_) {
            ESP_LOGI(TAG, "Spiel neu gestartet, hole den Stand neu.");
            SpielLadenBeauftragen();
        }

        // Ohne Aenderungsprotokoll wird je neuem Bericht ausgewertet.
        if (!ProtAktiv() && (!zaehler_bekannt_ || sammel_zaehler_ != letzter_zaehler_)) {
            for (const core::WatchEntry& e : letzte_) SchattenSetzen(e.addr, e.value);
            BildAuswerten();
        }
        letzter_zaehler_ = sammel_zaehler_;
        zaehler_bekannt_ = true;
    }

    // --- Aenderungsprotokoll ------------------------------------------------

    bool ProtAktiv() const { return prot_zuletzt_ != 0 && JetztMs() - prot_zuletzt_ < 2000; }

    void ProtSaetze(bool luecke, const std::vector<core::ProtSatz>& saetze) {
        if (luecke) {
            ++mess_luecken_;
            prot_luecke_ = true;
            prot_offen_.clear();
        }
        for (const core::ProtSatz& s : saetze) {
            if (s.eintrag != core::kProtBildEnde) {
                prot_offen_.push_back({s.eintrag, s.wert});
                if (prot_offen_.size() > (size_t)core::kFirmwareMaxEintraege * 2) {
                    prot_offen_.clear();
                    prot_luecke_ = true;
                }
                continue;
            }
            const uint32_t bild = s.wert;
            // Bild 1 ist ein Neustart des Spiels und bringt ohnehin alle Werte.
            if (bild != 1 && prot_bild_bekannt_ && bild != prot_letztes_bild_ + 1)
                prot_luecke_ = true;
            prot_letztes_bild_ = bild;
            prot_bild_bekannt_ = true;
            prot_zuletzt_ = JetztMs() | 1u;

            // Umgesetzt auf Adressen wird mit der Adressliste aus dem letzten
            // WATCH_REPORT: Eintrag i ist dort der i-te.
            if (letzte_.empty()) {
                prot_luecke_ = true;
                prot_offen_.clear();
                continue;
            }
            for (const auto& e : prot_offen_)
                if (e.first < letzte_.size()) SchattenSetzen(letzte_[e.first].addr, e.second);
            prot_offen_.clear();

            // Nach einer Luecke erst auswerten, wenn die Saturn alle Eintraege
            // einmal aufgefrischt hat (8 je Bild), dann die Laufzeit neu
            // beginnen. Sonst taeuschten Werte vor und nach der Luecke einen
            // Wechsel vor, den es so nie gab.
            if (prot_luecke_) sperr_bilder_ = (int)(letzte_.size() + 1) / 8 + 2;
            prot_luecke_ = false;
            if (sperr_bilder_ > 0) {
                if (--sperr_bilder_ == 0 && laufzeit_) rc_runtime_reset(laufzeit_);
                continue;
            }
            BildAuswerten();
        }
    }

    // --- Auswertung --------------------------------------------------------

    void SchattenSetzen(uint32_t saturn_adresse, uint32_t wert) {
        uint32_t ra = 0;
        if (!NachRaAdresse(saturn_adresse, &ra)) return;
        // RetroAchievements sieht den Saturn-Speicher mit vertauschten Bytes in
        // jedem 16-Bit-Wort. Saturn-Wort b0 b1 b2 b3
        // (b0 hoechstwertig) -> RA-Bytes b1 b0 b3 b2.
        const uint8_t b0 = (uint8_t)(wert >> 24), b1 = (uint8_t)(wert >> 16);
        const uint8_t b2 = (uint8_t)(wert >> 8),  b3 = (uint8_t)wert;
        schatten_[ra + 0] = b1;
        schatten_[ra + 1] = b0;
        schatten_[ra + 2] = b3;
        schatten_[ra + 3] = b2;
    }

    static uint32_t Lesen(uint32_t adresse, uint32_t bytes, void* ud) {
        RawTurn* self = static_cast<RawTurn*>(ud);
        uint32_t wert = 0;
        for (uint32_t i = 0; i < bytes && i < 4; ++i) {
            const auto it = self->schatten_.find(adresse + i);
            const uint8_t b = (it == self->schatten_.end()) ? 0 : it->second;
            wert |= (uint32_t)b << (8 * i);
        }
        return wert;
    }

    // rc_runtime reicht dem Ereignis-Rueckruf keine Benutzerdaten durch.
    static RawTurn* s_aktiv;
    static void Ereignis(const rc_runtime_event_t* e) {
        if (!s_aktiv || !e) return;
        if (e->type == RC_RUNTIME_EVENT_ACHIEVEMENT_TRIGGERED)
            s_aktiv->ausgeloest_.push_back(e->id);
    }

    void BildAuswerten() {
        if (!laufzeit_ || !spiel_geladen_) return;
        s_aktiv = this;
        const int64_t t0 = esp_timer_get_time();
        rc_runtime_do_frame(laufzeit_, &RawTurn::Ereignis, &RawTurn::Lesen, this, nullptr);
        const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
        s_aktiv = nullptr;
        ++mess_bilder_;
        mess_summe_us_ += us;
        if (us > mess_max_us_) mess_max_us_ = us;
        PraesenzPflegen();
        if (ausgeloest_.empty()) return;
        std::vector<uint32_t> ids;
        ids.swap(ausgeloest_);
        for (uint32_t id : ids) {
            rc_runtime_deactivate_achievement(laufzeit_, id);
            Freischalten(id);
        }
    }

    // Fehlen dem Satz auf der Karte Adressen des Rich-Presence-Skripts?
    bool PraesenzFehlt() const {
        if (praesenz_worte_.empty() || letzte_.empty()) return false;
        for (uint32_t w : praesenz_worte_) {
            bool da = false;
            for (const core::WatchEntry& e : letzte_) da = da || e.addr == w;
            if (!da) return true;
        }
        return false;
    }

    // Text fuer das RA-Profil, hoechstens einmal je Sekunde. Erst wenn jede
    // Adresse einen Wert hat; mit Nullen gerechnet stimmte er nicht.
    void PraesenzPflegen() {
        if (praesenz_worte_.empty() || JetztMs() - praesenz_zeit_ < 1000) return;
        praesenz_zeit_ = JetztMs();
        for (uint32_t w : praesenz_worte_) {
            uint32_t ra = 0;
            if (!NachRaAdresse(w, &ra) || !schatten_.count(ra)) return;
        }
        static char t[256];
        t[0] = 0;
        rc_runtime_get_richpresence(laufzeit_, t, sizeof(t), &RawTurn::Lesen, this, nullptr);
        TextSetzen(t);
    }

    void TextSetzen(const std::string& t) {
        if (!sperre_) return;
        xSemaphoreTake(sperre_, portMAX_DELAY);
        ping_text_ = t;
        xSemaphoreGive(sperre_);
    }

    std::string TextLesen() {
        xSemaphoreTake(sperre_, portMAX_DELAY);
        const std::string t = ping_text_;
        xSemaphoreGive(sperre_);
        return t;
    }

    // Alle 30 s eine Zeile: Kommt die Auswertung mit 60 Bildern je Sekunde mit?
    void MessungMelden(uint32_t jetzt) {
        if (jetzt - mess_zeit_ < 30000) return;
        mess_zeit_ = jetzt;
        ESP_LOGI(TAG, "Empfang: %lu Rahmen gut, %lu kaputt, %lu Bytes verworfen.",
                 (unsigned long)parser_.frames_ok, (unsigned long)parser_.frames_crc_fehler,
                 (unsigned long)leitung_.Verloren());
        if (mess_bilder_ > 0)
            ESP_LOGI(TAG, "Auswertung: %lu Bilder, Rechnen %lu us im Mittel, %lu us hoechstens, "
                          "%lu Luecken, %lu Pruefsummenfehler.",
                     (unsigned long)mess_bilder_, (unsigned long)(mess_summe_us_ / mess_bilder_),
                     (unsigned long)mess_max_us_, (unsigned long)mess_luecken_,
                     (unsigned long)parser_.frames_crc_fehler);
        mess_bilder_ = mess_max_us_ = mess_luecken_ = 0;
        mess_summe_us_ = 0;
    }

    void Freischalten(uint32_t id) {
        for (core::RaAchievement& a : spiel_.achievements) {
            if (a.id != id) continue;
            if (a.freigeschaltet) return;
            a.freigeschaltet = true;
            ESP_LOGI(TAG, ">>> FREIGESCHALTET: %s (%d Punkte) <<<", a.titel.c_str(), a.punkte);
            basis::OsscZeigen(a.titel, a.beschreibung, a.punkte);
            ListeMelden();
            break;
        }
        led::feier();
        NetzAuftrag n = {};
        n.art = NetzArt::Freischalten;
        n.id = id;
        n.hardcore = HardcoreWirksam();
        std::snprintf(n.md5, sizeof(n.md5), "%s", spiel_.hash.c_str());
        xQueueSend(netz_auftraege_, &n, pdMS_TO_TICKS(100));
    }

    void LaufzeitAbbauen() {
        if (!laufzeit_) return;
        rc_runtime_destroy(laufzeit_);
        delete laufzeit_;
        laufzeit_ = nullptr;
        schatten_.clear();
        ausgeloest_.clear();
        praesenz_worte_.clear();
    }

    void LaufzeitAufbauen() {
        LaufzeitAbbauen();
        laufzeit_ = new rc_runtime_t();
        rc_runtime_init(laufzeit_);
        int aktiv = 0, abgelehnt = 0, frei = 0;
        for (const core::RaAchievement& a : spiel_.achievements) {
            if (a.freigeschaltet) { ++frei; continue; }
            if (a.definition.empty()) { ++abgelehnt; continue; }
            if (rc_runtime_activate_achievement(laufzeit_, a.id, a.definition.c_str(),
                                                nullptr, 0) == RC_OK)
                ++aktiv;
            else
                ++abgelehnt;
        }
        praesenz_worte_ = core::PraesenzAdressen(spiel_.praesenz);
        if (!praesenz_worte_.empty() &&
            rc_runtime_activate_richpresence(laufzeit_, spiel_.praesenz.c_str(), nullptr, 0) != RC_OK)
            praesenz_worte_.clear();
        // Passen die Adressen nicht mehr in den Satz, gibt es keinen Text.
        if (!praesenz_worte_.empty() &&
            !core::HookFuerSpiel(kennung_, spiel_.titel, spiel_.hash, spiel_.id, spiel_.achievements,
                                 CONFIG_RA_HARDCORE, spiel_.praesenz).praesenz)
            praesenz_worte_.clear();
        ESP_LOGI(TAG, "Rich Presence: %d Adressen%s.", (int)praesenz_worte_.size(),
                 praesenz_worte_.empty() ? ", kein Text" : "");
        ESP_LOGI(TAG, "%s: %d Achievements, %d schon freigeschaltet, %d werden beobachtet.",
                 spiel_.titel.c_str(), (int)spiel_.achievements.size(), frei, aktiv);
        if (abgelehnt > 0)
            ESP_LOGW(TAG, "%d Achievement(s) nutzen Merkmale, die hier nicht abbildbar sind.",
                     abgelehnt);
        for (const core::RaAchievement& a : spiel_.achievements)
            if (!a.freigeschaltet) ESP_LOGI(TAG, "  offen: [%lu] %s", (unsigned long)a.id,
                                            a.titel.c_str());
    }

    // Hardcore zaehlt nur, wenn die Saturn-Firmware gesperrte Speicherstaende
    // bestaetigt und seit dem Spielstart keiner geladen wurde.
    bool SaturnMeldetSperre() const {
        return status_da_ &&
               (saturn_status_ & core::kStatusKennMaske) == core::kStatusKenn &&
               (saturn_status_ & core::kStatusGesperrt) != 0;
    }
    bool HardcoreWirksam() const {
        return CONFIG_RA_HARDCORE && SaturnMeldetSperre() &&
               (saturn_status_ & core::kStatusGeladen) == 0;
    }

    // --- Hook nachtragen -----------------------------------------------------
    //
    // Spiel erkannt, Set geladen, aber keine Watch-Werte: Fuer dieses Spiel
    // liegt auf der Karte kein Hook-Satz. Die SAROO bekommt ihn ueber die
    // Leitung und legt ihn selbst ab; wirksam ab dem naechsten Spielstart.
    // Drei Sekunden Wartezeit nach der Erkennung, danach hoechstens alle 30 s.
    // Laeuft der Hook, passt aber die Sperre nicht zur Hardcore-Einstellung,
    // geht der Satz mit der richtigen Sperre noch einmal raus.
    void HookPruefen() {
        if (!spiel_geladen_ || spiel_.achievements.empty() || hook_sendet_) return;
        const bool sperre_soll = CONFIG_RA_HARDCORE;
        const bool hook_fehlt = !hook_je_geliefert_;
        const bool sperre_falsch = hook_je_geliefert_ && status_da_ &&
                                   SaturnMeldetSperre() != sperre_soll;
        // Satz aus einer aelteren Fassung ohne die Rich-Presence-Adressen:
        // einmal je Spiel ergaenzen.
        const bool text_fehlt = !hook_fehlt && !sperre_falsch && !praesenz_nachgetragen_ &&
                                PraesenzFehlt();
        if (!hook_fehlt && !sperre_falsch && !text_fehlt) { hook_wartet_seit_ = 0; return; }
        if (hook_fehlt && hook_angenommen_) return;     // wartet auf den Neustart
        if (sperre_falsch && hook_angenommen_ && gesendete_sperre_ == sperre_soll) return;

        const uint32_t jetzt = JetztMs();
        if (hook_zuletzt_ != 0 && jetzt - hook_zuletzt_ < 30000) return;
        if (hook_wartet_seit_ == 0) { hook_wartet_seit_ = jetzt | 1u; return; }
        if (jetzt - hook_wartet_seit_ < 3000) return;
        hook_zuletzt_ = jetzt | 1u;

        const core::SetupErgebnis e = core::HookFuerSpiel(kennung_, spiel_.titel, spiel_.hash,
                                                          spiel_.id, spiel_.achievements,
                                                          sperre_soll, spiel_.praesenz);
        if (!e.installierbar) {
            ESP_LOGW(TAG, "Hook nicht erzeugbar: %s %s", e.status.c_str(), e.hinweis.c_str());
            return;
        }
        const std::string inhalt = core::HookDateiInhalt(e);
        const std::vector<std::vector<uint8_t>> rahmen =
            core::BaueHookUebertragung(kennung_, inhalt);
        if (rahmen.empty()) {
            ESP_LOGW(TAG, "Hook-Satz ist zu gross zum Uebertragen.");
            return;
        }
        for (const std::vector<uint8_t>& r : rahmen)
            if (!leitung_.Schreiben(r.data(), r.size())) {
                ESP_LOGW(TAG, "Hook-Satz konnte nicht gesendet werden.");
                return;
            }
        hook_sendet_ = true;
        hook_angenommen_ = false;
        if (text_fehlt) praesenz_nachgetragen_ = true;
        gesendete_sperre_ = sperre_soll;
        ESP_LOGI(TAG, "Hook fuer %s an die SAROO: %d Watch-Adressen, %d Zeilen, %d Bytes.",
                 e.name.c_str(), e.watch, (int)e.zeilen.size(), (int)inhalt.size());
    }

    void LedSetzen() {
        led::Zustand z = led::Zustand::WartetAufSpiel;
        if (hook_angenommen_ && !hook_je_geliefert_) z = led::Zustand::Neustart;
        else if (laufzeit_ && spiel_geladen_ && (ProtAktiv() || hook_je_geliefert_))
            z = led::Zustand::Bereit;
        if (z == led::Zustand::Bereit && offene_anzahl_ > 0) z = led::Zustand::Nacharbeit;
        if (z != led_zuletzt_) {
            led_zuletzt_ = z;
            led::zeige(z);
        }
    }

    // --- Aufgabe Netz -----------------------------------------------------

    static void NetzAufgabe(void* arg) {
        static_cast<RawTurn*>(arg)->NetzSchleife();
        vTaskDelete(nullptr);
    }

    void NetzSchleife() {
        core::RaClient client;
        client.TokenSetzen(anmeldung_.benutzer, anmeldung_.token);
        uint32_t ping_zuletzt = 0;
        uint32_t nachbuchen_zuletzt = 0;
        uint32_t ping_spiel = 0;
        std::string ping_hash;
        // Spiel laden fehlgeschlagen: derselbe Auftrag spaeter noch einmal,
        // bis ein neuer kommt.
        NetzAuftrag wiederholen = {};
        uint32_t wiederholen_um = 0;
        bool wiederholen_offen = false;

        while (!netz_ende_) {
            NetzAuftrag a;
            bool da = xQueueReceive(netz_auftraege_, &a, pdMS_TO_TICKS(1000)) == pdTRUE;
            if (da && a.art == NetzArt::SpielLaden) wiederholen_offen = false;
            if (!da && wiederholen_offen && (int32_t)(JetztMs() - wiederholen_um) >= 0) {
                a = wiederholen;
                da = true;
                wiederholen_offen = false;
            }
            if (da) {
                if (a.art == NetzArt::Ende) break;
                if (a.art == NetzArt::SpielLaden) {
                    core::RaSpiel s;
                    const uint32_t r = SpielHolen(client, a, &s);
                    if (r > 1) {
                        wiederholen = a;
                        wiederholen_um = JetztMs() + r;
                        wiederholen_offen = true;
                    }
                    if (r == 1) {
                        ping_spiel = s.id;
                        ping_hash = s.hash;
                        xSemaphoreTake(sperre_, portMAX_DELAY);
                        spiel_netz_ = std::move(s);
                        spiel_netz_md5_ = a.md5;
                        spiel_bereit_ = true;
                        xSemaphoreGive(sperre_);
                    }
                } else if (a.art == NetzArt::Freischalten) {
                    std::string fehler;
                    if (client.Freischalten(a.id, a.md5, a.hardcore, &fehler)) {
                        ESP_LOGI(TAG, "Freischaltung %lu gebucht.", (unsigned long)a.id);
                    } else {
                        offene_.push_back({a.id, a.md5, a.hardcore});
                        offene_anzahl_ = (int)offene_.size();
                        ESP_LOGW(TAG, "Buchung von %lu fehlgeschlagen (%s), %d offen.",
                                 (unsigned long)a.id, fehler.c_str(), (int)offene_.size());
                        basis::OsscMeldung("Unlock not sent to RA yet", "Will retry");
                    }
                }
            }

            const uint32_t jetzt = JetztMs();
            // Offene Buchungen etwa alle 10 s erneut, bis der Server sie annimmt.
            if (!offene_.empty() && jetzt - nachbuchen_zuletzt >= 10000) {
                nachbuchen_zuletzt = jetzt;
                const OffeneBuchung b = offene_.front();
                std::string fehler;
                if (client.Freischalten(b.id, b.hash, b.hardcore, &fehler)) {
                    offene_.erase(offene_.begin());
                    ESP_LOGI(TAG, "Nachgebucht: %lu (%d noch offen).", (unsigned long)b.id,
                             (int)offene_.size());
                }
                offene_anzahl_ = (int)offene_.size();
            }
            // Lebenszeichen an RetroAchievements, solange ein Spiel laeuft.
            if (ping_spiel != 0 && jetzt - ping_zuletzt >= 120000) {
                ping_zuletzt = jetzt;
                const std::string text = TextLesen();
                const bool ok = client.Ping(ping_spiel, ping_hash, CONFIG_RA_HARDCORE, text);
                ESP_LOGI(TAG, "Lebenszeichen an RA %s: \"%s\"", ok ? "ok" : "fehlgeschlagen", text.c_str());
            }
        }
        xSemaphoreGive(netz_fertig_);
    }

    // Ergebnis: 1 geladen, 0 nicht auf RA (nicht wiederholen),
    // sonst Wartezeit in ms bis zum naechsten Versuch.
    uint32_t SpielHolen(core::RaClient& client, const NetzAuftrag& a, core::RaSpiel* aus) {
        std::string fehler;
        uint32_t gid = 0;
        bool ok = false;
        for (int v = 1; v <= 3 && !ok; ++v) {
            ok = client.SpielAusHash(a.md5, &gid, &fehler);
            if (!ok) vTaskDelay(pdMS_TO_TICKS(2000));
        }
        if (!ok) {
            ESP_LOGW(TAG, "Nachfrage bei RetroAchievements fehlgeschlagen: %s", fehler.c_str());
            basis::OsscMeldung("No connection to RA", "Retrying");
            return 5000;
        }
        if (gid == 0) {
            ESP_LOGW(TAG, "RetroAchievements kennt diesen Abzug nicht (Pruefsumme %s).", a.md5);
            basis::OsscMeldung("Game not on RetroAchievements", std::string("Disc ") + std::string(a.md5).substr(0, 16));
            return 0;
        }
        ok = false;
        for (int v = 1; v <= 3 && !ok; ++v) {
            ok = client.SpielLaden(gid, a.md5, aus, &fehler);
            if (!ok) {
                ESP_LOGW(TAG, "Set nicht geladen (Versuch %d von 3): %s", v, fehler.c_str());
                vTaskDelay(pdMS_TO_TICKS(3000));
            }
        }
        if (!ok) {
            basis::OsscMeldung("Achievement set not loaded", "Retrying");
            return 30000;
        }
        if (!client.SitzungStarten(aus, a.hardcore, &fehler))
            ESP_LOGW(TAG, "Sitzung nicht gestartet: %s", fehler.c_str());
        if (aus->achievements.empty()) {
            if (aus->inoffiziell > 0)
                ESP_LOGW(TAG, "%s: nur %d inoffizielle Achievement(s), es gibt nichts "
                              "auszuwerten.", aus->titel.c_str(), aus->inoffiziell);
            else
                ESP_LOGW(TAG, "%s: RetroAchievements hat noch keine Achievements.",
                         aus->titel.c_str());
            basis::OsscMeldung(aus->titel.substr(0, 28), "No achievements yet");
        }
        return 1;
    }

    // --- Zustand ---------------------------------------------------------

    basis::NeuesGeraet geraet_;
    Anmeldung anmeldung_;
    basis::Leitung leitung_;
    volatile bool laeuft_ = false;
    volatile bool wartet_wieder_ = false;
    volatile bool wieder_da_ = false;
    basis::NeuesGeraet wieder_ = {};
    int abrisse_ = 0;
    volatile bool netz_ende_ = false;

    QueueHandle_t netz_auftraege_ = nullptr;
    SemaphoreHandle_t sperre_ = nullptr;
    SemaphoreHandle_t netz_fertig_ = nullptr;

    // Uebergabe Netz -> Leitung, unter sperre_.
    volatile bool spiel_bereit_ = false;
    core::RaSpiel spiel_netz_;
    std::string spiel_netz_md5_;

    // Nur die Netz-Aufgabe. Bleibt ueber ein Abziehen hinweg erhalten und wird
    // beim naechsten Verbinden weiter versucht.
    std::vector<OffeneBuchung> offene_;
    volatile int offene_anzahl_ = 0;

    // Ab hier nur die Leitungs-Aufgabe.
    core::FrameParser parser_;
    std::string klartext_zeile_;
    bool klartext_rest_ = false;
    core::DiscKopfSammler kopf_;
    std::string kennung_, titel_, md5_, geladen_fuer_md5_;
    uint32_t spiel_erkannt_ms_ = 0;

    core::RaSpiel spiel_;
    bool spiel_geladen_ = false;
    rc_runtime_t* laufzeit_ = nullptr;
    std::map<uint32_t, uint8_t> schatten_;     // RA-Adresse -> Byte
    std::vector<uint32_t> ausgeloest_;
    std::vector<uint32_t> praesenz_worte_;
    uint32_t praesenz_zeit_ = 0;
    bool praesenz_nachgetragen_ = false;
    std::string ping_text_;                    // unter sperre_
    uint32_t mess_zeit_ = 0, mess_bilder_ = 0, mess_max_us_ = 0, mess_luecken_ = 0;
    uint64_t mess_summe_us_ = 0;

    std::vector<core::WatchEntry> sammler_;
    uint32_t sammel_zaehler_ = 0;
    bool sammel_bekannt_ = false;
    std::vector<core::WatchEntry> letzte_;
    uint32_t letzter_zaehler_ = 0;
    bool zaehler_bekannt_ = false;
    bool nach_wechsel_ = true;
    bool wechsel_zaehler_bekannt_ = false;
    uint32_t wechsel_zaehler_ = 0;
    int kleiner_folge_ = 0;

    bool hook_je_geliefert_ = false;
    bool hook_sendet_ = false;
    bool hook_angenommen_ = false;
    bool gesendete_sperre_ = false;
    uint32_t hook_zuletzt_ = 0;
    uint32_t hook_wartet_seit_ = 0;
    bool status_da_ = false;
    uint32_t saturn_status_ = 0;

    std::vector<std::pair<uint16_t, uint32_t>> prot_offen_;   // Eintrag, Wert
    bool prot_luecke_ = true;
    bool prot_bild_bekannt_ = false;
    uint32_t prot_letztes_bild_ = 0;
    uint32_t prot_zuletzt_ = 0;
    uint32_t prot_dauer_us_ = 0, prot_max_us_ = 0;
    int sperr_bilder_ = 0;

    led::Zustand led_zuletzt_ = led::Zustand::Start;
};

RawTurn* RawTurn::s_aktiv = nullptr;

}  // namespace

Modul& ModulRawTurn() {
    static RawTurn m;
    return m;
}
