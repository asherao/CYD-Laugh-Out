# CYD-Laugh-Out

A "You Laugh, You're Out"-style party game for the
**ESP32-2432S028R "Cheap Yellow Display"** (2.8″ resistive touch).
Landscape 320 × 240, dark playful UI, no WiFi needed.

One player — the **Joker** — secretly peeks at a silly prompt card and
has a short countdown to act it out and make everyone else laugh.
Anyone who laughs is out. Players, laugh tokens and scoring are
handled in real life, on purpose: the CYD is the deck and the timer,
nothing more.

Inspired by the commercial party game *You Laugh, You're Out*
(DSS Games). This is an unofficial fan-made version: **none of the
commercial game's cards are used.** The deck is 375 original prompts
written in the same spirit — act it out, silly voices, funny faces —
all suitable for players aged 12 and under, with just a little mild
potty humour.

**Hardware-tested** on a real ESP32-2432S028R (dual-USB) with
ESP32 core 2.0.17.

## The deck

- **375 prompt cards**, shuffled with no repeats until the deck runs
  out. The header shows `Card X of 375`.
- At the last card you're prompted to shuffle again.
- No categories, no difficulty levels — just the prompt, big and
  readable at arm's length.

## How to play

1. Tap **SHUFFLE & START** on the start screen.
2. The Joker picks up the CYD. The card starts **hidden** (peek
   privacy — the audience can't read it over their shoulder).
3. **Tap the card** to reveal it, tap again to hide it.
4. Pick a timer length — **30, 45 or 60 seconds** (chips under the
   timer; your last pick is remembered) — and **tap the timer** to
   start it. Tap again to pause. **Long-press the timer** to reset
   it and run the same card again.
5. While the timer runs down, nothing flashes, beeps or changes
   colour — the number just counts. When it hits zero, the screen
   and the CYD's back RGB LED pulse **red, slowly and dim**, for
   10 seconds, with a short beep per pulse if a speaker is wired
   (see below). Tap anywhere to stop the flashing early.
6. **Hold the card for 2 seconds** for the next card — a progress
   line at the bottom of the card fills while you hold, and letting
   go early cancels. The next card starts hidden, timer reset.

## Edit the cards on SD

The full deck is included as a plain text file:

- `SD/CYD-Laugh-Out/cards.txt` — copy the `CYD-Laugh-Out` folder to
  the root of the CYD's SD card so the file sits at
  `/CYD-Laugh-Out/cards.txt`.

One prompt per line; blank lines and lines starting with `#` are
ignored. If that file is present at boot with at least one usable
line, it **replaces** the built-in deck (up to 600 cards), and the
start screen says "SD cards" so you know which deck you're playing.
Edit it in any text editor — add your own prompts, delete duds, fix
wording — no reflashing needed. With no SD card (or no file), the
built-in 375 are used.

## Optional speaker

The stock CYD has no speaker; the time's-up beeps need a MAX98357A
I2S amp + small speaker wired as:

- BCLK → GPIO 22, LRC → GPIO 27, DIN → GPIO 1

That's the wiring used by CYD-Music-Box and similar projects. Note
DIN is the ESP32's TX pin — unplug it before USB uploads, or the
upload will fail. Without a speaker the game is fully playable; the
flash is silent.

## Touch calibration

Calibration runs on first boot — tap the 4 corner markers. Touch
uses a bit-bang XPT2046 driver (software SPI on GPIO 25/32/39/33/36)
with median reads and a 4-corner affine fit; calibration is stored
in NVS.

## CYD-Launcher

This game is a companion app for **CYD-Launcher** — an SD-card app
launcher for the same board. Flash the Launcher once, and apps like
this one live on the SD card as `.bin` files you can launch from a
menu and manage from a browser.

For that to work, an app has to hand control back: on restart, the
device should boot the Launcher again, not the app. This sketch does
it with the **return snippet** at the very top of `setup()` — it
points the next boot at the other OTA slot if a valid app image (the
Launcher) is there, and does nothing when the sketch was flashed
standalone by USB. If you don't use the Launcher, you can ignore it
(or delete the snippet; the game doesn't depend on it).

To use the game under the Launcher:

1. Build it with the settings below and choose **Sketch → Export
   Compiled Binary** (~0.43 MB).
2. Upload the `.bin` through the Launcher's web page as an app
   named e.g. `CYD-Laugh-Out` (it writes the `meta.txt` for you;
   one is included here for reference).
3. Launch it from the Launcher menu; restart the CYD to return.

One rule from the Launcher applies to every app, this one included:
**never run an app's own OTA updater while it runs under the
Launcher** — it would overwrite the Launcher's slot. This game has
no updater, so there's nothing to avoid here.

## Hardware & build requirements

- ESP32-2432S028R (2.8″, resistive touch, dual USB)
- Arduino IDE with:
  - Board: **ESP32 Dev Module**
  - Partition Scheme: **Minimal SPIFFS (1.9MB APP with OTA)** —
    required, so the two OTA slots the Launcher mechanism relies on
    exist
  - ESP32 core **2.0.17**
  - TFT_eSPI (2.5.44 used for the tested build) configured with the
    included `setups/User_Setup_CYD_28R_DualUSB.h` (copy it over
    `libraries/TFT_eSPI/User_Setup.h`)
  - Optional: an SD card for the editable deck

## First run

1. Open `CYD-Laugh-Out/CYD-Laugh-Out.ino`, set the board and
   partition scheme above, and Upload.
2. On first boot, touch calibration runs — tap the 4 corner markers.
3. Tap **SHUFFLE & START**. That's the whole tutorial.

## Files

- `CYD-Laugh-Out/CYD-Laugh-Out.ino` — the game
- `CYD-Laugh-Out/cards.h` — the built-in deck (375 prompts)
- `SD/CYD-Laugh-Out/cards.txt` — the same deck as an editable SD file
- `setups/User_Setup_CYD_28R_DualUSB.h` — TFT_eSPI setup for this board
- `meta.txt` — name/version, in the format CYD-Launcher uses on the
  SD card

## Changelog

- **1.3** — The version number is now shown on the start screen,
  under the title, so you can tell which build is running.
  Verified working on the ESP32-2432S028R.
- **1.2** — The Shuffle & Start label still overflowed at 12pt, so the
  button labels (Shuffle & Start, Shuffle Again) now use the smaller
  9pt bold font, and both buttons are the same wide size.
- **1.1** — Start screen fix: the Shuffle & Start button is wider, so
  its label fits inside the button.
- **1.0** — First release: 375-card kid-safe deck, hidden-card peek
  privacy, tap to reveal, 2-second hold for the next card, 30/45/60
  second numeric timer, gentle red time's-up pulse on screen + back
  LED with optional I2S speaker beeps, SD-editable deck,
  CYD-Launcher return snippet. Hardware-tested on the
  ESP32-2432S028R.

## Disclaimer — AI-assisted project

This project was designed and written with the help of an AI
assistant (Muse by Meta), working from the author's specifications
and on-device test reports. The author directed the features, tested
builds on real hardware, and made the final calls; the code itself
is AI-generated.

That has practical consequences if you use it:

- The sketch is compiled with the real Arduino toolchain (ESP32
  core 2.0.17) and tested on the author's hardware, but it is not a
  full verification suite. Review the code before trusting it, and
  expect that a first compile or flash may need small fixes.
- Behaviour described here reflects the author's hardware (one
  ESP32-2432S028R) and Arduino core 2.0.17. Your panel or core
  version may behave differently.
- No warranty of any kind: flash at your own risk.

## License

MIT — see [LICENSE](LICENSE).
