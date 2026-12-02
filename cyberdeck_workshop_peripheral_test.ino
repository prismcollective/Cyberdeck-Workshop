// Cyberdeck Workshop w/ PRISM Collective
// Dec 1 2026
//    At power-up: buzzer test, servo sweep, I2C scan, display pixel test.
//    Then:  Button 1 = beep
//           Hold both buttons for 1 s = run all tests again
//    Results are shown on the display and printed to the Serial Monitor (115200).
// ============================================================
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <mbed.h>

// ---------- Pins ----------
const int PIN_SDA     = 26;   // (Make sure SDA=26, SCL=27!!)
const int PIN_SCL     = 27;   
const int NUM_BTNS    = 2;
const int BTN_PINS[NUM_BTNS] = {16, 17};
const int PIN_BUZZER  = 1;
const int PIN_SERVO   = 19;

// ---------- Settings ----------
#define OLED_SH1106        true  // set true for SH1106 displays (often 1.3"): fixes a 2px shift / noisy column
#define BUZZER_ACTIVE_LOW  false  // set true if the buzzer sounds when it should be silent
#define SERVO_MIN_US       500    // pulse for 0 degrees   (raise to 600 if the servo strains at 0)
#define SERVO_MAX_US       2500   // pulse for 180 degrees (lower to 2400 if it strains at 180)
#define BOTH_HOLD_MS       1000   // hold both buttons this long to rerun all tests
#define DEBOUNCE_MS        25

// ---------- State ----------
arduino::MbedI2C oledWire(PIN_SDA, PIN_SCL);   // the built-in Wire is fixed to GP4/GP5
GFXcanvas1     oled(128, 64);
uint8_t        oledAddr = 0;      // found by the I2C scan (0 = no display)
mbed::PwmOut  *buzzer = nullptr;
mbed::PwmOut  *servo  = nullptr;
int            servoAngle = 90;
char           lastEvent[22] = "BOOT";
bool           btnHeld[NUM_BTNS]    = {false, false};
bool           btnRaw[NUM_BTNS]     = {false, false};
uint32_t       btnChanged[NUM_BTNS] = {0, 0};
uint32_t       bothSince = 0;     // when both buttons became held (0 = not both)
bool           bothFired = false; // all-tests already run for this hold

// ============================================================
//  Display (SSD1306 / SH1106 over I2C; page mode works on both)
// ============================================================
void oledCmd(uint8_t c) {
  oledWire.beginTransmission(oledAddr);
  oledWire.write(0x00);           // control byte: command
  oledWire.write(c);
  oledWire.endTransmission();
}

void oledInit() {
  const uint8_t seq[] = {
    0xAE,             // display off
    0xD5, 0x80,       // clock
    0xA8, 0x3F,       // 64 rows
    0xD3, 0x00,       // no vertical offset
    0x40,             // start line 0
    0x8D, 0x14,       // charge pump on (SSD1306; ignored by SH1106)
    0xA1, 0xC8,       // flip so (0,0) is top-left
    0xDA, 0x12,       // COM pins
    0x81, 0xCF,       // contrast
    0xD9, 0xF1,       // precharge
    0xDB, 0x40,       // VCOM level
    0xA4, 0xA6,       // show RAM, not inverted
    0xAF              // display on
  };
  for (uint8_t c : seq) oledCmd(c);
}

// Send the canvas to the display, one 8-pixel-tall page at a time.
void oledShow() {
  if (!oledAddr) return;
  const uint8_t colOff = OLED_SH1106 ? 2 : 0;
  for (uint8_t page = 0; page < 8; page++) {
    oledCmd(0xB0 + page);
    oledCmd(0x00 | (colOff & 0x0F));
    oledCmd(0x10 | (colOff >> 4));
    for (int x = 0; x < 128; x += 16) {
      oledWire.beginTransmission(oledAddr);
      oledWire.write(0x40);       // control byte: data
      for (int i = 0; i < 16; i++) {
        uint8_t b = 0;
        for (int bit = 0; bit < 8; bit++)
          if (oled.getPixel(x + i, page * 8 + bit)) b |= 1 << bit;
        oledWire.write(b);
      }
      oledWire.endTransmission();
    }
  }
}

void centerText(const char *s, int y) {
  oled.setCursor((128 - (int)strlen(s) * 6) / 2, y);
  oled.print(s);
}

// Full-screen message used during the automatic tests.
void showMessage(const char *line1, const char *line2) {
  oled.fillScreen(0);
  oled.drawRect(0, 0, 128, 64, 1);
  oled.setTextColor(1);
  oled.setTextSize(1);
  centerText(line1, 20);
  centerText(line2, 36);
  oledShow();
}

// Main screen: buttons, servo gauge, last action.
void drawStatus() {
  oled.fillScreen(0);
  oled.setTextSize(1);
  oled.setTextColor(1);

  centerText("PERIPHERAL TEST", 0);
  oled.drawFastHLine(0, 9, 128, 1);

  // Buttons: filled box while held
  oled.setCursor(2, 13);
  oled.print("BUTTONS");
  for (int i = 0; i < NUM_BTNS; i++) {
    int x = 4 + i * 26;
    if (btnHeld[i]) oled.fillRect(x, 23, 22, 13, 1);
    else            oled.drawRect(x, 23, 22, 13, 1);
    oled.setTextColor(btnHeld[i] ? 0 : 1);
    oled.setCursor(x + 8, 26);
    oled.print(i + 1);
    oled.setTextColor(1);
  }

  // Last action
  oled.setCursor(2, 41);
  oled.print("> ");
  oled.print(lastEvent);

  // Servo gauge: half circle with a needle (0 deg = left, 180 = right)
  const int cx = 104, cy = 40, r = 20;
  oled.drawCircleHelper(cx, cy, r, 0x1 | 0x2, 1);
  oled.drawFastHLine(cx - r, cy, 2 * r + 1, 1);
  float a = servoAngle * DEG_TO_RAD;
  oled.drawLine(cx, cy, cx - (int)roundf(r * cosf(a)), cy - (int)roundf(r * sinf(a)), 1);
  char buf[8];
  snprintf(buf, sizeof(buf), "%3d", servoAngle);
  oled.setCursor(cx - 12, 13);
  oled.print(buf);
  oled.drawCircle(cx + 7, 14, 1, 1);   // degree sign

  // Hint bar
  oled.drawFastHLine(0, 53, 128, 1);
  oled.setCursor(4, 56);
  oled.print("1:BEEP 2:SRV 1+2:ALL");

  oledShow();
}

//  Buzzer 
void buzzerOff()    { buzzer->write(BUZZER_ACTIVE_LOW ? 1.0f : 0.0f); }
void buzzerSteady() { buzzer->write(BUZZER_ACTIVE_LOW ? 0.0f : 1.0f); }

void buzzerTone(int hz, int ms) {
  buzzer->period_us(1000000 / hz);
  buzzer->write(0.5f);
  delay(ms);
  buzzerOff();
}

//  Servo 
void servoWrite(int angle) {
  servoAngle = constrain(angle, 0, 180);
  servo->pulsewidth_us(map(servoAngle, 0, 180, SERVO_MIN_US, SERVO_MAX_US));
}

void servoSweepTo(int target, int msPerDeg) {
  int step = target > servoAngle ? 1 : -1;
  while (servoAngle != target) {
    servoWrite(servoAngle + step);
    delay(msPerDeg);
  }
}

//  Tests
void setEvent(const char *s) {
  strncpy(lastEvent, s, sizeof(lastEvent) - 1);
  lastEvent[sizeof(lastEvent) - 1] = 0;
  Serial.print("[event] ");
  Serial.println(s);
}

void testBuzzer() {
  Serial.println("Buzzer (I/O = GP1): 1) steady 300 ms  2) three rising notes");
  Serial.println("  heard both  -> passive buzzer, working");
  Serial.println("  heard only 1 (or 3 identical clicks/beeps) -> active buzzer, working");
  Serial.println("  heard nothing -> check I/O = GP1, VCC, GND");
  showMessage("BUZZER TEST", "BEEP + 3 NOTES");
  buzzerSteady();
  delay(300);
  buzzerOff();
  delay(300);
  buzzerTone(523, 180);   // C5
  buzzerTone(659, 180);   // E5
  buzzerTone(784, 300);   // G5
  setEvent("BUZZER TESTED");
}

void testServo() {
  Serial.println("Servo (signal GP19, power VBUS pin 40): centre -> 0 -> 180 -> centre");
  showMessage("SERVO TEST", "0 > 180 > 90");
  servoWrite(90);
  delay(400);
  servoSweepTo(0, 6);
  delay(300);
  servoSweepTo(180, 6);
  delay(300);
  servoSweepTo(90, 6);
  setEvent("SERVO TESTED");
}

void i2cScan() {
  Serial.println("I2C scan (SDA=GP26, SCL=GP27):");
  Serial.println("  (if the log stops during the scan, the I2C wiring is the problem)");
  int found = 0;
  for (uint8_t a = 1; a < 127; a++) {
    if (a % 16 == 0) { Serial.print("  ...0x"); Serial.println(a, HEX); }   // progress, to spot a hang
    oledWire.beginTransmission(a);
    oledWire.write(0x00);         // one harmless byte (a 0-byte probe is unreliable on this core)
    if (oledWire.endTransmission() == 0) {
      Serial.print("  device at 0x");
      Serial.println(a, HEX);
      found++;
      if (!oledAddr && (a == 0x3C || a == 0x3D)) oledAddr = a;
    }
  }
  if (!found) Serial.println("  nothing found: check SDA=GP26 / SCL=GP27 (not swapped?), VCC and GND");
  if (oledAddr) { Serial.print("  -> using display at 0x"); Serial.println(oledAddr, HEX); }
  else if (found) Serial.println("  -> no device at 0x3C/0x3D: this may not be an SSD1306/SH1106 display");
}

void testDisplay() {
  if (!oledAddr) { Serial.println("Display: skipped (not found)"); return; }
  Serial.println("Display: all pixels on (look for dead pixels), then a checkerboard");
  oled.fillScreen(1);
  oledShow();
  delay(700);
  for (int y = 0; y < 64; y++)
    for (int x = 0; x < 128; x++)
      oled.drawPixel(x, y, ((x >> 3) + (y >> 3)) & 1);
  oledShow();
  delay(700);
  showMessage("DISPLAY OK", oledAddr == 0x3C ? "I2C 0x3C" : "I2C 0x3D");
  delay(800);
}

// Buzzer and servo run first: they don't depend on I2C, so a display
// problem can't stop them from being tested.
void runAllTests() {
  Serial.println("Step 1/3: buzzer");
  testBuzzer();
  Serial.println("Step 2/3: servo");
  testServo();
  Serial.println("Step 3/3: display");
  testDisplay();
  setEvent("ALL TESTS DONE");
  Serial.println("Now: button 1 = beep, button 2 = servo, hold both 1 s = all tests");
}

// ============================================================
//  Arduino entry points
// ============================================================
void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) { }    // wait up to 3 s for the Serial Monitor
  Serial.println();
  Serial.println("=== Peripheral test ===");

  for (int i = 0; i < NUM_BTNS; i++) pinMode(BTN_PINS[i], INPUT_PULLUP);

  buzzer = new mbed::PwmOut(digitalPinToPinName(PIN_BUZZER));
  buzzerOff();

  servo = new mbed::PwmOut(digitalPinToPinName(PIN_SERVO));
  servo->period_ms(20);
  servoWrite(90);

  // Buzzer and servo before touching I2C, so a display wiring fault
  // (which can freeze the scan) can't stop them from being tested.
  Serial.println("Step 1/3: buzzer");
  testBuzzer();
  Serial.println("Step 2/3: servo");
  testServo();

  Serial.println("Step 3/3: display");
  oledWire.begin();
  oledWire.setClock(100000);      // slow, reliable speed for the scan
  i2cScan();
  if (oledAddr) {
    oledInit();
    oledWire.setClock(400000);
  }
  testDisplay();

  setEvent("ALL TESTS DONE");
  Serial.println("Now: button 1 = beep, button 2 = servo, hold both 1 s = all tests");
  drawStatus();
}

void loop() {
  const uint32_t now = millis();
  bool changed = false;

  for (int i = 0; i < NUM_BTNS; i++) {
    bool r = digitalRead(BTN_PINS[i]) == LOW;
    if (r != btnRaw[i]) { btnRaw[i] = r; btnChanged[i] = now; }
    if (now - btnChanged[i] < DEBOUNCE_MS || r == btnHeld[i]) continue;   // debounce

    btnHeld[i] = r;
    changed = true;
    Serial.print("Button ");
    Serial.print(i + 1);
    Serial.println(r ? " pressed" : " released");
    if (!r) continue;

    if (btnHeld[0] && btnHeld[1]) continue;      // second of a both-button hold: no single action
    drawStatus();                                // show the box filled before the action runs
    if (i == 0) {
      setEvent("BEEP 880 HZ");
      buzzerTone(880, 150);
    } else {
      static const int POS[4] = {0, 90, 180, 90};
      static int idx = 1;
      idx = (idx + 1) % 4;
      servoSweepTo(POS[idx], 4);
      char buf[22];
      snprintf(buf, sizeof(buf), "SERVO %d DEG", POS[idx]);
      setEvent(buf);
    }
  }

  // Both buttons held for BOTH_HOLD_MS: run every test again (once per hold).
  if (btnHeld[0] && btnHeld[1]) {
    if (!bothSince) { bothSince = now; setEvent("HOLD FOR ALL..."); changed = true; }
    if (!bothFired && now - bothSince >= BOTH_HOLD_MS) {
      bothFired = true;
      runAllTests();
      changed = true;
    }
  } else {
    bothSince = 0;
    bothFired = false;
  }

  if (changed) drawStatus();
  delay(5);
}
