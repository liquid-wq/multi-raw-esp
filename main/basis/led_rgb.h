#pragma once

// Statusanzeige ueber die eingebaute RGB-LED (WS2812) des Boards.
//
// Ohne Monitor gibt es sonst kein Zeichen, wann das Geraet bereit ist -
// und ohne das ist der Betrieb ohne PC nicht benutzbar: der Spieler muss
// wissen, ab wann er das Level betreten darf (der Wertespiegel ist
// schreibgetrieben, wer zu frueh startet, loest nichts aus).
//
// Bewusst OHNE die Komponente `espressif/led_strip`: die hatte in Version
// 2.5.3 einen eigenen Baufehler (fehlendes esp_heap_caps.h im SPI-Backend)
// und hat den Bau unabhaengig von unserem Code abgebrochen. Hier direkt
// ueber die RMT-Einheit, das ist eine Handvoll Zeilen und haengt an nichts
// Fremdem.
//
// Schlaegt die Einrichtung fehl, werden alle Aufrufe still zu Leerlauf -
// eine fehlende LED darf den Betrieb nie aufhalten.

// Rueckfallwerte, falls die sdkconfig die Eintraege (noch) nicht kennt -
// etwa weil die Kconfig.projbuild nicht mitkopiert wurde. Ohne das bricht
// der Bau mit "CONFIG_RA_LED_HELLIGKEIT was not declared" ab, obwohl am
// Code nichts fehlt.
#ifndef CONFIG_RA_LED_GPIO
#define CONFIG_RA_LED_GPIO 48
#endif
#ifndef CONFIG_RA_LED_HELLIGKEIT
#define CONFIG_RA_LED_HELLIGKEIT 6
#endif
#ifndef CONFIG_RA_LED_FEIER_MS
#define CONFIG_RA_LED_FEIER_MS 10000
#endif

namespace led {

enum class Zustand {
    Start,            // rot        - nichts bereit
    Verbindet,        // blau       - WLAN-Verbindung laeuft
    Anmeldung,        // blau       - WLAN steht, Zeitabgleich/Anmeldung
    WartetAufSpiel,   // gelb       - bereit, aber kein Spiel erkannt
    Bereit,           // GRUEN      - Ueberwachung laeuft, jetzt spielen
    Nacharbeit,       // violett    - Buchung offen, wird wiederholt
    Fehler,           // rot blinkt nicht, bleibt rot
    NichtUnterstuetzt,// orange     - Geraet erkannt, aber dafuer gibt es kein Modul
    Neustart,         // weiss      - Hook nachgetragen, Spiel einmal neu starten
    Einrichtung,      // blau blinkend - Hotspot MULTI-RAW offen, bitte einrichten
};

// gpio: Datenleitung der WS2812. Vorgabe kommt aus der sdkconfig.
void init(int gpio);

void zeige(Zustand z);

// Freischaltung: Regenbogen durch den Farbkreis, danach zurueck in den
// zuletzt gesetzten Zustand. Dauer ueber `RA_LED_FEIER_MS` einstellbar,
// Vorgabe 10 s.
//
// Kehrt SOFORT zurueck. Die Anzeige laeuft in einer eigenen Aufgabe, sonst
// stuende die Achievement-Ueberwachung fuer die ganze Dauer still - bei
// zehn Sekunden koennten dabei flankenabhaengige Bedingungen durchrutschen.
void feier();

} // namespace led
