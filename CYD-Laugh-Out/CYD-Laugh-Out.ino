// ============================================================================
//  CYD-Laugh-Out v1.3 -- a CYD version of "You Laugh, You're Out"
//  One player (the Joker) peeks at a silly prompt card and has the timer
//  (30 / 45 / 60 seconds) to act it out and make everyone else laugh.
//  Anyone who laughs is out -- tokens and scoring are handled in real
//  life, NOT on screen. Prompts are original-style creations in the
//  spirit of the game (NOT the commercial game's actual cards), all
//  suitable for age 12 and under.
//
//  Board:   ESP32-2432S028R (2.8" dual-USB CYD), landscape 320x240,
//           rotation 1 fixed.
//  IDE:     Board "ESP32 Dev Module", Partition Scheme
//           "Minimal SPIFFS (1.9MB APP with OTA)" -- required if you run
//           it through CYD-Launcher (export the .bin: Sketch > Export
//           Compiled Binary) and harmless if you flash it standalone.
//  Library: TFT_eSPI with the User_Setup.h from the setups/ folder next
//           to this sketch copied over libraries/TFT_eSPI/User_Setup.h.
//           ESP32 core 2.0.17 is the known-good core for these CYDs.
//
//  Controls:
//    START screen: pick a timer preset (30/45/60), tap SHUFFLE & START.
//    GAME screen:  the card starts HIDDEN (peek privacy). Tap the card
//                  to show/hide it. HOLD the card for 2 seconds (watch
//                  the progress line fill) for the next card. Tap the
//                  timer number to start/pause; HOLD the timer 1 second
//                  to reset it to the preset (restart for the same card).
//    TIME UP:      the screen pulses LOW dark red / black at about
//                  1 pulse per second for 10 seconds, the back RGB LED
//                  pulses red in sync, and a speaker (if wired) beeps at
//                  each pulse. Tap anywhere to stop it early.
//    END screen:   deck finished -- SHUFFLE AGAIN reshuffles from card 1.
//
//  Cards: 375 built in (cards.h). If the SD card has /CYD-Laugh-Out/cards.txt
//  with at least one usable line, that deck is used INSTEAD (max 600).
//  Speaker (optional): MAX98357A, BCLK GPIO22, LRC GPIO27, DIN GPIO1 --
//  the CYD-Music-Box wiring. DIN is the USB TX pin: unplug it before
//  USB uploads (or use OTA). No speaker wired = silent, still fine.
// ============================================================================

#include <SPI.h>
#include <TFT_eSPI.h>
#include <Preferences.h>
#include <esp_ota_ops.h>   // CYD-Launcher return snippet (see setup())
#include <SD.h>
#include <FS.h>
#include <driver/i2s.h>    // raw ESP-IDF I2S for the time-up beeps
#include <math.h>
#include "cards.h"

// ---------------------------------------------------------------------------
//  Settings + state -- declared BEFORE the first function definition on
//  purpose: the Arduino IDE hoists function prototypes to the top of the
//  file, and a struct defined later fails with "does not name a type".
//  Globals are NOT hoisted either, so every global lives up here.
// ---------------------------------------------------------------------------
struct Settings {
  uint8_t preset   = 30;     // timer preset seconds: 30, 45 or 60
  float   cal[6]   = {};     // touch affine map, rotation 1 only
  bool    calValid = false;
};

#define TFT_BL_PIN 21
#define TOUCH_CLK_PIN  25
#define TOUCH_MOSI_PIN 32
#define TOUCH_MISO_PIN 39
#define TOUCH_CS_PIN   33
#define TOUCH_IRQ_PIN  36

// CYD back RGB LED, active LOW
#define LED_R_PIN 4
#define LED_G_PIN 16
#define LED_B_PIN 17

// MAX98357A speaker (same wiring as CYD-Music-Box)
#define I2S_BCLK_PIN 22
#define I2S_LRC_PIN  27
#define I2S_DIN_PIN  1

// Layout, landscape 320x240
#define SCR_W 320
#define SCR_H 240
#define HEADER_H 32
#define CARD_X 6
#define CARD_Y 38
#define CARD_W 200
#define CARD_H 196
#define TIMER_X 212
#define TIMER_Y 38
#define TIMER_W 102
#define TIMER_H 196

#define MAX_DECK 600

enum Screen { SCR_START = 0, SCR_GAME = 1, SCR_END = 2 };

#define APP_VERSION "1.3"  // shown on the start screen; bump with meta.txt

TFT_eSPI tft = TFT_eSPI();
Preferences prefs;
Settings S;                      // globals are NOT hoisted: declare above use

// Deck
String   sdDeck[MAX_DECK];       // only filled when the SD deck is used
int      deckOrder[MAX_DECK];    // shuffled order: positions into the deck
int      deckCount = 0;
bool     usingSD   = false;
int      cardIdx   = 0;          // position in deckOrder (0-based)
bool     cardHidden = true;

// Timer
int           timerRemaining = 30;
bool          timerRunning   = false;
unsigned long timerLastTick  = 0;

// Screens / flash
Screen screen = SCR_START;
bool          flashing    = false;
unsigned long flashStart  = 0;
bool          flashPhase  = false;   // true = dim red showing
bool          flashTouchWas = false;

// Speaker
bool spkReady = false;

// Touch press state machine (live polling -- NOT wait-for-release, so the
// timer and the hold progress bar keep updating while a finger is down)
bool          pActive   = false;
bool          pConsumed = false;     // a hold action already fired
unsigned long pStart    = 0;
int           pZone     = 0;
int           pLastPct  = -1;        // last hold-bar percentage drawn

// ---------------------------------------------------------------------------
//  Settings persistence (NVS, namespace "cydlaughout")
// ---------------------------------------------------------------------------
void saveSettings() {
  prefs.begin("cydlaughout", false);
  prefs.putUChar("preset", S.preset);
  prefs.putBytes("cal", S.cal, sizeof(S.cal));
  prefs.putBool("calv", S.calValid);
  prefs.end();
}

void loadSettings() {
  prefs.begin("cydlaughout", true);
  S.preset = prefs.getUChar("preset", S.preset);
  if (S.preset != 30 && S.preset != 45 && S.preset != 60) S.preset = 30;
  prefs.getBytes("cal", S.cal, sizeof(S.cal));
  S.calValid = prefs.getBool("calv", false);
  prefs.end();
}

// ---------------------------------------------------------------------------
//  Colours
// ---------------------------------------------------------------------------
uint16_t C565(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
uint16_t colBg()       { return C565(20, 24, 40); }
uint16_t colHeader()   { return C565(30, 36, 54); }
uint16_t colCardBg()   { return C565(255, 248, 220); }
uint16_t colCardEdge() { return C565(242, 194, 48); }
uint16_t colCardText() { return C565(34, 34, 34); }
uint16_t colHiddenBg() { return C565(43, 51, 80); }
uint16_t colHiddenEdge(){ return C565(124, 134, 173); }
uint16_t colTimerBg()  { return C565(35, 42, 66); }
uint16_t colAccent()   { return C565(55, 201, 120); }
uint16_t colAmber()    { return C565(242, 168, 29); }
uint16_t colMuted()    { return C565(170, 180, 214); }
uint16_t colFlashRed() { return C565(120, 0, 0); }   // LOW brightness red

// ---------------------------------------------------------------------------
//  Backlight (PWM on GPIO 21). Core 2.0.17 uses ledcSetup/ledcAttachPin;
//  core 3.x renamed it ledcAttach -- keep both, like the other CYD sketches.
// ---------------------------------------------------------------------------
void initBacklight() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(TFT_BL_PIN, 5000, 8);
#else
  ledcSetup(0, 5000, 8);
  ledcAttachPin(TFT_BL_PIN, 0);
#endif
  ledcWrite(0, 255);
}

// ---------------------------------------------------------------------------
//  Back RGB LED (active LOW: LOW = on)
// ---------------------------------------------------------------------------
void ledAllOff() {
  digitalWrite(LED_R_PIN, HIGH);
  digitalWrite(LED_G_PIN, HIGH);
  digitalWrite(LED_B_PIN, HIGH);
}
void ledRed(bool on) { digitalWrite(LED_R_PIN, on ? LOW : HIGH); }
void initLed() {
  pinMode(LED_R_PIN, OUTPUT);
  pinMode(LED_G_PIN, OUTPUT);
  pinMode(LED_B_PIN, OUTPUT);
  ledAllOff();
}

// ---------------------------------------------------------------------------
//  Speaker -- raw ESP-IDF I2S (no audioI2S library). If no MAX98357 is
//  wired the driver still installs and the writes go nowhere: harmless.
// ---------------------------------------------------------------------------
void speakerInit() {
  i2s_config_t cfg;
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = 22050;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags = 0;
  cfg.dma_buf_count = 4;
  cfg.dma_buf_len = 256;
  cfg.use_apll = false;
  cfg.tx_desc_auto_clear = true;
  cfg.fixed_mclk = 0;
  i2s_pin_config_t pins;
  pins.bck_io_num = I2S_BCLK_PIN;
  pins.ws_io_num = I2S_LRC_PIN;
  pins.data_out_num = I2S_DIN_PIN;
  pins.data_in_num = I2S_PIN_NO_CHANGE;
  if (i2s_driver_install(I2S_NUM_0, &cfg, 0, NULL) == ESP_OK &&
      i2s_set_pin(I2S_NUM_0, &pins) == ESP_OK) {
    spkReady = true;
  }
}

// One short ~880Hz sine beep, ~120ms.
void speakerBeep() {
  if (!spkReady) return;
  const int rate = 22050;
  const int total = rate * 120 / 1000;
  static int16_t buf[512];
  int done = 0;
  while (done < total) {
    int n = total - done;
    if (n > 512) n = 512;
    for (int i = 0; i < n; i++) {
      double t = (double)(done + i) / rate;
      double env = 1.0 - (double)(done + i) / total;   // fade out, no click
      buf[i] = (int16_t)(9000.0 * env * sin(2.0 * M_PI * 880.0 * t));
    }
    size_t written = 0;
    i2s_write(I2S_NUM_0, buf, n * sizeof(int16_t), &written, 100);
    done += n;
  }
}

// ---------------------------------------------------------------------------
//  TOUCH -- built-in XPT2046 driver, BIT-BANG software SPI on the touch
//  chip's own pins (CLK 25, MOSI 32, MISO 39, CS 33, IRQ 36). Hardware SPI
//  fights TFT_eSPI's display pin mux and leaves touch silently dead --
//  this is the proven pattern from CYD-Helvetictoc / CYD-Calculator.
//  Calibration is an affine map fitted from 4 corner taps, stored for
//  rotation 1 (the only rotation this app uses).
// ---------------------------------------------------------------------------
inline void touchBegin() { digitalWrite(TOUCH_CS_PIN, LOW); delayMicroseconds(2); }
inline void touchEnd()   { digitalWrite(TOUCH_CS_PIN, HIGH); }

uint16_t touchReadChannel(uint8_t cmd) {
  for (int i = 7; i >= 0; i--) {
    digitalWrite(TOUCH_MOSI_PIN, (cmd >> i) & 1);
    digitalWrite(TOUCH_CLK_PIN, HIGH); delayMicroseconds(1);
    digitalWrite(TOUCH_CLK_PIN, LOW);  delayMicroseconds(1);
  }
  uint16_t v = 0;
  for (int i = 0; i < 16; i++) {
    digitalWrite(TOUCH_CLK_PIN, HIGH); delayMicroseconds(1);
    v = (uint16_t)((v << 1) | (digitalRead(TOUCH_MISO_PIN) ? 1 : 0));
    digitalWrite(TOUCH_CLK_PIN, LOW);  delayMicroseconds(1);
  }
  return (v >> 3) & 0x0FFF;
}

int touchPressureZ() {
  touchBegin();
  uint16_t z1 = touchReadChannel(0xB0);
  uint16_t z2 = touchReadChannel(0xC0);
  touchEnd();
  return (int)z1 + 4095 - (int)z2;
}

bool touchRawSample(uint16_t &rx, uint16_t &ry) {
  touchBegin();
  uint16_t z1 = touchReadChannel(0xB0);
  uint16_t z2 = touchReadChannel(0xC0);
  int z = (int)z1 + 4095 - (int)z2;
  if (z < 350) { touchEnd(); return false; }
  rx = touchReadChannel(0xD0);
  ry = touchReadChannel(0x90);
  touchReadChannel(0x90);
  touchEnd();
  return rx > 100 && rx < 4000 && ry > 100 && ry < 4000;
}

bool touchRawMedian(uint16_t &rx, uint16_t &ry) {
  uint16_t xs[5], ys[5]; int got = 0;
  for (int i = 0; i < 12 && got < 5; i++) {
    uint16_t x, y;
    if (touchRawSample(x, y)) { xs[got] = x; ys[got] = y; got++; }
    delay(2);
  }
  if (got < 3) return false;
  for (int i = 0; i < got - 1; i++)
    for (int j = i + 1; j < got; j++) {
      if (xs[j] < xs[i]) { uint16_t t = xs[i]; xs[i] = xs[j]; xs[j] = t; }
      if (ys[j] < ys[i]) { uint16_t t = ys[i]; ys[i] = ys[j]; ys[j] = t; }
    }
  rx = xs[got / 2]; ry = ys[got / 2];
  return true;
}

bool touchPressed() {
  if (digitalRead(TOUCH_IRQ_PIN) == LOW) return true;
  return touchPressureZ() > 350;
}

// Calibrated screen coordinates (rotation 1).
bool readTouch(int &sx, int &sy) {
  if (!S.calValid) return false;
  if (!touchPressed()) return false;
  uint16_t rx, ry;
  if (!touchRawMedian(rx, ry)) return false;
  const float* c = S.cal;
  sx = constrain((int)lroundf(c[0] * rx + c[1] * ry + c[2]), 0, tft.width() - 1);
  sy = constrain((int)lroundf(c[3] * rx + c[4] * ry + c[5]), 0, tft.height() - 1);
  return true;
}

bool solveAxis(const float r[3][2], const float s[3], float out[3]) {
  float det = r[0][0] * (r[1][1] - r[2][1]) - r[0][1] * (r[1][0] - r[2][0])
            + (r[1][0] * r[2][1] - r[2][0] * r[1][1]);
  if (fabsf(det) < 1.0f) return false;
  out[0] = (s[0] * (r[1][1] - r[2][1]) - r[0][1] * (s[1] - s[2]) + (s[1] * r[2][1] - s[2] * r[1][1])) / det;
  out[1] = (r[0][0] * (s[1] - s[2]) - s[0] * (r[1][0] - r[2][0]) + (s[2] * r[1][0] - s[1] * r[2][0])) / det;
  out[2] = (r[0][0] * (r[1][1] * s[2] - r[2][1] * s[1]) - r[0][1] * (r[1][0] * s[2] - r[2][0] * s[1])
            + s[0] * (r[1][0] * r[2][1] - r[2][0] * r[1][1])) / det;
  return true;
}

void runCalibration() {
  const int W = tft.width(), H = tft.height(), M = 24;
  const int cornerX[4] = {M, W - M, M, W - M};
  const int cornerY[4] = {M, M, H - M, H - M};
  float rawPts[4][2];

  for (int c = 0; c < 4; c++) {
    tft.fillScreen(colBg());
    tft.setTextColor(TFT_WHITE, colBg());
    tft.setFreeFont(&FreeSansBold12pt7b);
    tft.setCursor((W - tft.textWidth("Touch calibration")) / 2, H / 2 - 24);
    tft.print("Touch calibration");
    tft.setFreeFont(&FreeSans9pt7b);
    tft.setCursor((W - tft.textWidth("Tap the + marker,")) / 2, H / 2 + 2);
    tft.print("Tap the + marker,");
    { String line = "corner " + String(c + 1) + " of 4";
      tft.setCursor((W - tft.textWidth(line)) / 2, H / 2 + 22);
      tft.print(line); }
    int cx = cornerX[c], cy = cornerY[c];
    uint16_t mark = C565(255, 0, 255);
    tft.drawCircle(cx, cy, 10, mark);
    tft.drawLine(cx - 14, cy, cx + 14, cy, mark);
    tft.drawLine(cx, cy - 14, cx, cy + 14, mark);
    while (!touchPressed()) delay(10);
    uint32_t sumX = 0, sumY = 0; int n = 0;
    unsigned long t0 = millis();
    while (touchPressed() && millis() - t0 < 3000) {
      uint16_t x, y;
      if (touchRawSample(x, y)) { sumX += x; sumY += y; n++; }
      delay(5);
    }
    if (n == 0) { c--; delay(400); continue; }
    rawPts[c][0] = (float)sumX / n;
    rawPts[c][1] = (float)sumY / n;
    tft.fillCircle(cx, cy, 6, C565(0, 200, 0));
    while (touchPressed()) delay(10);
    delay(200);
  }

  float scr[4][2] = {{(float)cornerX[0], (float)cornerY[0]}, {(float)cornerX[1], (float)cornerY[1]},
                     {(float)cornerX[2], (float)cornerY[2]}, {(float)cornerX[3], (float)cornerY[3]}};
  const int triA[3] = {0, 1, 2};
  const int triB[3] = {1, 3, 2};
  float coef[6] = {0, 0, 0, 0, 0, 0};
  bool ok = true;
  for (int half = 0; half < 2 && ok; half++) {
    const int* tri = half ? triB : triA;
    float r[3][2], sxArr[3], syArr[3], ax[3], ay[3];
    for (int i = 0; i < 3; i++) {
      r[i][0] = rawPts[tri[i]][0]; r[i][1] = rawPts[tri[i]][1];
      sxArr[i] = scr[tri[i]][0];   syArr[i] = scr[tri[i]][1];
    }
    ok = solveAxis(r, sxArr, ax) && solveAxis(r, syArr, ay);
    if (ok) for (int i = 0; i < 3; i++) { coef[i] += ax[i] / 2; coef[3 + i] += ay[i] / 2; }
  }

  tft.fillScreen(colBg());
  tft.setTextColor(TFT_WHITE, colBg());
  tft.setFreeFont(&FreeSansBold12pt7b);
  if (ok) {
    memcpy(S.cal, coef, sizeof(coef));
    S.calValid = true;
    saveSettings();
    tft.setCursor((W - tft.textWidth("Calibration saved.")) / 2, H / 2);
    tft.print("Calibration saved.");
  } else {
    tft.setCursor((W - tft.textWidth("Calibration failed.")) / 2, H / 2);
    tft.print("Calibration failed.");
    tft.setFreeFont(&FreeSans9pt7b);
    tft.setCursor((W - tft.textWidth("Power off and on to try again.")) / 2, H / 2 + 28);
    tft.print("Power off and on to try again.");
  }
  delay(1000);
}

// ---------------------------------------------------------------------------
//  Deck -- SD editable deck wins over the built-in one
// ---------------------------------------------------------------------------
void loadDeck() {
  deckCount = 0;
  usingSD = false;
  if (SD.begin(5)) {
    File f = SD.open("/CYD-Laugh-Out/cards.txt", FILE_READ);
    if (f) {
      while (f.available() && deckCount < MAX_DECK) {
        String line = f.readStringUntil('\n');
        line.trim();
        if (line.length() > 0 && line.charAt(0) != '#')
          sdDeck[deckCount++] = line;
      }
      f.close();
    }
  }
  if (deckCount > 0) {
    usingSD = true;
  } else {
    deckCount = BUILTIN_CARD_COUNT;
  }
  for (int i = 0; i < deckCount; i++) deckOrder[i] = i;
}

// Fisher-Yates shuffle of the deck order: no repeats until the deck is
// exhausted, because a game walks deckOrder from start to finish.
void shuffleDeck() {
  for (int i = deckCount - 1; i > 0; i--) {
    int j = (int)(esp_random() % (uint32_t)(i + 1));
    int t = deckOrder[i]; deckOrder[i] = deckOrder[j]; deckOrder[j] = t;
  }
}

String currentCardText() {
  int idx = deckOrder[cardIdx];
  if (usingSD) return sdDeck[idx];
  return String(CARDS[idx]);
}

// ---------------------------------------------------------------------------
//  Drawing helpers
// ---------------------------------------------------------------------------
void drawCentered(const char* s, int cx, int baselineY) {
  int w = tft.textWidth(s);
  tft.setCursor(cx - w / 2, baselineY);
  tft.print(s);
}
void drawCenteredStr(const String& s, int cx, int baselineY) {
  int w = tft.textWidth(s);
  tft.setCursor(cx - w / 2, baselineY);
  tft.print(s);
}

// Word-wrap `text` into lines[] at the currently-set font.
// Returns the line count (capped at maxLines).
int wrapText(const String& text, int maxW, String* lines, int maxLines) {
  int count = 0;
  String cur = "";
  int start = 0;
  while (start <= (int)text.length() && count < maxLines) {
    int sp = text.indexOf(' ', start);
    String word = (sp < 0) ? text.substring(start) : text.substring(start, sp);
    if (word.length() > 0) {
      String trial = (cur.length() == 0) ? word : cur + " " + word;
      if (tft.textWidth(trial) <= maxW || cur.length() == 0) {
        cur = trial;
      } else {
        lines[count++] = cur;
        cur = word;
        if (count >= maxLines) return count;
      }
    }
    if (sp < 0) break;
    start = sp + 1;
  }
  if (cur.length() > 0 && count < maxLines) lines[count++] = cur;
  return count;
}

// ---------------------------------------------------------------------------
//  GAME screen pieces
// ---------------------------------------------------------------------------
void drawHeader() {
  tft.fillRect(0, 0, SCR_W, HEADER_H, colHeader());
  tft.setTextColor(TFT_WHITE, colHeader());
  tft.setFreeFont(&FreeSansBold9pt7b);
  tft.setCursor(8, 21);
  tft.print("CYD-Laugh-Out");
  // "Card X of N" pill, right side
  String pill = "Card " + String(cardIdx + 1) + " of " + String(deckCount);
  tft.setFreeFont(&FreeSansBold9pt7b);
  int pw = tft.textWidth(pill) + 16;
  int px = SCR_W - 6 - pw;
  tft.fillRoundRect(px, 6, pw, 20, 10, TFT_WHITE);
  tft.setTextColor(colBg(), TFT_WHITE);
  tft.setCursor(px + 8, 21);
  tft.print(pill);
}

// Hold-progress line at the bottom of the card panel. Only this thin
// strip is ever redrawn while a hold is in progress.
void drawHoldBar(float frac) {
  int bx = CARD_X + 10, bw = CARD_W - 20;
  int by = CARD_Y + CARD_H - 13;
  uint16_t panel = cardHidden ? colHiddenBg() : colCardBg();
  tft.fillRect(bx, by, bw, 6, panel);
  tft.drawRect(bx, by, bw, 6, cardHidden ? colHiddenEdge() : colCardEdge());
  int fw = (int)((bw - 2) * frac);
  if (fw > 0) tft.fillRect(bx + 1, by + 1, fw, 4, colAmber());
}

void drawCardPanel() {
  if (cardHidden) {
    tft.fillRoundRect(CARD_X, CARD_Y, CARD_W, CARD_H, 10, colHiddenBg());
    tft.drawRoundRect(CARD_X, CARD_Y, CARD_W, CARD_H, 10, colHiddenEdge());
    tft.setTextColor(TFT_WHITE, colHiddenBg());
    tft.setFreeFont(&FreeSansBold12pt7b);
    drawCentered("CARD HIDDEN", CARD_X + CARD_W / 2, CARD_Y + 78);
    tft.setTextColor(colMuted(), colHiddenBg());
    tft.setFreeFont(&FreeSans9pt7b);
    drawCentered("Only the Joker", CARD_X + CARD_W / 2, CARD_Y + 106);
    drawCentered("should look!", CARD_X + CARD_W / 2, CARD_Y + 124);
    tft.setFreeFont(&FreeSans9pt7b);
    drawCentered("Tap card to peek", CARD_X + CARD_W / 2, CARD_Y + 152);
  } else {
    tft.fillRoundRect(CARD_X, CARD_Y, CARD_W, CARD_H, 10, colCardBg());
    tft.drawRoundRect(CARD_X, CARD_Y, CARD_W, CARD_H, 10, colCardEdge());
    // Prompt text, word-wrapped and centred, auto-shrinking font:
    // Bold12 -> Bold9 -> plain 9 until it fits the text area.
    String text = currentCardText();
    const int areaW = CARD_W - 20;
    const int areaTop = CARD_Y + 12;
    const int areaH = CARD_H - 58;         // leaves room for hint + bar
    String lines[9];
    int count = 0, lineH = 20;
    tft.setFreeFont(&FreeSansBold12pt7b);
    count = wrapText(text, areaW, lines, 9);
    lineH = 21;
    if (count * lineH > areaH) {
      tft.setFreeFont(&FreeSansBold9pt7b);
      count = wrapText(text, areaW, lines, 9);
      lineH = 17;
      if (count * lineH > areaH) {
        tft.setFreeFont(&FreeSans9pt7b);
        count = wrapText(text, areaW, lines, 9);
        lineH = 16;
      }
    }
    tft.setTextColor(colCardText(), colCardBg());
    int y = areaTop + (areaH - count * lineH) / 2 + lineH - 5;
    for (int i = 0; i < count; i++) {
      drawCenteredStr(lines[i], CARD_X + CARD_W / 2, y);
      y += lineH;
    }
    tft.setTextColor(C565(110, 100, 60), colCardBg());
    tft.setFreeFont(&FreeSans9pt7b);
    drawCentered("Tap = hide  Hold = next", CARD_X + CARD_W / 2, CARD_Y + CARD_H - 20);
  }
  drawHoldBar(0);
}

String timerText() {
  String s = String(timerRemaining / 60) + ":";
  if (timerRemaining % 60 < 10) s += "0";
  s += String(timerRemaining % 60);
  return s;
}

bool chipsVisible() { return !timerRunning && timerRemaining == (int)S.preset; }

// Preset chips inside the timer panel (game screen). idx 0/1/2 = 30/45/60.
void gameChipRect(int idx, int& x, int& y, int& w, int& h) {
  w = 28; h = 24;
  x = TIMER_X + 5 + idx * (w + 4);
  y = TIMER_Y + TIMER_H - 34;
}
const int PRESETS[3] = {30, 45, 60};

void drawTimerPanel() {
  tft.fillRoundRect(TIMER_X, TIMER_Y, TIMER_W, TIMER_H, 10, colTimerBg());
  tft.setTextColor(colMuted(), colTimerBg());
  tft.setTextFont(1);
  tft.setTextSize(1);
  drawCentered("TIMER", TIMER_X + TIMER_W / 2, TIMER_Y + 14);
  // Big digital number -- the ONLY thing that changes while counting
  // down. No flashes, pulses, beeps or colour changes during countdown.
  tft.setTextColor(TFT_WHITE, colTimerBg());
  tft.setFreeFont(&FreeSansBold18pt7b);
  drawCenteredStr(timerText(), TIMER_X + TIMER_W / 2, TIMER_Y + 62);
  tft.setTextColor(colMuted(), colTimerBg());
  tft.setTextFont(1);
  tft.setTextSize(1);
  drawCentered(timerRunning ? "Tap: pause" : "Tap: start",
               TIMER_X + TIMER_W / 2, TIMER_Y + 84);
  drawCentered("Hold: reset", TIMER_X + TIMER_W / 2, TIMER_Y + 96);
  if (chipsVisible()) {
    for (int i = 0; i < 3; i++) {
      int x, y, w, h;
      gameChipRect(i, x, y, w, h);
      bool sel = PRESETS[i] == (int)S.preset;
      if (sel) {
        tft.fillRoundRect(x, y, w, h, 6, TFT_WHITE);
        tft.setTextColor(colBg(), TFT_WHITE);
      } else {
        tft.fillRoundRect(x, y, w, h, 6, C565(57, 65, 94));
        tft.setTextColor(colMuted(), C565(57, 65, 94));
      }
      tft.setFreeFont(&FreeSansBold9pt7b);
      drawCenteredStr(String(PRESETS[i]), x + w / 2, y + 17);
    }
  }
}

// Redraw only the number while the timer ticks.
void drawTimerNumber() {
  tft.fillRect(TIMER_X + 4, TIMER_Y + 30, TIMER_W - 8, 40, colTimerBg());
  tft.setTextColor(TFT_WHITE, colTimerBg());
  tft.setFreeFont(&FreeSansBold18pt7b);
  drawCenteredStr(timerText(), TIMER_X + TIMER_W / 2, TIMER_Y + 62);
}

void drawGame() {
  tft.fillScreen(colBg());
  drawHeader();
  drawCardPanel();
  drawTimerPanel();
}

// ---------------------------------------------------------------------------
//  START screen
// ---------------------------------------------------------------------------
void startChipRect(int idx, int& x, int& y, int& w, int& h) {
  w = 52; h = 30;
  x = SCR_W / 2 - (3 * w + 2 * 8) / 2 + idx * (w + 8);
  y = 118;
}
void shuffleBtnRect(int& x, int& y, int& w, int& h) {
  x = 25; y = 162; w = 270; h = 48;  // wide enough for the 12pt label
}

void drawStart() {
  tft.fillScreen(colBg());
  tft.setTextColor(TFT_WHITE, colBg());
  tft.setFreeFont(&FreeSansBold18pt7b);
  drawCentered("CYD-Laugh-Out", SCR_W / 2, 64);
  tft.setTextColor(colMuted(), colBg());
  tft.setFreeFont(&FreeSans9pt7b);
  String info = String(deckCount) + " cards - " +
                (usingSD ? "SD cards" : "Built-in cards");
  drawCenteredStr(info, SCR_W / 2, 104);
  tft.setFreeFont(&FreeSans9pt7b);
  drawCentered("v" APP_VERSION, SCR_W / 2, 86);
  for (int i = 0; i < 3; i++) {
    int x, y, w, h;
    startChipRect(i, x, y, w, h);
    bool sel = PRESETS[i] == (int)S.preset;
    if (sel) {
      tft.fillRoundRect(x, y, w, h, 7, TFT_WHITE);
      tft.setTextColor(colBg(), TFT_WHITE);
    } else {
      tft.fillRoundRect(x, y, w, h, 7, C565(57, 65, 94));
      tft.setTextColor(colMuted(), C565(57, 65, 94));
    }
    tft.setFreeFont(&FreeSansBold12pt7b);
    drawCenteredStr(String(PRESETS[i]), x + w / 2, y + 21);
  }
  int x, y, w, h;
  shuffleBtnRect(x, y, w, h);
  tft.fillRoundRect(x, y, w, h, 10, colAccent());
  tft.setTextColor(C565(6, 43, 22), colAccent());
  tft.setFreeFont(&FreeSansBold9pt7b);
  drawCentered("SHUFFLE & START", SCR_W / 2, y + 29);
  tft.setTextColor(colMuted(), colBg());
  tft.setTextFont(1);
  tft.setTextSize(1);
  drawCentered("Joker peeks & acts it out. Laugh = you're out!",
               SCR_W / 2, 230);
}

// ---------------------------------------------------------------------------
//  END screen
// ---------------------------------------------------------------------------
void againBtnRect(int& x, int& y, int& w, int& h) {
  x = 25; y = 140; w = 270; h = 48;  // same width as the start button
}

void drawEnd() {
  tft.fillScreen(colBg());
  tft.setTextColor(TFT_WHITE, colBg());
  tft.setFreeFont(&FreeSansBold18pt7b);
  drawCentered("Deck finished!", SCR_W / 2, 92);
  tft.setTextColor(colMuted(), colBg());
  tft.setFreeFont(&FreeSans9pt7b);
  String info = "All " + String(deckCount) + " cards played";
  drawCenteredStr(info, SCR_W / 2, 120);
  int x, y, w, h;
  againBtnRect(x, y, w, h);
  tft.fillRoundRect(x, y, w, h, 10, colAccent());
  tft.setTextColor(C565(6, 43, 22), colAccent());
  tft.setFreeFont(&FreeSansBold9pt7b);
  drawCentered("SHUFFLE AGAIN", SCR_W / 2, y + 29);
}

// ---------------------------------------------------------------------------
//  Game actions
// ---------------------------------------------------------------------------
void resetTimer() {
  timerRunning = false;
  timerRemaining = S.preset;
}

void startGame() {
  shuffleDeck();
  cardIdx = 0;
  cardHidden = true;
  resetTimer();
  screen = SCR_GAME;
  drawGame();
}

void nextCard() {
  if (cardIdx >= deckCount - 1) {
    resetTimer();
    screen = SCR_END;
    drawEnd();
    return;
  }
  cardIdx++;
  cardHidden = true;
  resetTimer();
  drawGame();
}

void setPreset(int secs) {
  S.preset = (uint8_t)secs;
  saveSettings();
  resetTimer();
}

// ---------------------------------------------------------------------------
//  TIME UP flash -- 10 seconds of LOW dark red / black at about 1 pulse
//  per second (500ms on, 500ms off), back LED red in sync, one short
//  speaker beep at each pulse start. Tap anywhere stops it early.
// ---------------------------------------------------------------------------
void startFlash() {
  flashing = true;
  flashStart = millis();
  flashPhase = true;
  flashTouchWas = touchPressed();
  tft.fillScreen(colFlashRed());
  ledRed(true);
  speakerBeep();
}

void endFlash() {
  flashing = false;
  ledRed(false);
  resetTimer();
  drawGame();          // card stays exactly as it was
}

void serviceFlash() {
  unsigned long now = millis();
  if (now - flashStart >= 10000) { endFlash(); return; }
  bool phase = ((now - flashStart) / 500) % 2 == 0;
  if (phase != flashPhase) {
    flashPhase = phase;
    tft.fillScreen(phase ? colFlashRed() : TFT_BLACK);
    ledRed(phase);
    if (phase) speakerBeep();
  }
  bool down = touchPressed();
  if (down && !flashTouchWas) { endFlash(); return; }
  flashTouchWas = down;
}

// ---------------------------------------------------------------------------
//  Touch zones. Zone codes:
//    START screen: 10 = shuffle button, 11..13 = preset chips
//    GAME screen:   1 = card panel, 2 = timer panel, 20..22 = timer chips
//    END screen:   30 = shuffle again button
// ---------------------------------------------------------------------------
bool inRect(int x, int y, int rx, int ry, int rw, int rh) {
  return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

int zoneAt(int x, int y) {
  if (screen == SCR_START) {
    int rx, ry, rw, rh;
    shuffleBtnRect(rx, ry, rw, rh);
    if (inRect(x, y, rx, ry, rw, rh)) return 10;
    for (int i = 0; i < 3; i++) {
      startChipRect(i, rx, ry, rw, rh);
      if (inRect(x, y, rx, ry, rw, rh)) return 11 + i;
    }
    return 0;
  }
  if (screen == SCR_END) {
    int rx, ry, rw, rh;
    againBtnRect(rx, ry, rw, rh);
    if (inRect(x, y, rx, ry, rw, rh)) return 30;
    return 0;
  }
  // GAME
  if (chipsVisible()) {
    for (int i = 0; i < 3; i++) {
      int rx, ry, rw, rh;
      gameChipRect(i, rx, ry, rw, rh);
      if (inRect(x, y, rx, ry, rw, rh)) return 20 + i;
    }
  }
  if (inRect(x, y, CARD_X, CARD_Y, CARD_W, CARD_H)) return 1;
  if (inRect(x, y, TIMER_X, TIMER_Y, TIMER_W, TIMER_H)) return 2;
  return 0;
}

void tapAction(int zone) {
  if (screen == SCR_START) {
    if (zone == 10) { startGame(); return; }
    if (zone >= 11 && zone <= 13) { setPreset(PRESETS[zone - 11]); drawStart(); return; }
    return;
  }
  if (screen == SCR_END) {
    if (zone == 30) startGame();
    return;
  }
  // GAME
  if (zone == 1) {
    cardHidden = !cardHidden;
    drawCardPanel();
  } else if (zone == 2) {
    if (timerRemaining > 0) {
      timerRunning = !timerRunning;
      if (timerRunning) timerLastTick = millis();
      drawTimerPanel();
    }
  } else if (zone >= 20 && zone <= 22) {
    setPreset(PRESETS[zone - 20]);
    drawTimerPanel();
  }
}

// Live-polling press state machine, called every loop().
void serviceTouch() {
  if (!pActive) {
    int x, y;
    if (readTouch(x, y)) {
      pActive = true;
      pConsumed = false;
      pStart = millis();
      pZone = zoneAt(x, y);
      pLastPct = -1;
    }
    return;
  }
  bool down = touchPressed();
  unsigned long held = millis() - pStart;
  if (down && !pConsumed && screen == SCR_GAME && pZone == 1) {
    // HOLD card 2s = next card, with the progress line filling
    if (held >= 2000) {
      pConsumed = true;
      nextCard();
      return;
    }
    int pct = (int)(held * 100 / 2000);
    if (pct != pLastPct) {
      pLastPct = pct;
      drawHoldBar(held / 2000.0f);
    }
  }
  if (down && !pConsumed && screen == SCR_GAME && pZone == 2) {
    // Long-press timer 1s = reset; fires while still held, press consumed
    if (held >= 1000) {
      pConsumed = true;
      resetTimer();
      drawTimerPanel();
      return;
    }
  }
  if (!down) {
    int zone = pZone;
    bool consumed = pConsumed;
    pActive = false;
    pZone = 0;
    if (!consumed) {
      if (screen == SCR_GAME && zone == 1) drawHoldBar(0);  // cancel the fill
      tapAction(zone);
    }
  }
}

// Timer tick: the number changes once per second, nothing else happens
// while counting down.
void serviceTimer() {
  if (!timerRunning || screen != SCR_GAME) return;
  unsigned long now = millis();
  if (now - timerLastTick >= 1000) {
    timerLastTick += 1000;
    if (timerRemaining > 0) timerRemaining--;
    drawTimerNumber();
    if (timerRemaining <= 0) {
      timerRunning = false;
      startFlash();
    }
  }
}

// ---------------------------------------------------------------------------
void setup() {
  // ---- CYD-Launcher return snippet — paste block, keep it FIRST in setup()
  // What this does: this app was launched from CYD-Launcher, which copied
  // it into one of the ESP32's two OTA slots and booted it. The OTHER slot
  // still holds the Launcher. These lines point the NEXT boot back at that
  // other slot, so a power cycle or reset returns to the Launcher — while
  // THIS boot keeps running this app normally.
  // The 0xE9 check is the first byte of every real app image: if the other
  // slot is empty (app flashed standalone by USB), the snippet does
  // nothing and is safe to leave in. Do NOT use this app's own OTA update
  // while running under the Launcher — it would overwrite the Launcher.
  const esp_partition_t *run  = esp_ota_get_running_partition();
  const esp_partition_t *prev = esp_ota_get_next_update_partition(run);
  if (prev) {
    uint8_t magic = 0;
    esp_partition_read(prev, 0, &magic, 1);
    if (magic == 0xE9) esp_ota_set_boot_partition(prev);
  }
  // ---- end CYD-Launcher return snippet -----------------------------------

  loadSettings();
  timerRemaining = S.preset;

  tft.init();
  tft.setRotation(1);
  // The 2.8R panel shows a photo negative until this is called:
  // hardcoded false for his panel.
  tft.invertDisplay(false);
  initBacklight();
  initLed();

  pinMode(TOUCH_CS_PIN, OUTPUT);
  digitalWrite(TOUCH_CS_PIN, HIGH);
  pinMode(TOUCH_CLK_PIN, OUTPUT);
  digitalWrite(TOUCH_CLK_PIN, LOW);
  pinMode(TOUCH_MOSI_PIN, OUTPUT);
  pinMode(TOUCH_MISO_PIN, INPUT);
  pinMode(TOUCH_IRQ_PIN, INPUT);

  speakerInit();
  loadDeck();

  if (!S.calValid) runCalibration();
  drawStart();
}

void loop() {
  if (flashing) {
    serviceFlash();
    delay(10);
    return;
  }
  serviceTimer();
  if (!flashing) serviceTouch();   // serviceTimer may have started a flash
  delay(5);
}
