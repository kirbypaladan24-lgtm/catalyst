#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <time.h>
#include <sys/time.h>
#include <Adafruit_SSD1306.h>

// ===================== CONFIG CONSTANTS =====================
#define DEFAULT_BILL_DAY        24      // 24 for prototype demo; change to 1 for retail
#define DEFAULT_INTERVAL_DAYS   30
#define DEFAULT_TARIFF_PHP      12.50f  // Default PHP/kWh
#define PH_TZ_INFO              "PHT-8" // Philippines UTC+8 (no DST)
#define MIN_VALID_EPOCH         1704067200LL // Jan 1, 2024 UTC
#define CHECKPOINT_INTERVAL_MS  (15UL * 60UL * 1000UL) // 15 min NVS wear protection
#define OLED_AUTOSLEEP_MS       (5UL * 60UL * 1000UL)  // 5 min inactivity panel protection
#define TOAST_DURATION_MS       1600UL

enum TrackMode : uint8_t {
  MODE_DAY_OF_MONTH = 0, // 1. Fixed calendar day (1-31)
  MODE_EVERY_N_DAYS = 1, // 2. Rolling interval (1-99 days)
  MODE_RHYTHM_LOCK  = 2  // 3. One-tap "Bill Arrived" calendar lock
};

enum TrackMenuState : uint8_t {
  TM_CLOSED = 0,
  TM_MAIN_LIST,
  TM_INPUT_DAY,
  TM_INPUT_INTERVAL,
  TM_CONFIRM_ARRIVED,
  TM_TOAST
};

class CatalystBilling {
public:
  // Live billing state
  double    currKwh            = 0.0;
  double    prevKwh            = 0.0;
  double    todayKwh           = 0.0;
  bool      hasPrev            = false;
  float     tariffPhp          = DEFAULT_TARIFF_PHP;

  // Rollover configuration
  uint8_t   trackMode          = MODE_DAY_OF_MONTH;
  uint8_t   billDay            = DEFAULT_BILL_DAY;
  uint8_t   intervalDays       = DEFAULT_INTERVAL_DAYS;
  int64_t   intervalStartEpoch = 0;
  int32_t   lastRollYm         = 0;     // YYYYMM
  int32_t   todayYday          = 0;     // YYYYDDD
  bool      cloudSyncEnabled   = false; // Phase 3 ready

  // Display / Stealth state
  bool      stealthOff         = false;
  bool      oledAsleep         = false;

  // Menu state
  TrackMenuState menuState     = TM_CLOSED;
  uint8_t        menuCursor    = 0;     // 0..3

  void begin(int pinLedR, int pinLedG, int pinLedB, bool ledActiveHigh = true) {
    _pinR = pinLedR;
    _pinG = pinLedG;
    _pinB = pinLedB;
    _ledActiveHigh = ledActiveHigh;

    // Set Philippine timezone for localtime_r()
    setenv("TZ", PH_TZ_INFO, 1);
    tzset();

    loadFromNVS();
    _lastCheckpointMs = millis();
    _lastActivityMs   = millis();
  }

  // Call once Wi-Fi connects to pull exact SNTP time
  void syncTimeWithNTP() {
    configTzTime(PH_TZ_INFO, "pool.ntp.org", "time.nist.gov");
  }

  // Call from companion app local sync (Phase 2) or bench testing
  void syncTimeFromEpoch(time_t epoch) {
    if (epoch < MIN_VALID_EPOCH) return;
    struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
    settimeofday(&tv, nullptr);
    _dirty = true;
  }

  // Feed live real power from your MCP3208 / NILM calculation
  // Runs even while stealthOff == true so billing has zero blind spots
  void addPowerSample(float watts, uint32_t elapsedMs) {
    if (watts <= 0.0f || elapsedMs == 0) return;
    double deltaKwh = ((double)watts * ((double)elapsedMs / 3600000.0)) / 1000.0;
    currKwh  += deltaKwh;
    todayKwh += deltaKwh;
    _dirty = true;
  }

  // Optional Month-1 starting kWh offset (e.g., from companion app onboarding)
  void applyStartingOffsetKwh(double offsetKwh) {
    if (offsetKwh < 0.0) return;
    currKwh += offsetKwh;
    saveAllToNVS();
  }

  void setTariff(float newTariff) {
    if (newTariff <= 0.0f) return;
    tariffPhp = newTariff;
    saveAllToNVS();
  }

  double getCurrentBillPhp() const { return currKwh * tariffPhp; }
  double getPrevBillPhp()    const { return prevKwh * tariffPhp; }
  double getTodayBillPhp()   const { return todayKwh * tariffPhp; }

  // Call frequently inside loop()
  void tick(Adafruit_SSD1306 &display) {
    uint32_t nowMs = millis();

    // 1. Toast timeout
    if (menuState == TM_TOAST && (nowMs - _toastStartMs >= TOAST_DURATION_MS)) {
      menuState = TM_CLOSED;
    }

    // 2. Check midnight & automatic billing rollover once per second
    if (nowMs - _lastClockCheckMs >= 1000UL) {
      _lastClockCheckMs = nowMs;
      checkMidnightAndRollover();
    }

    // 3. Safe 15-minute NVS checkpoint (protects flash endurance)
    if (nowMs - _lastCheckpointMs >= CHECKPOINT_INTERVAL_MS) {
      _lastCheckpointMs = nowMs;
      if (_dirty) {
        saveCheckpointToNVS();
      }
    }

    // 4. Optional OLED auto-sleep to extend panel lifespan
    if (!stealthOff && !oledAsleep && (nowMs - _lastActivityMs >= OLED_AUTOSLEEP_MS)) {
      sleepOledOnly(display);
    }
  }

  // ===================== STEALTH POWER OFF & WAKE =====================
  // Called from Long-Press Green -> "4. Power Off"
  void setStealthPowerOff(bool enable, Adafruit_SSD1306 &display) {
    stealthOff = enable;
    if (enable) {
      oledAsleep = true;
      menuState  = TM_CLOSED;
      display.ssd1306_command(SSD1306_DISPLAYOFF);
      turnOffStatusLeds();
      saveCheckpointToNVS(); // Save progress immediately before going dark
    } else {
      wakeDisplay(display);
    }
  }

  // Call on ANY button or keypad press; returns true if the press only woke the screen
  bool handleUserWake(Adafruit_SSD1306 &display) {
    _lastActivityMs = millis();
    if (stealthOff || oledAsleep) {
      stealthOff = false;
      wakeDisplay(display);
      return true; // Consume first press so it doesn't trigger an unintended action
    }
    return false;
  }

  // ===================== LONG-PRESS BLUE MENU =====================
  void openTrackingMenu() {
    menuState  = TM_MAIN_LIST;
    menuCursor = 0;
    _inputLen  = 0;
    _inputBuf[0] = '\0';
  }

  bool isMenuOpen() const { return menuState != TM_CLOSED; }

  // Feed 4x4 keypad keys ('0'-'9', '*', '#', 'A'-'D') while isMenuOpen() == true
  void handleKeypadInput(char key) {
    if (key == 0 || menuState == TM_CLOSED || menuState == TM_TOAST) return;
    _lastActivityMs = millis();

    if (menuState == TM_MAIN_LIST) {
      if (key == '1')      { menuCursor = 0; enterSelectedMenuItem(); }
      else if (key == '2') { menuCursor = 1; enterSelectedMenuItem(); }
      else if (key == '3') { menuCursor = 2; enterSelectedMenuItem(); }
      else if (key == '4') { menuCursor = 3; enterSelectedMenuItem(); }
      else if (key == 'A') { menuCursor = (menuCursor + 3) % 4; } // Up
      else if (key == 'B') { menuCursor = (menuCursor + 1) % 4; } // Down
      else if (key == '#') { enterSelectedMenuItem(); }
      else if (key == '*') { menuState = TM_CLOSED; }
      return;
    }

    if (menuState == TM_INPUT_DAY || menuState == TM_INPUT_INTERVAL) {
      if (key >= '0' && key <= '9') {
        if (_inputLen < 2) {
          _inputBuf[_inputLen++] = key;
          _inputBuf[_inputLen]   = '\0';
        }
      } else if (key == '*') {
        if (_inputLen > 0) {
          _inputBuf[--_inputLen] = '\0'; // Backspace
        } else {
          menuState = TM_MAIN_LIST;      // Return to list
        }
      } else if (key == '#') {
        int val = atoi(_inputBuf);
        if (menuState == TM_INPUT_DAY) {
          if (val >= 1 && val <= 31) {
            setDayOfMonthMode((uint8_t)val);
            showToast("Day of Month", val);
          } else {
            showToastText("Invalid (1-31)");
          }
        } else {
          if (val >= 1 && val <= 99) {
            setEveryNDaysMode((uint8_t)val);
            showToast("Every N Days", val);
          } else {
            showToastText("Invalid (1-99)");
          }
        }
      }
      return;
    }

    if (menuState == TM_CONFIRM_ARRIVED) {
      if (key == '#') {
        triggerBillArrived();
        showToast("Locked Day", billDay);
      } else if (key == '*') {
        menuState = TM_MAIN_LIST;
      }
    }
  }

  // Optional navigation using your dedicated 4 buttons while menu is open
  void handleNavUp()      { if (menuState == TM_MAIN_LIST) menuCursor = (menuCursor + 3) % 4; }
  void handleNavDown()    { if (menuState == TM_MAIN_LIST) menuCursor = (menuCursor + 1) % 4; }
  void handleNavConfirm() { handleKeypadInput('#'); }
  void handleNavBack()    { handleKeypadInput('*'); }

  // ===================== TRACKING MODE SETTERS ("LAST-UPDATED WINS") =====================
  void setDayOfMonthMode(uint8_t day) {
    billDay   = constrain(day, 1, 31);
    trackMode = MODE_DAY_OF_MONTH;

    // Prevent immediate wipe if the newly chosen day already passed this month
    struct tm t;
    if (getValidLocalTime(t)) {
      int year = t.tm_year + 1900;
      int mon  = t.tm_mon + 1;
      int eff  = min((int)billDay, daysInMonth(year, mon));
      lastRollYm = (t.tm_mday >= eff) ? (year * 100 + mon) : prevYearMonth(year, mon);
    }
    saveAllToNVS();
  }

  void setEveryNDaysMode(uint8_t days) {
    intervalDays       = constrain(days, 1, 99);
    trackMode          = MODE_EVERY_N_DAYS;
    intervalStartEpoch = (int64_t)time(nullptr);
    saveAllToNVS();
  }

  void triggerBillArrived() {
    performRollover();
    trackMode = MODE_RHYTHM_LOCK;

    struct tm t;
    if (getValidLocalTime(t)) {
      int year   = t.tm_year + 1900;
      int mon    = t.tm_mon + 1;
      billDay    = (uint8_t)t.tm_mday;
      lastRollYm = year * 100 + mon; // Marks this month rolled so auto-timer won't double-reset
    }
    saveAllToNVS();
  }

  void resetTrackingToDefault() {
    setDayOfMonthMode(DEFAULT_BILL_DAY);
  }

  // ===================== OLED RENDERERS (128x64) =====================
  void drawElectricityCostsScreen(Adafruit_SSD1306 &display) {
    if (stealthOff || oledAsleep) return;
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);

    // Header bar
    display.setTextSize(1);
    display.setCursor(0, 0);
    display.print(F("CURRENT BILL"));

    // Active mode badge on top-right (e.g., [D24], [30d], [L24])
    char badge[10];
    if (trackMode == MODE_EVERY_N_DAYS) {
      snprintf(badge, sizeof(badge), "[%ud]", intervalDays);
    } else if (trackMode == MODE_RHYTHM_LOCK) {
      snprintf(badge, sizeof(badge), "[L%u]", billDay);
    } else {
      snprintf(badge, sizeof(badge), "[D%u]", billDay);
    }
    int16_t badgeX = 128 - (strlen(badge) * 6);
    display.setCursor(badgeX, 0);
    display.print(badge);
    display.drawFastHLine(0, 9, 128, SSD1306_WHITE);

    // Hero number: Live Current Bill (TextSize 2 -> fits up to P99,999.99)
    char buf[16];
    formatPeso(buf, sizeof(buf), getCurrentBillPhp(), true);
    display.setTextSize(2);
    display.setCursor(0, 12);
    display.print(buf);

    display.drawFastHLine(0, 31, 128, SSD1306_WHITE);

    // Supporting rows (TextSize 1)
    display.setTextSize(1);

    formatPeso(buf, sizeof(buf), getTodayBillPhp(), false);
    display.setCursor(0, 35);
    display.print(F("Today: "));
    display.print(buf);

    display.setCursor(0, 45);
    display.print(F("Prev : "));
    if (hasPrev) {
      formatPeso(buf, sizeof(buf), getPrevBillPhp(), false);
      display.print(buf);
    } else {
      display.print(F("--"));
    }

    display.setCursor(0, 55);
    display.printf("Rate : P%.2f/kWh", tariffPhp);

    display.display();
  }

  void drawTrackingMenu(Adafruit_SSD1306 &display) {
    if (stealthOff || oledAsleep || menuState == TM_CLOSED) return;
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);
    display.setTextSize(1);

    if (menuState == TM_MAIN_LIST) {
      display.setCursor(0, 0);
      display.print(F("SETUP TRACKING (*=Act)"));
      display.drawFastHLine(0, 9, 128, SSD1306_WHITE);

      char lines[4][24];
      snprintf(lines[0], sizeof(lines[0]), "1.Day of Mo [%u]%s",
               billDay, (trackMode == MODE_DAY_OF_MONTH) ? "*" : "");
      snprintf(lines[1], sizeof(lines[1]), "2.Every #d  [%u]%s",
               intervalDays, (trackMode == MODE_EVERY_N_DAYS) ? "*" : "");
      snprintf(lines[2], sizeof(lines[2]), "3.Bill Arrived%s",
               (trackMode == MODE_RHYTHM_LOCK) ? " *" : "");
      snprintf(lines[3], sizeof(lines[3]), "4.Reset Default");

      for (uint8_t i = 0; i < 4; i++) {
        int y = 13 + (i * 11);
        if (i == menuCursor) {
          display.fillRect(0, y - 1, 128, 10, SSD1306_WHITE);
          display.setTextColor(SSD1306_BLACK);
        } else {
          display.setTextColor(SSD1306_WHITE);
        }
        display.setCursor(2, y);
        display.print(lines[i]);
      }
      display.setTextColor(SSD1306_WHITE);
      display.setCursor(0, 56);
      display.print(F("#:Select  *:Exit"));
    }
    else if (menuState == TM_INPUT_DAY || menuState == TM_INPUT_INTERVAL) {
      display.setCursor(0, 0);
      display.print(menuState == TM_INPUT_DAY ? F("SET DAY OF MONTH") : F("SET EVERY # DAYS"));
      display.drawFastHLine(0, 9, 128, SSD1306_WHITE);

      display.setCursor(0, 15);
      display.print(menuState == TM_INPUT_DAY ? F("Range: 1 - 31") : F("Range: 1 - 99"));

      display.setTextSize(2);
      display.setCursor(0, 29);
      display.print(F("> "));
      display.print(_inputLen > 0 ? _inputBuf : "_");

      display.setTextSize(1);
      display.setCursor(0, 54);
      display.print(F("#:Save   *:Back"));
    }
    else if (menuState == TM_CONFIRM_ARRIVED) {
      display.setCursor(0, 0);
      display.print(F("BILL ARRIVED TODAY?"));
      display.drawFastHLine(0, 9, 128, SSD1306_WHITE);

      display.setCursor(0, 15);
      display.print(F("Moves Current -> Prev"));
      display.setCursor(0, 26);
      display.print(F("and locks today's"));
      display.setCursor(0, 36);
      display.print(F("date for next months."));

      display.setCursor(0, 54);
      display.print(F("#:Confirm  *:Cancel"));
    }
    else if (menuState == TM_TOAST) {
      display.drawRect(4, 16, 120, 32, SSD1306_WHITE);
      display.setCursor(12, 28);
      display.print(_toastMsg);
    }

    display.display();
  }

private:
  static constexpr const char* NVS_NS = "cat_bill";
  Preferences _prefs;

  int      _pinR = -1, _pinG = -1, _pinB = -1;
  bool     _ledActiveHigh    = true;
  bool     _dirty            = false;
  uint32_t _lastCheckpointMs = 0;
  uint32_t _lastClockCheckMs = 0;
  uint32_t _lastActivityMs   = 0;
  uint32_t _toastStartMs     = 0;

  char     _inputBuf[4]      = {0};
  uint8_t  _inputLen         = 0;
  char     _toastMsg[22]     = {0};

  void enterSelectedMenuItem() {
    _inputLen = 0;
    _inputBuf[0] = '\0';
    if (menuCursor == 0)      menuState = TM_INPUT_DAY;
    else if (menuCursor == 1) menuState = TM_INPUT_INTERVAL;
    else if (menuCursor == 2) menuState = TM_CONFIRM_ARRIVED;
    else if (menuCursor == 3) {
      resetTrackingToDefault();
      showToast("Default: Day", billDay);
    }
  }

  void showToast(const char* prefix, int value) {
    snprintf(_toastMsg, sizeof(_toastMsg), "%s %d", prefix, value);
    _toastStartMs = millis();
    menuState = TM_TOAST;
  }

  void showToastText(const char* msg) {
    snprintf(_toastMsg, sizeof(_toastMsg), "%s", msg);
    _toastStartMs = millis();
    menuState = TM_TOAST;
  }

  void performRollover() {
    prevKwh = currKwh;
    hasPrev = true;
    currKwh = 0.0;
  }

  void checkMidnightAndRollover() {
    struct tm t;
    if (!getValidLocalTime(t)) return;

    int year = t.tm_year + 1900;
    int mon  = t.tm_mon + 1;

    // 1. Midnight reset for "Today" cost
    int32_t currentYday = year * 1000 + t.tm_yday;
    if (todayYday == 0) {
      todayYday = currentYday;
    } else if (currentYday != todayYday) {
      todayKwh  = 0.0;
      todayYday = currentYday;
      saveCheckpointToNVS();
    }

    // 2. Billing cycle rollover
    if (trackMode == MODE_DAY_OF_MONTH || trackMode == MODE_RHYTHM_LOCK) {
      int32_t currentYm = year * 100 + mon;
      int effDay = min((int)billDay, daysInMonth(year, mon));

      // Initialize first-ever boot without triggering a false rollover
      if (lastRollYm == 0) {
        lastRollYm = (t.tm_mday >= effDay) ? currentYm : prevYearMonth(year, mon);
        saveAllToNVS();
        return;
      }

      if (currentYm > lastRollYm && t.tm_mday >= effDay) {
        performRollover();
        lastRollYm = currentYm;
        saveAllToNVS();
      }
    } else if (trackMode == MODE_EVERY_N_DAYS) {
      int64_t now = (int64_t)time(nullptr);
      int64_t periodSec = (int64_t)intervalDays * 86400LL;

      if (intervalStartEpoch < MIN_VALID_EPOCH) {
        intervalStartEpoch = now;
        saveAllToNVS();
        return;
      }

      if (now >= intervalStartEpoch + periodSec) {
        performRollover();
        int64_t steps = (now - intervalStartEpoch) / periodSec;
        intervalStartEpoch += steps * periodSec;
        saveAllToNVS();
      }
    }
  }

  // ===================== NVS STORAGE =====================
  void loadFromNVS() {
    _prefs.begin(NVS_NS, true); // Read-only open
    currKwh            = _prefs.getDouble("currKwh", 0.0);
    prevKwh            = _prefs.getDouble("prevKwh", 0.0);
    todayKwh           = _prefs.getDouble("todayKwh", 0.0);
    hasPrev            = _prefs.getBool("hasPrev", false);
    tariffPhp          = _prefs.getFloat("tariff", DEFAULT_TARIFF_PHP);
    trackMode          = _prefs.getUChar("tMode", MODE_DAY_OF_MONTH);
    billDay            = _prefs.getUChar("billDay", DEFAULT_BILL_DAY);
    intervalDays       = _prefs.getUChar("intDays", DEFAULT_INTERVAL_DAYS);
    intervalStartEpoch = _prefs.getLong64("intStart", 0);
    lastRollYm         = _prefs.getInt("lastRollYm", 0);
    todayYday          = _prefs.getInt("todayYday", 0);
    cloudSyncEnabled   = _prefs.getBool("cloudSync", false);
    int64_t savedEpoch = _prefs.getLong64("lastEpoch", 0);
    _prefs.end();

    // Brownout clock recovery if system clock reset to 1970
    if ((int64_t)time(nullptr) < MIN_VALID_EPOCH && savedEpoch >= MIN_VALID_EPOCH) {
      struct timeval tv = { .tv_sec = (time_t)savedEpoch, .tv_usec = 0 };
      settimeofday(&tv, nullptr);
    }
  }

  void saveCheckpointToNVS() {
    _prefs.begin(NVS_NS, false);
    _prefs.putDouble("currKwh", currKwh);
    _prefs.putDouble("todayKwh", todayKwh);
    _prefs.putInt("todayYday", todayYday);
    int64_t now = (int64_t)time(nullptr);
    if (now >= MIN_VALID_EPOCH) {
      _prefs.putLong64("lastEpoch", now);
    }
    _prefs.end();
    _dirty = false;
  }

  void saveAllToNVS() {
    _prefs.begin(NVS_NS, false);
    _prefs.putDouble("currKwh", currKwh);
    _prefs.putDouble("prevKwh", prevKwh);
    _prefs.putDouble("todayKwh", todayKwh);
    _prefs.putBool("hasPrev", hasPrev);
    _prefs.putFloat("tariff", tariffPhp);
    _prefs.putUChar("tMode", trackMode);
    _prefs.putUChar("billDay", billDay);
    _prefs.putUChar("intDays", intervalDays);
    _prefs.putLong64("intStart", intervalStartEpoch);
    _prefs.putInt("lastRollYm", lastRollYm);
    _prefs.putInt("todayYday", todayYday);
    _prefs.putBool("cloudSync", cloudSyncEnabled);
    int64_t now = (int64_t)time(nullptr);
    if (now >= MIN_VALID_EPOCH) {
      _prefs.putLong64("lastEpoch", now);
    }
    _prefs.end();
    _dirty = false;
  }

  // ===================== HELPERS =====================
  void sleepOledOnly(Adafruit_SSD1306 &display) {
    oledAsleep = true;
    display.ssd1306_command(SSD1306_DISPLAYOFF);
  }

  void wakeDisplay(Adafruit_SSD1306 &display) {
    oledAsleep = false;
    display.ssd1306_command(SSD1306_DISPLAYON);
  }

  void turnOffStatusLeds() {
    int offState = _ledActiveHigh ? LOW : HIGH;
    if (_pinR >= 0) digitalWrite(_pinR, offState);
    if (_pinG >= 0) digitalWrite(_pinG, offState);
    if (_pinB >= 0) digitalWrite(_pinB, offState);
  }

  static bool getValidLocalTime(struct tm &t) {
    time_t now = time(nullptr);
    if (now < MIN_VALID_EPOCH) return false;
    localtime_r(&now, &t);
    return true;
  }

  static int daysInMonth(int year, int month1to12) {
    static const uint8_t days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (month1to12 == 2) {
      bool leap = ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);
      return leap ? 29 : 28;
    }
    return days[constrain(month1to12, 1, 12) - 1];
  }

  static int32_t prevYearMonth(int year, int month1to12) {
    if (month1to12 <= 1) return (int32_t)(year - 1) * 100 + 12;
    return (int32_t)year * 100 + (month1to12 - 1);
  }

  static void formatPeso(char* out, size_t len, double pesos, bool compactHero) {
    if (pesos < 0.0) pesos = 0.0;
    long whole = (long)pesos;
    int cents  = (int)((pesos - whole) * 100.0 + 0.5);
    if (cents >= 100) { whole++; cents = 0; }

    if (compactHero && whole >= 100000) {
      snprintf(out, len, "P%ld,%03ld", whole / 1000, whole % 1000);
    } else if (whole >= 1000) {
      snprintf(out, len, "P%ld,%03ld.%02d", whole / 1000, whole % 1000, cents);
    } else {
      snprintf(out, len, "P%ld.%02d", whole, cents);
    }
  }
};