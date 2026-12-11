#include "InputControl.h"
#include "AppState.h"
#include "Billing.h"
#include "DisplayUI.h"
#include "LocalSync.h"
#include <esp_timer.h>
#include <time.h>
#include <string.h>
#include <stdlib.h>

static volatile int8_t  pendingMode  = -1;
static volatile int64_t lastBtnIrqUs = 0;

static volatile bool pendingPowerLongPress = false;
static volatile bool pendingBtn1ShortPress = false;
static uint16_t btn1HeldTicks = 0;
static bool     btn1LongFired = false;

static volatile bool pendingTrackLongPress = false;
static volatile bool pendingBtn2ShortPress = false;
static uint16_t btn2HeldTicks = 0;
static bool     btn2LongFired = false;

static volatile bool pendingResetLongPress = false;
static volatile bool pendingBtn4ShortPress = false;
static uint16_t btn4HeldTicks = 0;
static bool     btn4LongFired = false;

static volatile char pendingKey = '\0';
static char    kpLastCandidate = '\0';
static char    kpLatchedKey    = '\0';
static uint8_t kpDebounceTicks = 0;

static void IRAM_ATTR onBtn3() {
  int64_t nowUs = esp_timer_get_time();
  if (nowUs - lastBtnIrqUs > 30000) {
    lastBtnIrqUs = nowUs;
    pendingMode = MODE_ELEC;
  }
}

static char scanKeypadMatrix() {
  char detected = '\0';
  for (int r = 0; r < 4; r++) {
    pinMode(KP_ROW_PINS[r], OUTPUT);
    digitalWrite(KP_ROW_PINS[r], LOW);
    delayMicroseconds(10);

    for (int c = 0; c < 4; c++) {
      if (digitalRead(KP_COL_PINS[c]) == LOW) {
        detected = KP_KEYMAP[r][c];
      }
    }

    pinMode(KP_ROW_PINS[r], INPUT);
    if (detected != '\0') break;
  }
  return detected;
}

static void onInputTimer(void *arg) {
  // 1. Green Power Button (BTN_1)
  bool btn1Down = (digitalRead(BTN_1) == LOW);
  if (btn1Down) {
    if (btn1HeldTicks < 60000) btn1HeldTicks++;
    if (btn1HeldTicks == 80 && !btn1LongFired) {
      btn1LongFired = true;
      pendingPowerLongPress = true;
    }
  } else {
    if (btn1HeldTicks >= 2 && !btn1LongFired) pendingBtn1ShortPress = true;
    btn1HeldTicks = 0;
    btn1LongFired = false;
  }

  // 2. Blue Costs/Tracking Button (BTN_2)
  bool btn2Down = (digitalRead(BTN_2) == LOW);
  if (btn2Down) {
    if (btn2HeldTicks < 60000) btn2HeldTicks++;
    if (btn2HeldTicks == 80 && !btn2LongFired) {
      btn2LongFired = true;
      pendingTrackLongPress = true;
    }
  } else {
    if (btn2HeldTicks >= 2 && !btn2LongFired) pendingBtn2ShortPress = true;
    btn2HeldTicks = 0;
    btn2LongFired = false;
  }

  // 3. Red Reset/Appliance Button (BTN_4)
  bool btn4Down = (digitalRead(BTN_4) == LOW);
  if (btn4Down) {
    if (btn4HeldTicks < 60000) btn4HeldTicks++;
    if (btn4HeldTicks == 80 && !btn4LongFired) {
      btn4LongFired = true;
      pendingResetLongPress = true;
    }
  } else {
    if (btn4HeldTicks >= 2 && !btn4LongFired) pendingBtn4ShortPress = true;
    btn4HeldTicks = 0;
    btn4LongFired = false;
  }

  // 4. 4x4 Matrix Keypad
  char rawKey = scanKeypadMatrix();
  if (rawKey == kpLastCandidate) {
    if (kpDebounceTicks < 1) {
      kpDebounceTicks++;
    } else if (rawKey != kpLatchedKey) {
      kpLatchedKey = rawKey;
      if (rawKey != '\0' && pendingKey == '\0') {
        pendingKey = rawKey;
      }
    }
  } else {
    kpLastCandidate = rawKey;
    kpDebounceTicks = 0;
  }
}

void initInputs() {
  pinMode(BTN_1, INPUT_PULLUP);
  pinMode(BTN_2, INPUT_PULLUP);
  pinMode(BTN_3, INPUT_PULLUP);
  pinMode(BTN_4, INPUT_PULLUP);

  for (int i = 0; i < 4; i++) {
    pinMode(KP_ROW_PINS[i], INPUT);
    if (KP_COL_PINS[i] < 34) {
      pinMode(KP_COL_PINS[i], INPUT_PULLUP);
    } else {
      pinMode(KP_COL_PINS[i], INPUT);
    }
  }

  attachInterrupt(digitalPinToInterrupt(BTN_3), onBtn3, FALLING);

  const esp_timer_create_args_t inputTimerArgs = {
    .callback = &onInputTimer,
    .arg = nullptr,
    .dispatch_method = ESP_TIMER_TASK,
    .name = "input_scan"
  };
  esp_timer_handle_t inputTimer;
  esp_timer_create(&inputTimerArgs, &inputTimer);
  esp_timer_start_periodic(inputTimer, 10000);
}

void clearPendingInputs() {
  pendingBtn1ShortPress = false;
  pendingPowerLongPress = false;
  pendingBtn2ShortPress = false;
  pendingTrackLongPress = false;
  pendingBtn4ShortPress = false;
  pendingResetLongPress = false;
  pendingMode = -1;
  pendingKey = '\0';
}

static void startKeypadEntry(KeypadAction action, char initialDigit = '\0') {
  kpAction = action;
  kpLen = 0;
  kpBuffer[0] = '\0';
  if (initialDigit != '\0') {
    if (initialDigit == '*') {
      kpBuffer[kpLen++] = '0';
      kpBuffer[kpLen++] = '.';
    } else {
      kpBuffer[kpLen++] = initialDigit;
    }
    kpBuffer[kpLen] = '\0';
  }
}

void handleKeyPress(char key) {
  Serial.printf("{\"key\":\"%c\"}\n", key);

  if (kpAction == KP_TOAST) {
    kpAction = KP_NONE;
    currentMode = MODE_COSTS;
    return;
  }

  if (kpAction == KP_TRACK_MENU) {
    if (key == '1') {
      startKeypadEntry(KP_TRACK_DAY);
    } else if (key == '2') {
      startKeypadEntry(KP_TRACK_INTERVAL);
    } else if (key == '3') {
      kpAction = KP_TRACK_ARRIVED;
    } else if (key == '4') {
      resetTrackingToDefault();
      char msg[22];
      snprintf(msg, sizeof(msg), "Day of Month: %u", billDay);
      showToast("RESET TO DEFAULT", msg);
    } else if (key == 'C') {
      kpAction = KP_NONE;
    }
    return;
  }

  if (kpAction == KP_TRACK_DAY || kpAction == KP_TRACK_INTERVAL) {
    if (key >= '0' && key <= '9') {
      if (kpLen < 2) {
        kpBuffer[kpLen++] = key;
        kpBuffer[kpLen] = '\0';
      }
    } else if (key == 'D') {
      if (kpLen > 0) kpBuffer[--kpLen] = '\0';
    } else if (key == 'C') {
      kpLen = 0;
      kpBuffer[0] = '\0';
      kpAction = KP_TRACK_MENU;
    } else if (key == '#') {
      int val = atoi(kpBuffer);
      char msg[22];
      if (kpAction == KP_TRACK_DAY) {
        if (kpLen > 0 && val >= 1 && val <= 31) {
          setDayOfMonthMode((uint8_t)val);
          snprintf(msg, sizeof(msg), "Day of Month: %d", val);
          showToast("TRACKING SAVED", msg);
        } else {
          showToast("INVALID DAY", "Enter 1 - 31");
        }
      } else {
        if (kpLen > 0 && val >= 1 && val <= 99) {
          setEveryNDaysMode((uint8_t)val);
          snprintf(msg, sizeof(msg), "Every %d Days", val);
          showToast("TRACKING SAVED", msg);
        } else {
          showToast("INVALID DAYS", "Enter 1 - 99");
        }
      }
      kpLen = 0;
      kpBuffer[0] = '\0';
    }
    return;
  }

  if (kpAction == KP_TRACK_ARRIVED) {
    if (key == '#') {
      triggerBillArrived();
      struct tm t;
      char msg[22];
      if (getValidLocalTime(t)) {
        snprintf(msg, sizeof(msg), "Locked to Day %u", billDay);
      } else {
        snprintf(msg, sizeof(msg), "New Cycle Started");
      }
      showToast("BILL ROLLED OVER", msg);
    } else if (key == 'C') {
      kpAction = KP_TRACK_MENU;
    }
    return;
  }

  if (kpAction == KP_POWER_MENU) {
    if (key == '1')      triggerDeviceRestart();
    else if (key == '2') enterDisplaySleep();
    else if (key == '3') kpAction = KP_SYS_INFO;
    else if (key == '4') enterSoftPowerOff();
    else if (key == '5') kpAction = KP_WIFI_PORTAL;
    else if (key == 'C') kpAction = KP_NONE;
    return;
  }

  if (kpAction == KP_WIFI_PORTAL) {
    if (key == '1') {
      forceSoftApSetupMode();
      showToast("WIFI PORTAL ON", "192.168.4.1");
    } else if (key == '2') {
      disableSoftApSetupMode();
      showToast("WIFI PORTAL OFF", "Hotspot Closed");
    } else if (key == 'C') {
      kpAction = KP_POWER_MENU;
    }
    return;
  }

  if (kpAction == KP_SYS_INFO) {
    if (key == 'C' || key == 'D') kpAction = KP_NONE;
    return;
  }

  if (kpAction == KP_CONFIRM_ZERO) {
    if (key == '1') {
      resetTodaySessionData();
      kpAction = KP_NONE;
    } else if (key == '2') {
      resetAllFactoryData();
      kpAction = KP_NONE;
      currentMode = MODE_LIVE;
    } else if (key == 'C') {
      kpAction = KP_NONE;
    }
    return;
  }

  if (key == 'A') { startKeypadEntry(KP_EDIT_RATE);   return; }
  if (key == 'B') { startKeypadEntry(KP_EDIT_BUDGET); return; }
  if (key == 'C') {
    if (kpAction != KP_NONE) {
      kpAction = KP_NONE;
      kpLen = 0;
      kpBuffer[0] = '\0';
    } else {
      budgetAlertMuted = true;
    }
    return;
  }

  if (kpAction == KP_NONE) {
    if (key == '#') {
      currentMode = (currentMode + 1) % 4;
    } else if ((key >= '0' && key <= '9') || key == '*') {
      startKeypadEntry(KP_EDIT_RATE, key);
    }
    return;
  }

  if (key >= '0' && key <= '9') {
    if (kpLen < 8) {
      kpBuffer[kpLen++] = key;
      kpBuffer[kpLen] = '\0';
    }
  } else if (key == '*') {
    if (strchr(kpBuffer, '.') == nullptr && kpLen < 7) {
      if (kpLen == 0) kpBuffer[kpLen++] = '0';
      kpBuffer[kpLen++] = '.';
      kpBuffer[kpLen] = '\0';
    }
  } else if (key == 'D') {
    if (kpLen > 0) kpBuffer[--kpLen] = '\0';
  } else if (key == '#') {
    if (kpLen > 0) {
      float entered = atof(kpBuffer);
      if (kpAction == KP_EDIT_RATE && entered > 0.0f && entered <= 200.0f) {
        ratePhpPerKwh = entered;
        todayCostPhp = (float)(todayKwh * (double)ratePhpPerKwh);
        prefs.putFloat("rate", ratePhpPerKwh);
        currentMode = MODE_COSTS;
      } else if (kpAction == KP_EDIT_BUDGET && entered >= 0.0f && entered <= 50000.0f) {
        dailyBudgetPhp = entered;
        budgetAlertMuted = false;
        prefs.putFloat("budget", dailyBudgetPhp);
        currentMode = MODE_LIVE;
      }
    }
    kpAction = KP_NONE;
    kpLen = 0;
    kpBuffer[0] = '\0';
  }
}

void processInputs(unsigned long nowMs) {
  if (pendingPowerLongPress) {
    pendingPowerLongPress = false;
    pendingBtn1ShortPress = false;

    if (!devicePoweredOn) {
      powerOnDevice();
      renderOLED();
      lastDisplayMs = millis();
    } else {
      wakeDisplay();
      kpAction = (kpAction == KP_POWER_MENU) ? KP_NONE : KP_POWER_MENU;
      renderOLED();
      lastDisplayMs = millis();
    }
  }

  if (!devicePoweredOn) {
    pendingBtn1ShortPress = false;
    pendingBtn2ShortPress = false;
    pendingTrackLongPress = false;
    pendingBtn4ShortPress = false;
    pendingResetLongPress = false;
    pendingMode = -1;
    pendingKey = '\0';
    return;
  }

  if (kpAction == KP_TOAST && (nowMs - toastStartMs >= TOAST_DURATION_MS)) {
    kpAction = KP_NONE;
    currentMode = MODE_COSTS;
    renderOLED();
    lastDisplayMs = nowMs;
  }

  if (pendingTrackLongPress) {
    pendingTrackLongPress = false;
    pendingBtn2ShortPress = false;
    wakeDisplay();
    if (kpAction == KP_TRACK_MENU || kpAction == KP_TRACK_DAY ||
        kpAction == KP_TRACK_INTERVAL || kpAction == KP_TRACK_ARRIVED) {
      kpAction = KP_NONE;
    } else {
      kpLen = 0;
      kpBuffer[0] = '\0';
      kpAction = KP_TRACK_MENU;
    }
    renderOLED();
    lastDisplayMs = millis();
  }

  if (pendingBtn2ShortPress) {
    pendingBtn2ShortPress = false;
    wakeDisplay();
    kpAction = KP_NONE;
    currentMode = MODE_COSTS;
    renderOLED();
    lastDisplayMs = millis();
  }

  if (pendingResetLongPress) {
    pendingResetLongPress = false;
    pendingBtn4ShortPress = false;
    wakeDisplay();
    if (kpAction == KP_CONFIRM_ZERO) {
      kpAction = KP_NONE;
    } else {
      kpLen = 0;
      kpBuffer[0] = '\0';
      kpAction = KP_CONFIRM_ZERO;
    }
    renderOLED();
    lastDisplayMs = millis();
  }

  if (pendingBtn4ShortPress) {
    pendingBtn4ShortPress = false;
    wakeDisplay();
    kpAction = KP_NONE;
    currentMode = MODE_NILM;
    renderOLED();
    lastDisplayMs = millis();
  }

  if (pendingBtn1ShortPress) {
    pendingBtn1ShortPress = false;
    wakeDisplay();
    kpAction = KP_NONE;
    currentMode = MODE_LIVE;
    renderOLED();
    lastDisplayMs = millis();
  }

  int8_t requestedMode = pendingMode;
  if (requestedMode != -1) {
    pendingMode = -1;
    wakeDisplay();
    kpAction = KP_NONE;
    currentMode = (uint8_t)requestedMode;
    renderOLED();
    lastDisplayMs = millis();
  }

  char pressedKey = pendingKey;
  if (pressedKey != '\0') {
    pendingKey = '\0';
    if (displayAsleep) {
      wakeDisplay();
    } else {
      lastUserActivityMs = millis();
      handleKeyPress(pressedKey);
    }
    renderOLED();
    lastDisplayMs = millis();
  }

  if (!displayAsleep && (millis() - lastUserActivityMs >= OLED_AUTOSLEEP_MS)) {
    enterDisplaySleep();
  }
}
