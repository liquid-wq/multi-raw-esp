# MULTI-RAW ESP

RetroAchievements auf echten Konsolen, kabellos und ohne PC.

[English version](README.md) · [Projektseite](https://liquid-wq.github.io/multi-raw-esp/) · [Anleitung](https://liquid-wq.github.io/raw-beam/setup.html)

![Ein Achievement-Popup im Fernsehbild, geschickt vom ESP32-Board](https://liquid-wq.github.io/raw-beam/img/popup-achievement.png)

MULTI-RAW ESP bringt die RAW-Tools auf ein kleines ESP32-Board. Das Board
spricht über USB mit dem Modul oder Adapter deiner Konsole, über dein WLAN mit
RetroAchievements und, falls vorhanden, mit einem OSSC mit
[RAW-BEAM](https://liquid-wq.github.io/raw-beam/). Dein PC kann
aus bleiben. Mit dem OSSC erscheinen Popups und deine Achievement-Liste direkt
im Fernsehbild. Auf dem NES erscheinen Popups auch ohne OSSC, direkt im Bild der
Konsole.

Unterstützte Konsolen:

- MEGA-RAW – Mega Drive mit einem Mega EverDrive PRO
- DREAM-RAW – Dreamcast mit einem GDEMU und einem Coder's Cable
- RAW-NES – NES mit einem EverDrive N8 PRO
- RAW-SNES – Super Nintendo mit einem FXPak Pro
- RAW-TURN – Sega Saturn mit einer SAROO

Weitere Tools folgen als Updates über das Einrichtungsprogramm.

## Was du brauchst

- Ein Board ESP32-S3-DevKitC-1 N16R8 (16 MB Flash, 8 MB PSRAM)
- Windows für die Einrichtung, ein WLAN und ein kostenloses
  RetroAchievements-Konto
- Für Popups und die Achievement-Liste: ein OSSC mit RAW-BEAM. Auf dem NES gehen
  Popups auch ohne
- Für das NES: das USB-Kabel des EverDrive N8 PRO. Das Einrichtungsprogramm
  bereitet die SD-Karte einmalig vor, sichert vorher die Original-Mapper und kann
  sie wiederherstellen
- Für den Saturn: eine SAROO mit der RAW-TURN-Firmware und ihrem
  USB-Seriell-Adapter. Das PC-Programm
  [RAW-TURN](https://github.com/liquid-wq/raw-turn) spielt diese Firmware einmalig
  auf und zeigt, wie der Adapter angeschlossen wird.

## Los geht's

Die [Anleitung](https://liquid-wq.github.io/raw-beam/setup.html) zeigt
jeden Schritt mit Bildern, auch den Lötpunkt auf der Rückseite des Boards.

1. Das neueste Release herunterladen und entpacken.
2. Den **COM**-Anschluss des Boards mit dem PC verbinden und
   `MULTI-RAW-ESP-Setup.exe` starten.
3. Den Schritten folgen: Das Programm bereitet das Board vor, du wählst deine
   Konsolen und gibst WLAN und RetroAchievements-Zugang ein.
4. Das Board vom PC trennen und ein Netzteil an **COM** anschließen.
5. Das Kabel deiner Konsole an **USB** stecken und die Konsole einschalten.

Mit einem OSSC verbinden fünf Kabel das Board mit dessen JTAG-Anschluss:

![Verkabelungsplan: OSSC-JTAG Pin 1 an ESP 4, Pin 3 an 5, Pin 5 an 6, Pin 9 an 7, Pin 10 an GND. Pin 4 des OSSC bleibt frei.](https://liquid-wq.github.io/raw-beam/img/wiring.png)

Dasselbe Programm hält das Board aktuell. Erscheint eine neue Version oder ein
neues Tool, taucht es dort auf und lässt sich mit einem Klick installieren. Das
Board sagt es dir auch selbst: Kurz nach dem Start eines Spiels meldet ein Popup
auf dem Fernseher, dass ein Update bereitsteht.

## Fehler und Rückmeldungen

Fehler bitte über [GitHub Issues](https://github.com/liquid-wq/multi-raw-esp/issues)
melden, mit Konsole, Hardware und dem, was das Einrichtungsprogramm oder der
Fernseher gezeigt hat. Nur dort verfolge ich sie.

## Lizenz

MULTI-RAW ESP ist kostenlos. Der Quelltext der Firmware ist nur öffentlich,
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
