#include "DisplayUI.h"
#include "AppState.h"
#include "Billing.h"
#include "StorageFS.h"
#include "InputControl.h"
#include <string.h>

// ============================================================================
// INITIALIZATION & RGB LED CONTROLLER (PRODUCTION PINOUT RESTORED)
// ============================================================================
void writeRgbChannel(uint8_t pin, bool on) {
  if (RGB_COMMON_ANODE) {
    digitalWrite(pin, on ? LOW : HIGH);
  } else {
    digitalWrite(pin, on ? HIGH : LOW);
  }
}

void setAllLedsOff() {
  writeRgbChannel(LED_PWR_G_PIN, false);
  writeRgbChannel(LED_BUDGET_R_PIN, false);
  writeRgbChannel(LED_CONN_B_PIN, false);
}

void initDisplayAndLeds() {
  pinMode(LED_PWR_G_PIN, OUTPUT);
  pinMode(LED_BUDGET_R_PIN, OUTPUT);
  pinMode(LED_CONN_B_PIN, OUTPUT);
  setAllLedsOff();

  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("OLED initialization failed");
    while (1) {}
  }
}

void updateStatusLeds() {
  if (!devicePoweredOn) {
    setAllLedsOff();
    return;
  }

  writeRgbChannel(LED_PWR_G_PIN, true);

  bool budgetExceeded = (dailyBudgetPhp > 0.0f && todayCostPhp >= dailyBudgetPhp);
  writeRgbChannel(LED_BUDGET_R_PIN, budgetExceeded);

  bool anyConnectivity = (wifiConnected || bleConnected);
  writeRgbChannel(LED_CONN_B_PIN, anyConnectivity);
}

// ============================================================================
// RETRO CRT BOOT & SHUTDOWN ANIMATIONS
// ============================================================================
void playRetroBootAnimation() {
  display.ssd1306_command(SSD1306_DISPLAYON);
  displayAsleep = false;
  setAllLedsOff();

  for (int halfW = 4; halfW <= 64; halfW += 12) {
    display.clearDisplay();
    display.drawFastHLine(64 - halfW, 32, halfW * 2, SSD1306_WHITE);
    display.display();
    delay(25);
  }

  writeRgbChannel(LED_PWR_G_PIN, true);
  for (int halfH = 2; halfH <= 30; halfH += 4) {
    display.clearDisplay();
    display.drawRect(0, 32 - halfH, SCREEN_WIDTH, halfH * 2, SSD1306_WHITE);
    display.display();
    delay(25);
  }

  writeRgbChannel(LED_CONN_B_PIN, true);
  for (int revealY = 12; revealY <= 52; revealY += 4) {
    display.clearDisplay();
    display.drawRect(0, 2, SCREEN_WIDTH, 60, SSD1306_WHITE);
    display.drawRect(2, 4, SCREEN_WIDTH - 4, 56, SSD1306_WHITE);

    display.setTextSize(2);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(16, 15);
    display.print("CATALYST");

    display.setTextSize(1);
    display.setCursor(13, 36);
    display.print("ENERGY MONITOR");

    if (revealY < 50) {
      display.fillRect(4, revealY + 2, SCREEN_WIDTH - 8, 52 - revealY, SSD1306_BLACK);
      display.fillRect(4, revealY, SCREEN_WIDTH - 8, 2, SSD1306_WHITE);
    }
    display.display();
    delay(30);
  }

  writeRgbChannel(LED_BUDGET_R_PIN, true);
  for (int step = 1; step <= 10; step++) {
    display.fillRect(14, 47, 100, 8, SSD1306_BLACK);
    display.drawRect(14, 47, 100, 8, SSD1306_WHITE);
    for (int b = 0; b < step; b++) {
      display.fillRect(16 + b * 10, 49, 8, 4, SSD1306_WHITE);
    }
    display.display();
    delay(45);
  }

  writeRgbChannel(LED_BUDGET_R_PIN, false);
  writeRgbChannel(LED_CONN_B_PIN, false);
  writeRgbChannel(LED_PWR_G_PIN, true);
  delay(3000);

  setAllLedsOff();
}

void playRetroShutdownAnimation() {
  display.ssd1306_command(SSD1306_DISPLAYON);
  displayAsleep = false;

  writeRgbChannel(LED_PWR_G_PIN, true);
  writeRgbChannel(LED_CONN_B_PIN, true);
  writeRgbChannel(LED_BUDGET_R_PIN, true);

  for (int step = 10; step >= 0; step--) {
    display.clearDisplay();
    display.drawRect(0, 2, SCREEN_WIDTH, 60, SSD1306_WHITE);
    display.drawRect(2, 4, SCREEN_WIDTH - 4, 56, SSD1306_WHITE);

    display.setTextSize(2);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(16, 15);
    display.print("CATALYST");

    display.setTextSize(1);
    display.setCursor(22, 36);
    display.print("SHUTTING DOWN...");

    display.drawRect(14, 47, 100, 8, SSD1306_WHITE);
    for (int b = 0; b < step; b++) {
      display.fillRect(16 + b * 10, 49, 8, 4, SSD1306_WHITE);
    }
    display.display();

    if (step == 6) writeRgbChannel(LED_BUDGET_R_PIN, false);
    if (step == 3) writeRgbChannel(LED_CONN_B_PIN, false);
    delay(45);
  }

  for (int wipeY = 52; wipeY >= 12; wipeY -= 4) {
    display.clearDisplay();
    display.drawRect(0, 2, SCREEN_WIDTH, 60, SSD1306_WHITE);
    display.drawRect(2, 4, SCREEN_WIDTH - 4, 56, SSD1306_WHITE);

    display.setTextSize(2);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(16, 15);
    display.print("CATALYST");

    display.setTextSize(1);
    display.setCursor(22, 36);
    display.print("SHUTTING DOWN...");

    display.fillRect(4, wipeY, SCREEN_WIDTH - 8, 56 - wipeY, SSD1306_BLACK);
    display.fillRect(4, wipeY, SCREEN_WIDTH - 8, 2, SSD1306_WHITE);
    display.display();
    delay(28);
  }

  for (int halfH = 30; halfH >= 2; halfH -= 4) {
    display.clearDisplay();
    display.drawRect(0, 32 - halfH, SCREEN_WIDTH, halfH * 2, SSD1306_WHITE);
    display.display();
    delay(25);
  }

  for (int halfW = 64; halfW >= 2; halfW -= 12) {
    display.clearDisplay();
    display.drawFastHLine(64 - halfW, 32, halfW * 2, SSD1306_WHITE);
    display.display();
    delay(25);
  }

  display.clearDisplay();
  display.drawPixel(64, 32, SSD1306_WHITE);
  display.display();
  delay(80);

  setAllLedsOff();
  display.clearDisplay();
  display.display();
}

// ============================================================================
// DISPLAY SLEEP, STEALTH POWER OFF & RESTART
// ============================================================================
void enterDisplaySleep() {
  displayAsleep = true;
  kpAction = KP_NONE;
  display.clearDisplay();
  display.display();
  display.ssd1306_command(SSD1306_DISPLAYOFF);
}

void wakeDisplay() {
  lastUserActivityMs = millis();
  if (displayAsleep) {
    displayAsleep = false;
    display.ssd1306_command(SSD1306_DISPLAYON);
  }
}

void enterSoftPowerOff() {
  // Stealth Background Metering: display & LEDs off, CT clamp billing stays active
  devicePoweredOn = false;
  kpAction = KP_NONE;
  kpLen = 0;
  kpBuffer[0] = '\0';

  saveBillingCheckpointToNVS();
  Serial.println("{\"power\":\"STEALTH_OFF\"}");
  playRetroShutdownAnimation();
  display.ssd1306_command(SSD1306_DISPLAYOFF);

  lastEnergyIntegrateMs = millis();
  clearPendingInputs();
}

void powerOnDevice() {
  devicePoweredOn = true;
  powerOnMillis = millis();
  lastUserActivityMs = millis();
  currentMode = MODE_LIVE;
  kpAction = KP_NONE;
  Serial.println("{\"power\":\"ON\"}");
  playRetroBootAnimation();

  lastEnergyIntegrateMs = millis();
  clearPendingInputs();
}

void triggerDeviceRestart() {
  flushHourlyRecordNow();
  saveBillingCheckpointToNVS();
  Serial.println("{\"power\":\"RESTART\"}");
  playRetroShutdownAnimation();
  delay(250);
  ESP.restart();
}

// ============================================================================
// GRAPHICS & FORMATTING HELPERS
// ============================================================================
static void drawPeso(int16_t x, int16_t y, uint8_t scale) {
  display.fillRect(x + 1 * scale, y, scale, 7 * scale, SSD1306_WHITE);
  display.fillRect(x + 1 * scale, y, 3 * scale, scale, SSD1306_WHITE);
  display.fillRect(x + 4 * scale, y + 1 * scale, scale, 3 * scale, SSD1306_WHITE);
  display.fillRect(x + 1 * scale, y + 4 * scale, 3 * scale, scale, SSD1306_WHITE);
  display.fillRect(x, y + 1 * scale, 5 * scale, scale, SSD1306_WHITE);
  display.fillRect(x, y + 3 * scale, 5 * scale, scale, SSD1306_WHITE);
}

static void formatCommaNumber(double val, uint8_t decimals, char *out, size_t outSize) {
  char raw[24];
  snprintf(raw, sizeof(raw), "%.*f", decimals, val);

  char *dot = strchr(raw, '.');
  int intLen = dot ? (int)(dot - raw) : (int)strlen(raw);
  int startIdx = (raw[0] == '-') ? 1 : 0;
  int digits = intLen - startIdx;

  size_t pos = 0;
  if (startIdx == 1 && pos + 1 < outSize) out[pos++] = '-';

  for (int i = 0; i < digits && pos + 1 < outSize; i++) {
    if (i > 0 && (digits - i) % 3 == 0) {
      out[pos++] = ',';
      if (pos + 1 >= outSize) break;
    }
    out[pos++] = raw[startIdx + i];
  }

  if (dot && pos + 1 < outSize) {
    snprintf(out + pos, outSize - pos, "%s", dot);
  } else {
    out[pos] = '\0';
  }
}

static void formatRate(float rate, char *out, size_t outSize) {
  snprintf(out, outSize, "%.4f", rate);
  char *dot = strchr(out, '.');
  if (dot) {
    int len = (int)strlen(out);
    while (len > (int)(dot - out) + 3 && out[len - 1] == '0') {
      out[--len] = '\0';
    }
  }
}

static void drawStatusBadge(int16_t x, int16_t y, const char *label, bool active) {
  int16_t w = (int16_t)strlen(label) * 6 + 3;
  if (active) {
    display.fillRect(x, y, w, 9, SSD1306_WHITE);
    display.setTextColor(SSD1306_BLACK);
    display.setCursor(x + 2, y + 1);
    display.print(label);
    display.setTextColor(SSD1306_WHITE);
  } else {
    display.drawRect(x, y, w, 9, SSD1306_WHITE);
    display.setCursor(x + 2, y + 1);
    display.print(label);
  }
}

static void drawRightAligned(int16_t y, const char *text) {
  int16_t w = (int16_t)strlen(text) * 6;
  int16_t x = max(0, (int)(SCREEN_WIDTH - w));
  display.setCursor(x, y);
  display.print(text);
}

// ============================================================================
// OVERLAYS: TRACKING SETUP, POWER OPTIONS, SYSTEM INFO & KEYPAD INPUT
// ============================================================================
static void renderTrackingMenu() {
  display.setCursor(0, 0);
  display.print("SETUP TRACKING");
  drawRightAligned(0, "*=Act");
  display.drawFastHLine(0, 9, SCREEN_WIDTH, SSD1306_WHITE);

  char line[24];
  snprintf(line, sizeof(line), "1.Day of Mo [%u]%s",
           billDay, (trackMode == TRACK_DAY_OF_MONTH) ? "*" : "");
  display.setCursor(2, 12);
  display.print(line);

  snprintf(line, sizeof(line), "2.Every #d  [%u]%s",
           intervalDays, (trackMode == TRACK_EVERY_N_DAYS) ? "*" : "");
  display.setCursor(2, 22);
  display.print(line);

  snprintf(line, sizeof(line), "3.Bill Arrived%s",
           (trackMode == TRACK_RHYTHM_LOCK) ? " *" : "");
  display.setCursor(2, 32);
  display.print(line);

  display.setCursor(2, 42);
  display.print("4.Reset Default");

  display.drawFastHLine(0, 52, SCREEN_WIDTH, SSD1306_WHITE);
  display.setCursor(1, 55);
  display.print("[1-4]Select [C]Cancel");
}

static void renderTrackingInput() {
  bool isDay = (kpAction == KP_TRACK_DAY);
  display.setCursor(0, 0);
  display.print(isDay ? "SET DAY OF MONTH" : "SET EVERY # DAYS");
  display.drawFastHLine(0, 9, SCREEN_WIDTH, SSD1306_WHITE);

  char buf[24];
  display.setCursor(0, 13);
  if (isDay) {
    snprintf(buf, sizeof(buf), "Current: Day %u (1-31)", billDay);
  } else {
    snprintf(buf, sizeof(buf), "Current: %ud (1-99)", intervalDays);
  }
  display.print(buf);

  display.drawRect(0, 24, SCREEN_WIDTH, 22, SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(8, 28);
  display.print("> ");
  display.print(kpLen > 0 ? kpBuffer : "_");
  display.setTextSize(1);

  display.setCursor(0, 49);
  display.print("[D]Del   [#]Save");
  display.setCursor(0, 57);
  display.print("[C]Back  [B1-4]Exit");
}

static void renderTrackingArrived() {
  display.setCursor(0, 0);
  display.print("BILL ARRIVED TODAY?");
  display.drawFastHLine(0, 9, SCREEN_WIDTH, SSD1306_WHITE);

  display.setCursor(0, 14);
  display.print("Moves Current -> Prev");
  display.setCursor(0, 24);
  display.print("Resets Current to 0");
  display.setCursor(0, 34);
  display.print("& locks today's date.");

  display.drawFastHLine(0, 47, SCREEN_WIDTH, SSD1306_WHITE);
  display.setCursor(0, 53);
  display.print("[#]Confirm  [C]Cancel");
}

static void renderToastOverlay() {
  display.drawRect(2, 12, SCREEN_WIDTH - 4, 40, SSD1306_WHITE);
  int16_t w1 = (int16_t)strlen(toastLine1) * 6;
  int16_t w2 = (int16_t)strlen(toastLine2) * 6;
  display.setCursor(max(4, (int)(SCREEN_WIDTH - w1) / 2), 20);
  display.print(toastLine1);
  display.setCursor(max(4, (int)(SCREEN_WIDTH - w2) / 2), 34);
  display.print(toastLine2);
}

static void renderPowerOptionsMenu() {
  display.setCursor((SCREEN_WIDTH - 13 * 6) / 2, 1);
  display.print("POWER OPTIONS");
  display.drawFastHLine(0, 10, SCREEN_WIDTH, SSD1306_WHITE);

  display.setCursor(4, 12);
  display.print("1. Restart Device");

  display.setCursor(4, 20);
  display.print("2. Display Sleep");

  display.setCursor(4, 28);
  display.print("3. System Info");

  display.setCursor(4, 36);
  display.print("4. Power Off");

  display.setCursor(4, 44);
  display.print("5. Wifi Portal");

  display.drawFastHLine(0, 53, SCREEN_WIDTH, SSD1306_WHITE);
  display.setCursor(4, 56);
  display.print("C: Cancel");
}

static void renderSystemInfo() {
  display.setCursor(0, 0);
  display.print("SYSTEM INFO");
  drawRightAligned(0, "v2.0");
  display.drawFastHLine(0, 9, SCREEN_WIDTH, SSD1306_WHITE);

  char buf[24];
  unsigned long upSec = (millis() - powerOnMillis) / 1000UL;
  unsigned int hrs  = upSec / 3600U;
  unsigned int mins = (upSec % 3600U) / 60U;
  unsigned int secs = upSec % 60U;

  // Unique per-device Setup Key (SoftAP password & LAN Wi-Fi admin PIN)
  display.setCursor(0, 12);
  snprintf(buf, sizeof(buf), "Key:  %s", deviceSetupKey);
  display.print(buf);

  display.setCursor(0, 21);
  if (wifiConnected) {
    snprintf(buf, sizeof(buf), "IP:   %s", localIpStr);
  } else if (softApActive) {
    snprintf(buf, sizeof(buf), "AP:   192.168.4.1");
  } else {
    snprintf(buf, sizeof(buf), "WiFi: Reconnecting");
  }
  display.print(buf);

  display.setCursor(0, 30);
  snprintf(buf, sizeof(buf), "Up:   %02u:%02u:%02u", hrs, mins, secs);
  display.print(buf);

  display.setCursor(0, 39);
  float fsHz = (actualSamplePeriodSec > 0.0f) ? (1.0f / actualSamplePeriodSec) : 0.0f;
  snprintf(buf, sizeof(buf), "Fs:   %.0f Hz", fsHz);
  display.print(buf);

  display.setCursor(0, 48);
  snprintf(buf, sizeof(buf), "Heap: %lu KB", (unsigned long)(ESP.getFreeHeap() / 1024));
  display.print(buf);

  display.setCursor(0, 57);
  display.print("C: Close");
}

static void renderWifiPortalMenu() {
  display.setCursor(0, 0);
  display.print("WIFI PORTAL");
  drawRightAligned(0, softApActive ? "[ON]" : "[OFF]");
  display.drawFastHLine(0, 9, SCREEN_WIDTH, SSD1306_WHITE);

  display.setCursor(4, 14);
  display.print(softApActive ? "1. ON  *" : "1. ON");

  display.setCursor(4, 24);
  display.print(!softApActive ? "2. OFF *" : "2. OFF");

  display.setCursor(4, 38);
  display.print(softApActive ? "AP: 192.168.4.1" : "AP: Closed");

  display.drawFastHLine(0, 52, SCREEN_WIDTH, SSD1306_WHITE);
  display.setCursor(1, 55);
  display.print("[1-2]Select [C]Cancel");
}

static void renderKeypadOverlay() {
  if (kpAction == KP_TOAST)          { renderToastOverlay();     return; }
  if (kpAction == KP_TRACK_MENU)     { renderTrackingMenu();     return; }
  if (kpAction == KP_TRACK_DAY ||
      kpAction == KP_TRACK_INTERVAL) { renderTrackingInput();    return; }
  if (kpAction == KP_TRACK_ARRIVED)  { renderTrackingArrived();  return; }
  if (kpAction == KP_POWER_MENU)     { renderPowerOptionsMenu(); return; }
  if (kpAction == KP_WIFI_PORTAL)    { renderWifiPortalMenu();   return; }
  if (kpAction == KP_SYS_INFO)       { renderSystemInfo();       return; }

  display.setCursor(0, 0);
  if (kpAction == KP_EDIT_RATE) {
    display.print("SET UTILITY RATE");
  } else if (kpAction == KP_EDIT_BUDGET) {
    display.print("SET DAILY BUDGET");
  } else {
    display.print("RESET DATA");
  }
  display.drawFastHLine(0, 9, SCREEN_WIDTH, SSD1306_WHITE);

  if (kpAction == KP_CONFIRM_ZERO) {
    display.setCursor(2, 14);
    display.print("1: Today Only");
    display.setCursor(2, 24);
    display.print("2: Reset ALL Data");
    display.setCursor(2, 34);
    display.print("   (Rate,Budget,Bill)");
    display.drawFastHLine(0, 47, SCREEN_WIDTH, SSD1306_WHITE);
    display.setCursor(2, 52);
    display.print("[1] [2]    [C] Cancel");
    return;
  }

  char buf[24];
  char rateBuf[12];
  display.setCursor(0, 13);
  if (kpAction == KP_EDIT_RATE) {
    formatRate(ratePhpPerKwh, rateBuf, sizeof(rateBuf));
    snprintf(buf, sizeof(buf), "Current: %s/kWh", rateBuf);
  } else if (dailyBudgetPhp > 0.0f) {
    snprintf(buf, sizeof(buf), "Current: %.2f/day", dailyBudgetPhp);
  } else {
    snprintf(buf, sizeof(buf), "Current: OFF");
  }
  display.print(buf);

  display.drawRect(0, 24, SCREEN_WIDTH, 22, SSD1306_WHITE);
  drawPeso(5, 28, 2);
  display.setTextSize(2);
  display.setCursor(19, 28);
  display.print(kpLen > 0 ? kpBuffer : "_");
  display.setTextSize(1);

  display.setCursor(0, 49);
  display.print("[*]Dot [D]Del [#]Save");
  display.setCursor(0, 57);
  display.print("[C]Cancel  [B1-4]Exit");
}

// ============================================================================
// FOUR DEDICATED OLED INTERFACE MODES
// ============================================================================
static void renderModeLive() {
  display.setCursor(0, 1);
  display.print("CATALYST");
  drawStatusBadge(66, 0, "BLE", bleConnected);
  drawStatusBadge(89, 0, "WIFI", wifiConnected);
  drawStatusBadge(118, 0, "C", cloudConnected);

  char numBuf[16];
  char heroBuf[20];
  if (hasValidSample) {
    formatCommaNumber(realWatts, 0, numBuf, sizeof(numBuf));
    snprintf(heroBuf, sizeof(heroBuf), "%s W", numBuf);
  } else {
    snprintf(heroBuf, sizeof(heroBuf), "-- W");
  }
  display.setTextSize(2);
  int16_t heroW = (int16_t)strlen(heroBuf) * 12;
  display.setCursor(max(0, (int)(SCREEN_WIDTH - heroW) / 2), 11);
  display.print(heroBuf);
  display.setTextSize(1);

  display.setCursor((SCREEN_WIDTH - 10 * 6) / 2, 29);
  display.print("LIVE POWER");

  display.setCursor(0, 39);
  if (hasValidSample || todayKwh > 0.0) {
    snprintf(numBuf, sizeof(numBuf), "Today: %.2f kWh", todayKwh);
    display.print(numBuf);
  } else {
    display.print("Today: -- kWh");
  }

  display.setCursor(0, 48);
  display.print("Cost:  ");
  if (hasValidSample || todayKwh > 0.0) {
    drawPeso(42, 48, 1);
    formatCommaNumber(todayCostPhp, 2, numBuf, sizeof(numBuf));
    display.setCursor(49, 48);
    display.print(numBuf);
  } else {
    display.print("--");
  }

  display.setCursor(0, 57);
  if (!hasValidSample) {
    display.print("Acquiring Signal...");
  } else if (!budgetAlertMuted && dailyBudgetPhp > 0.0f && todayCostPhp >= dailyBudgetPhp) {
    drawStatusBadge(0, 55, "BUDGET EXCEEDED!", true);
  } else if (!wifiConnected && softApActive) {
    display.print("Setup: CATALYST-Setup");
  } else {
    display.print("Monitoring Active");
  }
}

static void renderModeCosts() {
  display.setCursor(0, 1);
  display.print("CURRENT BILL");

  if (cloudConnected) {
    drawStatusBadge(82, 0, "C", true);
  }

  char badge[10];
  if (trackMode == TRACK_EVERY_N_DAYS) {
    snprintf(badge, sizeof(badge), "[%ud]", intervalDays);
  } else if (trackMode == TRACK_RHYTHM_LOCK) {
    snprintf(badge, sizeof(badge), "[L%u]", billDay);
  } else {
    snprintf(badge, sizeof(badge), "[D%u]", billDay);
  }
  drawRightAligned(1, badge);

  char numBuf[22];
  double currBillPhp = getCurrentBillPhp();
  uint8_t heroDecimals = (currBillPhp >= 100000.0) ? 0 : 2;
  formatCommaNumber(currBillPhp, heroDecimals, numBuf, sizeof(numBuf));

  display.setTextSize(2);
  int16_t totalW = 13 + (int16_t)strlen(numBuf) * 12;
  int16_t startX = max(0, (int)(SCREEN_WIDTH - totalW) / 2);
  drawPeso(startX, 11, 2);
  display.setCursor(startX + 13, 11);
  display.print(numBuf);
  display.setTextSize(1);

  display.drawFastHLine(0, 29, SCREEN_WIDTH, SSD1306_WHITE);

  display.setCursor(0, 34);
  display.print("Today: ");
  drawPeso(42, 34, 1);
  formatCommaNumber(todayCostPhp, 2, numBuf, sizeof(numBuf));
  display.setCursor(49, 34);
  display.print(numBuf);

  display.setCursor(0, 44);
  display.print("Prev:  ");
  if (hasPrevBill) {
    drawPeso(42, 44, 1);
    formatCommaNumber(prevBillPhp, 2, numBuf, sizeof(numBuf));
    display.setCursor(49, 44);
    display.print(numBuf);
  } else {
    display.print("--");
  }

  display.setCursor(0, 55);
  display.print("Rate:  ");
  drawPeso(42, 55, 1);
  char rateStr[12];
  formatRate(ratePhpPerKwh, rateStr, sizeof(rateStr));
  snprintf(numBuf, sizeof(numBuf), "%s/kWh", rateStr);
  display.setCursor(49, 55);
  display.print(numBuf);
}

static void renderModeElectrical() {
  display.setCursor(0, 0);
  display.print("ELECTRICAL DATA");
  display.drawFastHLine(0, 9, SCREEN_WIDTH, SSD1306_WHITE);

  char valBuf[22];

  display.setCursor(0, 11);
  display.print("Voltage:");
  if (hasValidSample) snprintf(valBuf, sizeof(valBuf), "%.1f V", vRms);
  else snprintf(valBuf, sizeof(valBuf), "-- V");
  drawRightAligned(11, valBuf);

  display.setCursor(0, 20);
  display.print("Current:");
  if (hasValidSample) snprintf(valBuf, sizeof(valBuf), "%.2f A", iRms);
  else snprintf(valBuf, sizeof(valBuf), "-- A");
  drawRightAligned(20, valBuf);

  display.setCursor(0, 29);
  display.print("Power:");
  if (hasValidSample) snprintf(valBuf, sizeof(valBuf), "%.0f W", realWatts);
  else snprintf(valBuf, sizeof(valBuf), "-- W");
  drawRightAligned(29, valBuf);

  display.setCursor(0, 38);
  display.print("PF:");
  if (hasValidSample && hasValidThd) {
    snprintf(valBuf, sizeof(valBuf), "%.2f  THD:%.0f%%", powerFactor, thdPct);
  } else if (hasValidSample) {
    snprintf(valBuf, sizeof(valBuf), "%.2f", powerFactor);
  } else {
    snprintf(valBuf, sizeof(valBuf), "--");
  }
  drawRightAligned(38, valBuf);

  display.setCursor(0, 47);
  display.print("Frequency:");
  if (hasValidSample && hasValidFreq) snprintf(valBuf, sizeof(valBuf), "%.1f Hz", gridFreqHz);
  else snprintf(valBuf, sizeof(valBuf), "-- Hz");
  drawRightAligned(47, valBuf);

  display.setCursor(0, 56);
  display.print("Energy:");
  if (hasValidSample || todayKwh > 0.0) snprintf(valBuf, sizeof(valBuf), "%.2f kWh", todayKwh);
  else snprintf(valBuf, sizeof(valBuf), "-- kWh");
  drawRightAligned(56, valBuf);
}

static void renderModeAppliances() {
  display.setCursor(0, 0);
  display.print("APPLIANCE ACTIVITY");
  display.drawFastHLine(0, 9, SCREEN_WIDTH, SSD1306_WHITE);

  char rightBuf[16];
  int rowsDrawn = 0;

  if (!hasValidSample) {
    display.setCursor(0, 14);
    display.print("Acquiring data...");
  } else if (recognizedCount == 0) {
    display.setCursor(0, 14);
    display.print("No recognized load");
    display.setCursor(0, 24);
    display.print("Status: IDLE / UNK");
  } else {
    for (int i = 0; i < MAX_APPLIANCES && rowsDrawn < MAX_OLED_APPLIANCE_ROWS; i++) {
      if (!appliances[i].active) continue;
      int16_t rowY = 12 + rowsDrawn * 9;
      display.setCursor(0, rowY);
      display.print(appliances[i].name);

      if (appliances[i].watts > 0.0f && appliances[i].confidence > 0) {
        snprintf(rightBuf, sizeof(rightBuf), "%.0fW %u%%",
                 appliances[i].watts, appliances[i].confidence);
      } else {
        snprintf(rightBuf, sizeof(rightBuf), "DETECTED");
      }
      drawRightAligned(rowY, rightBuf);
      rowsDrawn++;
    }
  }

  display.drawFastHLine(0, 40, SCREEN_WIDTH, SSD1306_WHITE);

  display.setCursor(0, 43);
  if (!hasValidSample) {
    display.print("Unknown Load: --");
  } else {
    snprintf(rightBuf, sizeof(rightBuf), "Unknown Load: %.0fW", unknownLoadWatts);
    display.print(rightBuf);
  }

  display.setCursor(0, 53);
  if (recognizedCount > MAX_OLED_APPLIANCE_ROWS) {
    display.print("More in mobile app");
  } else {
    snprintf(rightBuf, sizeof(rightBuf), "Recognized: %d", recognizedCount);
    display.print(rightBuf);
  }
}

void renderOLED() {
  if (!devicePoweredOn || displayAsleep) {
    return;
  }

  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  if (kpAction != KP_NONE) {
    renderKeypadOverlay();
  } else {
    switch (currentMode) {
      case MODE_LIVE:  renderModeLive();       break;
      case MODE_COSTS: renderModeCosts();      break;
      case MODE_ELEC:  renderModeElectrical(); break;
      case MODE_NILM:  renderModeAppliances(); break;
      default:         renderModeLive();       break;
    }
  }

  display.display();
}
