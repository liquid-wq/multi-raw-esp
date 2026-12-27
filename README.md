# MULTI-RAW ESP

RetroAchievements on real consoles, wireless and without a PC.

**What follows may sound complicated, but it isn't:** open the setup program and get going.
Everything below just describes it in more detail.

[Deutsche Fassung](README.de.md) · [Project page](https://raw-tools.de/multi-raw-esp/) · [Setup guide](https://raw-tools.de/raw-beam/setup.html)

![An achievement popup in the TV picture, sent by the ESP32 board](https://raw-tools.de/raw-beam/img/popup-achievement.png)

MULTI-RAW ESP moves the RAW tools into a small ESP32 board. The board talks to
your console's cartridge or adapter over USB, to RetroAchievements over your
WiFi and, if you have one, to an OSSC with
[RAW-BEAM](https://raw-tools.de/raw-beam/). Your PC can
stay off. With the OSSC, popups and your achievement list appear right in your
TV picture. On the NES and the Mega Drive (CORE, PRO to follow), popups can
also appear without an OSSC if you like, directly in the picture of the console.

**Over-the-air updates (OTA):** Your board updates itself over WiFi, no PC
needed. Hold one button for 2 seconds, and the new version installs.

![An over-the-air update, shown on the TV during a Mega Drive game](docs/img/ota-update.gif)

Supported consoles:

- MEGA-RAW – Mega Drive with a Mega EverDrive PRO or CORE
- DREAM-RAW – Dreamcast with a GDEMU and a Coder's Cable
- RAW-NES – NES with an EverDrive N8 PRO
- RAW-SNES – Super Nintendo with an FXPak Pro
- RAW-TURN – Sega Saturn with a SAROO

## What you need

- An ESP32-S3-DevKitC-1 N16R8 board (16 MB flash, 8 MB PSRAM)
- Windows for the setup, a WiFi network and a RetroAchievements account
- **For popups and the achievement list:** an OSSC with RAW-BEAM. This option
  offers the most: popups and the list are shown on top of the picture,
  independent of the game, on every console
- **Without an OSSC:** on the NES and the Mega Drive (CORE; PRO and other consoles
  to follow), popups can appear directly in the game, with no extra device
- The cable of your console: the USB cable of the EverDrive or FXPak Pro, the
  Coder's Cable for the Dreamcast or the USB-to-serial adapter for the SAROO

## Getting started

The [setup guide](https://raw-tools.de/raw-beam/setup.html)
shows every step with pictures. The drop of solder on the back of the board is
for the Dreamcast and the Saturn: there, the adapter gets its power from the
board. An EverDrive or FXPak Pro is powered by the console.

1. Download the latest release and unpack it.
2. Connect the board's **COM** port to your PC and start
   `MULTI-RAW-ESP-Setup.exe`.
3. Follow the steps: the program prepares the board, you tick your consoles
   and enter your WiFi and RetroAchievements login. It also prepares the SD card
   for the Mega Drive, NES and Dreamcast and the SAROO for the Saturn. The SNES
   needs no preparation.
4. Unplug the board from the PC and connect a power supply to **COM**.
5. Connect your console's cable to **USB** and switch the console on.

**With an OSSC:** RAW-BEAM has its own
[setup page](https://raw-tools.de/raw-beam/setup.html). It shows how to connect
the board to the OSSC, with a wiring plan and pictures.

## Settings

You choose where to change your settings:

- **In the setup program** on your PC, for all consoles
- **Directly on the console with the MULTI-RAW ESP Settings program**, on an EverDrive
  N8 PRO or a Mega EverDrive CORE (PRO to follow): start the file `MULTI-RAW` in the EverDrive
  menu and use the gamepad

![The MULTI-RAW ESP Settings program on the TV](docs/img/menu.png)

Both ways, you can set up WiFi, the RetroAchievements login and popups, see the
status and install updates. For popups, you choose for each console whether they
appear through the OSSC or directly in the game (NES and Mega Drive; CORE, PRO
to follow).

The MULTI-RAW ESP Settings program also has **profiles:** up to four RetroAchievements accounts on
one board, each with its own popup choice.

The setup program puts the MULTI-RAW ESP Settings program on the SD card of the
EverDrive when it checks the card.

## Updates over the air

Shortly after you start a game, a message on your TV says that an update is
ready. It appears directly in the picture on the NES and on the Mega Drive
(CORE, PRO to follow), and on every console through an OSSC with RAW-BEAM. The MULTI-RAW ESP
Settings program shows the update, too. On the Mega Drive, press START to go
through the message.

1. Hold the button labeled **BOOT** on the ESP32 board for 2 seconds, then let go.
2. Leave the board on its power supply for 1 to 3 minutes. It loads the update
   over WiFi, checks it and restarts by itself. You don't need a PC.
3. The next message on your TV says **Update successful**.

Without a message on the TV, the update works the same way.

If a new version does not start, the board goes back to the previous one. You
can also start the update in the MULTI-RAW ESP Settings program or with the setup program on
your PC.

If you already use an older version, install 1.2.1 once with the setup program
on your PC. After that, updates come over WiFi. Only new
mappers for the SD card of an EverDrive still come through the setup program.

## Bugs and feedback

Please report bugs through [GitHub Issues](https://github.com/liquid-wq/multi-raw-esp/issues),
with your console, your hardware and what the setup program or the TV showed.
That is the only place I track them.

## License

The source of the firmware is public only so you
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
