// HTTPS fuer RAW-TURN auf dem Geraet: core/http.h ueber esp_http_client.
//
// Gleiche Naht wie in mega-raw (ra_network_esp.cpp): Nur diese Datei kennt die
// Plattform. Zertifikate kommen aus dem Buendel von ESP-IDF; RetroAchievements
// braucht dazu CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_CROSS_SIGNED_VERIFY.
#include "core/http.h"

#include <cctype>
#include <cstdio>
#include <cstring>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"

namespace core {
namespace {

const char* TAG = "HTTP";
const char* kAgent = "SaturnRA/1.0";

struct Sammler {
    std::string koerper;
    int wiederholen_nach = 0;
};

esp_err_t Ereignis(esp_http_client_event_t* evt) {
    Sammler* s = static_cast<Sammler*>(evt->user_data);
    if (!s) return ESP_OK;
    switch (evt->event_id) {
        case HTTP_EVENT_ON_HEADER:
            if (strcasecmp(evt->header_key, "Retry-After") == 0)
                s->wiederholen_nach = std::atoi(evt->header_value);
            break;
        // Den Koerper liest Anfrage() selbst mit esp_http_client_read.
        default:
            break;
    }
    return ESP_OK;
}

HttpAntwort Anfrage(const std::string& host, const std::string& pfad,
                    const std::string* formular, int timeout_ms) {
    HttpAntwort a;
    Sammler s;
    s.koerper.reserve(formular ? 32 * 1024 : 8 * 1024);
    const std::string url = "https://" + host + pfad;

    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.event_handler = Ereignis;
    cfg.user_data = &s;
    cfg.timeout_ms = timeout_ms;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.method = formular ? HTTP_METHOD_POST : HTTP_METHOD_GET;
    cfg.buffer_size = 4096;
    cfg.keep_alive_enable = false;

    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        a.fehler = "esp_http_client_init fehlgeschlagen";
        return a;
    }
    esp_http_client_set_header(c, "User-Agent", kAgent);
    if (formular) {
        esp_http_client_set_header(c, "Content-Type", "application/x-www-form-urlencoded");
    }

    // Nicht esp_http_client_perform: Das bricht bei HTTP 401 mit
    // ESP_ERR_NOT_SUPPORTED ab, sobald der Server "WWW-Authenticate: Bearer"
    // schickt (RetroAchievements bei abgelehntem Schluessel), und der Koerper mit der Absage geht verloren. Die Anmeldung
    // hielt das fuer einen Netzfehler und versuchte es endlos. Deshalb hier
    // oeffnen, senden, Kopf holen und den Koerper bei jedem Status lesen.
    const int laenge = formular ? (int)formular->size() : 0;
    esp_err_t err = esp_http_client_open(c, laenge);
    if (err == ESP_OK && laenge > 0) {
        int geschrieben = 0;
        while (geschrieben < laenge) {
            const int w = esp_http_client_write(c, formular->data() + geschrieben, laenge - geschrieben);
            if (w <= 0) { err = ESP_FAIL; break; }
            geschrieben += w;
        }
    }
    if (err == ESP_OK && esp_http_client_fetch_headers(c) < 0) err = ESP_FAIL;
    if (err == ESP_OK) {
        char puffer[1024];
        while (true) {
            const int n = esp_http_client_read(c, puffer, sizeof(puffer));
            if (n < 0) { err = ESP_FAIL; break; }
            if (n == 0) break;
            s.koerper.append(puffer, (size_t)n);
        }
    }
    if (err != ESP_OK) {
        a.fehler = std::string("Verbindung fehlgeschlagen: ") + esp_err_to_name(err);
        ESP_LOGW(TAG, "%s%s: %s", host.c_str(), pfad.c_str(), esp_err_to_name(err));
        esp_http_client_cleanup(c);
        return a;
    }
    a.status = esp_http_client_get_status_code(c);
    esp_http_client_close(c);
    esp_http_client_cleanup(c);

    a.koerper = std::move(s.koerper);
    a.wiederholen_nach = s.wiederholen_nach;
    a.ok = a.status >= 200 && a.status < 300;
    if (!a.ok) {
        char t[48];
        std::snprintf(t, sizeof(t), "HTTP %d", a.status);
        a.fehler = t;
    }
    return a;
}

}  // namespace

HttpAntwort HttpPost(const std::string& host, const std::string& pfad,
                     const std::string& formular, int timeout_ms) {
    return Anfrage(host, pfad, &formular, timeout_ms);
}

HttpAntwort HttpGet(const std::string& host, const std::string& pfad, int timeout_ms) {
    return Anfrage(host, pfad, nullptr, timeout_ms);
}

std::string UrlKodieren(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string aus;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            aus += (char)c;
        } else if (c == ' ') {
            aus += '+';
        } else {
            aus += '%';
            aus += hex[c >> 4];
            aus += hex[c & 15];
        }
    }
    return aus;
}

void FormularFeld(std::string& formular, const std::string& name, const std::string& wert) {
    if (!formular.empty()) formular += '&';
    formular += UrlKodieren(name);
    formular += '=';
    formular += UrlKodieren(wert);
}

}  // namespace core
