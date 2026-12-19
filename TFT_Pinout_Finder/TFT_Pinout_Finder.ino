/*
 * TFT Pinout Finder for ESP32 (classic ESP32, bit-banged)
 * =======================================================
 * Finds the full pinout of an unknown feature-phone SPI LCD (14/15/16 pins).
 *
 *   Stage 1 (panel UNPOWERED)
 *     diode map   -> GND, IOVCC, VCI and the signal pads
 *     LED finder  -> LED+ and LED- (you confirm the glow)
 *   Stage 2 (panel POWERED)
 *     SPI scan    -> CS, SCK, SDA, RST, DC (3-wire or 4-wire), chip ID,
 *                    then red, green and blue bars (labelled R, G, B) on a
 *                    black screen as proof
 *
 * Diode-map method:
 * hold one pad LOW, read every other pad through a weak pull-up. ESD diodes
 * inside the driver chip make GND and IOVCC show up clearly. No ADC needed.
 *
 * ------------------------------------------------------------------------
 * WIRING FOR STAGE 1  (nothing else connected to the panel, NO 3.3V to it)
 *
 *   ESP32 GPIO --[ 330 ohm ]-- FPC pad      (one resistor per pad)
 *   The 330 ohm resistors are recommended, not required: the scan works
 *   without them. They only limit the current if a pad turns out to be
 *   something unexpected. Use them on a new panel or when stage 1 looks unsure.
 *   ESP32 GND  ---------------- (not connected to the panel in stage 1)
 *
 *   Fixed mapping, the same for every panel. It follows the pin order of a
 *   30-pin ESP32-WROOM DevKit (USB port at the bottom), top to bottom on each
 *   side, so the wires run in sequence. Wire only as many pads as the panel
 *   has (14-pin: FPC1-14, 15-pin: FPC1-15, 16-pin: FPC1-16).
 *
 *     RIGHT side, top to bottom          LEFT side, top to bottom
 *       FPC1 -> GPIO23  (D23)              FPC10 -> GPIO32  (D32)
 *       FPC2 -> GPIO22  (D22)              FPC11 -> GPIO33  (D33)
 *       (skip TX0, RX0)                    FPC12 -> GPIO25  (D25)
 *       FPC3 -> GPIO21  (D21)              FPC13 -> GPIO26  (D26)
 *       FPC4 -> GPIO19  (D19)              FPC14 -> GPIO27  (D27)
 *       FPC5 -> GPIO18  (D18)              FPC15 -> GPIO14  (D14)
 *       FPC6 -> GPIO5   (D5)               (skip D12)
 *       FPC7 -> GPIO17  (TX2)              FPC16 -> GPIO13  (D13)
 *       FPC8 -> GPIO16  (RX2)
 *       FPC9 -> GPIO4   (D4)
 *   The pin count is asked over Serial (command 'n') and saved in flash.
 *
 *   Do NOT use GPIO 0, 2, 12, 15 (boot straps), 6-11 (flash), 34-39 (input only).
 *   On ESP32-WROVER boards GPIO 16/17 are used by PSRAM: pick other pins.
 *
 * WIRING FOR STAGE 2  (Stage 1 prints exactly what to move)
 *   GND pads   -> ESP32 GND directly (remove their GPIO wire)
 *   IOVCC/VCI  -> ESP32 3V3 directly (remove their GPIO wire)
 *   LED+       -> 3V3 through 10-22 ohm (required: limits the backlight current)
 *   LED- pads  -> GND
 *   Signal pads stay on their GPIO (+ 330 ohm, recommended).
 *   Never use 5V.
 *
 * ------------------------------------------------------------------------
 * USE
 *   Serial Monitor at 115200, line ending "Newline". Type a command:
 *     n  Set the display pin count (4-16, e.g. 14, 15 or 16)
 *     d  Stage 1: diode map + LED finder    (panel unpowered)
 *     s  Stage 2: SPI scan                   (panel powered, rewired)
 *     p  Print saved results
 *     x  Clear saved results
 *   Stage 1 results are saved in flash, so you can unplug, rewire, and run 's'.
 *   'n' and 'x' erase the saved stage 1 results without asking.
 *
 *   During the LED finder, look at the screen in a dim room. When the backlight
 *   glows (it will be faint), press the BOOT button or type y + Enter.
 *
 * LIMITS
 *   - Classification is a strong hint, not proof. Confirm VCC with the small
 *     capacitor on the FPC and GND with continuity to the metal frame.
 *   - Stage 2 needs a bidirectional SDA (true for most feature-phone panels).
 *   - Stage 2 results are printed only, not saved: write the pinout down.
 */

#include <Arduino.h>
#include <Preferences.h>

// ============================================================================
//  USER CONFIG
// ============================================================================

// ESP32 GPIO for FPC pad 1..16. Only the first <pin count> entries are used.
// Use -1 for a pad you did not wire.
const int PAD_GPIO[16] = {
  23, 22, 21, 19, 18, 5, 17, 16, 4,     // FPC1..9  : right side of the board, top to bottom
  32, 33, 25, 26, 27, 14, 13            // FPC10..16: left side of the board, top to bottom
};
const int DEFAULT_PIN_COUNT = 14;   // used until you set one with 'n'

// Optional: skip stage 1 and give the unknown signal pads yourself
// (FPC numbers, 1-based), e.g. {1, 3, 4, 5, 6, 7, 8}.  {0} = not used.
const int MANUAL_SIGNAL_PADS[] = {0};

const int  BOOT_BTN   = 0;      // used to confirm the backlight glow
const int  CONFIRM_MS = 1500;   // time per LED test
const int  HALF_US    = 2;      // half SPI clock period in us (~125 kHz)
const bool DRAW_TEST  = true;   // draw the R, G, B test bars on the best SPI hit

// ============================================================================
//  TYPES AND SHARED STATE
// ============================================================================

const int MAX_PADS = 16;        // largest FPC supported
const int MAX_CANDS = 10;       // most signal pads stage 2 will scan

int padCount = DEFAULT_PIN_COUNT;   // display pin count, set at runtime

// What stage 1 decided each pad is. Saved to flash as one byte per pad, so do
// not reorder these.
enum PadRole : uint8_t {
  R_UNWIRED, R_UNKNOWN, R_GND, R_IOVCC, R_VCI, R_SIGNAL, R_ISOLATED, R_LEDP, R_LEDN, R_NC
};
const char* ROLE_TXT[] = {
  "not wired", "unknown", "GND", "IOVCC (power)", "VCI (power, likely)",
  "signal", "isolated", "LED+", "LED-", "NC"
};

uint8_t padRole[MAX_PADS];
bool    pullsLow[MAX_PADS][MAX_PADS];   // pullsLow[a][b]: pad b reads LOW while pad a is held LOW
int     parentOf[MAX_PADS];             // union-find: pads that pull each other LOW share a group
Preferences prefs;

// Stage 2 types. Declared here, before the first function, so the prototypes
// the Arduino builder generates can see them.
enum Role { SCK_R, SDA_R, CS_R, RST_R, DC_R, ROLE_COUNT };

struct Hit {
  bool     fourWire;
  int      pins[ROLE_COUNT];    // index into the candidate list, per role
  uint32_t id;
  uint8_t  pm0, pm1;            // power mode before / after Sleep Out
  bool     cmdOk, dataOk;
};

// ============================================================================
//  PAD HELPERS
// ============================================================================

inline bool wired(int p) { return PAD_GPIO[p] >= 0; }

void padsFloat() {
  for (int p = 0; p < padCount; p++) {
    if (wired(p)) pinMode(PAD_GPIO[p], INPUT);
  }
}

void padsPullup() {
  for (int p = 0; p < padCount; p++) {
    if (wired(p)) pinMode(PAD_GPIO[p], INPUT_PULLUP);
  }
}

// ============================================================================
//  PIN COUNT (asked over Serial, kept in flash)
// ============================================================================

int askPinCount() {
  delay(50);
  while (Serial.available()) Serial.read();
  Serial.println("\nHow many pins does the display have? Type 14, 15 or 16 and press Enter:");

  while (true) {
    while (!Serial.available()) delay(10);
    int v = Serial.parseInt();
    while (Serial.available()) Serial.read();

    if (v >= 4 && v <= 16) {
      Serial.printf("Pin count = %d. Wire FPC1..FPC%d (last one -> GPIO%d).\n", v, v, PAD_GPIO[v - 1]);
      return v;
    }
    Serial.println("Please type a number from 4 to 16:");
  }
}

void savePinCount() {
  prefs.begin("lcdpf", false);
  prefs.putUChar("count", padCount);
  prefs.end();
}

bool loadPinCount() {
  prefs.begin("lcdpf", true);
  int v = prefs.getUChar("count", 0);
  prefs.end();

  if (v < 4 || v > 16) return false;
  padCount = v;
  return true;
}

// ============================================================================
//  STAGE 1 RESULTS (kept in flash)
// ============================================================================

void saveRoles() {
  prefs.begin("lcdpf", false);
  prefs.putUChar("np", padCount);
  prefs.putBytes("roles", padRole, padCount);
  prefs.end();
}

// True only if results were saved for the current pin count.
bool loadRoles() {
  prefs.begin("lcdpf", true);
  bool ok = prefs.getUChar("np", 0) == padCount &&
            prefs.getBytes("roles", padRole, padCount) == (size_t)padCount;
  prefs.end();
  return ok;
}

void clearRoles() {
  prefs.begin("lcdpf", false);
  prefs.remove("np");
  prefs.remove("roles");
  prefs.end();

  for (int p = 0; p < padCount; p++) {
    padRole[p] = wired(p) ? R_UNKNOWN : R_UNWIRED;
  }
}

void printRoles() {
  Serial.println("\n FPC | GPIO | role");
  Serial.println("-----+------+---------------------");
  for (int p = 0; p < padCount; p++) {
    Serial.printf(" %3d | %4d | %s\n", p + 1, PAD_GPIO[p], ROLE_TXT[padRole[p]]);
  }
}

// ============================================================================
//  STAGE 1: DIODE MAP
// ============================================================================

// Union-find root with path halving.
int findRoot(int x) {
  while (parentOf[x] != x) {
    parentOf[x] = parentOf[parentOf[x]];
    x = parentOf[x];
  }
  return x;
}

// True if the two pads are in the same group (they pull each other LOW).
inline bool same(int a, int b) { return findRoot(a) == findRoot(b); }

// Fills pullsLow[][]: hold each pad LOW in turn and record which other pads
// follow it LOW through the chip's protection diodes.
void diodeMap() {
  for (int a = 0; a < padCount; a++) {
    for (int b = 0; b < padCount; b++) pullsLow[a][b] = true;
  }

  // AND of 3 passes = stable readings only. Pass 1 runs in reverse order so a
  // slow-recovering pad (e.g. VCC with a decoupling cap) cannot fake the same
  // "pulled LOW" reading in every pass.
  for (int rep = 0; rep < 3; rep++) {
    for (int i = 0; i < padCount; i++) {
      int a = (rep == 1) ? padCount - 1 - i : i;
      if (!wired(a)) continue;

      padsPullup();

      // Let every pad (and any FPC capacitor) charge back HIGH before the next test.
      unsigned long t0 = millis();
      for (;;) {
        bool allHigh = true;
        for (int p = 0; p < padCount; p++) {
          if (wired(p) && digitalRead(PAD_GPIO[p]) == LOW) { allHigh = false; break; }
        }
        if (allHigh || millis() - t0 > 1500) break;
        delay(2);
      }
      delay(20);

      pinMode(PAD_GPIO[a], OUTPUT);
      digitalWrite(PAD_GPIO[a], LOW);
      delay(20);

      for (int b = 0; b < padCount; b++) {
        if (b == a || !wired(b)) continue;
        bool isLow = digitalRead(PAD_GPIO[b]) == LOW;
        pullsLow[a][b] = pullsLow[a][b] && isLow;
      }
    }
  }
  padsFloat();

  Serial.println("\nDiode map (pad held LOW -> pads pulled LOW):");
  for (int a = 0; a < padCount; a++) {
    if (!wired(a)) continue;
    Serial.printf("  FPC%-2d ->", a + 1);
    bool any = false;
    for (int b = 0; b < padCount; b++) {
      if (b != a && wired(b) && pullsLow[a][b]) { Serial.printf(" %d", b + 1); any = true; }
    }
    Serial.println(any ? "" : " (none)");
  }
}

// Turns the diode map into a role per pad.
void classify() {
  // Group pads that pull each other LOW (they are connected inside the panel).
  for (int p = 0; p < padCount; p++) parentOf[p] = p;
  for (int a = 0; a < padCount; a++) {
    for (int b = a + 1; b < padCount; b++) {
      if (wired(a) && wired(b) && pullsLow[a][b] && pullsLow[b][a]) parentOf[findRoot(a)] = findRoot(b);
    }
  }

  // GND: the group pulled LOW by the most other pads (every ESD diode returns to GND)
  int gnd = -1, gndScore = 1;
  for (int r = 0; r < padCount; r++) {
    if (!wired(r) || findRoot(r) != r) continue;
    int score = 0;
    for (int a = 0; a < padCount; a++) {
      if (!wired(a) || same(a, r)) continue;
      for (int b = 0; b < padCount; b++) {
        if (wired(b) && same(b, r) && pullsLow[a][b]) { score++; break; }
      }
    }
    if (score > gndScore) { gndScore = score; gnd = r; }
  }

  // IOVCC: the group that pulls the most other pads LOW (signal ESD diodes go to IOVCC)
  int vdd = -1, vddScore = 1;
  for (int r = 0; r < padCount; r++) {
    if (!wired(r) || findRoot(r) != r || (gnd >= 0 && same(r, gnd))) continue;
    int score = 0;
    for (int b = 0; b < padCount; b++) {
      if (!wired(b) || same(b, r) || (gnd >= 0 && same(b, gnd))) continue;
      for (int a = 0; a < padCount; a++) {
        if (wired(a) && same(a, r) && pullsLow[a][b]) { score++; break; }
      }
    }
    if (score > vddScore) { vddScore = score; vdd = r; }
  }

  // Everything else, judged by how it relates to GND and IOVCC.
  for (int p = 0; p < padCount; p++) {
    if (!wired(p))                    { padRole[p] = R_UNWIRED; continue; }
    if (gnd >= 0 && same(p, gnd))     { padRole[p] = R_GND;     continue; }
    if (vdd >= 0 && same(p, vdd))     { padRole[p] = R_IOVCC;   continue; }

    bool pullsGnd = false, pulledByVdd = false, link = false;
    for (int x = 0; x < padCount; x++) {
      if (!wired(x) || same(x, p)) continue;
      if (gnd >= 0 && same(x, gnd) && pullsLow[p][x]) pullsGnd = true;
      if (vdd >= 0 && same(x, vdd) && pullsLow[x][p]) pulledByVdd = true;
      if (pullsLow[p][x] || pullsLow[x][p]) link = true;
    }

    // Signal: its ESD diodes go to both rails, so it pulls GND LOW and IOVCC
    // pulls it LOW. VCI (second supply): tied to GND the same way, but IOVCC
    // does not pull it LOW.
    if (pullsGnd && pulledByVdd) padRole[p] = R_SIGNAL;
    else if (pullsGnd)           padRole[p] = R_VCI;
    else if (!link)              padRole[p] = R_ISOLATED;
    else                         padRole[p] = R_UNKNOWN;
  }
}

// ============================================================================
//  STAGE 1: LED FINDER
// ============================================================================

// Drives pad a HIGH and pad b LOW for CONFIRM_MS and returns true if the user
// confirms the backlight glows (BOOT button or 'y').
bool askBacklight(int a, int b) {
  padsFloat();
  pinMode(PAD_GPIO[b], OUTPUT); digitalWrite(PAD_GPIO[b], LOW);
  pinMode(PAD_GPIO[a], OUTPUT); digitalWrite(PAD_GPIO[a], HIGH);
  Serial.printf("  FPC%d=HIGH  FPC%d=LOW  -> glowing? BOOT or 'y'\n", a + 1, b + 1);

  while (Serial.available()) Serial.read();
  bool yes = false;
  unsigned long t0 = millis();
  while (millis() - t0 < (unsigned long)CONFIRM_MS) {
    if (digitalRead(BOOT_BTN) == LOW) { yes = true; break; }
    if (Serial.available()) {
      char c = Serial.read();
      if (c == 'y' || c == 'Y') { yes = true; break; }
    }
    delay(5);
  }

  digitalWrite(PAD_GPIO[a], LOW);
  padsFloat();

  if (yes) {
    Serial.println("    -> YES");
    while (digitalRead(BOOT_BTN) == LOW) delay(5);
    delay(300);
  }
  return yes;
}

// Tries the isolated pads in pairs to find LED+ and LED-.
void ledFinder() {
  int iso[MAX_PADS], k = 0;
  for (int p = 0; p < padCount; p++) {
    if (padRole[p] == R_ISOLATED) iso[k++] = p;
  }

  Serial.printf("\nLED finder: %d isolated pad(s) to test.\n", k);
  if (k < 2) {
    Serial.println("  Not enough isolated pads. Find the backlight with a multimeter (diode mode).");
    return;
  }
  Serial.println("  Dim the room and watch the screen. The glow will be faint.");
  delay(1500);

  // Pads the diode map shows as connected to each other (same group) are never
  // driven against each other: that would short two GPIOs and can light nothing.
  // They share one role instead.
  int anode = -1;
  for (int i = 0; i < k && anode < 0; i++) {
    for (int j = 0; j < k && anode < 0; j++) {
      if (i != j && !same(iso[i], iso[j]) && askBacklight(iso[i], iso[j])) {
        anode = iso[i];
        for (int m = 0; m < k; m++) {
          if (same(iso[m], iso[i]))      padRole[iso[m]] = R_LEDP;
          else if (same(iso[m], iso[j])) padRole[iso[m]] = R_LEDN;
        }
      }
    }
  }

  if (anode < 0) {
    Serial.println("  No glow found. Check with a multimeter; pads stay 'isolated'.");
    return;
  }

  Serial.println("  Checking the other pads for more LED- cathodes...");
  for (int i = 0; i < k; i++) {
    int x = iso[i];
    if (padRole[x] != R_ISOLATED) continue;
    if (askBacklight(anode, x)) {
      for (int m = 0; m < k; m++) {
        if (same(iso[m], x)) padRole[iso[m]] = R_LEDN;
      }
    }
  }

  // Whatever never lit up is not connected.
  for (int i = 0; i < k; i++) {
    if (padRole[iso[i]] == R_ISOLATED) padRole[iso[i]] = R_NC;
  }
}

// Number of separate VCI supplies found (pads connected to each other count once).
// Only valid right after classify(), while the pad groups are still known.
int vciGroupCount() {
  int count = 0;
  for (int p = 0; p < padCount; p++) {
    if (padRole[p] != R_VCI) continue;
    bool seenBefore = false;
    for (int q = 0; q < p; q++) {
      if (padRole[q] == R_VCI && same(q, p)) seenBefore = true;
    }
    if (!seenBefore) count++;
  }
  return count;
}

void printStage2Wiring() {
  // A panel normally has one VCI. Two or more means the diode map could not
  // tell a supply from a signal, and wiring a signal straight to 3V3 is unsafe.
  bool vciUnsure = vciGroupCount() > 1;
  if (vciUnsure) {
    Serial.println("\nWARNING: more than one VCI (power) pad found. A panel normally has one,");
    Serial.println("so one of them may really be a signal. Do NOT wire them to 3V3 yet:");
    Serial.println("  - the real power pad goes to a small capacitor on the FPC; check with a multimeter");
    Serial.println("  - a pad that is a signal: list all signal pads in MANUAL_SIGNAL_PADS and re-upload");
  }

  Serial.println("\nBefore stage 2, rewire (power OFF while you do it):");
  for (int p = 0; p < padCount; p++) {
    switch (padRole[p]) {
      case R_GND:   Serial.printf("  FPC%-2d GND    -> ESP32 GND (remove GPIO%d wire)\n", p + 1, PAD_GPIO[p]); break;
      case R_IOVCC:
      case R_VCI:
        if (padRole[p] == R_VCI && vciUnsure) {
          Serial.printf("  FPC%-2d power? -> NOT SURE, check first (see WARNING). Leave on GPIO%d + 330 ohm until checked\n", p + 1, PAD_GPIO[p]);
        } else {
          Serial.printf("  FPC%-2d power  -> ESP32 3V3 (remove GPIO%d wire)\n", p + 1, PAD_GPIO[p]);
        }
        break;
      case R_LEDP:  Serial.printf("  FPC%-2d LED+   -> 3V3 via 10-22 ohm (remove GPIO%d wire)\n", p + 1, PAD_GPIO[p]); break;
      case R_LEDN:  Serial.printf("  FPC%-2d LED-   -> ESP32 GND (remove GPIO%d wire)\n", p + 1, PAD_GPIO[p]); break;
      case R_SIGNAL:
      case R_UNKNOWN:
      case R_NC:    Serial.printf("  FPC%-2d keep on GPIO%d + 330 ohm\n", p + 1, PAD_GPIO[p]); break;
      default: break;
    }
  }
  Serial.println("Then type 's'.");
}

void runStage1() {
  Serial.println("\n=== STAGE 1: panel must be UNPOWERED (no 3V3, no GND to it) ===");
  diodeMap();
  classify();
  ledFinder();
  saveRoles();
  printRoles();
  printStage2Wiring();
}

// ============================================================================
//  STAGE 2: BIT-BANGED SPI
// ============================================================================

const char* SPI_NAME[ROLE_COUNT] = {"SCK", "SDA", "CS", "RST", "DC"};

// Candidate signal pads for the scan, and the mapping currently being tried.
int  candGpio[MAX_CANDS], candPad[MAX_CANDS];
int  candCount = 0;
int  pinOf[ROLE_COUNT];        // candidate index assigned to each role
bool used[MAX_PADS];
bool fourWire = false;         // true: 4-wire 8-bit, false: 3-wire 9-bit
unsigned long tries = 0;

const int MAX_HITS = 16;
Hit hits[MAX_HITS];
int hitCount = 0;
bool fullMatch = false;   // a hit with cmd:OK and data:OK was found: stop scanning

// GPIO currently assigned to a role.
inline int gpioOf(Role r) { return candGpio[pinOf[r]]; }

void releaseCands() {
  for (int i = 0; i < candCount; i++) pinMode(candGpio[i], INPUT_PULLDOWN);
}

// Drives the pins of the mapping being tried; every other candidate is released.
void setupRoles() {
  releaseCands();
  pinMode(gpioOf(SCK_R), OUTPUT); digitalWrite(gpioOf(SCK_R), LOW);
  pinMode(gpioOf(SDA_R), OUTPUT); digitalWrite(gpioOf(SDA_R), LOW);
  pinMode(gpioOf(CS_R),  OUTPUT); digitalWrite(gpioOf(CS_R),  HIGH);
  pinMode(gpioOf(RST_R), OUTPUT); digitalWrite(gpioOf(RST_R), HIGH);
  if (fourWire) { pinMode(gpioOf(DC_R), OUTPUT); digitalWrite(gpioOf(DC_R), HIGH); }
}

void hwReset() {
  digitalWrite(gpioOf(RST_R), HIGH); delay(1);
  digitalWrite(gpioOf(RST_R), LOW);  delay(1);
  digitalWrite(gpioOf(RST_R), HIGH); delay(6);
}

void clockOutBit(bool b) {
  digitalWrite(gpioOf(SDA_R), b);
  delayMicroseconds(HALF_US);
  digitalWrite(gpioOf(SCK_R), HIGH);
  delayMicroseconds(HALF_US);
  digitalWrite(gpioOf(SCK_R), LOW);
}

bool clockInBit() {
  delayMicroseconds(HALF_US);
  digitalWrite(gpioOf(SCK_R), HIGH);
  bool b = digitalRead(gpioOf(SDA_R));
  delayMicroseconds(HALF_US);
  digitalWrite(gpioOf(SCK_R), LOW);
  return b;
}

void sendByte(uint8_t v, bool isData) {
  if (fourWire) digitalWrite(gpioOf(DC_R), isData);
  else          clockOutBit(isData);            // 9th bit = D/C in 3-wire mode
  for (int i = 7; i >= 0; i--) clockOutBit((v >> i) & 1);
}

// Same as sendByte but without the per-bit delays: only for bulk pixel writes
// once the mapping is known (display writes tolerate a much faster clock).
void sendByteFast(uint8_t v, bool isData) {
  const int sda = gpioOf(SDA_R), sck = gpioOf(SCK_R);
  if (fourWire) digitalWrite(gpioOf(DC_R), isData);
  else { digitalWrite(sda, isData); digitalWrite(sck, HIGH); digitalWrite(sck, LOW); }
  for (int i = 7; i >= 0; i--) {
    digitalWrite(sda, (v >> i) & 1);
    digitalWrite(sck, HIGH);
    digitalWrite(sck, LOW);
  }
}

// Sends a command and its n parameter bytes.
void cmd(uint8_t c, const uint8_t* d = nullptr, int n = 0) {
  digitalWrite(gpioOf(CS_R), LOW);
  sendByte(c, false);
  for (int i = 0; i < n; i++) sendByte(d[i], true);
  digitalWrite(gpioOf(CS_R), HIGH);
}

// Sends a read command, then clocks nbits back in on SDA (up to 32).
uint32_t readReg(uint8_t c, int nbits) {
  digitalWrite(gpioOf(CS_R), LOW);
  sendByte(c, false);
  pinMode(gpioOf(SDA_R), INPUT_PULLDOWN);
  uint32_t v = 0;
  for (int i = 0; i < nbits; i++) v = (v << 1) | clockInBit();
  digitalWrite(gpioOf(CS_R), HIGH);
  pinMode(gpioOf(SDA_R), OUTPUT);
  return v;
}

// Register reads. k = number of dummy bits the chip sends before the data
// (0 or 1); two extra bits are always read so either alignment fits.
uint32_t readId(int k)     { return (readReg(0x04, 26) >> (2 - k)) & 0xFFFFFF; }   // RDDID
uint8_t  readPM(int k)     { return (readReg(0x0A, 10) >> (2 - k)) & 0xFF; }       // RDDPM
uint8_t  readColmod(int k) { return (readReg(0x0C, 10) >> (2 - k)) & 0xFF; }       // RDDCOLMOD

// All-zeros or all-ones means nothing answered.
bool sane24(uint32_t v) { return v != 0 && v != 0xFFFFFF; }
bool sane8(uint8_t v)   { return v != 0 && v != 0xFF; }

// Like readReg, for reads longer than 32 bits.
uint64_t readReg64(uint8_t c, int nbits) {
  digitalWrite(gpioOf(CS_R), LOW);
  sendByte(c, false);
  pinMode(gpioOf(SDA_R), INPUT_PULLDOWN);
  uint64_t v = 0;
  for (int i = 0; i < nbits; i++) v = (v << 1) | clockInBit();
  digitalWrite(gpioOf(CS_R), HIGH);
  pinMode(gpioOf(SDA_R), OUTPUT);
  return v;
}

// ============================================================================
//  STAGE 2: CHIP IDENTIFICATION
// ============================================================================

// 0x04 (RDDID) values. "confirmed" = seen on a real panel / datasheet;
// "likely" = follows the vendor's usual pattern, not verified.
struct ChipId { uint32_t id; const char* name; };
const ChipId CHIP_04[] = {
  {0x858552, "ST7789V / ST7789VW / ST7789V2 (confirmed)"},
  {0x7C89F0, "ST7735S"},
  {0x009A01, "GC9A01 (likely)"},
  {0x009306, "GC9306 (likely)"},
  {0x009307, "GC9307 (likely)"},
  {0x009106, "GC9106 (likely)"},
  {0x009107, "GC9107 (likely)"},
};

// 0xD3 (RDID4) codes used by ILITEK chips: dummy, 0x00, 0x93, 0x41 etc.
struct ChipD3 { uint16_t code; const char* name; };
const ChipD3 CHIP_D3[] = {
  {0x9341, "ILI9341"}, {0x9342, "ILI9342"}, {0x9481, "ILI9481"},
  {0x9486, "ILI9486"}, {0x9488, "ILI9488"}, {0x9163, "ILI9163"},
};

// RDDID (0x04) may or may not have a dummy bit before its 24 data bits, and a
// misaligned read is still non-zero, so "first non-zero" picks the wrong one.
// Read both alignments and keep the one that agrees with RDID1-3 (DA/DB/DC) or
// with a known chip. Display only: hit detection does not use this value.
uint32_t alignedId(int k8, uint32_t fallback) {
  uint32_t abc = 0;
  const uint8_t regs[3] = {0xDA, 0xDB, 0xDC};
  for (int i = 0; i < 3; i++) abc = (abc << 8) | ((readReg(regs[i], 10) >> (2 - k8)) & 0xFF);

  uint32_t id[2] = {readId(0), readId(1)};
  if (sane24(abc)) {
    for (int a = 0; a < 2; a++) if (id[a] == abc) return id[a];
  }
  for (int a = 0; a < 2; a++) {
    for (const ChipId& c : CHIP_04) if (c.id == id[a]) return id[a];
  }
  return fallback;
}

// Reads and prints the ID registers, then names the chip if it is known.
void identifyChip(int k) {
  hwReset();
  uint32_t id04 = alignedId(k, readId(k));
  uint8_t  da = (readReg(0xDA, 10) >> (2 - k)) & 0xFF;
  uint8_t  db = (readReg(0xDB, 10) >> (2 - k)) & 0xFF;
  uint8_t  dc = (readReg(0xDC, 10) >> (2 - k)) & 0xFF;
  uint64_t d3 = readReg64(0xD3, 34);

  Serial.println("\n===== CHIP ID =====");
  Serial.printf("  RDDID  (0x04)      : %02X %02X %02X\n",
                (unsigned)(id04 >> 16) & 0xFF, (unsigned)(id04 >> 8) & 0xFF, (unsigned)id04 & 0xFF);
  Serial.printf("  RDID1-3 (DA/DB/DC) : %02X %02X %02X\n", da, db, dc);
  Serial.printf("  RDID4  (0xD3) raw  : %09llX\n", (unsigned long long)d3);

  const char* name = nullptr;
  uint32_t idABC = ((uint32_t)da << 16) | ((uint32_t)db << 8) | dc;
  for (const ChipId& c : CHIP_04) {
    if (c.id == id04 || c.id == idABC) { name = c.name; break; }
  }

  if (!name) {                                   // look for an ILITEK code at any bit offset
    for (const ChipD3& c : CHIP_D3) {
      for (int s = 0; s <= 34 - 16 && !name; s++) {
        if (((d3 >> s) & 0xFFFF) == c.code) name = c.name;
      }
      if (name) break;
    }
  }

  if (name) Serial.printf("  Chip: %s\n", name);
  else      Serial.println("  Chip: unknown. Note the bytes above and look them up.");
}

// ============================================================================
//  STAGE 2: SCAN
// ============================================================================

// Tests the mapping in pinOf[]. A mapping is a HIT when the chip answers;
// cmd:OK means Sleep Out changed the power mode, data:OK means a pixel-format
// write read back correctly. Both OK = the real pinout.
void tryCurrent() {
  tries++;
  if (tries % 200 == 0) Serial.printf("  ... %lu tries (%s)\n", tries, fourWire ? "4-wire" : "3-wire");

  setupRoles();
  hwReset();

  // Quick reject: nothing sane on the ID or power-mode registers.
  uint32_t id = 0; int idK = -1;
  for (int k = 0; k < 2 && idK < 0; k++) {
    uint32_t v = readId(k);
    if (sane24(v)) { id = v; idK = k; }
  }
  uint8_t probe0 = readPM(0), probe1 = readPM(1);
  if (idK < 0 && !sane8(probe0) && !sane8(probe1)) return;

  // Command test: the "sleep out" bit (0x10) must go from 0 to 1.
  hwReset();
  uint8_t pm0[2] = {readPM(0), readPM(1)};
  cmd(0x11);
  delay(125);
  uint8_t pm1[2] = {readPM(0), readPM(1)};

  int k = -1;
  for (int a = 0; a < 2; a++) {
    if (!(pm0[a] & 0x10) && (pm1[a] & 0x10) && pm1[a] != 0xFF) { k = a; break; }
  }
  bool cmdOk = (k >= 0);
  if (!cmdOk && idK < 0) return;
  if (k < 0) k = (idK >= 0) ? idK : 0;

  // Data test: write the other pixel format and read it back.
  uint8_t before = readColmod(k) & 0x07;
  uint8_t fmt = (before == 0x05) ? 0x66 : 0x55;
  cmd(0x3A, &fmt, 1);
  delay(2);
  bool dataOk = ((readColmod(k) & 0x07) == (fmt & 0x07));
  id = alignedId(k, id);     // only fixes the ID shown in the HIT line

  if (cmdOk && dataOk) {
    fullMatch = true;
    if (hitCount == MAX_HITS) hitCount--;   // list full of weak hits: keep the real one
  }
  if (hitCount < MAX_HITS) {
    Hit& h = hits[hitCount++];
    h.fourWire = fourWire;
    for (int r = 0; r < ROLE_COUNT; r++) h.pins[r] = pinOf[r];
    h.id = id; h.pm0 = pm0[k]; h.pm1 = pm1[k];
    h.cmdOk = cmdOk; h.dataOk = dataOk;
  }

  Serial.printf("HIT [%s] ", fourWire ? "4-wire" : "3-wire");
  int roles = fourWire ? 5 : 4;
  for (int r = 0; r < roles; r++) Serial.printf("%s=FPC%d ", SPI_NAME[r], candPad[pinOf[r]] + 1);
  Serial.printf("| ID=%06lX PM %02X->%02X | cmd:%s data:%s\n",
                (unsigned long)id, pm0[k], pm1[k], cmdOk ? "OK" : "--", dataOk ? "OK" : "--");
}

// Tries every way of assigning candidate pads to the roles (recursive).
void assign(int roleIdx, int roleCount) {
  if (roleIdx == roleCount) { tryCurrent(); return; }
  for (int i = 0; i < candCount; i++) {
    if (fullMatch) return;      // later tries only add false hits (chip is left awake)
    if (used[i]) continue;
    used[i] = true;
    pinOf[roleIdx] = i;
    assign(roleIdx + 1, roleCount);
    used[i] = false;
  }
}

void runMode(bool fw) {
  fourWire = fw;
  int roles = fw ? 5 : 4;
  if (candCount < roles) {
    Serial.printf("Skipping %s: need %d signal pads\n", fw ? "4-wire" : "3-wire", roles);
    return;
  }
  Serial.printf("\n=== Scanning %s mode ===\n", fw ? "4-wire 8-bit" : "3-wire 9-bit");
  memset(used, 0, sizeof(used));
  assign(0, roles);
}

// Proof of the mapping: black screen with red, green and blue bars and the
// letters R, G, B in white under them.
void drawTestBars(const Hit& h) {
  fourWire = h.fourWire;
  for (int r = 0; r < ROLE_COUNT; r++) pinOf[r] = h.pins[r];
  setupRoles();
  hwReset();
  delay(120);     // the chip was awake from the scan: it needs 120 ms after reset

  cmd(0x11); delay(125);                    // Sleep Out
  uint8_t fmt = 0x55; cmd(0x3A, &fmt, 1);   // 16-bit pixels
  uint8_t mad = 0x00; cmd(0x36, &mad, 1);   // default orientation

  // Clear the whole screen to black first: after power-up the display RAM holds
  // random data (the "noise"). After reset the address window already covers the
  // chip's full RAM, so just write enough pixels for the largest common size
  // (240x320). Extra pixels wrap around inside the window and do no harm.
  Serial.println("Clearing the screen...");
  unsigned long t0 = millis();
  digitalWrite(gpioOf(CS_R), LOW);
  sendByte(0x2C, false);
  for (long i = 0; i < 240L * 320L; i++) { sendByteFast(0x00, true); sendByteFast(0x00, true); }
  digitalWrite(gpioOf(CS_R), HIGH);
  Serial.printf("  done in %lu ms\n", millis() - t0);

  cmd(0x29); delay(20);                     // Display On

  // Three bars side by side (red, green, blue), 30x100 each, with a white
  // letter R, G, B under each one (5x7 font drawn 4x larger: 20x28).
  // If a bar does not have the colour its letter says, or the letters are
  // rotated or mirrored, the panel needs inversion, BGR colour order or a
  // different orientation (MADCTL).
  static const uint16_t BAR_COLOR[3] = {0xF800, 0x07E0, 0x001F};
  static const uint8_t FONT_RGB[3][7] = {
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},   // R
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F},   // G
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},   // B
  };
  const int BAR_W = 30, BAR_H = 100, BAR_GAP = 5, BAR_Y = 20;
  const int SCALE = 4, TEXT_Y = 130;

  for (int n = 0; n < 3; n++) {
    int bx = 20 + n * (BAR_W + BAR_GAP);

    uint8_t col[4] = {0, (uint8_t)bx, 0, (uint8_t)(bx + BAR_W - 1)};
    uint8_t row[4] = {0, (uint8_t)BAR_Y, 0, (uint8_t)(BAR_Y + BAR_H - 1)};
    cmd(0x2A, col, 4);
    cmd(0x2B, row, 4);
    digitalWrite(gpioOf(CS_R), LOW);
    sendByte(0x2C, false);
    for (int i = 0; i < BAR_W * BAR_H; i++) {
      sendByteFast(BAR_COLOR[n] >> 8, true);
      sendByteFast(BAR_COLOR[n] & 0xFF, true);
    }
    digitalWrite(gpioOf(CS_R), HIGH);

    int tx = bx + (BAR_W - 5 * SCALE) / 2;          // letter centred under its bar
    uint8_t tcol[4] = {0, (uint8_t)tx, 0, (uint8_t)(tx + 5 * SCALE - 1)};
    uint8_t trow[4] = {0, (uint8_t)TEXT_Y, 0, (uint8_t)(TEXT_Y + 7 * SCALE - 1)};
    cmd(0x2A, tcol, 4);
    cmd(0x2B, trow, 4);
    digitalWrite(gpioOf(CS_R), LOW);
    sendByte(0x2C, false);
    for (int y = 0; y < 7 * SCALE; y++) {
      for (int x = 0; x < 5 * SCALE; x++) {
        bool on = (FONT_RGB[n][y / SCALE] >> (4 - x / SCALE)) & 1;
        sendByteFast(on ? 0xFF : 0x00, true);
        sendByteFast(on ? 0xFF : 0x00, true);
      }
    }
    digitalWrite(gpioOf(CS_R), HIGH);
  }
}

// Builds the list of pads to scan: MANUAL_SIGNAL_PADS if set, otherwise the
// pads stage 1 marked "signal" or "unknown".
bool buildCandidates() {
  candCount = 0;
  if (MANUAL_SIGNAL_PADS[0] != 0) {
    for (size_t i = 0; i < sizeof(MANUAL_SIGNAL_PADS) / sizeof(int); i++) {
      int p = MANUAL_SIGNAL_PADS[i] - 1;
      if (p < 0 || p >= padCount || !wired(p) || candCount >= MAX_CANDS) continue;
      candPad[candCount] = p; candGpio[candCount] = PAD_GPIO[p]; candCount++;
    }
  } else {
    for (int p = 0; p < padCount; p++) {
      if (padRole[p] == R_SIGNAL || padRole[p] == R_UNKNOWN) {
        if (candCount >= MAX_CANDS) {
          Serial.println("More than 10 signal pads: fix stage 1 or use MANUAL_SIGNAL_PADS.");
          return false;
        }
        candPad[candCount] = p; candGpio[candCount] = PAD_GPIO[p]; candCount++;
      }
    }
  }

  if (candCount < 4) {
    Serial.println("Need at least 4 signal pads. Run stage 1 ('d') or set MANUAL_SIGNAL_PADS.");
    return false;
  }
  Serial.printf("Signal pads (%d):", candCount);
  for (int i = 0; i < candCount; i++) Serial.printf(" FPC%d", candPad[i] + 1);
  Serial.println();
  return true;
}

void runStage2() {
  Serial.println("\n=== STAGE 2: panel must be POWERED and rewired ===");

  if (MANUAL_SIGNAL_PADS[0] == 0) {
    bool haveStage1 = false;
    for (int p = 0; p < padCount; p++) {
      if (wired(p) && padRole[p] != R_UNKNOWN) haveStage1 = true;
    }
    if (!haveStage1) {
      Serial.printf("No stage 1 results for this %d-pin setting. Unpower the panel, rewire for stage 1, run 'd' first.\n", padCount);
      return;
    }
  }
  if (!buildCandidates()) return;
  padsFloat();

  // Scan: 3-wire first, then 4-wire unless the pinout is already found.
  tries = 0; hitCount = 0; fullMatch = false;
  runMode(false);
  if (!fullMatch) runMode(true);
  if (fullMatch) Serial.println("Full match found (cmd:OK data:OK): scan stopped.");
  Serial.printf("\nDone. %lu tries, %d hit(s).\n", tries, hitCount);

  // Best hit: the first one that passed both tests, else the first hit.
  int best = -1;
  for (int i = 0; i < hitCount; i++) {
    if (hits[i].cmdOk && hits[i].dataOk) { best = i; break; }
  }
  if (best < 0 && hitCount > 0) best = 0;
  if (best < 0) {
    Serial.println("No hits. Check power/GND/backlight wiring, or the panel may use a separate SDO.");
    return;
  }

  const Hit& h = hits[best];
  int roles = h.fourWire ? 5 : 4;
  Serial.printf("\nBest: %s SPI\n", h.fourWire ? "4-wire" : "3-wire 9-bit");
  Serial.println("\n===== FULL PINOUT =====");
  for (int p = 0; p < padCount; p++) {
    const char* txt = ROLE_TXT[padRole[p]];
    for (int r = 0; r < roles; r++) {
      if (candPad[h.pins[r]] == p) txt = SPI_NAME[r];
    }
    bool isCand = false;
    for (int i = 0; i < candCount; i++) {
      if (candPad[i] == p) isCand = true;
    }
    if (isCand && (txt == ROLE_TXT[R_SIGNAL] || txt == ROLE_TXT[R_UNKNOWN]))
      txt = "unused (TE, D/C in 3-wire, or NC)";
    Serial.printf("  FPC%-2d : %s\n", p + 1, txt);
  }

  // Identify the controller with the best mapping
  fourWire = h.fourWire;
  for (int r = 0; r < ROLE_COUNT; r++) pinOf[r] = h.pins[r];
  setupRoles();
  hwReset();
  int k = 0;
  for (int a = 0; a < 2; a++) {
    if (sane24(readId(a))) { k = a; break; }
  }
  identifyChip(k);

  if (DRAW_TEST) {
    Serial.println("\nDrawing red, green and blue bars with R, G, B under them...");
    Serial.println("If you see them, the mapping is correct.");
    drawTestBars(h);
  }
}

// ============================================================================
//  MAIN
// ============================================================================

void printMenu() {
  Serial.printf("\nDisplay: %d pins (FPC1..FPC%d)\n", padCount, padCount);
  Serial.println("Commands:  n = set pin count          d = stage 1 (unpowered)");
  Serial.println("           s = stage 2 (powered)      p = print saved results");
  Serial.println("           x = clear saved results");
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  pinMode(BOOT_BTN, INPUT_PULLUP);
  for (int p = 0; p < 16; p++) {
    if (PAD_GPIO[p] >= 0) pinMode(PAD_GPIO[p], INPUT);
  }
  Serial.println("\nTFT Pinout Finder");

  if (!loadPinCount()) { padCount = askPinCount(); savePinCount(); }
  if (loadRoles()) { Serial.println("Saved stage 1 results found:"); printRoles(); }
  else clearRoles();
  printMenu();
}

void loop() {
  if (!Serial.available()) return;
  char c = Serial.read();
  switch (c) {
    case 'n': case 'N':
      padCount = askPinCount();
      savePinCount();
      clearRoles();          // old results belong to a different panel
      printMenu();
      break;
    case 'd': case 'D': runStage1(); printMenu(); break;
    case 's': case 'S': runStage2(); printMenu(); break;
    case 'p': case 'P': printRoles(); printMenu(); break;
    case 'x': case 'X': clearRoles(); Serial.println("Cleared."); printMenu(); break;
    default: break;
  }
}
