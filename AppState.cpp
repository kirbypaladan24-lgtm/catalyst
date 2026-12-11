#include "AppState.h"
#include <Wire.h>

// Shared hardware objects
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
Preferences prefs;

// Acquisition & telemetry state
uint16_t rawV[SAMPLES] = {0};
uint16_t rawI[SAMPLES] = {0};
float actualSamplePeriodSec = 0.000260f;

bool hasValidSample = false;
uint32_t packetCount = 0;

float vRms         = 0.0f;
float iRms         = 0.0f;
float realWatts    = 0.0f;
float apparentVA   = 0.0f;
float reactiveVar   = 0.0f;
float calVPerCount   = V_PER_COUNT;
float calAPerCount   = A_PER_COUNT;
float calPhaseDeg    = DEFAULT_PHASE_CAL_DEG;
float calNoiseFloorW = DEFAULT_NOISE_FLOOR_W;
char  lastNilmEventType[8]  = "NONE";
char  lastNilmEventApp[20]  = "None";
float lastNilmDeltaP        = 0.0f;
float lastNilmDeltaQ        = 0.0f;
float powerFactor  = 0.0f;
float gridFreqHz   = 0.0f;
bool  hasValidFreq = false;

float h1 = 0.0f, h3 = 0.0f, h5 = 0.0f, h7 = 0.0f;
float thdPct = 0.0f;
bool  hasValidThd = false;

// Billing, rollover & connectivity state
float   ratePhpPerKwh      = DEFAULT_RATE_PHP;
float   dailyBudgetPhp     = 0.0f;
bool    budgetAlertMuted   = false;

double  todayKwh           = 0.0;
double  currBillKwh        = 0.0;
double  prevBillKwh        = 0.0;
double  prevBillPhp        = 0.0;
bool    hasPrevBill        = false;
float   todayCostPhp       = 0.0f;

uint8_t trackMode          = TRACK_DAY_OF_MONTH;
uint8_t billDay            = DEFAULT_BILL_DAY;
uint8_t intervalDays       = DEFAULT_INTERVAL_DAYS;
int64_t intervalStartEpoch = 0;
int32_t lastRollYm         = 0;
int32_t todayYday          = 0;
bool    cloudSyncEnabled   = false;

bool          billingDirty          = false;
bool          ntpSynced             = false;
unsigned long lastEnergyIntegrateMs = 0;
unsigned long lastCheckpointMs      = 0;
unsigned long lastClockCheckMs      = 0;

bool          bleConnected          = false;
bool          wifiConnected         = false;
bool          cloudConnected        = false;
bool          softApActive          = false;
uint8_t       wifiProvState         = WIFI_PROV_SETUP_AP;
char          localIpStr[20]        = "0.0.0.0";
char          deviceSetupKey[12]    = {0};
char          wifiStatusReason[48]  = "Setup Mode Active";

// Power, appliances & UI state
bool devicePoweredOn = true;
bool displayAsleep   = false;
unsigned long powerOnMillis      = 0;
unsigned long lastUserActivityMs = 0;

ApplianceEntry appliances[MAX_APPLIANCES] = {
  {"Elec Kettle", false, 0.0f, 0},
  {"Stand Fan",   false, 0.0f, 0},
  {"Laptop SMPS", false, 0.0f, 0},
  {"AC Unit",     false, 0.0f, 0},
  {"Refrig.",     false, 0.0f, 0}
};
int recognizedCount = 0;
float unknownLoadWatts = 0.0f;

uint8_t currentMode = MODE_LIVE;
KeypadAction kpAction = KP_NONE;
char kpBuffer[12] = {0};
uint8_t kpLen = 0;

char toastLine1[22] = {0};
char toastLine2[22] = {0};
unsigned long toastStartMs = 0;

unsigned long lastSampleMs  = 0;
unsigned long lastDisplayMs = 0;
