# MULTI-RAW ESP

RetroAchievements on real consoles, wireless and without a PC.

[Deutsche Fassung](README.de.md) · [Project page](https://liquid-wq.github.io/multi-raw-esp/) · [Setup guide](https://liquid-wq.github.io/raw-beam/setup.html)

![An achievement popup in the TV picture, sent by the ESP32 board](https://liquid-wq.github.io/raw-beam/img/popup-achievement.png)

MULTI-RAW ESP moves the RAW tools into a small ESP32 board. The board talks to
your console's cartridge or adapter over USB, to RetroAchievements over your
WiFi and, if you have one, to an OSSC with
[RAW-BEAM](https://liquid-wq.github.io/raw-beam/). Your PC can
stay off. With the OSSC, popups and your achievement list appear right in your
TV picture. On the NES, popups also appear without an OSSC, directly in the
picture of the console.

Supported consoles:

- MEGA-RAW – Mega Drive with a Mega EverDrive PRO
- DREAM-RAW – Dreamcast with a GDEMU and a Coder's Cable
- RAW-NES – NES with an EverDrive N8 PRO
- RAW-SNES – Super Nintendo with an FXPak Pro
- RAW-TURN – Sega Saturn with a SAROO

More tools follow as updates through the setup program.

## What you need

- An ESP32-S3-DevKitC-1 N16R8 board (16 MB flash, 8 MB PSRAM)
- Windows for the setup, a WiFi network and a free RetroAchievements account
- For popups and the achievement list: an OSSC with RAW-BEAM. On the NES, popups
  work without it
- For the NES: the USB cable of the EverDrive N8 PRO. The setup program prepares
  the SD card once, backs up the original mappers first and can restore them
- For the Saturn: a SAROO with the RAW-TURN firmware and its USB-to-serial
  adapter. The [RAW-TURN](https://github.com/liquid-wq/raw-turn) program for the
  PC installs that firmware once and shows how to connect the adapter.

## Getting started

The [setup guide](https://liquid-wq.github.io/raw-beam/setup.html)
shows every step with pictures, including the drop of solder on the back of
the board.

1. Download the latest release and unpack it.
2. Connect the board's **COM** port to your PC and start
   `MULTI-RAW-ESP-Setup.exe`.
3. Follow the steps: the program prepares the board, you tick your consoles
   and enter your WiFi and RetroAchievements login.
4. Unplug the board from the PC and connect a power supply to **COM**.
5. Connect your console's cable to **USB** and switch the console on.

With an OSSC, five wires connect the board to its JTAG port:

![Wiring plan: OSSC JTAG pin 1 to ESP pin 4, pin 3 to 5, pin 5 to 6, pin 9 to 7, pin 10 to GND. Pin 4 of the OSSC stays empty.](https://liquid-wq.github.io/raw-beam/img/wiring.png)

The same program keeps the board up to date. When a new version or a new tool
is released, it shows up there and installs with one click. The board tells you
itself: shortly after you start a game, a popup on your TV says that an update
is available.

## Bugs and feedback

Please report bugs through [GitHub Issues](https://github.com/liquid-wq/multi-raw-esp/issues),
with your console, your hardware and what the setup program or the TV showed.
That is the only place I track them.

## License

MULTI-RAW ESP costs nothing. The source of the firmware is public only so you
can check that it contains no malware — see [LICENSE](LICENSE). Third-party
components are listed in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt).

MULTI-RAW ESP runs without a PC. If you prefer to use a PC, there is a
separate tool for each console:
[MEGA-RAW](https://github.com/liquid-wq/mega-raw),
[DREAM-RAW](https://github.com/liquid-wq/dream-raw),
[RAW-SNES](https://github.com/liquid-wq/raw-snes),
[RAW-NES](https://github.com/liquid-wq/raw-nes) and
[RAW-TURN](https://github.com/liquid-wq/raw-turn).

Liqui
