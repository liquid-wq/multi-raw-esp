#include "leitung.h"

#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/idf_additions.h"
#include "esp_private/cdc_host_common.h"
#include "usb/usb_host.h"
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

// Der CH340 puffert nur wenige Bytes, bei 1 MBaud reicht das fuer Bruchteile
// einer Millisekunde. Der USB-Treiber darf deshalb nicht warten: Er meldet
// sonst jede Statusmeldung des Wandlers auf der Konsole (115200 Baud, rund
// 9 ms) und holt so lange nichts ab. Vorrang nur, solange der Wandler offen ist.
void TreiberVorrang(bool an) {
    static UBaseType_t vorher = 0;
    TaskHandle_t t = xTaskGetHandle("USB-CDC");
    esp_log_level_set("cdc_acm", an ? ESP_LOG_ERROR : ESP_LOG_INFO);
    if (!t) return;
    if (an && !vorher) {
        vorher = uxTaskPriorityGet(t);
        vTaskPrioritySet(t, configMAX_PRIORITIES - 1);
    } else if (!an && vorher) {
        vTaskPrioritySet(t, vorher);
        vorher = 0;
    }
}

}  // namespace

// Der CDC-Treiber haelt nur einen Empfangsauftrag bereit. Der CH340 schliesst
// ihn nach jedem kurzen Paket ab, und bis zum naechsten Auftrag holt niemand
// etwas ab; bei 1 MBaud laeuft sein Puffer dabei ueber. Mit mehreren Auftraegen
// startet der USB-Baustein den naechsten ohne Pause. Alle Auftraege desselben
// Endpunkts werden der Reihe nach fertig und in derselben Aufgabe gemeldet.
void Leitung::ZusatzRueckruf(usb_transfer_t* t) {
    Leitung* self = static_cast<Leitung*>(t->context);
    if (t->status == USB_TRANSFER_STATUS_COMPLETED) {
        if (t->actual_num_bytes > 0)
            DatenRueckruf(t->data_buffer, (size_t)t->actual_num_bytes, self);
        if (!self->zusatz_ende_ && usb_host_transfer_submit(t) == ESP_OK) return;
    }
    self->zusatz_offen_ = self->zusatz_offen_ - 1;
}

void Leitung::ZusatzStarten() {
    const usb_transfer_t* vorbild = hdl_ ? hdl_->data.in_xfer : nullptr;
    const int mps = hdl_ ? hdl_->data.in_mps : 0;
    if (!vorbild || mps <= 0) return;
    zusatz_ende_ = false;
    int bereit = 0;
    for (int i = 0; i < kZusatz; ++i) {
        usb_transfer_t* t = nullptr;
        if (usb_host_transfer_alloc(512, 0, &t) != ESP_OK) break;
        t->callback = &Leitung::ZusatzRueckruf;
        t->context = this;
        t->device_handle = vorbild->device_handle;
        t->bEndpointAddress = vorbild->bEndpointAddress;
        t->num_bytes = 512 - 512 % mps;
        zusatz_[i] = t;
        ++bereit;
    }
    // Zaehler vor dem Absenden setzen: Die Rueckrufe laufen auf dem anderen Kern.
    zusatz_offen_ = bereit;
    int fehlen = 0;
    for (int i = 0; i < bereit; ++i)
        if (usb_host_transfer_submit(zusatz_[i]) != ESP_OK) ++fehlen;
    if (fehlen) {
        ESP_LOGW(TAG, "%d Empfangsauftraege nicht gestartet.", fehlen);
        vTaskSuspendAll();
        zusatz_offen_ = zusatz_offen_ - fehlen;
        xTaskResumeAll();
    }
}

// Vor dem Schliessen des Treibers: Er gibt den Endpunkt frei, dann darf kein
// Auftrag mehr offen sein.
void Leitung::ZusatzBeenden() {
    if (!zusatz_[0]) return;
    zusatz_ende_ = true;
    if (!getrennt_ && zusatz_offen_ > 0) {
        const usb_device_handle_t dev = zusatz_[0]->device_handle;
        const uint8_t ep = zusatz_[0]->bEndpointAddress;
        if (usb_host_endpoint_halt(dev, ep) == ESP_OK) usb_host_endpoint_flush(dev, ep);
        usb_host_endpoint_clear(dev, ep);
    }
    for (int i = 0; i < 100 && zusatz_offen_ > 0; ++i) vTaskDelay(pdMS_TO_TICKS(10));
    if (zusatz_offen_ > 0) ESP_LOGW(TAG, "%d Empfangsauftraege noch offen.", zusatz_offen_);
    for (usb_transfer_t*& t : zusatz_) {
        if (t && zusatz_offen_ <= 0) usb_host_transfer_free(t);
        t = nullptr;
    }
    zusatz_offen_ = 0;
}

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
        TreiberVorrang(true);
        err = ch34x_vcp_open(pid, 0, &cfg, &hdl_);
        if (err != ESP_OK) TreiberVorrang(false);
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
    if (vid == NANJING_QINHENG_MICROE_VID) ZusatzStarten();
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
        ZusatzBeenden();
        cdc_acm_host_close(hdl_);
        hdl_ = nullptr;
        TreiberVorrang(false);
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
