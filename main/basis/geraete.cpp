#include "geraete.h"

#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "usb/cdc_acm_host.h"
#include "usb/usb_host.h"

namespace basis {
namespace {

const char* TAG = "GERAETE";
QueueHandle_t s_neu = nullptr;
// Adressen, die der Rueckruf beim Start schon gemeldet hat. Verhindert, dass
// VorhandeneMelden dasselbe Geraet ein zweites Mal meldet.
uint32_t s_gemeldet[4] = {};

// Pumpt die Ereignisse der USB-Host-Bibliothek, solange das Geraet laeuft.
void HostAufgabe(void* arg) {
    usb_host_config_t cfg = {};
    cfg.skip_phy_setup = false;
    cfg.intr_flags = ESP_INTR_FLAG_LOWMED;
    cfg.peripheral_map = BIT0;
    const esp_err_t err = usb_host_install(&cfg);
    xTaskNotify((TaskHandle_t)arg, err == ESP_OK ? 1 : 2, eSetValueWithOverwrite);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB-Host nicht installierbar: %s", esp_err_to_name(err));
        vTaskDelete(nullptr);
        return;
    }
    while (true) {
        uint32_t flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
    }
}

// Aus dem Kontext des USB-Hosts. Hier nur die Kennung lesen und weiterreichen;
// geoeffnet wird das Geraet spaeter vom Modul.
void NeuesGeraetRueckruf(usb_device_handle_t dev) {
    const usb_device_desc_t* desc = nullptr;
    if (usb_host_get_device_descriptor(dev, &desc) != ESP_OK || !desc) return;
    // Ein Hub (z. B. mit Netzteil, damit das Coder's Cable Strom bekommt) ist
    // kein Geraet fuer ein Modul; die Geraete dahinter kommen einzeln.
    if (desc->bDeviceClass == 0x09) return;
    usb_device_info_t info = {};
    usb_host_device_info(dev, &info);

    NeuesGeraet g;
    g.vid = desc->idVendor;
    g.pid = desc->idProduct;
    g.adresse = info.dev_addr;
    ESP_LOGI(TAG, "Angesteckt: %04X:%04X an Adresse %u", g.vid, g.pid, g.adresse);
    if (g.adresse < 128) s_gemeldet[g.adresse / 32] |= 1u << (g.adresse % 32);
    if (s_neu) xQueueSend(s_neu, &g, 0);
}

void LeererRueckruf(const usb_host_client_event_msg_t*, void*) {}

// Ein Geraet, das schon beim Einschalten steckt, kann aufgezaehlt sein, bevor
// der CDC-Treiber seinen Rueckruf angemeldet hat. Es kaeme dann nie als neu
// an. Deshalb einmal nachsehen, was schon da ist.
void VorhandeneMelden() {
    usb_host_client_config_t cc = {};
    cc.is_synchronous = false;
    cc.max_num_event_msg = 4;
    cc.async.client_event_callback = LeererRueckruf;
    cc.async.callback_arg = nullptr;
    usb_host_client_handle_t client = nullptr;
    if (usb_host_client_register(&cc, &client) != ESP_OK) return;

    uint8_t adressen[8];
    int n = 0;
    if (usb_host_device_addr_list_fill(sizeof(adressen), adressen, &n) == ESP_OK) {
        for (int i = 0; i < n; ++i) {
            const uint8_t a = adressen[i];
            if (a < 128 && (s_gemeldet[a / 32] & (1u << (a % 32)))) continue;
            usb_device_handle_t dev = nullptr;
            if (usb_host_device_open(client, adressen[i], &dev) != ESP_OK) continue;
            NeuesGeraetRueckruf(dev);
            usb_host_device_close(client, dev);
        }
    }
    usb_host_client_deregister(client);
    for (uint32_t& w : s_gemeldet) w = 0;
}

}  // namespace

bool GeraeteStarten() {
    s_neu = xQueueCreate(4, sizeof(NeuesGeraet));
    if (!s_neu) return false;

    xTaskCreatePinnedToCore(HostAufgabe, "usb_host", 4096, xTaskGetCurrentTaskHandle(),
                            5, nullptr, 0);
    uint32_t ergebnis = 0;
    if (xTaskNotifyWait(0, UINT32_MAX, &ergebnis, pdMS_TO_TICKS(2000)) != pdTRUE ||
        ergebnis != 1)
        return false;

    cdc_acm_host_driver_config_t drv = {};
    drv.driver_task_stack_size = 6144;
    drv.driver_task_priority = 10;
    drv.xCoreID = 0;
    drv.new_dev_cb = NeuesGeraetRueckruf;
    const esp_err_t err = cdc_acm_host_install(&drv);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "CDC-Treiber nicht installierbar: %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "USB-Host bereit.");
    vTaskDelay(pdMS_TO_TICKS(500));
    VorhandeneMelden();
    return true;
}

bool NaechstesGeraet(NeuesGeraet* aus, int timeout_ms) {
    if (!s_neu || !aus) return false;
    return xQueueReceive(s_neu, aus, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

}  // namespace basis
