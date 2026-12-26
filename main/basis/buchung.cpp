#include "basis/buchung.h"

#include <mutex>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "basis/ossc.h"
#include "core/ra.h"

namespace basis {
namespace {

std::mutex s_m;            // s_liste, s_benutzer, s_token
Buchungsliste s_liste;
std::string s_benutzer, s_token;
TaskHandle_t s_aufgabe = nullptr;

int64_t JetztMs() { return esp_timer_get_time() / 1000; }

// Hat der Nutzer es schon, ist die Buchung erledigt und nicht fehlgeschlagen.
bool SchonFrei(const std::string& f) { return f.find("already has") != std::string::npos; }

// Antwort des Servers, kein Netzfehler: Wiederholen hilft dann meist nicht.
bool Abgelehnt(const std::string& f) {
    return f.find("Verbindung fehlgeschlagen") == std::string::npos &&
           f.find("Keine Antwort") == std::string::npos && f.find("Anfragelimit") == std::string::npos &&
           f.find("HTTP 5") == std::string::npos && f.find("HTTP 429") == std::string::npos;
}

// Kurzer Grund fuer die Bildzeile (28 Zeichen)
std::string KurzGrund(const std::string& f) {
    const size_t p = f.find("ESP_ERR_");
    return (p != std::string::npos ? f.substr(p + 8) : f).substr(0, 28);
}

void Senden(core::RaClient& client, const Buchung& b) {
    std::string f;
    const bool angenommen = client.Freischalten(b.id, b.hash, false, &f);
    const bool schon = !angenommen && SchonFrei(f);
    Ausgang a;
    int offen;
    {
        std::lock_guard<std::mutex> l(s_m);
        a = s_liste.Ergebnis(b, angenommen || schon, Abgelehnt(f), JetztMs());
        offen = s_liste.Offen(b.werkzeug);
    }
    switch (a) {
        case Ausgang::Gebucht:
            if (schon)
                ESP_LOGI(b.tag, ">>> ACHIEVEMENT: %s -- war schon freigeschaltet <<<", b.titel.c_str());
            else
                ESP_LOGI(b.tag, ">>> ACHIEVEMENT: %s (%d Punkte) -- gebucht <<<", b.titel.c_str(), b.punkte);
            break;
        case Ausgang::Nachgebucht:
            ESP_LOGI(b.tag, "Nachgebucht: %lu (%d noch offen).", (unsigned long)b.id, offen);
            break;
        case Ausgang::Offen:
            ESP_LOGW(b.tag, ">>> ACHIEVEMENT: %s (%d Punkte) -- Buchung fehlgeschlagen (%s), %d offen <<<",
                     b.titel.c_str(), b.punkte, f.c_str(), offen);
            OsscMeldung("Unlock not sent to RA yet", KurzGrund(f));
            break;
        case Ausgang::WeiterOffen:
            ESP_LOGW(b.tag, "Nachbuchen %lu fehlgeschlagen (Versuch %d): %s", (unsigned long)b.id,
                     b.versuche + 1, f.c_str());
            break;
        case Ausgang::Aufgegeben:
            ESP_LOGE(b.tag, "RA lehnt %lu ab (%s), gebe nach %d Versuchen auf.", (unsigned long)b.id,
                     f.c_str(), b.versuche + 1);
            OsscMeldung("RA rejected the unlock", KurzGrund(f));
            break;
    }
}

void Aufgabe(void*) {
    core::RaClient client;
    while (true) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        while (true) {
            Buchung b;
            Lebenszeichen p;
            bool buchen, melden = false;
            {
                std::lock_guard<std::mutex> l(s_m);
                client.TokenSetzen(s_benutzer, s_token);
                buchen = s_liste.NaechsteBuchung(JetztMs(), &b);
                if (!buchen) melden = s_liste.NaechstesLebenszeichen(&p);
            }
            if (buchen) {
                Senden(client, b);
            } else if (melden) {
                if (!client.Ping(p.spiel, p.hash, false, p.text))
                    ESP_LOGW(p.tag, "Lebenszeichen an RA fehlgeschlagen.");
            } else {
                break;
            }
        }
    }
}

void Wecken() {
    if (s_aufgabe) xTaskNotifyGive(s_aufgabe);
}

}  // namespace

void BuchungAnmelden(const std::string& benutzer, const std::string& token) {
    std::lock_guard<std::mutex> l(s_m);
    s_benutzer = benutzer;
    s_token = token;
    // Kern 0, die Module lesen und rechnen auf Kern 1.
    if (!s_aufgabe &&
        xTaskCreatePinnedToCore(Aufgabe, "buchung", 20480, nullptr, 3, &s_aufgabe, 0) != pdPASS) {
        s_aufgabe = nullptr;
        ESP_LOGE("BUCHUNG", "Aufgabe nicht startbar.");
    }
}

void Buchen(Buchung b) {
    {
        std::lock_guard<std::mutex> l(s_m);
        s_liste.Neu(std::move(b));
    }
    Wecken();
}

void LebenszeichenSenden(Lebenszeichen p) {
    {
        std::lock_guard<std::mutex> l(s_m);
        s_liste.Setze(std::move(p));
    }
    Wecken();
}

int BuchungenOffen(uint32_t werkzeug) {
    std::lock_guard<std::mutex> l(s_m);
    return s_liste.Offen(werkzeug);
}

}  // namespace basis