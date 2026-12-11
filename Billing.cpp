#include "Billing.h"
#include "AppState.h"
#include "StorageFS.h"
#include <WiFi.h>
#include <sys/time.h>

double getCurrentBillPhp() {
  return currBillKwh * (double)ratePhpPerKwh;
}

bool getValidLocalTime(struct tm &t) {
  time_t now = time(nullptr);
  if ((int64_t)now < MIN_VALID_EPOCH) return false;
  localtime_r(&now, &t);
  return true;
}

int daysInMonth(int year, int month1to12) {
  static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month1to12 == 2) {
    bool leap = ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);
    return leap ? 29 : 28;
  }
  return days[constrain(month1to12, 1, 12) - 1];
}

int32_t prevYearMonth(int year, int month1to12) {
  if (month1to12 <= 1) return (int32_t)(year - 1) * 100 + 12;
  return (int32_t)year * 100 + (month1to12 - 1);
}

void syncTimeFromEpoch(time_t epoch) {
  if ((int64_t)epoch < MIN_VALID_EPOCH) return;
  struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
  settimeofday(&tv, nullptr);
  billingDirty = true;
}

void saveBillingCheckpointToNVS() {
  prefs.putDouble("currKwh", currBillKwh);
  prefs.putDouble("todayKwh", todayKwh);
  prefs.putInt("todayYday", todayYday);
  int64_t now = (int64_t)time(nullptr);
  if (now >= MIN_VALID_EPOCH) {
    prefs.putLong64("lastEpoch", now);
  }
  billingDirty = false;
}

void saveAllBillingToNVS() {
  prefs.putFloat("rate", ratePhpPerKwh);
  prefs.putFloat("budget", dailyBudgetPhp);
  prefs.putDouble("currKwh", currBillKwh);
  prefs.putDouble("prevKwh", prevBillKwh);
  prefs.putDouble("prevPhp", prevBillPhp);
  prefs.putDouble("todayKwh", todayKwh);
  prefs.putBool("hasPrev", hasPrevBill);
  prefs.putUChar("tMode", trackMode);
  prefs.putUChar("billDay", billDay);
  prefs.putUChar("intDays", intervalDays);
  prefs.putLong64("intStart", intervalStartEpoch);
  prefs.putInt("lastRollYm", lastRollYm);
  prefs.putInt("todayYday", todayYday);
  prefs.putBool("cloudSync", cloudSyncEnabled);
  int64_t now = (int64_t)time(nullptr);
  if (now >= MIN_VALID_EPOCH) {
    prefs.putLong64("lastEpoch", now);
  }
  billingDirty = false;
}

void loadAllBillingFromNVS() {
  ratePhpPerKwh      = prefs.getFloat("rate", DEFAULT_RATE_PHP);
  dailyBudgetPhp     = prefs.getFloat("budget", 0.0f);
  currBillKwh        = prefs.getDouble("currKwh", 0.0);
  prevBillKwh        = prefs.getDouble("prevKwh", 0.0);
  prevBillPhp        = prefs.getDouble("prevPhp", 0.0);
  todayKwh           = prefs.getDouble("todayKwh", 0.0);
  hasPrevBill        = prefs.getBool("hasPrev", false);
  trackMode          = prefs.getUChar("tMode", TRACK_DAY_OF_MONTH);
  billDay            = constrain(prefs.getUChar("billDay", DEFAULT_BILL_DAY), (uint8_t)1, (uint8_t)31);
  intervalDays       = constrain(prefs.getUChar("intDays", DEFAULT_INTERVAL_DAYS), (uint8_t)1, (uint8_t)99);
  intervalStartEpoch = prefs.getLong64("intStart", 0);
  lastRollYm         = prefs.getInt("lastRollYm", 0);
  todayYday          = prefs.getInt("todayYday", 0);
  cloudSyncEnabled   = prefs.getBool("cloudSync", false);
  int64_t savedEpoch = prefs.getLong64("lastEpoch", 0);

  todayCostPhp = (float)(todayKwh * (double)ratePhpPerKwh);

  if ((int64_t)time(nullptr) < MIN_VALID_EPOCH && savedEpoch >= MIN_VALID_EPOCH) {
    struct timeval tv = { .tv_sec = (time_t)savedEpoch, .tv_usec = 0 };
    settimeofday(&tv, nullptr);
  }
}

void performBillRollover() {
  prevBillKwh = currBillKwh;
  prevBillPhp = currBillKwh * (double)ratePhpPerKwh;
  hasPrevBill = true;
  currBillKwh = 0.0;
}

void setDayOfMonthMode(uint8_t day) {
  billDay   = constrain(day, (uint8_t)1, (uint8_t)31);
  trackMode = TRACK_DAY_OF_MONTH;

  struct tm t;
  if (getValidLocalTime(t)) {
    int year = t.tm_year + 1900;
    int mon  = t.tm_mon + 1;
    int eff  = min((int)billDay, daysInMonth(year, mon));
    lastRollYm = (t.tm_mday >= eff) ? (year * 100 + mon) : prevYearMonth(year, mon);
  }
  saveAllBillingToNVS();
}

void setEveryNDaysMode(uint8_t days) {
  intervalDays       = constrain(days, (uint8_t)1, (uint8_t)99);
  trackMode          = TRACK_EVERY_N_DAYS;
  intervalStartEpoch = (int64_t)time(nullptr);
  saveAllBillingToNVS();
}

void triggerBillArrived() {
  performBillRollover();
  trackMode = TRACK_RHYTHM_LOCK;

  struct tm t;
  if (getValidLocalTime(t)) {
    int year   = t.tm_year + 1900;
    int mon    = t.tm_mon + 1;
    billDay    = (uint8_t)t.tm_mday;
    lastRollYm = year * 100 + mon;
  }
  saveAllBillingToNVS();
}

void resetTrackingToDefault() {
  setDayOfMonthMode(DEFAULT_BILL_DAY);
}

void checkMidnightAndRollover() {
  struct tm t;
  if (!getValidLocalTime(t)) return;

  int year = t.tm_year + 1900;
  int mon  = t.tm_mon + 1;

  // 1. Midnight reset for "Today" energy & cost + Daily LittleFS archive
  int32_t currentYday = year * 1000 + t.tm_yday;
  if (todayYday == 0) {
    todayYday = currentYday;
  } else if (currentYday != todayYday) {
    int32_t ymd = (int32_t)year * 10000 + (int32_t)mon * 100 + (int32_t)t.tm_mday;
    appendDailySummaryRecord(ymd, (int64_t)time(nullptr), todayKwh, todayCostPhp);

    todayKwh         = 0.0;
    todayCostPhp     = 0.0f;
    budgetAlertMuted = false;
    todayYday        = currentYday;
    saveBillingCheckpointToNVS();
  }

  // 2. Billing cycle rollover
  if (trackMode == TRACK_DAY_OF_MONTH || trackMode == TRACK_RHYTHM_LOCK) {
    int32_t currentYm = year * 100 + mon;
    int effDay = min((int)billDay, daysInMonth(year, mon));

    if (lastRollYm == 0) {
      lastRollYm = (t.tm_mday >= effDay) ? currentYm : prevYearMonth(year, mon);
      saveAllBillingToNVS();
      return;
    }

    if (currentYm > lastRollYm && t.tm_mday >= effDay) {
      performBillRollover();
      lastRollYm = currentYm;
      saveAllBillingToNVS();
      Serial.printf("{\"rollover\":\"CALENDAR\",\"day\":%u,\"prevPhp\":%.2f}\n",
                    billDay, prevBillPhp);
    }
  } else if (trackMode == TRACK_EVERY_N_DAYS) {
    int64_t now       = (int64_t)time(nullptr);
    int64_t periodSec = (int64_t)intervalDays * 86400LL;

    if (intervalStartEpoch < MIN_VALID_EPOCH) {
      intervalStartEpoch = now;
      saveAllBillingToNVS();
      return;
    }

    if (now >= intervalStartEpoch + periodSec) {
      performBillRollover();
      int64_t steps = (now - intervalStartEpoch) / periodSec;
      intervalStartEpoch += steps * periodSec;
      saveAllBillingToNVS();
      Serial.printf("{\"rollover\":\"INTERVAL\",\"days\":%u,\"prevPhp\":%.2f}\n",
                    intervalDays, prevBillPhp);
    }
  }
}

void billingTick(unsigned long nowMs) {
  // Automatically sync NTP time once Wi-Fi station associates
  if (wifiConnected && !ntpSynced) {
    configTzTime(PH_TZ_INFO, "pool.ntp.org", "time.nist.gov");
    ntpSynced = true;
  } else if (!wifiConnected) {
    ntpSynced = false;
  }

  // Check midnight reset & cycle rollover once per second
  if (nowMs - lastClockCheckMs >= 1000UL) {
    lastClockCheckMs = nowMs;
    checkMidnightAndRollover();
  }

  // Save flash-safe checkpoint every 15 minutes
  if (nowMs - lastCheckpointMs >= CHECKPOINT_INTERVAL_MS) {
    lastCheckpointMs = nowMs;
    if (billingDirty) {
      saveBillingCheckpointToNVS();
    }
  }
}

void showToast(const char *line1, const char *line2) {
  snprintf(toastLine1, sizeof(toastLine1), "%s", line1);
  snprintf(toastLine2, sizeof(toastLine2), "%s", line2);
  toastStartMs = millis();
  kpAction = KP_TOAST;
}

void resetTodaySessionData() {
  todayKwh = 0.0;
  todayCostPhp = 0.0f;
  budgetAlertMuted = false;
  packetCount = 0;
  lastEnergyIntegrateMs = millis();
  saveBillingCheckpointToNVS();
  Serial.println("{\"reset\":\"TODAY\"}");
}

void resetAllFactoryData() {
  // Preserve Wi-Fi credentials if set, or wipe everything cleanly while keeping device operational
  String keepSsid = prefs.getString("wifi_ssid", "");
  String keepPass = prefs.getString("wifi_pass", "");
  prefs.clear();
  if (keepSsid.length() > 0) {
    prefs.putString("wifi_ssid", keepSsid);
    prefs.putString("wifi_pass", keepPass);
  }

  clearAllHistoryFiles();

  ratePhpPerKwh      = DEFAULT_RATE_PHP;
  dailyBudgetPhp     = 0.0f;
  budgetAlertMuted   = false;
  todayKwh           = 0.0;
  todayCostPhp       = 0.0f;
  currBillKwh        = 0.0;
  prevBillKwh        = 0.0;
  prevBillPhp        = 0.0;
  hasPrevBill        = false;
  trackMode          = TRACK_DAY_OF_MONTH;
  billDay            = DEFAULT_BILL_DAY;
  intervalDays       = DEFAULT_INTERVAL_DAYS;
  intervalStartEpoch = 0;
  lastRollYm         = 0;
  todayYday          = 0;
  cloudSyncEnabled   = false;
  packetCount        = 0;
  lastEnergyIntegrateMs = millis();
  saveAllBillingToNVS();
  Serial.println("{\"reset\":\"ALL_FACTORY\"}");
}
