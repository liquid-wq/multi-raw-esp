# MULTI-RAW ESP

RetroAchievements auf echten Konsolen, kabellos und ohne PC.

**Das Nachfolgende klingt vielleicht kompliziert, ist es aber nicht:**
Einrichtungsprogramm öffnen und loslegen. Alles Weitere unten beschreibt es nur genauer.

[English version](README.md) · [Projektseite](https://raw-tools.de/multi-raw-esp/) · [Anleitung](https://raw-tools.de/raw-beam/setup.html)

![Ein Achievement-Popup im Fernsehbild, geschickt vom ESP32-Board](https://raw-tools.de/raw-beam/img/popup-achievement.png)

MULTI-RAW ESP bringt die RAW-Tools auf ein kleines ESP32-Board. Das Board
spricht über USB mit dem Modul oder Adapter deiner Konsole, über dein WLAN mit
RetroAchievements und, falls vorhanden, mit einem OSSC mit
[RAW-BEAM](https://raw-tools.de/raw-beam/). Dein PC kann
aus bleiben. Mit dem OSSC erscheinen Popups und deine Achievement-Liste direkt
im Fernsehbild. Auf dem NES und dem Mega Drive (CORE, PRO folgt) erscheinen
Popups wahlweise auch ohne OSSC, direkt im Bild der Konsole.

**Updates über WLAN (OTA):** Dein Board aktualisiert sich selbst, ganz ohne PC.
Eine Taste 2 Sekunden halten, und die neue Version wird installiert.

![Ein Update über WLAN, gezeigt auf dem Fernseher während eines Mega-Drive-Spiels](docs/img/ota-update.gif)

Unterstützte Konsolen:

- MEGA-RAW – Mega Drive mit einem Mega EverDrive PRO oder CORE
- DREAM-RAW – Dreamcast mit einem GDEMU und einem Coder's Cable
- RAW-NES – NES mit einem EverDrive N8 PRO
- RAW-SNES – Super Nintendo mit einem FXPak Pro
- RAW-TURN – Sega Saturn mit einer SAROO

## Was du brauchst

- Ein Board ESP32-S3-DevKitC-1 N16R8 (16 MB Flash, 8 MB PSRAM)
- Windows für die Einrichtung, ein WLAN und ein RetroAchievements-Konto
- **Für Popups und die Achievement-Liste:** ein OSSC mit RAW-BEAM. Das ist die
  Lösung, die am meisten bietet: Popups und Liste liegen unabhängig vom Spiel über dem Bild, und
  das auf allen Konsolen
- **Ohne OSSC:** Auf dem NES und dem Mega Drive (CORE, PRO und andere Konsolen
  folgen) erscheinen Popups wahlweise direkt im Spiel, ganz ohne Zusatzgerät
- Das Kabel deiner Konsole: das USB-Kabel vom EverDrive oder FXPak Pro, das
  Coder's Cable für die Dreamcast oder den USB-Seriell-Adapter für die SAROO

## Los geht's

Die [Anleitung](https://raw-tools.de/raw-beam/setup.html) zeigt
jeden Schritt mit Bildern. Den Lötpunkt auf der Rückseite des Boards brauchst du
für Dreamcast und Saturn: Dort bekommt der Adapter seinen Strom vom Board. Ein
EverDrive oder FXPak Pro wird von der Konsole versorgt.

1. Das neueste Release herunterladen und entpacken.
2. Den **COM**-Anschluss des Boards mit dem PC verbinden und
   `MULTI-RAW-ESP-Setup.exe` starten.
3. Den Schritten folgen: Das Programm bereitet das Board vor, du wählst deine
   Konsolen und gibst WLAN und RetroAchievements-Zugang ein. Es bereitet auch die
   SD-Karte für Mega Drive, NES und Dreamcast sowie die SAROO für den Saturn vor.
   Das SNES braucht keine Vorbereitung.
4. Das Board vom PC trennen und ein Netzteil an **COM** anschließen.
5. Das Kabel deiner Konsole an **USB** stecken und die Konsole einschalten.

**Mit einem OSSC:** RAW-BEAM hat eine eigene
[Einrichtungsseite](https://raw-tools.de/raw-beam/setup.html). Sie zeigt mit
Verkabelungsplan und Bildern, wie du das Board mit dem OSSC verbindest.

## Einstellungen

Du hast die Wahl, wo du etwas einstellst:

- **Im Einrichtungsprogramm** am PC, für alle Konsolen
- **Direkt an der Konsole mit dem MULTI-RAW ESP Settings-Programm**, auf einem
  EverDrive N8 PRO oder Mega EverDrive CORE (PRO folgt): im EverDrive-Menü die Datei `MULTI-RAW` starten
  und alles mit dem Gamepad bedienen

![Das MULTI-RAW ESP Settings-Programm auf dem Fernseher](docs/img/menu.png)

Auf beiden Wegen richtest du WLAN, RetroAchievements-Anmeldung und Popups ein,
siehst den Status und installierst Updates. Bei den Popups wählst du für jede
Konsole, ob sie über den OSSC oder direkt im Spiel erscheinen (NES und Mega
Drive; CORE, PRO folgt).

Im MULTI-RAW ESP Settings-Programm gibt es zusätzlich **Profile:** bis zu vier
RetroAchievements-Konten auf einem Board, jedes mit eigener Popup-Auswahl.

Das Einrichtungsprogramm legt das MULTI-RAW ESP Settings-Programm beim Prüfen der
SD-Karte auf die Karte des EverDrive.

## Updates über WLAN

Kurz nach dem Start eines Spiels meldet der Fernseher, dass ein Update
bereitsteht. Die Meldung erscheint auf dem NES und dem Mega Drive (CORE, PRO
folgt) direkt im Bild, auf allen Konsolen über ein OSSC mit RAW-BEAM. Auch das
MULTI-RAW ESP Settings-Programm zeigt das Update an. Auf dem Mega Drive blätterst du mit
START durch die Meldung.

1. Die Taste mit der Aufschrift **BOOT** auf dem ESP32-Board 2 Sekunden halten,
   dann loslassen.
2. Das Board 1 bis 3 Minuten am Strom lassen. Es lädt das Update über WLAN,
   prüft es und startet von selbst neu. Einen PC brauchst du dafür nicht.
3. Danach meldet der Fernseher **Update successful**.

Ohne Meldung auf dem Fernseher geht das Update genauso.

Startet eine neue Version nicht, kehrt das Board zur vorherigen zurück. Das
Update lässt sich auch im MULTI-RAW ESP Settings-Programm oder im Einrichtungsprogramm am PC
starten.

Wer schon eine ältere Version benutzt, installiert 1.2.1 einmal mit dem
Einrichtungsprogramm am PC. Danach kommen Updates über WLAN.
Nur neue Mapper für die SD-Karte eines EverDrive kommen weiter über das
Einrichtungsprogramm.

## Fehler und Rückmeldungen

Fehler bitte über [GitHub Issues](https://github.com/liquid-wq/multi-raw-esp/issues)
melden, mit Konsole, Hardware und dem, was das Einrichtungsprogramm oder der
Fernseher gezeigt hat. Nur dort verfolge ich sie.

## Lizenz

Der Quelltext der Firmware ist nur öffentlich,
damit jeder prüfen kann, dass er keine Schadsoftware enthält – siehe
[LICENSE](LICENSE). Fremde Bestandteile stehen in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt).

MULTI-RAW ESP läuft ohne PC. Wer lieber einen PC benutzt, findet für jede
Konsole ein eigenes Tool:
[MEGA-RAW](https://github.com/liquid-wq/mega-raw),
[DREAM-RAW](https://github.com/liquid-wq/dream-raw),
[RAW-SNES](https://github.com/liquid-wq/raw-snes),
[RAW-NES](https://github.com/liquid-wq/raw-nes) und
[RAW-TURN](https://github.com/liquid-wq/raw-turn).

Liqui
