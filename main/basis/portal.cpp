#include "portal.h"

#include <cstring>
#include <string>
#include <vector>

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include "wlan.h"

namespace basis {
namespace {

const char* TAG = "EINRICHTUNG";

Zugang s_bisher;
std::vector<Netz> s_netze;

// --- DNS: jede Anfrage zeigt auf das Geraet --------------------------------
//
// Handys pruefen beim Verbinden eine bekannte Adresse. Kommt statt der
// erwarteten Antwort die Einrichtungsseite, oeffnen sie sie von selbst.

void DnsAufgabe(void*) {
    const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) { vTaskDelete(nullptr); return; }
    sockaddr_in adr = {};
    adr.sin_family = AF_INET;
    adr.sin_port = htons(53);
    adr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (sockaddr*)&adr, sizeof(adr)) < 0) { close(s); vTaskDelete(nullptr); return; }

    uint8_t p[512];
    while (true) {
        sockaddr_in von = {};
        socklen_t vl = sizeof(von);
        const int n = recvfrom(s, p, sizeof(p) - 16, 0, (sockaddr*)&von, &vl);
        if (n < 12) continue;
        // Kopf: Antwort, keine Fehler, eine Frage, eine Antwort.
        p[2] = 0x81; p[3] = 0x80;
        p[6] = 0x00; p[7] = 0x01;
        p[8] = p[9] = p[10] = p[11] = 0;
        // Ende der Frage suchen (Name + Typ + Klasse).
        int i = 12;
        while (i < n && p[i] != 0) i += p[i] + 1;
        i += 5;
        if (i > n) continue;
        const uint8_t antwort[] = {
            0xC0, 0x0C,             // Zeiger auf den Namen der Frage
            0x00, 0x01, 0x00, 0x01, // Typ A, Klasse IN
            0x00, 0x00, 0x00, 0x3C, // 60 s gueltig
            0x00, 0x04, 192, 168, 4, 1,
        };
        std::memcpy(p + i, antwort, sizeof(antwort));
        sendto(s, p, i + sizeof(antwort), 0, (sockaddr*)&von, vl);
    }
}

// --- Seite ----------------------------------------------------------------

std::string Html(const std::string& s) {
    std::string a;
    for (char c : s) {
        switch (c) {
            case '&': a += "&amp;"; break;
            case '<': a += "&lt;"; break;
            case '>': a += "&gt;"; break;
            case '"': a += "&quot;"; break;
            default: a += c;
        }
    }
    return a;
}

std::string Seite() {
    std::string s =
        "<!doctype html><html lang=de><head><meta charset=utf-8>"
        "<meta name=viewport content='width=device-width,initial-scale=1'>"
        "<title>MULTI-RAW</title><style>"
        "body{font-family:sans-serif;background:#16161d;color:#eee;margin:0;padding:16px}"
        "main{max-width:420px;margin:auto}h1{font-size:1.4em}"
        "label{display:block;margin-top:14px;font-size:.9em;color:#bbb}"
        "input,select{width:100%;box-sizing:border-box;padding:10px;margin-top:4px;"
        "border-radius:6px;border:1px solid #444;background:#24242e;color:#eee;font-size:1em}"
        "button{margin-top:20px;width:100%;padding:12px;border:0;border-radius:6px;"
        "background:#e0a020;color:#111;font-size:1.05em;font-weight:bold}"
        ".f{background:#5a1e1e;padding:10px;border-radius:6px}"
        "small{color:#999}</style></head><body><main><h1>MULTI-RAW einrichten</h1>";
    if (!s_bisher.fehler.empty())
        s += "<p class=f>" + Html(s_bisher.fehler) + "</p>";
    s += "<form method=post action=/speichern>"
         "<label>WLAN</label><select name=netz><option value=''>Bitte w&auml;hlen</option>";
    for (const Netz& n : s_netze) {
        s += "<option";
        if (n.name == s_bisher.wlan_name) s += " selected";
        s += " value=\"" + Html(n.name) + "\">" + Html(n.name) + "</option>";
    }
    s += "</select>"
         "<label>oder Name von Hand</label><input name=netz2 autocomplete=off>"
         "<label>WLAN-Passwort</label><input name=wpw type=password>";
    if (!s_bisher.wlan_passwort.empty())
        s += "<small>Leer lassen, um das gespeicherte Passwort zu behalten.</small>";
    s += "<label>RetroAchievements-Benutzer</label><input name=rau autocomplete=username value=\"" +
         Html(s_bisher.ra_benutzer) + "\">"
         "<label>RetroAchievements-Passwort</label><input name=rapw type=password "
         "autocomplete=current-password>"
         "<small>Wird nur f&uuml;r die erste Anmeldung gebraucht und danach gel&ouml;scht.</small>"
         "<button>Speichern und neu starten</button></form></main></body></html>";
    return s;
}

esp_err_t SeiteSenden(httpd_req_t* r) {
    const std::string s = Seite();
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_send(r, s.data(), (ssize_t)s.size());
}

std::string Dekodieren(const std::string& s) {
    std::string a;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') a += ' ';
        else if (s[i] == '%' && i + 2 < s.size()) {
            a += (char)std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else a += s[i];
    }
    return a;
}

std::string Feld(const std::string& formular, const char* name) {
    const std::string schluessel = std::string(name) + "=";
    size_t pos = 0;
    while (pos < formular.size()) {
        size_t ende = formular.find('&', pos);
        if (ende == std::string::npos) ende = formular.size();
        if (formular.compare(pos, schluessel.size(), schluessel) == 0)
            return Dekodieren(formular.substr(pos + schluessel.size(),
                                              ende - pos - schluessel.size()));
        pos = ende + 1;
    }
    return {};
}

esp_err_t Umleiten(httpd_req_t* r, httpd_err_code_t) {
    httpd_resp_set_status(r, "303 See Other");
    httpd_resp_set_hdr(r, "Location", "http://192.168.4.1/");
    httpd_resp_send(r, "Weiter zur Einrichtung", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

void NeustartAufgabe(void*) {
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

esp_err_t Speichern(httpd_req_t* r) {
    std::string formular;
    char puffer[256];
    int rest = r->content_len;
    if (rest > 2048) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "zu lang");
    while (rest > 0) {
        const int n = httpd_req_recv(r, puffer, rest < (int)sizeof(puffer) ? rest : sizeof(puffer));
        if (n <= 0) return ESP_FAIL;
        formular.append(puffer, (size_t)n);
        rest -= n;
    }

    Zugang z = s_bisher;
    std::string netz = Feld(formular, "netz2");
    if (netz.empty()) netz = Feld(formular, "netz");
    const std::string wpw = Feld(formular, "wpw");
    const std::string rau = Feld(formular, "rau");
    const std::string rapw = Feld(formular, "rapw");

    if (netz.empty() || rau.empty()) {
        s_bisher.fehler = "Bitte WLAN und RetroAchievements-Benutzer angeben.";
        return SeiteSenden(r);
    }
    if (netz != z.wlan_name || !wpw.empty()) z.wlan_passwort = wpw;
    z.wlan_name = netz;
    if (rau != z.ra_benutzer) z.ra_token.clear();
    z.ra_benutzer = rau;
    if (!rapw.empty()) { z.ra_passwort_neu = rapw; z.ra_token.clear(); }
    if (z.ra_token.empty() && z.ra_passwort_neu.empty()) {
        s_bisher.fehler = "Bitte das RetroAchievements-Passwort angeben.";
        return SeiteSenden(r);
    }
    z.fehler.clear();
    ZugangSpeichern(z);
    ESP_LOGI(TAG, "Gespeichert: WLAN \"%s\", RA-Benutzer %s. Neustart.", z.wlan_name.c_str(),
             z.ra_benutzer.c_str());

    static const char kFertig[] =
        "<!doctype html><html lang=de><head><meta charset=utf-8>"
        "<meta name=viewport content='width=device-width,initial-scale=1'>"
        "<style>body{font-family:sans-serif;background:#16161d;color:#eee;padding:16px}"
        "</style></head><body><h1>Gespeichert</h1><p>Das Ger&auml;t startet neu und verbindet "
        "sich. Leuchtet die LED danach gelb, ist alles fertig.</p><p>Erscheint das WLAN "
        "MULTI-RAW wieder, hat etwas nicht geklappt. Dann noch einmal verbinden, oben auf der "
        "Seite steht der Grund.</p></body></html>";
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_send(r, kFertig, sizeof(kFertig) - 1);
    xTaskCreate(NeustartAufgabe, "neustart", 2048, nullptr, 5, nullptr);
    return ESP_OK;
}

}  // namespace

void PortalStarten(const Zugang& bisher) {
    s_bisher = bisher;
    // Das Passwort steht nicht im Protokoll; das Einrichtungswerkzeug zeigt es
    // an, verschluesselt ueber das USB-Kabel geholt.
    HotspotStarten("MULTI-RAW", HotspotPasswort());
    s_netze = WlanSuchen();
    ESP_LOGI(TAG, "%d WLAN(s) in Reichweite.", (int)s_netze.size());

    xTaskCreate(DnsAufgabe, "dns", 3072, nullptr, 4, nullptr);

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.stack_size = 8192;
    httpd_handle_t server = nullptr;
    if (httpd_start(&server, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "Webserver startet nicht.");
        return;
    }
    httpd_uri_t speichern = {};
    speichern.uri = "/speichern";
    speichern.method = HTTP_POST;
    speichern.handler = Speichern;
    httpd_register_uri_handler(server, &speichern);
    httpd_uri_t start = {};
    start.uri = "/";
    start.method = HTTP_GET;
    start.handler = SeiteSenden;
    httpd_register_uri_handler(server, &start);
    // Jede andere Adresse, auch die Pruefadressen der Handys, wird auf die
    // Seite umgeleitet. Wie im Captive-Portal-Beispiel von ESP-IDF: iOS
    // erkennt das Portal nur, wenn die Umleitung auch einen Inhalt hat.
    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, Umleiten);
}

}  // namespace basis
