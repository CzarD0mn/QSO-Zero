# QSO-Zero

A pocket FT8 / FT4 / JS8 / WSPR station for the **M5Stack Cardputer Zero** and the **ClockworkPi uConsole**, built for QRP operators in the field. It's plain C with no desktop: it draws straight to the Cardputer's screen, controls the radio through Hamlib, and decodes and transmits on its own. No PC needed.

> **Now on the ClockworkPi uConsole.** From version 0.2.11 the uConsole has its own package, `qso-zero-uconsole`, in its own release (**uconsole-vX.Y.Z** on the [Releases page](../../releases)). It has been tested on the uConsole with the QRP Labs QMX, Xiegu X6200 and Yaesu FT-891. See [ClockworkPi uConsole](#clockworkpi-uconsole).

> **Alpha software.** QSO-Zero is in active development and has been on the air with the Xiegu X6200, QRP Labs QMX and Yaesu FT-891. Expect rough edges, and send the activity log (`qso-zero-setup --log all`) with any problem report.

<p>
  <img src="docs/screenshots/ft8.png" width="400" alt="FT8 on 40 m: decodes, a QSO in progress and the waterfall">
  <img src="docs/screenshots/js8.png" width="400" alt="JS8 on 40 m: a directed message and heartbeats">
</p>

## What it does

* **FT8 and FT4:** decode, call CQ, answer stations, and run the whole QSO automatically (report, R-report, RR73, 73). Each QSO is logged to an ADIF file, and can optionally be uploaded to QRZ Logbook and Wavelog. Stations you hear are reported to PSKReporter.
* **Spots:** FT8, FT4, JS8 and WSPR stations you hear go to PSKReporter every 5 minutes while you're online; nothing is saved up while offline (JS8 on GHOSTNET is never reported). Turn it off in Setup.
* **JS8:** a native port of JS8Call that works with JS8Call stations. All four speeds, heartbeats, directed messages, free text, optional automatic replies, GHOSTNET and APRS messaging.
* **WSPR:** beacon to see how far you're heard, and decode other beacons with distance to each one. Spots upload to wsprnet and PSKReporter when you're online.
* **BCN (beacons):** listen to the 18 NCDXF / IARU CW beacons on 20–10 m and see how far you can hear, on a world map for each band. It's receive only, and offers only the bands your radio covers.
* **Rig control:** puts the radio on the right frequency and in USB-Digital mode, and keys PTT over CAT.
* **GPS time and grid** from the LoRa/GPS Cap, so it works with no internet.
* **HDMI:** switches to a large layout when a monitor is plugged in.

The full operating guide, with first-time setup and every command, is in **[Operations.md](Operations.md)**.

## Screenshots

| | |
|---|---|
| ![FT8 with a QSO in progress](docs/screenshots/ft8.png) **FT8.** CQ calls in cyan, messages to you on a yellow bar, your transmissions in red. | ![CQ-only filter](docs/screenshots/ft8_cqonly.png) `/cqonly` shows only CQ calls, plus your own QSO. |
| ![FT4 on 20 m](docs/screenshots/ft4.png) **FT4.** The same QSO flow on 7.5-second cycles. | ![JS8](docs/screenshots/js8.png) Directed messages, heartbeats and free text. |
| ![WSPR](docs/screenshots/wspr.png) **WSPR.** Spots with distance, and your beacon. | ![Setup](docs/screenshots/setup_audio.png) The *In signal* bar helps you set the receive level. |
| ![Help](docs/screenshots/help.png) **fn+1** shows the keys and common commands. | ![Setup top](docs/screenshots/setup_top.png) **Setup** (esc). Options for the current mode are listed first. |

On an HDMI monitor:

![Large layout on HDMI](docs/screenshots/ft8_hdmi.png)

*The screenshots use example callsigns.*

## Supported radios

| Radio | `radio =` | Connection | Bands |
|---|---|---|---|
| QRP Labs QMX 80-20m | `qmx` | one USB cable (CAT + audio) | 80, 60, 40, 30, 20 m |
| QRP Labs QMX 60-15m | `qmxmid` | one USB cable (CAT + audio) | 60, 40, 30, 20, 17, 15 m |
| QRP Labs QMX 20-10m | `qmxhigh` | one USB cable (CAT + audio) | 20, 17, 15, 12, 10 m |
| QRP Labs QMX+ | `qmxplus` | one USB cable | 160–6 m |
| Xiegu G90 | `g90` | Digirig (CAT + audio) | 160–10 m |
| Xiegu X6100 | `x6100` | built-in USB | 160–6 m |
| Xiegu X6200 | `x6200` | built-in USB | 160–6 m |
| Icom IC-705 | `ic705` | built-in USB (micro-USB port) | 160–6 m |
| Yaesu FT-891 | `ft891` | Digirig DR-891 (one USB cable), or a Digirig Mobile plus the radio's USB cable; CAT and PTT over the radio's USB port at 9600 baud | 160–6 m |

The QMX comes in three hardware versions with different band filters. They all look the same to the computer, so pick the one you have in **Setup › Radio**: QSO-Zero then only offers that version's bands.

QSO-Zero finds the radio's CAT port and USB sound card by itself. You can also pick them in Setup, along with the **CAT baud** rate, which must match the rate set in the radio's own menu.

Even with the defaults, you may need to set the correct paths yourself, for example when the radio has more than one serial port or another USB device is plugged in. Check that Setup shows your radio's port under **CAT port** (the X6100 and X6200 use their second port, `/dev/ttyACM1`, shown as `…-if02`; the IC-705 uses its first, `…-if00`) and its sound card under **Audio in** and **Audio out** (usually `plughw:CARD=Device,DEV=0`; on the IC-705, `plughw:CARD=CODEC,DEV=0`). The `[rig]` and `[audio]` lines from `qso-zero-setup --log` show which paths were used.

## Install from a package

Each version has two releases on the **[Releases page](../../releases)**: **vX.Y.Z** for the Cardputer Zero and **uconsole-vX.Y.Z** for the ClockworkPi uConsole ([see below](#clockworkpi-uconsole)). The Cardputer Zero release has two packages: the Cardputer Zero uses **arm64**; armhf is for 32-bit Raspberry Pi OS. On the device, `dpkg --print-architecture` tells you which you need.

### Requirements

* **Raspberry Pi OS Bookworm or newer** (or another Debian 12+ based image). The package needs `libc6` 2.34 or newer; `ldd --version` shows yours.
* An **internet connection during the install**, so `apt` can fetch the dependencies.

`apt` and the Cardputer Zero launcher / store install these for you:

| Package | Why | |
|---|---|---|
| `libhamlib-utils` | `rigctld`, which QSO-Zero uses to control the radio | required |
| `libasound2` (`libasound2t64` on newer images) | the sound cards: receive and transmit audio | recommended, installed by default |
| `libssl3` (or `libssl1.1`) | HTTPS uploads to wsprnet (plain HTTP is used without it) and to QRZ / Wavelog (which need it) | recommended, installed by default |

### Installing

**On the Cardputer Zero** (with the package downloaded to it):

```sh
sudo apt update                                 # refresh the package lists first, especially on a new unit
sudo apt install ./qso-zero_0.2.11_arm64.deb     # keep the ./ - this also installs libhamlib-utils
sudo systemctl restart APPLaunch.service        # show the new app in the launcher now
qso-zero-setup                                  # first time only: callsign, radio, permissions
sudo reboot                                     # first time only: applies the permissions
```

Then open **QSO-Zero** from the launcher. To exit, **hold esc for one second**.

**From your computer over SSH:**

```sh
scp qso-zero_0.2.11_arm64.deb pi@<device-ip>:/tmp/
ssh pi@<device-ip> 'sudo apt update && sudo apt install -y /tmp/qso-zero_0.2.11_arm64.deb && sudo systemctl restart APPLaunch.service'
```

**If the install stops with "dependency problems"** and leaves QSO-Zero unconfigured (this happens with `dpkg -i`, which doesn't download dependencies, or when the package lists are out of date), finish it with:

```sh
sudo apt update
sudo apt install -f        # installs the missing dependencies and finishes configuring QSO-Zero
```

If `apt` still refuses, check the OS version with `cat /etc/os-release`: images older than Bookworm can't run this package.

**Updating:** install the new package the same way. Your settings (`~/.config/qso-zero.conf`) and your QSO log (`~/qso-zero/qso-zero.adi`) are in your home folder, so updates and even uninstalling leave them alone.

**Optional: QRZ Logbook and Wavelog uploads.** Run `qso-zero-setup --logbook` over SSH to add a QRZ Logbook API key and/or your Wavelog URL, API key and station location. QSO-Zero then uploads each QSO as it's logged, and anything logged offline once it's back online. The ADIF log is never changed or deleted. See [Operations.md](Operations.md#uploading-the-log-to-qrz-and-wavelog).

**Uninstalling:** `sudo apt remove qso-zero`.

Every push to `main` also publishes test packages on the [`packages` branch](../../tree/packages).

## Quick start

First-time setup is covered step by step in [Operations.md](Operations.md#first-time-setup). In short: QSO-Zero opens in Setup, on the **Radio** line; set **Radio**, **Callsign** and **Grid**, choose **Save settings**, and press **esc** for the main screen.

1. **Set the receive level.** In Setup, select **In level** and use ← / → until the **In signal** bar sits between the two white marks (50–70%).
2. **See how far you're heard.** QSO-Zero starts in WSPR on 20 m the first time (after that, in the mode and band you used last). **ctrl+W** turns the beacon on, and the spots appear on wsprnet.
3. **Make an FT8 contact.** Press **Tab** to get to FT8. Select a station's CQ with ↑ / ↓ and press **Enter**. QSO-Zero calls them and finishes the QSO on its own. **ctrl+Q** calls CQ yourself instead.
4. **Stop transmitting** at any time with **ctrl+X**.
5. **Chat on JS8.** Press Tab until JS8, then type a message such as `W1AW HELLO FROM THE PARK` and press Enter.

### Essential keys

| Key | Does |
|---|---|
| fn+F / fn+X (↑ ↓) | select a decode; move in Setup |
| fn+Z / fn+C (← →) | move the audio offset 10 Hz (with shift: 100 Hz); change a Setup value |
| Enter | send what you typed, or reply to the selected decode |
| Tab | next mode: FT8 → FT4 → JS8 → WSPR → BCN |
| fn+L / fn+M | band up / down |
| ctrl+Q | call CQ (FT8, FT4, JS8) |
| ctrl+W | WSPR beacon on / off |
| ctrl+X | **halt transmit now** |
| esc | back, or open Setup. **Hold 1 s to exit** |
| fn+1 | help |

Every key and command is in [Operations.md](Operations.md#keys).

## ClockworkPi uConsole

QSO-Zero also runs on the **ClockworkPi uConsole** (arm64, Debian Trixie), from the same source, as its own package, `qso-zero-uconsole`. It works the same: same modes, commands, settings files and logs. The differences:

* **A normal desktop window** (Wayland or X11, through SDL2) instead of drawing to the framebuffer, with the desktop's title bar: **minimize**, **maximize** and **close (×)**, which exits QSO-Zero. It opens maximized and can be resized; **F11** switches to full screen (the large layout at exactly 1280×720) and back. Open it from the desktop menu (Ham Radio). **esc** only means "back" here; there's no hold-esc-to-exit. The desktop handles rotation and any external monitor.
* **The uConsole's own keyboard:** arrow keys, **PgUp / PgDn** for band up and down, **ctrl** shortcuts as on the Cardputer. `/` is typed directly.
* **Two decode columns** on the big screen (also the Cardputer's HDMI layout) for FT8, FT4 and WSPR: the newest decode is at the bottom of the left column; older ones rise to the top left, then continue from the bottom of the right column up to the top right. ↑ / ↓ move through them (↑ = older), and with a decode selected ← / → hop to the same row in the other column; with nothing selected, ← / → still move the audio offset. JS8 keeps one wide column for its long messages.
* **The mouse / trackball:** click a decode to select it; **double-click** to answer it, the same as Enter (FT8 / FT4: starts the QSO sequence with that station, which will transmit; JS8: fills in a message to that station on its frequency). The scroll wheel moves through the list.
* **Any USB or serial GPS** instead of the Cap's: pick it in Setup › **GPS port**, and set **GPS baud** to match it (9600 for most receivers; 4800 to 115200 available). The list includes USB GPS dongles under their own names, and the on-board UARTs (`/dev/serial0`, `/dev/ttyAMA*`, `/dev/ttyS0`) for a GPS on the serial pins: the HackerGadgets AIO v2's GPS is `/dev/ttyS0` on a CM4 uConsole and `/dev/ttyAMA0` on a CM5 (tested: CM5, 9600 baud), and the list marks which one applies to yours. The uConsole's own keyboard also appears as a USB serial port (`ClockworkPI uConsole`); it's labelled so it isn't picked by mistake. `/gps /dev/ttyACM0`, `/gps off` and `/gpsbaud 9600` do the same. GPS time sets QSO-Zero's clock and grid exactly as on the Cardputer. There's no GPS until you choose one.
* **Type a port in by hand:** the CAT port, Audio in, Audio out and GPS port lists end with **<< Type it in >>**, for ports that don't show up the usual way. It opens the input line with `/port `, `/ain `, `/aout ` or `/gps ` started; type the port or ALSA device and press Enter. Auto-detect still works as before.
* **Sharing the GPS with other programs (gpsd):** choose **gpsd (shared)** as the GPS port (or `/gps gpsd`). QSO-Zero then reads the GPS through gpsd on 127.0.0.1:2947 instead of opening the port itself, so Meshtastic, MeshCore, Pat and anything else using gpsd keep working. Time and grid work exactly as with a direct port. gpsd needs to know the GPS port: in `/etc/default/gpsd` set `DEVICES="/dev/ttyAMA0"` (your GPS port) and `GPSD_OPTIONS="-n"`, then `sudo systemctl restart gpsd`. If gpsd restarts, QSO-Zero reconnects by itself. When gpsd reads more than one GPS (say the AIO module and a USB dongle), the list also has **gpsd: ttyACM3** and so on for each of them: pick one so only that GPS's data is used. Pick a direct port only when nothing else needs the GPS: a port can only be read properly by one program at a time, and if gpsd already has it open, the GPS row says **busy**.
* **HackerGadgets AIO v2 GPS:** the board's GPS is switched off until you turn it on with HackerGadgets' `aiov2_ctl`. It's `/dev/ttyAMA0` on a CM5 (not `/dev/serial0` / `ttyAMA10`, the debug UART) and `/dev/ttyS0` on a CM4. `qso-zero-setup --check` shows whether gpsd is running and which port it reads.
* Needs `libsdl2-2.0-0` (installed with the package). Only the `dialout` and `audio` groups are needed; `qso-zero-setup` adds them.
* The two packages install the same commands, so only one can be on a machine (`qso-zero-uconsole` replaces `qso-zero`).

Install and set up, with the package from the **uconsole-vX.Y.Z** release on the [Releases page](../../releases):

```sh
sudo apt update
sudo apt install ./qso-zero-uconsole_<version>_arm64.deb
qso-zero-setup            # callsign and radio
```

Build it: `make deb-uconsole` on the uConsole (or `make PLATFORM=uconsole` for just the program, in `build-uconsole/`), or cross-compile it on a PC (see [Build a package](#build-a-package)).

## Build from source

On the Cardputer Zero or any Debian / Raspberry Pi OS machine:

```sh
sudo apt install build-essential libhamlib-utils
git clone https://github.com/CzarD0mn/QSO-Zero.git
cd QSO-Zero
make -j4               # builds build/qso-zero
make test              # optional: the test suite, about 3 minutes
build/qso-zero --nohw  # try the interface without a radio
```

`sudo make install` installs to `/usr/local`. Building a package (next section) is usually easier, because the package also sets up the launcher entry and permissions.

## Build a package

**On the Cardputer Zero (or another Pi):** this builds a package for the machine's own architecture.

```sh
make -j4
make deb                         # -> build/qso-zero_0.2.11_arm64.deb
make deb VERSION=0.2.11~test1     # a test build with its own version number
```

Install it with `sudo apt install ./build/qso-zero_<version>_<arch>.deb`.

**On a Linux PC, cross-compiling (fastest):** install an ARM compiler and build the package on the PC in about a minute. On Debian or Ubuntu:

```sh
sudo apt install build-essential gcc-aarch64-linux-gnu binutils-aarch64-linux-gnu libc6-dev-arm64-cross
make -j"$(nproc)" deb CROSS=aarch64-linux-gnu- BUILD=build-arm64                     # Cardputer Zero
make -j"$(nproc)" deb-uconsole CROSS=aarch64-linux-gnu- BUILD=build-uconsole-arm64   # uConsole
```

The packages land in `build-arm64/` and `build-uconsole-arm64/`. Keep these separate `BUILD` folders: they stop the PC's own build and the ARM build mixing their object files. `make test` still runs the tests on the PC itself. For armhf, install `gcc-arm-linux-gnueabihf binutils-arm-linux-gnueabihf libc6-dev-armhf-cross` and use `CROSS=arm-linux-gnueabihf-`.

The package can ask for a C library as new as the one the PC's compiler uses, so build on a distribution no newer than the device's: Debian 12 or Ubuntu 22.04 for Raspberry Pi OS Bookworm. A newer PC (Ubuntu 24.04, for example) builds packages a Bookworm device won't install; use Docker then.

**On a Linux PC with Docker:** QEMU emulates the Cardputer's processor, the same way the GitHub build does. Run this from the source folder:

```sh
docker run --privileged --rm tonistiigi/binfmt --install arm64    # once, to enable ARM emulation
docker run --rm --platform linux/arm64 -v "$PWD":/src -w /src debian:bookworm sh -ec '
  apt-get update -qq
  apt-get install -y -qq --no-install-recommends build-essential binutils >/dev/null
  make -j"$(nproc)" && make deb'
```

The package lands in `build/`. Use `--platform linux/arm/v7` for armhf. Emulation is slow: allow 10–15 minutes.

**On GitHub:** every push to `main` builds and tests all three packages (Cardputer Zero arm64 and armhf, uConsole arm64). When the `version` in [`app-builder.json`](app-builder.json) changes, the build also creates two GitHub Releases with the same version: `vX.Y.Z` with the Cardputer Zero packages, and `uconsole-vX.Y.Z` with the uConsole package.

## Files

| What | Where |
|---|---|
| Settings | `~/.config/qso-zero.conf` (written by **Save settings** or `/save`) |
| QSO log (ADIF) | `~/qso-zero/qso-zero.adi` (the folder is created automatically; never deleted) |
| QRZ / Wavelog settings | `~/.config/qso-zero-logbook.conf` (optional, readable only by you; written by `qso-zero-setup --logbook`) |
| What was uploaded | `~/qso-zero/uploads/qrz.txt` and `wavelog.txt`, one line per QSO |
| Activity log | `~/.cache/qso-zero/qso-zero.log`; the 5 newest are kept. View with `qso-zero-setup --log` |
| JS8 message inbox | `~/qso-zero/js8/qso-zero-inbox.txt` (the folder is created automatically) |

## Adding a radio

Radio profiles are in `src/rig/radios.c`. Each new radio needs:

* **Hamlib model,** with a fallback model for older Hamlib if needed.
* **CAT serial hint, default port and baud,** and `@ifNN` if CAT isn't the first USB interface.
* **Sound card hint** and **band coverage.**
* **Data mode (required):** set `data_mode = "PKTUSB"` (Hamlib's name for USB-D, U-DIG, DATA-U and PKT-U), so the radio runs in USB-Digital for every digital mode. If the radio has no data mode, QSO-Zero automatically falls back to USB at the widest passband it accepts. Use plain `"USB"` only for a radio that misbehaves when asked for PKTUSB, with a comment saying why.

Then add the radio's `/dev/serial/by-id` names and `/proc/asound` listing to `tests/test_devices.c`, and check the `[rig] mode …` line in `qso-zero-setup --log` with the real radio.

## How it's tested

`make test` runs 14 test programs:
* **JS8:** bit-exact with JS8Call's encoder over 20,000 random frames.
* **FT8 and FT4:** over-the-air round trips.
* **WSPR:** symbols identical to JTEncode, and 5/5 copy down to −28 dB.
* **Real time:** decoding through the live audio path, the early decode pass, and a full auto-sequenced QSO.
* **App behaviour:** keyboard handling with the Cardputer Zero's real keymap, the CQ filter, the radio frequency and mode commands against a fake rigctld, sound card detection from real device listings, wsprnet upload, PSKReporter datagrams checked byte for byte, QRZ / Wavelog uploads against a fake server, and log rotation.

`qso-zero --bench` times every decoder on the device itself. On the Cardputer Zero, an FT8 decode of a busy band takes about 400 ms.

## Radios tested on the air

These radios have been tested successfully with QSO-Zero:

| Radio | Cardputer Zero | ClockworkPi uConsole |
|---|---|---|
| Xiegu X6200 | CAT control, USB audio receive and transmit, FT8 and WSPR decoding, auto-sequenced FT8 contacts | tested (0.2.11) |
| QRP Labs QMX | CAT control, USB audio receive and transmit (into a dummy load), FT8 decoding in USB mode | tested (0.2.11) |
| Yaesu FT-891 (Digirig DR-891) | CAT control and PTT over CAT at 9600 baud | tested (0.2.11) |

On the uConsole, version 0.2.11 was tested with all three radios: FT8 and FT4, JS8 (including the GHOSTNET frequencies) and WSPR, each decoding and transmitting. Spots went to PSKReporter as designed, and stations heard on GHOSTNET were never reported.

Uploading the log has been tested with QRZ Logbook and with a self-hosted Wavelog server on a local network.

The **Xiegu G90** hasn't been tested on either device yet; future releases will be tested with it. The other radios in the [supported list](#supported-radios), the Xiegu X6100 and Icom IC-705, are set up from their documentation but haven't been tried yet. Reports are welcome: send the output of `qso-zero-setup --log all` with any problem.

## Known limits

* The FT8 decoder (ft8_lib) is about 2–3 dB less sensitive than WSJT-X.
* JS8 relays (`>`), `MSG TO:` store-and-forward and `QUERY MSG` retrieval are not automated.
* Holding an arrow key doesn't repeat; press it once per step.

## Licence

GPL-3.0-or-later. The JS8 modem and message layer are ports of JS8Call. Bundled: ft8_lib (MIT, Karlis Goba YL3JG), kissfft (BSD) and wsprd (GPLv3, K1JT/K9AN, C version by VA2GKA). `data/js8.jsc` is generated from JS8Call's dictionary by `tools/gen_jsc.py`.
