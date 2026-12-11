#include "StorageFS.h"
#include "AppState.h"
#include "Billing.h"
#include <FS.h>
#include <LittleFS.h>

static const char *HOURLY_FILE = "/hourly.bin";
static const char *DAILY_FILE  = "/daily.bin";
static const uint8_t RECORD_MAGIC = 0xA5;

static bool          fsReady          = false;
static double        currHourKwh      = 0.0;
static double        currHourCostPhp  = 0.0;
static float         currHourPeakW    = 0.0f;
static uint32_t      appTicks[MAX_APPLIANCES] = {0};
static int32_t       activeHourKey    = -1;
static unsigned long hourStartMs      = 0;

static void pruneOldestRecords(const char *path, size_t recSize, uint32_t maxRecords) {
  if (!fsReady || !LittleFS.exists(path)) return;
  File f = LittleFS.open(path, FILE_READ);
  if (!f) return;
  size_t totalBytes = f.size();
  uint32_t count = totalBytes / recSize;
  if (count <= maxRecords) {
    f.close();
    return;
  }

  // Drop oldest 10% of records in a single sequential pass
  uint32_t dropCount = max((uint32_t)1, maxRecords / 10);
  if (dropCount >= count) dropCount = count - maxRecords;
  size_t skipBytes = dropCount * recSize;

  const char *tmpPath = "/tmp_prune.bin";
  File out = LittleFS.open(tmpPath, FILE_WRITE);
  if (!out) {
    f.close();
    return;
  }

  f.seek(skipBytes, SeekSet);
  uint8_t buf[256];
  while (f.available()) {
    size_t n = f.read(buf, sizeof(buf));
    if (n > 0) out.write(buf, n);
  }
  f.close();
  out.close();

  LittleFS.remove(path);
  LittleFS.rename(tmpPath, path);
}

bool initStorageFS() {
  if (!LittleFS.begin(true)) {
    Serial.println("{\"storage\":\"LITTLEFS_MOUNT_FAILED\"}");
    fsReady = false;
    return false;
  }
  fsReady = true;
  hourStartMs = millis();

  // Restore any partial-hour RAM accumulator saved before reboot
  currHourKwh     = prefs.getDouble("hrKwh", 0.0);
  currHourCostPhp = prefs.getDouble("hrCost", 0.0);
  currHourPeakW   = prefs.getFloat("hrPeak", 0.0f);
  activeHourKey   = prefs.getInt("hrKey", -1);

  Serial.printf("{\"storage\":\"LITTLEFS_OK\",\"used\":%lu,\"total\":%lu}\n",
                (unsigned long)LittleFS.usedBytes(),
                (unsigned long)LittleFS.totalBytes());
  return true;
}

void recordEnergySampleForHistory(double deltaKwh, double deltaCostPhp, float watts) {
  if (deltaKwh > 0.0) {
    currHourKwh     += deltaKwh;
    currHourCostPhp += deltaCostPhp;
  }
  if (watts > currHourPeakW) {
    currHourPeakW = watts;
  }
  for (int i = 0; i < MAX_APPLIANCES; i++) {
    if (appliances[i].active) {
      appTicks[i]++;
    }
  }
}

void flushHourlyRecordNow() {
  if (!fsReady) return;
  if (currHourKwh <= 0.0 && currHourPeakW < 1.0f) return;

  uint8_t topIdx = 0xFF;
  uint32_t bestTicks = 0;
  for (int i = 0; i < MAX_APPLIANCES; i++) {
    if (appTicks[i] > bestTicks) {
      bestTicks = appTicks[i];
      topIdx = (uint8_t)i;
    }
    appTicks[i] = 0;
  }

  HourlyRecord rec;
  rec.epoch           = (int64_t)time(nullptr);
  rec.kwh             = (float)currHourKwh;
  rec.costPhp         = (float)currHourCostPhp;
  rec.peakWatts       = currHourPeakW;
  rec.topApplianceIdx = topIdx;
  rec.magic           = RECORD_MAGIC;
  rec.reserved[0]     = 0;
  rec.reserved[1]     = 0;

  if (LittleFS.usedBytes() > (LittleFS.totalBytes() * 85) / 100) {
    pruneOldestRecords(HOURLY_FILE, sizeof(HourlyRecord), MAX_HOURLY_RECORDS / 2);
  }

  File f = LittleFS.open(HOURLY_FILE, FILE_APPEND);
  if (f) {
    f.write((const uint8_t *)&rec, sizeof(HourlyRecord));
    f.close();
  }

  pruneOldestRecords(HOURLY_FILE, sizeof(HourlyRecord), MAX_HOURLY_RECORDS);

  currHourKwh     = 0.0;
  currHourCostPhp = 0.0;
  currHourPeakW   = 0.0f;
  prefs.putDouble("hrKwh", 0.0);
  prefs.putDouble("hrCost", 0.0);
  prefs.putFloat("hrPeak", 0.0f);
}

void appendDailySummaryRecord(int32_t ymd, int64_t epoch, double kwh, double costPhp) {
  if (!fsReady) return;

  DailyRecord rec;
  rec.ymd       = ymd;
  rec.epoch     = epoch;
  rec.kwh       = (float)kwh;
  rec.costPhp   = (float)costPhp;
  rec.peakWatts = currHourPeakW;

  File f = LittleFS.open(DAILY_FILE, FILE_APPEND);
  if (f) {
    f.write((const uint8_t *)&rec, sizeof(DailyRecord));
    f.close();
  }
  pruneOldestRecords(DAILY_FILE, sizeof(DailyRecord), MAX_DAILY_RECORDS);
}

void storageTick(unsigned long nowMs) {
  if (!fsReady) return;

  struct tm t;
  if (getValidLocalTime(t)) {
    int32_t hourKey = (t.tm_year + 1900) * 100000 + (t.tm_mon + 1) * 1000 + t.tm_mday * 24 + t.tm_hour;
    if (activeHourKey == -1) {
      activeHourKey = hourKey;
    } else if (hourKey != activeHourKey) {
      flushHourlyRecordNow();
      activeHourKey = hourKey;
    }
  } else {
    // Offline fallback before clock sync: flush once every 60 minutes of runtime
    if (nowMs - hourStartMs >= 3600000UL) {
      hourStartMs = nowMs;
      flushHourlyRecordNow();
    }
  }

  // Persist partial-hour state when 15-min NVS checkpoint runs
  static unsigned long lastHrSaveMs = 0;
  if (nowMs - lastHrSaveMs >= CHECKPOINT_INTERVAL_MS) {
    lastHrSaveMs = nowMs;
    prefs.putDouble("hrKwh", currHourKwh);
    prefs.putDouble("hrCost", currHourCostPhp);
    prefs.putFloat("hrPeak", currHourPeakW);
    prefs.putInt("hrKey", activeHourKey);
  }
}

void clearAllHistoryFiles() {
  currHourKwh     = 0.0;
  currHourCostPhp = 0.0;
  currHourPeakW   = 0.0f;
  activeHourKey   = -1;
  for (int i = 0; i < MAX_APPLIANCES; i++) appTicks[i] = 0;
  if (!fsReady) return;
  if (LittleFS.exists(HOURLY_FILE)) LittleFS.remove(HOURLY_FILE);
  if (LittleFS.exists(DAILY_FILE))  LittleFS.remove(DAILY_FILE);
}

uint32_t getHourlyRecordCount() {
  if (!fsReady || !LittleFS.exists(HOURLY_FILE)) return 0;
  File f = LittleFS.open(HOURLY_FILE, FILE_READ);
  if (!f) return 0;
  uint32_t cnt = f.size() / sizeof(HourlyRecord);
  f.close();
  return cnt;
}

uint32_t getDailyRecordCount() {
  if (!fsReady || !LittleFS.exists(DAILY_FILE)) return 0;
  File f = LittleFS.open(DAILY_FILE, FILE_READ);
  if (!f) return 0;
  uint32_t cnt = f.size() / sizeof(DailyRecord);
  f.close();
  return cnt;
}

bool readHourlyRecordAt(uint32_t idx, HourlyRecord &rec) {
  if (!fsReady || !LittleFS.exists(HOURLY_FILE)) return false;
  File f = LittleFS.open(HOURLY_FILE, FILE_READ);
  if (!f) return false;
  size_t offset = (size_t)idx * sizeof(HourlyRecord);
  if (offset + sizeof(HourlyRecord) > f.size()) {
    f.close();
    return false;
  }
  f.seek(offset, SeekSet);
  size_t n = f.read((uint8_t *)&rec, sizeof(HourlyRecord));
  f.close();
  return (n == sizeof(HourlyRecord) && rec.magic == RECORD_MAGIC);
}

bool readDailyRecordAt(uint32_t idx, DailyRecord &rec) {
  if (!fsReady || !LittleFS.exists(DAILY_FILE)) return false;
  File f = LittleFS.open(DAILY_FILE, FILE_READ);
  if (!f) return false;
  size_t offset = (size_t)idx * sizeof(DailyRecord);
  if (offset + sizeof(DailyRecord) > f.size()) {
    f.close();
    return false;
  }
  f.seek(offset, SeekSet);
  size_t n = f.read((uint8_t *)&rec, sizeof(DailyRecord));
  f.close();
  return (n == sizeof(DailyRecord));
}
