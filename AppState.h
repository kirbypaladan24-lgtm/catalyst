#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "Config.h"

// ============================================================================
// ENUMS & DATA STRUCTURES
// ============================================================================
enum TrackMode : uint8_t {
  TRACK_DAY_OF_MONTH = 0, // 1. Calendar day of month (1-31)
  TRACK_EVERY_N_DAYS = 1, // 2. Rolling interval (1-99 days)
  TRACK_RHYTHM_LOCK  = 2  // 3. One-tap "Bill Arrived" calendar lock
};

enum DisplayMode : uint8_t {
  MODE_LIVE  = 0,
  MODE_COSTS = 1,
  MODE_ELEC  = 2,
  MODE_NILM  = 3
};

enum KeypadAction : uint8_t {
  KP_NONE           = 0,
  KP_EDIT_RATE      = 1,
  KP_EDIT_BUDGET    = 2,
  KP_CONFIRM_ZERO   = 3,
  KP_POWER_MENU     = 4,
  KP_SYS_INFO       = 5,
  KP_TRACK_MENU     = 6,
  KP_TRACK_DAY      = 7,
  KP_TRACK_INTERVAL = 8,
  KP_TRACK_ARRIVED  = 9,
  KP_TOAST          = 10,
  KP_WIFI_PORTAL    = 11
};

enum WifiProvState : uint8_t {
  WIFI_PROV_SETUP_AP      = 0, // SoftAP active (no saved credentials)
  WIFI_PROV_CONNECTING    = 1, // Testing/connecting to household router
  WIFI_PROV_CONNECTED     = 2, // Associated with household router (LAN active)
  WIFI_PROV_RECONNECTING  = 3, // Lost link, attempting automatic reconnect
  WIFI_PROV_FAILED_AP     = 4  // Repeated failure or bad password; setup AP restored
};

struct ApplianceEntry {
  const char *name;
  bool active;
  float watts;
  uint8_t confidence;
};

// ============================================================================
// SHARED HARDWARE OBJECTS
// ============================================================================
extern Adafruit_SSD1306 display;
extern Preferences prefs;

// ============================================================================
// ACQUISITION & TELEMETRY STATE
// ============================================================================
extern uint16_t rawV[SAMPLES];
extern uint16_t rawI[SAMPLES];
extern float actualSamplePeriodSec;

extern bool hasValidSample;
extern uint32_t packetCount;

extern float vRms;
extern float iRms;
extern float realWatts;
extern float apparentVA;
extern float powerFactor;
extern float gridFreqHz;
extern bool  hasValidFreq;

extern float h1, h3, h5, h7;
extern float thdPct;
extern bool  hasValidThd;

extern float reactiveVar;

extern float calVPerCount;
extern float calAPerCount;
extern float calPhaseDeg;
extern float calNoiseFloorW;

extern char  lastNilmEventType[8];
extern char  lastNilmEventApp[20];
extern float lastNilmDeltaP;
extern float lastNilmDeltaQ;

// ============================================================================
// BILLING, ROLLOVER & CONNECTIVITY STATE
// ============================================================================
extern float   ratePhpPerKwh;
extern float   dailyBudgetPhp;
extern bool    budgetAlertMuted;

extern double  todayKwh;
extern double  currBillKwh;
extern double  prevBillKwh;
extern double  prevBillPhp;
extern bool    hasPrevBill;
extern float   todayCostPhp;

extern uint8_t trackMode;
extern uint8_t billDay;
extern uint8_t intervalDays;
extern int64_t intervalStartEpoch;
extern int32_t lastRollYm;
extern int32_t todayYday;
extern bool    cloudSyncEnabled;

extern bool          billingDirty;
extern bool          ntpSynced;
extern unsigned long lastEnergyIntegrateMs;
extern unsigned long lastCheckpointMs;
extern unsigned long lastClockCheckMs;

extern bool          bleConnected;
extern bool          wifiConnected;
extern bool          cloudConnected;
extern bool          softApActive;
extern uint8_t       wifiProvState;
extern char          localIpStr[20];
extern char          deviceSetupKey[12];
extern char          wifiStatusReason[48];

// ============================================================================
// POWER, APPLIANCES & UI STATE
// ============================================================================
extern bool devicePoweredOn; // false = Stealth Background Metering
extern bool displayAsleep;
extern unsigned long powerOnMillis;
extern unsigned long lastUserActivityMs;

extern ApplianceEntry appliances[MAX_APPLIANCES];
extern int recognizedCount;
extern float unknownLoadWatts;

extern uint8_t currentMode;
extern KeypadAction kpAction;
extern char kpBuffer[12];
extern uint8_t kpLen;

extern char toastLine1[22];
extern char toastLine2[22];
extern unsigned long toastStartMs;

extern unsigned long lastSampleMs;
extern unsigned long lastDisplayMs;
