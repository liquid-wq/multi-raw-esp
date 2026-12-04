#include "led_rgb.h"

#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"

namespace led {
namespace {

const char *TAG = "LED";

rmt_channel_handle_t s_kanal = nullptr;
rmt_encoder_handle_t s_kodierer = nullptr;
SemaphoreHandle_t s_sperre = nullptr;
bool s_bereit = false;

// Grundzustand, auf den nach einer Feier zurueckgefallen wird.
volatile Zustand s_grund = Zustand::Start;
// Zeitpunkt, bis zu dem der Regenbogen laeuft (0 = laeuft nicht).
volatile TickType_t s_feierBis = 0;

constexpr uint8_t kHell = CONFIG_RA_LED_HELLIGKEIT;

void sende(uint8_t r, uint8_t g, uint8_t b) {
    if (!s_bereit) return;
    xSemaphoreTake(s_sperre, portMAX_DELAY);
    // WS2812 erwartet die Reihenfolge Gruen, Rot, Blau.
    uint8_t daten[3] = {g, r, b};
    rmt_transmit_config_t tx = {};
    tx.loop_count = 0;
    if (rmt_transmit(s_kanal, s_kodierer, daten, sizeof(daten), &tx) == ESP_OK) {
        rmt_tx_wait_all_done(s_kanal, 100);
    }
    xSemaphoreGive(s_sperre);
}

// Farbwinkel 0..359 in RGB, volle Saettigung, Helligkeit `wert`.
// Sechs Sektoren zu 60 Grad, ganzzahlig - reicht fuer eine Statusanzeige
// und spart Fliesskomma.
void hsvNachRgb(int winkel, uint8_t wert, uint8_t& r, uint8_t& g, uint8_t& b) {
    const int sektor = (winkel / 60) % 6;
    const int rest   = winkel % 60;
    const uint8_t auf = (uint8_t)((wert * rest) / 60);
    const uint8_t ab  = (uint8_t)(wert - auf);
    switch (sektor) {
        case 0: r = wert; g = auf;  b = 0;    break;
        case 1: r = ab;   g = wert; b = 0;    break;
        case 2: r = 0;    g = wert; b = auf;  break;
        case 3: r = 0;    g = ab;   b = wert; break;
        case 4: r = auf;  g = 0;    b = wert; break;
        default:r = wert; g = 0;    b = ab;   break;
    }
}

void farbeFuer(Zustand z) {
    switch (z) {
        case Zustand::Start:          sende(kHell, 0, 0);          break;  // rot
        case Zustand::Verbindet:      sende(0, 0, kHell);          break;  // blau
        case Zustand::Anmeldung:      sende(0, 0, kHell);          break;  // blau wie Verbindet
        case Zustand::WartetAufSpiel: sende(kHell, kHell / 2, 0);  break;  // gelb
        case Zustand::Bereit:         sende(0, kHell, 0);          break;  // gruen
        case Zustand::Nacharbeit:     sende(kHell, 0, kHell);      break;  // violett
        case Zustand::Fehler:         sende(kHell, 0, 0);          break;  // rot
        case Zustand::NichtUnterstuetzt: sende(kHell, kHell / 5, 0); break; // orange
        case Zustand::Neustart:       sende(kHell, kHell, kHell);  break;  // weiss
        case Zustand::Einrichtung:    sende(0, 0, kHell);          break;  // blau, blinkt
    }
}

// Eigene Aufgabe fuer die Anzeige. Der Regenbogen laeuft dadurch NEBENHER -
// wuerde er im Aufrufer laufen, stuende die Achievement-Ueberwachung fuer
// die ganze Dauer still, und bei zehn Sekunden waere das zu viel: in der
// Zeit koennten flankenabhaengige Bedingungen durchrutschen.
void anzeigeAufgabe(void *) {
    int winkel = 0;
    Zustand gemalt = Zustand::Start;
    bool neu_malen = true;              // erzwingt das erste Malen
    int blinktakt = 0;
    while (true) {
        if (s_feierBis != 0) {
            if (xTaskGetTickCount() < s_feierBis) {
                uint8_t r, g, b;
                hsvNachRgb(winkel, kHell, r, g, b);
                sende(r, g, b);
                winkel = (winkel + 9) % 360;
                vTaskDelay(pdMS_TO_TICKS(20));
                continue;
            }
            s_feierBis = 0;
            neu_malen = true;           // danach Grundfarbe neu setzen
        }

        Zustand jetzt = s_grund;
        if (jetzt == Zustand::Einrichtung) {
            // Blau im Halbsekundentakt: unterscheidbar vom ruhigen Blau
            // beim Verbinden.
            if (blinktakt == 0) farbeFuer(jetzt);
            if (blinktakt == 10) sende(0, 0, 0);
            blinktakt = (blinktakt + 1) % 20;
            gemalt = jetzt;
        } else if (neu_malen || jetzt != gemalt) {
            farbeFuer(jetzt);
            gemalt = jetzt;
            neu_malen = false;
            blinktakt = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

} // namespace

void init(int gpio) {
    rmt_tx_channel_config_t kanalCfg = {};
    kanalCfg.gpio_num = (gpio_num_t)gpio;
    kanalCfg.clk_src = RMT_CLK_SRC_DEFAULT;
    kanalCfg.resolution_hz = 10 * 1000 * 1000;   // 0,1 us je Schritt
    kanalCfg.mem_block_symbols = 64;
    kanalCfg.trans_queue_depth = 4;

    if (rmt_new_tx_channel(&kanalCfg, &s_kanal) != ESP_OK) {
        ESP_LOGW(TAG, "RMT-Kanal nicht verfuegbar - Statusanzeige bleibt aus.");
        return;
    }

    // WS2812-Zeiten bei 0,1 us je Schritt:
    // Null = 0,3 us hoch / 0,9 us tief, Eins = 0,9 us hoch / 0,3 us tief.
    rmt_bytes_encoder_config_t encCfg = {};
    encCfg.bit0.level0 = 1; encCfg.bit0.duration0 = 3;
    encCfg.bit0.level1 = 0; encCfg.bit0.duration1 = 9;
    encCfg.bit1.level0 = 1; encCfg.bit1.duration0 = 9;
    encCfg.bit1.level1 = 0; encCfg.bit1.duration1 = 3;
    encCfg.flags.msb_first = 1;

    if (rmt_new_bytes_encoder(&encCfg, &s_kodierer) != ESP_OK) {
        ESP_LOGW(TAG, "RMT-Kodierer nicht verfuegbar - Statusanzeige bleibt aus.");
        rmt_del_channel(s_kanal);
        s_kanal = nullptr;
        return;
    }

    if (rmt_enable(s_kanal) != ESP_OK) {
        ESP_LOGW(TAG, "RMT-Kanal nicht einschaltbar - Statusanzeige bleibt aus.");
        return;
    }

    s_sperre = xSemaphoreCreateMutex();
    if (s_sperre == nullptr) {
        ESP_LOGW(TAG, "Kein Mutex fuer die Statusanzeige - bleibt aus.");
        return;
    }

    s_bereit = true;

    if (xTaskCreate(anzeigeAufgabe, "led", 2560, nullptr, 1, nullptr) != pdPASS) {
        ESP_LOGW(TAG, "Anzeige-Aufgabe nicht startbar - bleibt aus.");
        s_bereit = false;
        return;
    }

    ESP_LOGI(TAG, "Statusanzeige aktiv an GPIO %d, Helligkeit %d.", gpio, (int)kHell);
}

void zeige(Zustand z) {
    s_grund = z;
}

void feier() {
    if (!s_bereit) return;
    s_feierBis = xTaskGetTickCount() + pdMS_TO_TICKS(CONFIG_RA_LED_FEIER_MS);
}

} // namespace led
