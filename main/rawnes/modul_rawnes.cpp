// RAW-NES auf dem Geraet: EverDrive N8 PRO am USB-Host-Anschluss.
//
// Noch nicht umgesetzt. Das Geraet wird erkannt und gemeldet, damit beim
// Umstecken klar ist, dass das Board es sieht.

#include "modul.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "basis/led_rgb.h"
#include "basis/leitung.h"

namespace {

const char* TAG = "RAW-NES";

class RawNes : public Modul {
public:
    const char* Name() const override { return "RAW-NES"; }

    bool PasstZu(uint16_t vid, uint16_t pid) const override {
        return vid == 0x38DF && pid == 0x0017;
    }

    bool Starten(const basis::NeuesGeraet& g, const Anmeldung&) override {
        if (laeuft_) return false;
        geraet_ = g;
        laeuft_ = true;
        if (xTaskCreatePinnedToCore(&RawNes::Aufgabe, "rawnes", 8192, this, 5, nullptr, 1) !=
            pdPASS) {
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

    void Schleife() {
        ESP_LOGW(TAG, "EverDrive N8 PRO erkannt. RAW-NES ist auf dem Geraet noch nicht "
                      "umgesetzt.");
        led::zeige(led::Zustand::NichtUnterstuetzt);
        // Oeffnen, damit das Abziehen gemeldet wird.
        std::string fehler;
        if (!leitung_.Oeffnen(geraet_.vid, geraet_.pid, geraet_.adresse, 0, &fehler)) {
            ESP_LOGW(TAG, "Leitung nicht offen: %s", fehler.c_str());
            vTaskDelay(pdMS_TO_TICKS(5000));
        } else {
            while (!leitung_.Getrennt()) vTaskDelay(pdMS_TO_TICKS(200));
            leitung_.Schliessen();
        }
        laeuft_ = false;
    }

    basis::NeuesGeraet geraet_;
    basis::Leitung leitung_;
    volatile bool laeuft_ = false;
};

}  // namespace

Modul& ModulRawNes() {
    static RawNes m;
    return m;
}
