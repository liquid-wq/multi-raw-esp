#include "leitung.h"

#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/idf_additions.h"
#include "usb/vcp_ch34x.h"
#include "usb/vcp_cp210x.h"
#include "usb/vcp_ftdi.h"

namespace basis {
namespace {

const char* TAG = "LEITUNG";

// Bei 1 MBaud kommen rund 100 KByte je Sekunde. Der Puffer haelt damit gut
// eine Drittelsekunde, falls die lesende Aufgabe kurz nicht drankommt.
constexpr size_t kStromGross = 32 * 1024;
constexpr size_t kStromKlein = 8 * 1024;

}  // namespace

bool Leitung::DatenRueckruf(const uint8_t* data, size_t len, void* arg) {
    Leitung* self = static_cast<Leitung*>(arg);
    if (!self->strom_) return true;
    const size_t n = xStreamBufferSend(self->strom_, data, len, 0);
    if (n < len) self->verloren_ += (uint32_t)(len - n);
    return true;
}

void Leitung::EreignisRueckruf(const cdc_acm_host_dev_event_data_t* e, void* arg) {
    Leitung* self = static_cast<Leitung*>(arg);
    switch (e->type) {
        case CDC_ACM_HOST_DEVICE_DISCONNECTED:
            ESP_LOGI(TAG, "Geraet abgezogen.");
            self->getrennt_ = true;
            break;
        case CDC_ACM_HOST_ERROR:
            ESP_LOGW(TAG, "Fehler auf der Leitung: %d", e->data.error);
            break;
        default:
            break;
    }
}

bool Leitung::Oeffnen(uint16_t vid, uint16_t pid, uint8_t adresse, uint32_t baud,
                      std::string* fehler) {
    Schliessen();
    getrennt_ = false;
    verloren_ = 0;

    if (!strom_) {
        strom_ = xStreamBufferCreateWithCaps(kStromGross, 1, MALLOC_CAP_SPIRAM);
        if (!strom_) strom_ = xStreamBufferCreate(kStromKlein, 1);
        if (!strom_) {
            if (fehler) *fehler = "kein Speicher fuer den Empfangspuffer";
            return false;
        }
    }
    xStreamBufferReset(strom_);

    cdc_acm_host_device_config_t cfg = {};
    cfg.connection_timeout_ms = 3000;
    cfg.out_buffer_size = 512;
    cfg.in_buffer_size = 512;
    cfg.event_cb = &Leitung::EreignisRueckruf;
    cfg.data_cb = &Leitung::DatenRueckruf;
    cfg.user_arg = this;

    esp_err_t err;
    if (vid == NANJING_QINHENG_MICROE_VID) {
        err = ch34x_vcp_open(pid, 0, &cfg, &hdl_);
    } else if (vid == SILICON_LABS_VID) {
        err = cp210x_vcp_open(pid, 0, &cfg, &hdl_);
    } else if (vid == FTDI_VID) {
        err = ftdi_vcp_open(pid, 0, &cfg, &hdl_);
    } else {
        cdc_acm_host_open_config_t oc = {};
        oc.vid = vid;
        oc.pid = pid;
        oc.interface_idx = 0;
        oc.dev_addr = adresse;
        oc.connection_timeout_ms = cfg.connection_timeout_ms;
        oc.out_buffer_size = cfg.out_buffer_size;
        oc.in_buffer_size = cfg.in_buffer_size;
        oc.event_cb = cfg.event_cb;
        oc.data_cb = cfg.data_cb;
        oc.user_arg = cfg.user_arg;
        err = cdc_acm_host_open(&oc, &hdl_);
    }
    if (err != ESP_OK) {
        hdl_ = nullptr;
        if (fehler) *fehler = std::string("Oeffnen fehlgeschlagen: ") + esp_err_to_name(err);
        return false;
    }

    if (baud) {
        cdc_acm_line_coding_t lc = {};
        lc.dwDTERate = baud;
        lc.bCharFormat = 0;     // 1 Stoppbit
        lc.bParityType = 0;     // keine Paritaet
        lc.bDataBits = 8;
        err = cdc_acm_host_line_coding_set(hdl_, &lc);
        if (err != ESP_OK) {
            if (fehler) *fehler = std::string("Baudrate nicht setzbar: ") + esp_err_to_name(err);
            Schliessen();
            return false;
        }
        // Wie RAW-TURN am PC (serial.cpp): DTR und RTS aus.
        cdc_acm_host_set_control_line_state(hdl_, false, false);
    }
    ESP_LOGI(TAG, "Offen: %04X:%04X, %lu Baud", vid, pid, (unsigned long)baud);
    return true;
}

bool Leitung::SteuerleitungenSetzen(bool dtr, bool rts) {
    if (!hdl_) return false;
    return cdc_acm_host_set_control_line_state(hdl_, dtr, rts) == ESP_OK;
}

bool Leitung::BaudSetzen(uint32_t baud) {
    if (!hdl_) return false;
    cdc_acm_line_coding_t lc = {};
    lc.dwDTERate = baud;
    lc.bCharFormat = 0;
    lc.bParityType = 0;
    lc.bDataBits = 8;
    return cdc_acm_host_line_coding_set(hdl_, &lc) == ESP_OK;
}

// Silicon Labs AN571, Bitwerte wie im Linux-Treiber cp210x:
// 16 Byte ulControlHandshake, ulFlowReplace, ulXonLimit, ulXoffLimit (LE).
// Erratum CP2102N_E104: manche CP2102N lesen ulXonLimit als ulFlowReplace,
// deshalb steht der Wert in beiden Feldern (XON/XOFF wird nicht benutzt).
bool Leitung::Cp210xFlussSetzen(const uint8_t* einstellung) {
    if (!hdl_ || !einstellung) return false;
    uint8_t f[16];
    memcpy(f, einstellung, sizeof(f));
    return cdc_acm_host_send_custom_request(hdl_, 0x41, 0x13, 0, 0, sizeof(f), f) == ESP_OK;
}

bool Leitung::Cp210xFlusssteuerung(uint8_t* vorher) {
    if (!hdl_) return false;
    constexpr uint8_t kAnGeraet = 0x41, kVomGeraet = 0xC1, kSetFlow = 0x13, kGetFlow = 0x14;
    auto le32 = [](const uint8_t* p) { return (uint32_t)p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); };
    auto setze32 = [](uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; };
    uint8_t f[16] = {};
    if (cdc_acm_host_send_custom_request(hdl_, kVomGeraet, kGetFlow, 0, 0, sizeof(f), f) != ESP_OK) return false;
    if (vorher) memcpy(vorher, f, sizeof(f));
    uint32_t hs = le32(f), ers = le32(f + 4);
    hs &= ~(0x03u | 0x10u | 0x20u | 0x40u);   // DTR-Maske, DSR/DCD-Handshake, DSR-Empfindlichkeit
    hs |= 0x01u | 0x08u;                      // DTR aktiv, CTS-Handshake
    ers &= ~(0xC0u | 0x03u);                  // RTS-Maske, XON/XOFF aus
    ers |= 0x80u;                             // RTS = Flusssteuerung
    setze32(f, hs);
    setze32(f + 4, ers);
    setze32(f + 8, ers);
    if (cdc_acm_host_send_custom_request(hdl_, kAnGeraet, kSetFlow, 0, 0, sizeof(f), f) != ESP_OK) return false;
    uint8_t z[16] = {};
    if (cdc_acm_host_send_custom_request(hdl_, kVomGeraet, kGetFlow, 0, 0, sizeof(z), z) == ESP_OK)
        ESP_LOGI(TAG, "Flusssteuerung: %08lX %08lX %08lX %08lX", (unsigned long)le32(z),
                 (unsigned long)le32(z + 4), (unsigned long)le32(z + 8), (unsigned long)le32(z + 12));
    return true;
}

void Leitung::Schliessen() {
    if (hdl_) {
        cdc_acm_host_close(hdl_);
        hdl_ = nullptr;
    }
}

int Leitung::Lesen(uint8_t* ziel, size_t max, int timeout_ms) {
    if (!strom_) return -1;
    const size_t n = xStreamBufferReceive(strom_, ziel, max, pdMS_TO_TICKS(timeout_ms));
    if (n == 0 && (getrennt_ || !hdl_)) return -1;
    return (int)n;
}

bool Leitung::LiesGenau(uint8_t* ziel, size_t n, int timeout_ms) {
    const TickType_t start = xTaskGetTickCount();
    size_t da = 0;
    while (da < n) {
        const int vergangen = (int)pdTICKS_TO_MS(xTaskGetTickCount() - start);
        const int rest = timeout_ms - vergangen;
        if (rest <= 0) return false;
        const int r = Lesen(ziel + da, n - da, rest);
        if (r < 0) return false;
        da += (size_t)r;
    }
    return true;
}

bool Leitung::Schreiben(const uint8_t* daten, size_t n, int timeout_ms) {
    if (!hdl_ || getrennt_ || n == 0) return false;
    return cdc_acm_host_data_tx_blocking(hdl_, daten, n, (uint32_t)timeout_ms) == ESP_OK;
}

void Leitung::Leeren() {
    if (strom_) xStreamBufferReset(strom_);
}

}  // namespace basis
