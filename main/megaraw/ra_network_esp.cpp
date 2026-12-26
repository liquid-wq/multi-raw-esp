#include "ra_network_esp.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <iomanip>
#include <memory>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

const char *TAG = "RA-NET";

// Wie quote_plus(): alnum/_.-~ unveraendert,
// Leerzeichen -> '+', alles andere -> %XX (Grossbuchstaben-Hex).
std::string quote_plus(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '_' || c == '.' || c == '-' || c == '~') {
            out += static_cast<char>(c);
        } else if (c == ' ') {
            out += '+';
        } else {
            std::ostringstream hex;
            hex << '%' << std::uppercase << std::hex << std::setw(2) << std::setfill('0')
                << static_cast<int>(c);
            out += hex.str();
        }
    }
    return out;
}

struct HttpCtx {
    std::string body;
    int retry_after = -1;
    int datenPakete = 0;      // Anzahl HTTP_EVENT_ON_DATA
};

esp_err_t http_event_handler(esp_http_client_event_t *evt) {
    auto *ctx = static_cast<HttpCtx *>(evt->user_data);
    switch (evt->event_id) {
    case HTTP_EVENT_ON_HEADER:
        if (ctx && strcasecmp(evt->header_key, "Retry-After") == 0) {
            ctx->retry_after = std::atoi(evt->header_value);
        }
        break;
    case HTTP_EVENT_ON_DATA:
        // esp_http_client_perform() liefert hier bereits entschachtelte
        // Nutzdaten, unabhaengig davon ob die Antwort chunked war.
        if (ctx) {
            ctx->body.append(static_cast<const char *>(evt->data), evt->data_len);
            ++ctx->datenPakete;
        }
        break;
    default:
        break;
    }
    return ESP_OK;
}

} // namespace

std::string ra_urlencode(const std::map<std::string, std::string>& params) {
    std::string out;
    bool first = true;
    for (const auto& kv : params) {
        if (!first) out += "&";
        first = false;
        out += quote_plus(kv.first) + "=" + quote_plus(kv.second);
    }
    return out;
}

std::string ra_build_url(const std::map<std::string, std::string>& params) {
    return std::string("https://") + RA_HOST + "/dorequest.php?" + ra_urlencode(params);
}

RequestFn make_esp_request_fn(bool weiterbenutzen) {
    // Offene Verbindung der letzten Anfrage, leer = keine.
    auto offen = std::make_shared<std::unique_ptr<esp_http_client, decltype(&esp_http_client_cleanup)>>(
        nullptr, esp_http_client_cleanup);
    return [weiterbenutzen, offen](const std::map<std::string, std::string>& params) -> Json {
        std::string url = ra_build_url(params);
        HttpCtx ctx;
        // Platz vorab holen. Die Antwort auf ra_patch ist gross (ganzes
        // Achievement-Set); ohne Reservierung waechst der Puffer in vielen
        // Schritten und wird dabei jedes Mal umkopiert - im PSRAM langsam
        // genug, dass der Server die Verbindung vor dem letzten Chunk
        // schliessen kann ("Incomplete chunked data received").
        ctx.body.reserve(96 * 1024);

        esp_http_client_config_t config = {};
        config.url = url.c_str();
        config.event_handler = http_event_handler;
        config.user_data = &ctx;
        // Das ganze Set braucht laenger als Anmeldung und GameID.
        config.timeout_ms = 30000;
        config.crt_bundle_attach = esp_crt_bundle_attach;
        config.method = HTTP_METHOD_GET;
        // Groesserer Lesepuffer: weniger Runden durch TLS und Ereignis-
        // handler, die Antwort wird deutlich schneller abgeholt.
        config.buffer_size = 4096;
        config.keep_alive_enable = false;

        auto neu = [&config]() {
            esp_http_client_handle_t c = esp_http_client_init(&config);
            if (c == nullptr) {
                throw std::runtime_error("esp_http_client_init fehlgeschlagen");
            }
            esp_http_client_set_header(c, "User-Agent", RA_USER_AGENT);
            return c;
        };
        esp_http_client_handle_t client = offen->release();
        const bool alt = client != nullptr;
        if (alt) {
            esp_http_client_set_url(client, url.c_str());
            esp_http_client_set_user_data(client, &ctx);
        } else {
            client = neu();
        }

        // Protokoll: welche Anfrage, wie lange, wie viel.
        std::string art = "?";
        {
            auto it = params.find("r");
            if (it != params.end()) art = it->second;
        }
        TickType_t t0 = xTaskGetTickCount();

        esp_err_t err = esp_http_client_perform(client);
        if (err != ESP_OK && alt) {   // Server hat sie inzwischen geschlossen: neu verbinden
            esp_http_client_cleanup(client);
            ctx.body.clear();
            ctx.retry_after = -1;
            ctx.datenPakete = 0;
            client = neu();
            err = esp_http_client_perform(client);
        }
        int dauerMs = (int)pdTICKS_TO_MS(xTaskGetTickCount() - t0);

        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Anfrage \"%s\" fehlgeschlagen nach %d ms, %u Byte in %d Stuecken: %s",
                     art.c_str(), dauerMs, (unsigned)ctx.body.size(), ctx.datenPakete,
                     esp_err_to_name(err));
            std::string msg = std::string("RA-Anfrage fehlgeschlagen: ") + esp_err_to_name(err);
            esp_http_client_cleanup(client);
            throw std::runtime_error(msg);
        }

        int status = esp_http_client_get_status_code(client);
        ESP_LOGI(TAG, "Anfrage \"%s\": HTTP %d, %u Byte in %d Stuecken, %d ms",
                 art.c_str(), status, (unsigned)ctx.body.size(), ctx.datenPakete, dauerMs);
        if (weiterbenutzen && art == "gameid" && status == 200) {
            esp_http_client_set_user_data(client, nullptr);
            offen->reset(client);
        } else {
            esp_http_client_cleanup(client);
        }

        if (status == 429) {
            throw RateLimited(ctx.retry_after >= 0 ? ctx.retry_after : 0);
        }
        if (status != 200) {
            throw std::runtime_error("RA antwortet mit HTTP " + std::to_string(status));
        }

        try {
            return Json::parse(ctx.body);
        } catch (const std::exception&) {
            ESP_LOGW(TAG, "Ungueltiges JSON von RA: %s", ctx.body.c_str());
            throw std::runtime_error("ungueltige JSON-Antwort von RA");
        }
    };
}
