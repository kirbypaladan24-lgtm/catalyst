#pragma once
#include <Arduino.h>

struct __attribute__((packed)) HourlyRecord {
  int64_t epoch;
  float   kwh;
  float   costPhp;
  float   peakWatts;
  uint8_t topApplianceIdx;
  uint8_t magic;
  uint8_t reserved[2];
};

struct __attribute__((packed)) DailyRecord {
  int32_t ymd;      // YYYYMMDD (or sequential day index if clock unset)
  int64_t epoch;
  float   kwh;
  float   costPhp;
  float   peakWatts;
};

bool initStorageFS();
void recordEnergySampleForHistory(double deltaKwh, double deltaCostPhp, float watts);
void storageTick(unsigned long nowMs);
void flushHourlyRecordNow();
void appendDailySummaryRecord(int32_t ymd, int64_t epoch, double kwh, double costPhp);
void clearAllHistoryFiles();

uint32_t getHourlyRecordCount();
uint32_t getDailyRecordCount();
bool readHourlyRecordAt(uint32_t idx, HourlyRecord &rec);
bool readDailyRecordAt(uint32_t idx, DailyRecord &rec);
