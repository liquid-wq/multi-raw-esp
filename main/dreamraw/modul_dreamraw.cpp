// DREAM-RAW auf dem Geraet: Coder's Cable (CP2102N) am USB-Host-Anschluss,
// an der Dreamcast der Hook aus DC-RAW.
//
// Ablauf nachgebaut nach der Sitzung des PC-Werkzeugs
// (ra_dreamcast\pc-tool\src\core\sitzung.cpp): Spielkennung (DCRH) mit bis zu
// 15 Hash-Varianten, rc_client laedt das Spiel, Datenpakete der festen
// Adressliste der SD-Karte (Listen-ID 0xFE) fuellen den Wertestand, je Paket
// ein rc_client_do_frame. Die Adressliste wird wie beim Einrichten der Karte
// gebildet (core::AdresslisteAusSpiel in adressliste.cpp), sonst passen die
// Paketlaengen nicht.
//
// Am selben Wandler (10C4:EA60) kann auch die SAROO haengen. Welches Geraet
// es ist, zeigt der Datenverkehr (WandlerZuordnen).

#include "modul.h"

#include <algorithm>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include <cstdio>

#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "rc_api_runtime.h"
#include "rc_client.h"
#include "rc_runtime.h"

#include "basis/led_rgb.h"
#include "basis/leitung.h"
#include "basis/ossc.h"
#include "core/dcprotokoll.h"
#include "core/http.h"

namespace {

const char* TAG = "DREAM-RAW";
constexpr uint32_t kBaudDc = 1562500;          // Dreamcast SCIF, CP2102N erzeugt ~1,6 MBaud
constexpr uint32_t kBaudSaroo = 1000000;       // RAW-TURN (modul_rawturn.cpp)
constexpr uint8_t kVorgabeListe = 0xFE;        // feste Liste der SD-Karte
constexpr uint32_t kRamGroesse = 0x1000000;    // RA-Adressraum der Dreamcast

uint32_t JetztMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

// ---- Zwischenspeicher im NVS (wie hash_cache.txt und adresslisten\ am PC) --
// Je Spielkennung die passende Variante, je Spiel die Adressliste. Damit
// entfallen beim naechsten Start die erfolglosen Abfragen und der zweite
// Download der Spieldaten.
constexpr const char* kNvsBereich = "dreamraw";

std::string Schluessel(char art, const std::string& s) {
    uint32_t h = 2166136261u;                       // FNV-1a
    for (unsigned char c : s) h = (h ^ c) * 16777619u;
    char k[12];
    snprintf(k, sizeof(k), "%c%08lx", art, (unsigned long)h);
    return k;
}

int VarianteLesen(const std::string& erster_hash) {
    nvs_handle_t h;
    if (nvs_open(kNvsBereich, NVS_READONLY, &h) != ESP_OK) return -1;
    uint8_t v = 0;
    const esp_err_t e = nvs_get_u8(h, Schluessel('v', erster_hash).c_str(), &v);
    nvs_close(h);
    return e == ESP_OK ? v : -1;
}

// Zuletzt passende Variante ueber alle Spiele: Abbilder derselben Karte
// stammen meist aus derselben Quelle, also passt bei neuen Spielen oft dieselbe.
int LetzteVariante() {
    nvs_handle_t h;
    if (nvs_open(kNvsBereich, NVS_READONLY, &h) != ESP_OK) return -1;
    uint8_t v = 0;
    const esp_err_t e = nvs_get_u8(h, "letzte", &v);
    nvs_close(h);
    return e == ESP_OK ? v : -1;
}

void VarianteSchreiben(const std::string& erster_hash, size_t index) {
    nvs_handle_t h;
    if (nvs_open(kNvsBereich, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "letzte", (uint8_t)index);
    nvs_set_u8(h, Schluessel('v', erster_hash).c_str(), (uint8_t)index);
    nvs_commit(h);
    nvs_close(h);
}

bool ListeLesenNvs(uint32_t spiel_id, std::vector<core::Bereich>& liste) {
    nvs_handle_t h;
    if (nvs_open(kNvsBereich, NVS_READONLY, &h) != ESP_OK) return false;
    const std::string k = Schluessel('l', std::to_string(spiel_id));
    size_t n = 0;
    bool ok = false;
    if (nvs_get_blob(h, k.c_str(), nullptr, &n) == ESP_OK && n > 0 && n % 6 == 0) {
        std::vector<uint8_t> b(n);
        if (nvs_get_blob(h, k.c_str(), b.data(), &n) == ESP_OK) {
            liste.clear();
            for (size_t i = 0; i + 6 <= n; i += 6) {
                core::Bereich x;
                x.adresse = b[i] | (b[i + 1] << 8) | (b[i + 2] << 16) | ((uint32_t)b[i + 3] << 24);
                x.laenge = (uint16_t)(b[i + 4] | (b[i + 5] << 8));
                liste.push_back(x);
            }
            ok = !liste.empty();
        }
    }
    nvs_close(h);
    return ok;
}

void ListeSchreibenNvs(uint32_t spiel_id, const std::vector<core::Bereich>& liste) {
    std::vector<uint8_t> b;
    for (const auto& x : liste) {
        for (int i = 0; i < 4; ++i) b.push_back((uint8_t)(x.adresse >> (8 * i)));
        b.push_back((uint8_t)x.laenge);
        b.push_back((uint8_t)(x.laenge >> 8));
    }
    nvs_handle_t h;
    if (nvs_open(kNvsBereich, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, Schluessel('l', std::to_string(spiel_id)).c_str(), b.data(), b.size());
    nvs_commit(h);
    nvs_close(h);
}

void ListeLoeschenNvs(uint32_t spiel_id) {
    nvs_handle_t h;
    if (nvs_open(kNvsBereich, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_key(h, Schluessel('l', std::to_string(spiel_id)).c_str());
    nvs_commit(h);
    nvs_close(h);
}

// rc_api-Anfrage ueber core/http.h (gleiche Naht wie RAW-TURN)
int Senden(const rc_api_request_t* r, std::string& koerper) {
    std::string url = r->url ? r->url : "";
    const size_t p = url.find("://");
    if (p != std::string::npos) url = url.substr(p + 3);
    const size_t s = url.find('/');
    const std::string host = s == std::string::npos ? url : url.substr(0, s);
    const std::string pfad = s == std::string::npos ? "/" : url.substr(s);
    const core::HttpAntwort a = r->post_data ? core::HttpPost(host, pfad, r->post_data, 30000)
                                             : core::HttpGet(host, pfad, 30000);
    koerper = a.koerper;
    if (a.status == 0) return RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
    return a.status;
}

class DreamRaw : public Modul {
public:
    const char* Name() const override { return "DREAM-RAW"; }

    // Nicht ueber die Kennung: der Wandler ist mehrdeutig, siehe WandlerZuordnen.
    bool PasstZu(uint16_t, uint16_t) const override { return false; }

    bool Starten(const basis::NeuesGeraet& g, const Anmeldung& a) override {
        if (laeuft_) return false;
        geraet_ = g;
        anmeldung_ = a;
        laeuft_ = true;
        if (xTaskCreatePinnedToCore(&DreamRaw::Aufgabe, "dreamraw", 32768, this, 5, nullptr, 1) != pdPASS) {
            laeuft_ = false;
            return false;
        }
        return true;
    }

    bool Laeuft() const override { return laeuft_; }

private:
    static DreamRaw* self_;

    static void Aufgabe(void* arg) {
        static_cast<DreamRaw*>(arg)->Schleife();
        vTaskDelete(nullptr);
    }

    // ---- rc_client -------------------------------------------------------
    static uint32_t RC_CCONV SpeicherLesen(uint32_t adresse, uint8_t* puffer, uint32_t anzahl, rc_client_t*) {
        DreamRaw* d = self_;
        for (uint32_t i = 0; i < anzahl; ++i) {
            const uint32_t a = adresse + i;
            if (a >= kRamGroesse) return i;
            uint8_t w = 0;
            if (d->stand_gueltig_) {
                auto it = std::upper_bound(d->liste_.begin(), d->liste_.end(), a,
                                           [](uint32_t x, const core::Bereich& b) { return x < b.adresse; });
                if (it != d->liste_.begin()) {
                    --it;
                    if (a < it->adresse + it->laenge)
                        w = d->stand_[d->versatz_[it - d->liste_.begin()] + (a - it->adresse)];
                }
            }
            puffer[i] = w;
        }
        return anzahl;
    }

    static void RC_CCONV ServerAufruf(const rc_api_request_t* r, rc_client_server_callback_t rueckruf,
                                      void* daten, rc_client_t*) {
        std::string koerper;
        rc_api_server_response_t a = {};
        a.http_status_code = Senden(r, koerper);
        a.body = koerper.c_str();
        a.body_length = koerper.size();
        rueckruf(&a, daten);
    }

    static void RC_CCONV Ereignis(const rc_client_event_t* e, rc_client_t*) {
        switch (e->type) {
            case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
                ESP_LOGI(TAG, ">>> ACHIEVEMENT: %s (%u Punkte) <<<", e->achievement->title,
                         (unsigned)e->achievement->points);
                led::feier();
                basis::OsscZeigen(e->achievement->title ? e->achievement->title : "",
                                  e->achievement->description ? e->achievement->description : "",
                                  (int)e->achievement->points);
                self_->ListeMelden();
                break;
            case RC_CLIENT_EVENT_DISCONNECTED:
                ESP_LOGW(TAG, "Freischaltung nicht gemeldet, wird wiederholt.");
                self_->offen_ = true;
                basis::OsscMeldung("Unlock not sent to RA yet", "Will retry");
                break;
            case RC_CLIENT_EVENT_RECONNECTED:
                ESP_LOGI(TAG, "Ausstehende Freischaltungen gemeldet.");
                self_->offen_ = false;
                break;
            case RC_CLIENT_EVENT_SERVER_ERROR:
                ESP_LOGW(TAG, "RA-Server: %s",
                         e->server_error && e->server_error->error_message ? e->server_error->error_message : "Fehler");
                break;
            default:
                break;
        }
    }

    static void RC_CCONV Protokoll(const char* text, const rc_client_t*) { ESP_LOGW(TAG, "rcheevos: %s", text); }

    static void RC_CCONV NachAnmeldung(int ergebnis, const char* fehler, rc_client_t*, void*) {
        if (ergebnis != RC_OK) {
            ESP_LOGE(TAG, "Anmeldung fehlgeschlagen: %s", fehler ? fehler : rc_error_str(ergebnis));
            basis::OsscMeldung("RA login failed", std::string(fehler ? fehler : rc_error_str(ergebnis)).substr(0, 28));
            return;
        }
        self_->angemeldet_ = true;
    }

    static void RC_CCONV NachLaden(int ergebnis, const char* fehler, rc_client_t* c, void*) {
        DreamRaw* d = self_;
        d->laden_laeuft_ = false;
        const rc_client_game_t* spiel = rc_client_get_game_info(c);
        if (ergebnis == RC_OK && spiel && spiel->id) {
            d->spiel_geladen_ = true;
            d->spiel_id_ = spiel->id;
            const size_t variante = d->reihe_[d->hash_index_];
            ESP_LOGI(TAG, ">>> SPIEL: %s (ID %u, Variante %u, nach %lu ms) <<<", spiel->title ? spiel->title : "?",
                     (unsigned)spiel->id, (unsigned)variante, (unsigned long)(JetztMs() - d->t_kennung_));
            if (!d->aus_cache_ || d->hash_index_ != 0) VarianteSchreiben(d->hashes_[0], variante);
            rc_client_user_game_summary_t s = {};
            rc_client_get_user_game_summary(c, &s);
            basis::OsscMeldung(spiel->title ? spiel->title : d->titel_,
                               std::to_string(s.num_core_achievements) + " achievements, " +
                                   std::to_string(s.num_unlocked_achievements) + " unlocked");
            d->ListeMelden();
            if (!d->ListeHolen(spiel->id)) {
                ESP_LOGW(TAG, "Keine Adressliste - Karte mit DREAM-RAW einrichten.");
                basis::OsscMeldung("Game data not loaded", "Retrying");
            }
            return;
        }
        if (ergebnis == RC_NO_GAME_LOADED || (ergebnis == RC_OK && (!spiel || !spiel->id))) {
            // Abbild unbekannt: naechste Variante (Region/VGA) probieren
            ++d->hash_index_;
            d->naechster_versuch_ = JetztMs() + 1100;
            if (d->hash_index_ >= d->hashes_.size()) {
                ESP_LOGW(TAG, "%s: dieses Abbild kennt RetroAchievements nicht.", d->titel_.c_str());
                basis::OsscMeldung("Game not on RetroAchievements", d->titel_.substr(0, 28));
            }
            return;
        }
        // Keine Antwort (WLAN kurz weg, Zeitueberschreitung): bald erneut.
        // Lehnt der Server ab, hilft schnelles Wiederholen nicht.
        const bool netz = ergebnis == RC_NO_RESPONSE;
        const uint32_t warten = netz ? 5000 : 60000;
        ESP_LOGW(TAG, "Spiel laden fehlgeschlagen (%d): %s - neuer Versuch in %lu s", ergebnis,
                 fehler ? fehler : rc_error_str(ergebnis), (unsigned long)(warten / 1000));
        basis::OsscMeldung(netz ? "No connection to RA" : "Achievement set not loaded", "Retrying");
        d->naechster_versuch_ = JetztMs() + warten;
    }

    // ---- Adressliste wie core::AdresslisteAusSpiel ----------------------
    static uint32_t RC_CCONV ListeLesen(uint32_t adresse, uint32_t anzahl, void* ud) {
        auto* menge = static_cast<std::set<uint32_t>*>(ud);
        for (uint32_t i = 0; i < anzahl; ++i)
            if (adresse + i < kRamGroesse) menge->insert(adresse + i);
        return 0;
    }
    static void RC_CCONV ListeEreignis(const rc_runtime_event_t*) {}

    void ListeAnwenden(const std::vector<core::Bereich>& liste) {
        liste_ = liste;
        versatz_.clear();
        soll_ = 0;
        for (const auto& b : liste_) { versatz_.push_back((uint32_t)soll_); soll_ += b.laenge; }
        stand_.assign(soll_, 0);
        stand_gueltig_ = false;
        laenge_falsch_ = 0;
    }

    bool ListeHolen(uint32_t spiel_id) {
        std::vector<core::Bereich> gemerkt;
        if (ListeLesenNvs(spiel_id, gemerkt)) {
            ListeAnwenden(gemerkt);
            liste_aus_cache_ = true;
            ESP_LOGI(TAG, "Adressliste aus dem Speicher: %u Bereiche, %u Byte (nach %lu ms)",
                     (unsigned)liste_.size(), (unsigned)soll_, (unsigned long)(JetztMs() - t_kennung_));
            return true;
        }
        liste_aus_cache_ = false;
        rc_api_fetch_game_data_request_t p = {};
        p.username = anmeldung_.benutzer.c_str();
        p.api_token = anmeldung_.token.c_str();
        p.game_id = spiel_id;
        rc_api_request_t anfrage;
        if (rc_api_init_fetch_game_data_request(&anfrage, &p) != RC_OK) return false;
        std::string koerper;
        rc_api_server_response_t sa = {};
        sa.http_status_code = Senden(&anfrage, koerper);
        sa.body = koerper.c_str();
        sa.body_length = koerper.size();
        rc_api_destroy_request(&anfrage);

        rc_api_fetch_game_data_response_t r = {};
        const int rc = rc_api_process_fetch_game_data_server_response(&r, &sa);
        bool ok = false;
        if (rc == RC_OK && r.response.succeeded) {
            rc_runtime_t rt;
            rc_runtime_init(&rt);
            for (uint32_t i = 0; i < r.num_achievements; ++i)
                if (r.achievements[i].definition && *r.achievements[i].definition)
                    rc_runtime_activate_achievement(&rt, r.achievements[i].id, r.achievements[i].definition, nullptr, 0);
            for (uint32_t i = 0; i < r.num_leaderboards; ++i)
                if (r.leaderboards[i].definition)
                    rc_runtime_activate_lboard(&rt, r.leaderboards[i].id, r.leaderboards[i].definition, nullptr, 0);
            if (r.rich_presence_script && *r.rich_presence_script)
                rc_runtime_activate_richpresence(&rt, r.rich_presence_script, nullptr, 0);
            std::set<uint32_t> menge;
            rc_runtime_do_frame(&rt, ListeEreignis, ListeLesen, &menge, nullptr);
            rc_runtime_destroy(&rt);
            std::vector<core::Bereich> neu;
            core::BereicheBilden(menge, neu);
            ListeAnwenden(neu);
            ESP_LOGI(TAG, "Adressliste: %u Adressen, %u Bereiche, %u Byte (nach %lu ms)", (unsigned)menge.size(),
                     (unsigned)liste_.size(), (unsigned)soll_, (unsigned long)(JetztMs() - t_kennung_));
            ok = !liste_.empty();
            if (ok) ListeSchreibenNvs(spiel_id, liste_);
        } else {
            ESP_LOGW(TAG, "Spieldaten nicht abrufbar (%d)", rc);
        }
        rc_api_destroy_fetch_game_data_response(&r);
        return ok;
    }

    // Achievement-Liste fuer die Anzeige per OSSC-Fernbedienung (wie MEGA-RAW).
    // Nach ID geordnet, damit die Reihenfolge beim Freischalten gleich bleibt.
    void ListeMelden() {
        const rc_client_game_t* spiel = client_ ? rc_client_get_game_info(client_) : nullptr;
        if (!spiel || !spiel->id) { basis::OsscListe("", {}); return; }
        rc_client_achievement_list_t* l = rc_client_create_achievement_list(
            client_, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE, RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
        std::vector<const rc_client_achievement_t*> alle;
        if (l) {
            for (uint32_t b = 0; b < l->num_buckets; ++b)
                for (uint32_t i = 0; i < l->buckets[b].num_achievements; ++i)
                    alle.push_back(l->buckets[b].achievements[i]);
        }
        std::sort(alle.begin(), alle.end(),
                  [](const rc_client_achievement_t* a, const rc_client_achievement_t* b) { return a->id < b->id; });
        std::vector<basis::OsscEintrag> e;
        e.reserve(alle.size());
        for (const rc_client_achievement_t* a : alle)
            e.push_back({a->title ? a->title : "", (int)a->points, a->unlocked != 0,
                         a->description ? a->description : ""});
        if (l) rc_client_destroy_achievement_list(l);
        basis::OsscListe(spiel->title ? spiel->title : titel_, e);
    }

    void NaechsterHash() {
        if (!angemeldet_ || laden_laeuft_ || spiel_geladen_) return;
        if (hash_index_ >= hashes_.size() || (int32_t)(JetztMs() - naechster_versuch_) < 0) return;
        laden_laeuft_ = true;
        rc_client_begin_load_game(client_, hashes_[reihe_[hash_index_]].c_str(), NachLaden, nullptr);
    }

    void SpielEntladen() {
        if (spiel_geladen_) rc_client_unload_game(client_);
        spiel_geladen_ = false;
        spiel_id_ = 0;
        liste_.clear();
        stand_gueltig_ = false;
    }

    // ---- Hauptschleife ---------------------------------------------------
    void Schleife() {
        self_ = this;
        std::string fehler;
        if (!leitung_.Oeffnen(geraet_.vid, geraet_.pid, geraet_.adresse, kBaudDc, &fehler)) {
            ESP_LOGE(TAG, "Coder's Cable nicht nutzbar: %s", fehler.c_str());
            basis::OsscMeldung("Coder's Cable not usable", fehler.substr(0, 28));
            led::zeige(led::Zustand::Fehler);
            laeuft_ = false;
            return;
        }
        leitung_.SteuerleitungenSetzen(true, true);
        if (!leitung_.Cp210xFlusssteuerung()) ESP_LOGW(TAG, "Flusssteuerung nicht gesetzt.");

        client_ = rc_client_create(SpeicherLesen, ServerAufruf);
        rc_client_set_event_handler(client_, Ereignis);
        rc_client_enable_logging(client_, RC_CLIENT_LOG_LEVEL_WARN, Protokoll);
        rc_client_set_hardcore_enabled(client_, 0);
        rc_client_begin_login_with_token(client_, anmeldung_.benutzer.c_str(), anmeldung_.token.c_str(),
                                         NachAnmeldung, nullptr);

        core::Paketleser leser;
        static uint8_t puffer[2048];
        uint32_t letztes_paket = 0, letzte_auswertung = 0, letztes_idle = JetztMs();
        uint32_t letzte_hashanfrage = 0, letzte_ausgabe = JetztMs(), letztes_menue = 0;
        uint32_t letzte_bildnummer = 0;
        bool bildnummer_da = false;
        uint32_t z_bytes = 0, z_pakete = 0, z_bilder = 0, z_falsch = 0;
        led::zeige(led::Zustand::WartetAufSpiel);
        ESP_LOGI(TAG, "Bereit, warte auf DC-RAW.");
        basis::OsscMeldung("Coder's Cable connected", "Waiting for a game", true);

        uint32_t letzte_pause = JetztMs();
        while (!leitung_.Getrennt()) {
            // Nachholen eines vollen Puffers laesst Lesen nie warten; ohne
            // kurze Pause kommt die Leerlaufaufgabe nicht dran (Watchdog).
            if (JetztMs() - letzte_pause >= 200) {
                vTaskDelay(1);
                letzte_pause = JetztMs();
            }
            const int n = leitung_.Lesen(puffer, sizeof(puffer), 20);
            if (n < 0) break;
            if (n > 0) {
                z_bytes += n;
                leser.Einlesen(puffer, (size_t)n);
            }

            if (leser.MenueZeichen()) {
                letztes_menue = JetztMs();
                if (spiel_geladen_ || !hashes_.empty()) {
                    ESP_LOGI(TAG, "Dreamcast im DC-RAW-Menue, Spiel beendet.");
                    SpielEntladen();
                    hashes_.clear();
                    basis::OsscListe("", {});
                    basis::OsscMeldung("Coder's Cable connected", "Waiting for a game", true);
                }
            }

            core::HashPaket hp;
            while (leser.NaechstesHashpaket(hp)) {
                if (hp.hashes.empty()) continue;
                if (!hashes_.empty() && hashes_[0] == hp.hashes[0]) continue;   // dasselbe Spiel
                if (laden_laeuft_) continue;                                    // erst Laden abwarten
                SpielEntladen();
                hashes_ = hp.hashes;
                hash_index_ = 0;
                aus_cache_ = false;
                {
                    // Reihenfolge: gemerkte Variante dieses Spiels, sonst die zuletzt
                    // passende eines anderen Spiels, danach alle uebrigen.
                    int v = VarianteLesen(hashes_[0]);
                    if (v >= 0 && (size_t)v < hashes_.size()) aus_cache_ = true;
                    else v = LetzteVariante();
                    reihe_.clear();
                    if (v >= 0 && (size_t)v < hashes_.size()) reihe_.push_back((size_t)v);
                    for (size_t i = 0; i < hashes_.size(); ++i)
                        if ((int)i != v) reihe_.push_back(i);
                }
                naechster_versuch_ = JetztMs();
                t_kennung_ = JetztMs();
                erste_auswertung_gemeldet_ = false;
                titel_ = hp.titel;
                bildnummer_da = false;
                ESP_LOGI(TAG, "Spielkennung: \"%s\" (%u Varianten%s)", hp.titel.c_str(), (unsigned)hp.hashes.size(),
                         aus_cache_ ? ", Variante aus dem Speicher" : "");
            }
            NaechsterHash();

            core::DatenPaket dp;
            while (leser.NaechstesDatenpaket(dp)) {
                letztes_paket = JetztMs();
                ++z_pakete;
                if (dp.id != kVorgabeListe || liste_.empty()) continue;
                if (!dp.aenderung) {
                    if (dp.daten.size() != soll_) {
                        ++z_falsch;
                        // gemerkte Liste passt nicht zur Karte (Karte neu eingerichtet?): neu bilden
                        if (liste_aus_cache_ && ++laenge_falsch_ >= 20 && spiel_id_) {
                            ESP_LOGW(TAG, "Gemerkte Adressliste passt nicht, wird neu gebildet.");
                            ListeLoeschenNvs(spiel_id_);
                            ListeHolen(spiel_id_);
                        }
                        continue;
                    }
                    stand_ = dp.daten;
                    stand_gueltig_ = true;
                } else if (!stand_gueltig_ || !core::AenderungAnwenden(dp, stand_)) {
                    continue;
                }
                if (spiel_geladen_) {
                    uint32_t schritte = 1;
                    if (bildnummer_da && dp.bild > letzte_bildnummer && dp.bild - letzte_bildnummer <= 4)
                        schritte = dp.bild - letzte_bildnummer;
                    letzte_bildnummer = dp.bild;
                    bildnummer_da = true;
                    for (uint32_t i = 0; i < schritte; ++i) rc_client_do_frame(client_);
                    z_bilder += schritte;
                    letzte_auswertung = letztes_idle = JetztMs();
                    if (!erste_auswertung_gemeldet_) {
                        erste_auswertung_gemeldet_ = true;
                        ESP_LOGI(TAG, "Erste Auswertung (gruen) nach %lu ms", (unsigned long)(letzte_auswertung - t_kennung_));
                    }
                }
            }
            uint32_t w[core::Paketleser::kDiagWorte];
            leser.NaechsteZaehler(w);
            uint32_t b[3];
            leser.NaechsteBildrate(b);
            core::Paketleser::KabelPaket kp;
            while (leser.NaechstesKabelpaket(kp)) {}
            core::Paketleser::GdPaket gp;
            while (leser.NaechstesGdPaket(gp)) {}
            leser.UeberschriebenMeldungen();

            // Daten fliessen, aber keine Kennung (Geraet erst nach dem Spielstart an)
            const uint32_t jetzt = JetztMs();
            if (hashes_.empty() && letztes_paket && jetzt - letztes_paket < 3000 &&
                jetzt - letztes_menue > 3000 && jetzt - letzte_hashanfrage > 2000) {
                letzte_hashanfrage = jetzt;
                const auto a = core::AnfrageHash();
                leitung_.Schreiben(a.data(), a.size());
            }

            if (jetzt - letztes_idle >= 1000) {
                letztes_idle = jetzt;
                rc_client_idle(client_);
            }

            if (jetzt - letzte_ausgabe >= 1000) {
                letzte_ausgabe = jetzt;
                ESP_LOGI(TAG, "1 s: %lu Byte, %lu Pakete, %lu ausgewertet, Laenge falsch %lu, Pruefsummenfehler %llu, verloren %lu",
                         (unsigned long)z_bytes, (unsigned long)z_pakete, (unsigned long)z_bilder,
                         (unsigned long)z_falsch, (unsigned long long)leser.Fehler(),
                         (unsigned long)leitung_.Verloren());
                z_bytes = z_pakete = z_bilder = 0;
                if (offen_)
                    led::zeige(led::Zustand::Nacharbeit);
                else if (spiel_geladen_ && letzte_auswertung && jetzt - letzte_auswertung < 3000)
                    led::zeige(led::Zustand::Bereit);
                else
                    led::zeige(led::Zustand::WartetAufSpiel);
            }
        }

        ESP_LOGI(TAG, "Coder's Cable abgezogen.");
        basis::OsscListe("", {});
        SpielEntladen();
        rc_client_destroy(client_);
        client_ = nullptr;
        leitung_.Schliessen();
        hashes_.clear();
        angemeldet_ = laden_laeuft_ = offen_ = false;
        laeuft_ = false;
    }

    basis::NeuesGeraet geraet_;
    Anmeldung anmeldung_;
    basis::Leitung leitung_;
    volatile bool laeuft_ = false;
    rc_client_t* client_ = nullptr;
    bool angemeldet_ = false, spiel_geladen_ = false, laden_laeuft_ = false, offen_ = false;
    std::vector<std::string> hashes_;
    std::vector<size_t> reihe_;   // Versuchsreihenfolge der Varianten
    size_t hash_index_ = 0;       // Position in reihe_
    uint32_t naechster_versuch_ = 0;
    std::string titel_;
    std::vector<core::Bereich> liste_;
    std::vector<uint32_t> versatz_;
    std::vector<uint8_t> stand_;
    size_t soll_ = 0;
    bool stand_gueltig_ = false;
    bool aus_cache_ = false, liste_aus_cache_ = false, erste_auswertung_gemeldet_ = false;
    uint32_t spiel_id_ = 0, t_kennung_ = 0, laenge_falsch_ = 0;
};

DreamRaw* DreamRaw::self_ = nullptr;

// Sucht im Empfangenen nach dem Kennzeichen eines Geraets.
bool EnthaeltDc(const uint8_t* p, int n) {
    for (int i = 0; i + 2 < n; ++i)
        if (p[i] == 'D' && p[i + 1] == 'C' && p[i + 2] == 'R') return true;
    return false;
}
bool EnthaeltSaroo(const uint8_t* p, int n) {
    // protocol.h: Magic A5 5A, danach TYPE (Bericht, Lebenszeichen, Hallo, Disc-Kopf)
    for (int i = 0; i + 2 < n; ++i)
        if (p[i] == 0xA5 && p[i + 1] == 0x5A && p[i + 2] >= 0x01 && p[i + 2] <= 0x04) return true;
    return false;
}

// Hoert abwechselnd mit der Baudrate der Dreamcast und der SAROO mit, bis eines
// der beiden Geraete sich meldet (DC-RAW jede Sekunde, die SAROO mit ihrem
// Lebenszeichen). Gesendet wird dabei nichts.
bool Hoeren(basis::Leitung& l, bool (*erkannt)(const uint8_t*, int), int ms) {
    static uint8_t p[512];
    const uint32_t ende = JetztMs() + (uint32_t)ms;
    l.Leeren();
    while ((int32_t)(ende - JetztMs()) > 0) {
        const int n = l.Lesen(p, sizeof(p), 50);
        if (n < 0) return false;
        if (n > 0 && erkannt(p, n)) return true;
    }
    return false;
}

}  // namespace

Modul& ModulDreamRaw() {
    static DreamRaw m;
    return m;
}

bool WandlerMehrdeutig(uint16_t vid, uint16_t pid) { return vid == 0x10C4 && pid == 0xEA60; }

Modul* WandlerZuordnen(const basis::NeuesGeraet& g) {
    basis::Leitung l;
    std::string fehler;
    if (!l.Oeffnen(g.vid, g.pid, g.adresse, kBaudDc, &fehler)) {
        ESP_LOGE(TAG, "Wandler nicht nutzbar: %s", fehler.c_str());
        return nullptr;
    }
    // Der Hook eines laufenden Spiels sendet nur mit CTS. Die CDC-Anfrage fuer
    // RTS beantwortet der CP210x nicht (STALL), RTS kommt nur ueber SET_FLOW.
    // Ohne das meldet sich nach einem Neustart des Boards nur das DC-RAW-Menue.
    l.SteuerleitungenSetzen(true, true);
    uint8_t fluss_vorher[16] = {};
    const bool fluss_gesetzt = l.Cp210xFlusssteuerung(fluss_vorher);
    ESP_LOGI(TAG, "CP210x: hoere mit, ob Dreamcast oder SAROO ...");
    Modul* m = nullptr;
    for (int runde = 0; !m && !l.Getrennt(); ++runde) {
        l.BaudSetzen(kBaudDc);
        if (Hoeren(l, EnthaeltDc, 1500)) { m = &ModulDreamRaw(); break; }
        if (l.Getrennt()) break;
        l.BaudSetzen(kBaudSaroo);
        if (Hoeren(l, EnthaeltSaroo, 1500)) { m = &ModulRawTurn(); break; }
        if (runde % 10 == 9) ESP_LOGI(TAG, "Noch kein Signal - Konsole einschalten.");
    }
    // RAW-TURN arbeitet ohne Flusssteuerung: vorherige Einstellung zurueck
    if (fluss_gesetzt && m != &ModulDreamRaw() && !l.Getrennt()) l.Cp210xFlussSetzen(fluss_vorher);
    l.Schliessen();
    if (m) ESP_LOGI(TAG, "Am Wandler: %s", m->Name());
    return m;
}
