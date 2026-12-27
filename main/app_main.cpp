// MULTI-RAW auf dem ESP32-S3: ein Geraet fuer RAW-TURN, MEGA-RAW, RAW-NES,
// RAW-SNES und DREAM-RAW.
//
// Am USB-Host-Anschluss haengt immer genau ein Geraet: die SAROO ueber ihren
// Seriell-Wandler, der Mega EverDrive, der EverDrive N8 PRO, das FXPak Pro
// oder das Coder's Cable der Dreamcast. Was steckt, wird an der USB-Kennung
// erkannt und das passende Modul gestartet; beim CP210x, den SAROO und
// Dreamcast gleichermassen nutzen, entscheidet der Datenverkehr. Wird
// umgesteckt, beendet sich das alte Modul und das neue startet.
//
// Ohne Zugangsdaten oeffnet das Geraet den Hotspot "MULTI-RAW" mit der
// Einrichtungsseite. BOOT-Taste beim Einschalten 3 s halten loescht die
// Zugangsdaten.
//
// Status ueber die RGB-LED:
//   rot      Start / Fehler          blau     WLAN-Verbindung und Anmeldung
//   gelb     wartet auf Geraet oder Spiel
//   gruen    Ueberwachung laeuft     violett  Buchung offen, wird wiederholt
//   weiss    Hook nachgetragen, Spiel einmal neu starten
//   orange   Geraet erkannt, aber nicht unterstuetzt
//   blau blinkend  Einrichtung offen (Hotspot MULTI-RAW)
//   Regenbogen  Freischaltung

#include <cstdio>
#include <cstring>
#include <string>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "basis/app_sitzung.h"
#include "basis/geraete.h"
#include "basis/konsole.h"
#include "basis/led_rgb.h"
#include "basis/neustart.h"
#include "basis/ossc.h"
#include "basis/popup_wahl.h"
#include "basis/portal.h"
#include "basis/selbstupdate.h"
#include "basis/wlan.h"
#include "basis/zugang.h"
#include "core/ra.h"
#include "modul.h"

namespace {

const char* TAG = "MULTI-RAW";
constexpr gpio_num_t kBootTaste = GPIO_NUM_0;

// BOOT-Taste in den ersten drei Sekunden gehalten?
bool TasteGehalten() {
    gpio_config_t io = {};
    io.pin_bit_mask = 1ULL << kBootTaste;
    io.mode = GPIO_MODE_INPUT;
    io.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&io);
    for (int i = 0; i < 30; ++i) {
        if (gpio_get_level(kBootTaste) != 0) return false;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return true;
}

[[noreturn]] void EinrichtungOffen(const basis::Zugang& z) {
    basis::UpdateBestaetigen();   // laeuft bis zur Einrichtung, das genuegt
    led::zeige(led::Zustand::Einrichtung);
    basis::KonsoleMelden("EINRICHTUNG_OFFEN", z.fehler);
    // Sonst bliebe der Startbalken auf "Starting" stehen und es saehe aus wie haengen.
    // Mit Fehler (WLAN, Anmeldung) bleibt dessen Meldung stehen.
    if (z.fehler.empty()) basis::OsscMeldung("Setup needed", "Use the setup program", true);
    basis::PortalStarten(z);
    // Verbindet sich das gespeicherte WLAN doch noch (Router war nur kurz weg),
    // geht es ohne Eingabe weiter.
    while (true) {
        basis::NeuesGeraet g;
        if (basis::NaechstesGeraet(&g, 1000)) basis::AppEinrichtung(g, z);
        if (z.Einrichtbar() && basis::WlanSteht()) {
            ESP_LOGI(TAG, "WLAN ist doch erreichbar, Neustart.");
            basis::Zugang neu = z;
            neu.fehler.clear();
            basis::ZugangSpeichern(neu);
            esp_restart();
        }
    }
}

// Zugang aus der sdkconfig, falls dort einer steht.
void SdkconfigZugang(basis::Zugang* z) {
    if (z->Einrichtbar()) return;
    if (std::strcmp(CONFIG_RA_WIFI_SSID, "myssid") == 0) return;
    z->wlan_name = CONFIG_RA_WIFI_SSID;
    z->wlan_passwort = CONFIG_RA_WIFI_PASSWORD;
    z->ra_benutzer = CONFIG_RA_USERNAME;
    z->ra_passwort_neu = CONFIG_RA_PASSWORD;
}

// Einmal anmelden, der Schluessel gilt fuer alle Module. Bei Netzfehlern wird
// weiter versucht; lehnt RetroAchievements ab, oeffnet die Einrichtung.
Anmeldung Anmelden(basis::Zugang& z) {
    core::RaClient client;
    for (int versuch = 1;; ++versuch) {
        std::string fehler;
        bool ok;
        if (!z.ra_passwort_neu.empty()) {
            ok = client.Anmelden(z.ra_benutzer, z.ra_passwort_neu, &fehler);
        } else {
            client.TokenSetzen(z.ra_benutzer, z.ra_token);
            ok = client.Anmelden(z.ra_benutzer, "", &fehler);
        }
        if (ok) {
            ESP_LOGI(TAG, "Angemeldet als %s.", client.Benutzer().c_str());
            basis::KonsoleMelden("ANMELDUNG_OK", client.Benutzer());
            basis::OsscFortschritt(90, "Logged in: " + client.Benutzer());
            if (z.ra_token != client.Token() || !z.ra_passwort_neu.empty() || !z.fehler.empty()) {
                z.ra_token = client.Token();
                z.ra_passwort_neu.clear();
                z.fehler.clear();
                basis::ZugangSpeichern(z);
            }
            Anmeldung a;
            a.benutzer = client.Benutzer();
            a.token = client.Token();
            return a;
        }
        if (client.AnmeldungAbgelehnt()) {
            ESP_LOGE(TAG, "RetroAchievements lehnt die Anmeldung ab: %s", fehler.c_str());
            basis::KonsoleMelden("ANMELDUNG_FEHLER", fehler);
            basis::OsscMeldung("Login rejected", fehler, true);
            z.fehler = "RetroAchievements lehnt die Anmeldung ab: " + fehler;
            z.ra_passwort_neu.clear();
            z.ra_token.clear();
            basis::ZugangSpeichern(z);
            EinrichtungOffen(z);
        }
        int warten = versuch * 5;
        if (warten > 60) warten = 60;
        ESP_LOGW(TAG, "Anmeldung nicht moeglich: %s. Neuer Versuch in %d s.", fehler.c_str(),
                 warten);
        basis::KonsoleMelden("ANMELDUNG_WARTET", fehler);
        if (versuch == 1) basis::OsscMeldung("Login not possible yet", fehler + " - retrying");
        vTaskDelay(pdMS_TO_TICKS(warten * 1000));
    }
}

Modul* ModulFuer(uint16_t vid, uint16_t pid) {
    Modul* alle[] = {&ModulRawTurn(), &ModulMegaRaw(), &ModulRawNes(), &ModulRawSnes()};
    for (Modul* m : alle)
        if (m->PasstZu(vid, pid)) return m;
    return nullptr;
}

}  // namespace

extern "C" void app_main(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    ESP_LOGI(TAG, "MULTI-RAW Build %d, Quellen %s", MR_BUILD, MR_FINGERABDRUCK);
    basis::NeustartPruefen();
    led::init(CONFIG_RA_LED_GPIO);
    led::zeige(led::Zustand::Start);
    // Einrichtung vom PC aus (Einrichtungswerkzeug), auch ohne WLAN.
    basis::KonsoleStarten();
    basis::KonsoleMelden("START", std::to_string(MR_BUILD) + " " + MR_FINGERABDRUCK);
    if (TasteGehalten()) {
        ESP_LOGW(TAG, "BOOT-Taste gehalten: Zugangsdaten geloescht.");
        basis::ZugangLoeschen();
    }

    if (!basis::GeraeteStarten()) {
        ESP_LOGE(TAG, "USB-Host kommt nicht hoch.");
        led::zeige(led::Zustand::Fehler);
        return;
    }

    basis::OsscStarten();   // frueh, damit auch WLAN- und Anmeldefehler im Bild erscheinen
    basis::WlanStarten();
    basis::Zugang zugang;
    basis::ZugangLaden(&zugang);
    SdkconfigZugang(&zugang);
    if (!zugang.Einrichtbar()) {
        ESP_LOGI(TAG, "Noch nicht eingerichtet. Hotspot MULTI-RAW verbinden.");
        EinrichtungOffen(zugang);
    }

    led::zeige(led::Zustand::Verbindet);
    basis::KonsoleMelden("WLAN_VERBINDE");
    basis::OsscFortschritt(25, "Connecting to WiFi");
    if (!basis::WlanVerbinden(zugang.wlan_name, zugang.wlan_passwort, 30000)) {
        ESP_LOGW(TAG, "WLAN \"%s\" nicht erreichbar.", zugang.wlan_name.c_str());
        basis::KonsoleMelden("WLAN_FEHLER");
        if (basis::WlanAbgewiesen()) {
            basis::OsscMeldung("WiFi login failed", "Check the password for \"" + zugang.wlan_name + "\"", true);
            zugang.fehler = "Das WLAN \"" + zugang.wlan_name + "\" lehnt die Anmeldung ab. Stimmt das Passwort?";
        } else {
            basis::OsscMeldung("WiFi not found yet", "Still trying \"" + zugang.wlan_name + "\"", true);
            zugang.fehler = "Das WLAN \"" + zugang.wlan_name + "\" war noch nicht erreichbar.";
        }
        basis::ZugangSpeichern(zugang);
        EinrichtungOffen(zugang);
    }
    basis::KonsoleMelden("WLAN_OK");
    basis::UpdateBestaetigen();
    basis::OsscFortschritt(50, "WiFi connected");
    led::zeige(led::Zustand::Anmeldung);
    basis::ZeitStellen();
    basis::UpdateAusfuehren();
    basis::KonsoleMelden("ANMELDUNG");
    basis::OsscFortschritt(70, "Logging in");
    const Anmeldung anmeldung = Anmelden(zugang);
    basis::UpdateTasteStarten();
    led::zeige(led::Zustand::WartetAufSpiel);
    ESP_LOGI(TAG, "Bereit. Warte auf ein Geraet am USB-Anschluss.");
    basis::KonsoleMelden("BEREIT");
    // Start fertig - das ist NICHT die Verbindung zum Geraet, die meldet das Modul
    basis::OsscMeldung("MULTI-RAW ESP ready", "Waiting for a device", true);

    Modul* aktiv = nullptr;
    basis::NeuesGeraet wartend;
    bool wartet = false;

    while (true) {
        basis::NeuesGeraet g;
        if (basis::NaechstesGeraet(&g, 200) && !(aktiv && aktiv->Uebernimmt(g))) {
            wartend = g;
            wartet = true;
        }
        if (aktiv && !aktiv->Laeuft()) {
            ESP_LOGI(TAG, "%s beendet.", aktiv->Name());
            aktiv = nullptr;
            basis::PopupKonsole(0);
            led::zeige(led::Zustand::WartetAufSpiel);
            basis::OsscMeldung("MULTI-RAW ESP ready", "Waiting for a device", true);
        }
        // Neues Geraet erst, wenn das vorige Modul ganz fertig ist. Beim
        // schnellen Umstecken kommt das Anstecken oft vor dem Abschluss.
        if (!wartet || aktiv) continue;
        wartet = false;

        // CP210x: Coder's Cable der Dreamcast oder Wandler der SAROO. Entscheidet
        // der Datenverkehr; abgezogen, bevor sich etwas meldet -> nichts.
        Modul* m = nullptr;
        if (WandlerMehrdeutig(wartend.vid, wartend.pid)) {
            m = WandlerZuordnen(wartend);
            if (!m) continue;
        } else {
            m = ModulFuer(wartend.vid, wartend.pid);
        }
        if (!m) {
            ESP_LOGW(TAG, "Unbekanntes Geraet %04X:%04X - kein passendes Modul.", wartend.vid,
                     wartend.pid);
            led::zeige(led::Zustand::NichtUnterstuetzt);
            // Kennung nur im Protokoll; im Bild ein Hinweis, mit dem der Nutzer
            // etwas anfangen kann.
            basis::OsscMeldung("No supported device", "Check the USB connection", true);
            continue;
        }
        ESP_LOGI(TAG, "%04X:%04X -> %s", wartend.vid, wartend.pid, m->Name());
        if (!(basis::ModuleLaden() & basis::ModulBit(m->Name()))) {
            ESP_LOGW(TAG, "%s ist auf diesem Board nicht installiert.", m->Name());
            led::zeige(led::Zustand::NichtUnterstuetzt);
            basis::OsscMeldung(std::string(m->Name()) + " is not installed",
                               "Install it with the MULTI-RAW setup on your PC", true);
            continue;
        }
        // Ab hier gilt die Popup-Auswahl dieser Konsole.
        const uint32_t bit = basis::ModulBit(m->Name());
        const bool vorher = basis::PopupOsscErlaubt();
        basis::PopupKonsole(bit);
        if (vorher && !basis::PopupOsscErlaubt())
            basis::OsscAbloesen(basis::PopupWahl(bit) == basis::kPopupAus ? "Popups off" : "Popups in the game");
        if (m->Starten(wartend, anmeldung)) aktiv = m;
        else {
            basis::PopupKonsole(0);
            ESP_LOGE(TAG, "%s liess sich nicht starten.", m->Name());
        }
    }
}
