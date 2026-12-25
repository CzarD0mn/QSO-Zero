# QSO-Zero — notes for anyone (human or AI) working on this repo

## Radios
- **Every radio, existing and future, must be put in its USB-Digital / DATA
  mode for all digital modes (FT8, FT4, JS8, WSPR).** In
  `src/rig/radios.c` set `data_mode = "PKTUSB"` (Hamlib's name for USB-D,
  U-DIG, DATA-U, PKT-U).
- If a radio has no data mode, it must run **USB at the widest passband it
  accepts** (typically 3 kHz). `set_data_mode()` in `src/core/app.c` does
  this automatically: PKTUSB at 3 kHz, read back, else USB trying 3000 →
  2900 → 2800 → 2700 → 2400 Hz → radio default.
- Only use plain `"USB"` as `data_mode` for a radio known to misbehave when
  asked for PKTUSB, and say why in a comment.
- Exception: **BCN** (the NCDXF beacons) is CW, not a digital mode. With
  Setup > Radio mode = CW (the default) it puts the radio in Hamlib `CW` with
  a narrow filter (500 Hz, else 600 / 400 / default), dial on the beacon
  frequency; a radio that refuses CW gets the USB-D rule above, dial a pitch
  below the beacon (`set_cw_mode()` / `do_qsy()` in `src/core/app.c`).
- New radios also need: CAT serial hint (`@ifNN` if CAT isn't the first USB
  interface), sound-card hint, band coverage, and a test case in
  `tests/test_devices.c` using the real `/dev/serial/by-id` and
  `/proc/asound/{cards,pcm}` from the device.

## Keyboard (Cardputer Zero)
- The built-in keypad (TCA8418) sends each **Sym** symbol as its own key
  code (e.g. 43 = `^`, 53 = `(`, 92 = `/`), defined by the stock keymap
  `/usr/share/keymaps/tca8418_keypad_m5stack_keymap.map`. `src/ui/input.c`
  reads that file (fallback: the same 32 entries built in) and applies it
  **only to the built-in keypad** - USB keyboards keep the US layout.
- Never bind shortcuts to `;` `,` `.` `/` `` ` `` or other symbol key codes:
  on the Zero they are Sym symbols. Arrows are **fn + F / X / Z / C**
  (real KEY_UP/DOWN/LEFT/RIGHT), PgUp/PgDn are **fn + L / M**, F1 is
  **fn + 1**, and there is a real **esc** key and a **ctrl** key.
- Test keymap: `tests/data/tca8418_keypad_m5stack_keymap.map` (from a device).

## Platforms (uconsole branch)
- One source tree, two builds. `make` = Cardputer Zero (framebuffer `src/ui/fb.c`,
  evdev keyboard `src/ui/input.c`, Cap GPS on /dev/serial0). `make PLATFORM=uconsole`
  = ClockworkPi uConsole: `src/ui/sdlwin.c` replaces fb.c + input.c with a
  full-screen SDL2 window (libSDL2 dlopen'd), `-DQSOZERO_UCONSOLE`, build dir
  `build-uconsole/`, package `qso-zero-uconsole` (`make deb-uconsole`).
- uConsole: no framebuffer / HDMI code (the desktop handles displays); GPS is
  whatever USB / serial port the user picks (Setup > GPS port / GPS baud).
- Keep both builds compiling and `make test` passing; platform differences go
  behind `#ifdef QSOZERO_UCONSOLE`, nothing else forks.

## Working with the owner
- Changes are built and tested locally first. Make an arm64 test package
  (`0.x.y~testN`) for the device, and **do not push to GitHub until the
  owner has tested it and says to push.**
- Pushing a new `version` in `app-builder.json` makes CI publish two GitHub
  Releases automatically, one per device at the same version: `vX.Y.Z`
  (Cardputer Zero) and `uconsole-vX.Y.Z` (uConsole). Every test build makes
  both packages too.
- **Warn the owner before any test that transmits audio through the radio**
  (tune, CQ, beacon, QSO): the antenna may be non-resonant and a dummy load
  has to be connected first. Wait for the go-ahead.
- Screenshots, docs and tests use the example callsign **K1ABC**, never the
  owner's real callsign.
- Building: on an arm64 machine (uConsole, Pi) `make && make test`,
  `make deb` / `make PLATFORM=uconsole && make deb-uconsole`. Test packages
  are versioned `0.x.y~testN`.
- On an x86 PC, cross-compile instead (README "Build a package"):
  `make deb CROSS=aarch64-linux-gnu- BUILD=build-arm64`, `make deb-uconsole
  CROSS=aarch64-linux-gnu- BUILD=build-uconsole-arm64`. Native and cross builds
  need separate BUILD folders.
- Publishing to the Cardputer store, from the repo folder:
  `../CardputerZero-AppBuilder/czdev publish --deb qso-zero_<version>_arm64.deb`.
- **Never put a chat or session link in commits, PRs, release notes or files**
  (no `Claude-Session:` / `claude.ai/code/session_…` lines). The owner wants
  the conversation kept private. A plain `Co-Authored-By:` line is fine.
