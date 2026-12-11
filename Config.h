#pragma once
#include <Arduino.h>

// ============================================================================
// HARDWARE PIN DEFINITIONS (ALL PRODUCTION WIRING PRESERVED)
// ============================================================================
#define CS_PIN   5
#define BTN_1   32   // Green Button: Power Menu (Long Press) / Live Home (Short Press)
#define BTN_2   33   // Blue Button:  Setup Tracking (Long Press) / Electricity Costs (Short Press)
#define BTN_3   25   // Yellow Button: Electrical Measurements
#define BTN_4   26   // Red Button:   Reset Data (Long Press) / Appliance Activity (Short Press)

// 3 RGB Status LEDs (wire active color leg + COM to GND)
#define LED_PWR_G_PIN     12   // RGB LED 1 (Green): ON when device is awake/active
#define LED_BUDGET_R_PIN   0   // Moved off GPIO 3 (RX0) so Serial Monitor input works
#define LED_CONN_B_PIN     2   // RGB LED 3 (Blue):  ON when Wi-Fi or BLE connected
#define RGB_COMMON_ANODE false // Set true if using Common-Anode RGB LEDs (COM -> 3V3)

// 4x4 Matrix Keypad Pins
static const uint8_t KP_ROW_PINS[4] = {27, 14, 13, 15}; // R1..R4
static const uint8_t KP_COL_PINS[4] = {17, 16, 4, 34};  // C1..C4
static const char KP_KEYMAP[4][4] = {
  {'1', '2', '3', 'A'},
  {'4', '5', '6', 'B'},
  {'7', '8', '9', 'C'},
  {'*', '0', '#', 'D'}
};

// OLED Display (I2C on default GPIO 21/22)
#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT 64
#define OLED_ADDR     0x3C

// ============================================================================
// WI-FI PROVISIONING & LOCALSYNC CONSTANTS (NO HARDCODED HOUSEHOLD CREDS)
// ============================================================================
#define SOFTAP_SSID             "CATALYST-Setup"
#define MDNS_HOSTNAME           "catalyst"
#define HTTP_SERVER_PORT        80
#define DNS_SERVER_PORT         53

constexpr unsigned long WIFI_CONNECT_TIMEOUT_MS   = 15000UL; // 15 s STA association timeout
constexpr unsigned long WIFI_RECONNECT_BASE_MS    = 5000UL;  // 5 s initial reconnect backoff
constexpr unsigned long WIFI_RECONNECT_MAX_MS     = 30000UL; // 30 s max reconnect backoff
constexpr unsigned long AP_GRACE_AFTER_CONNECT_MS = 15000UL; // Keep AP briefly so phone sees IP
constexpr uint8_t       WIFI_MAX_FAIL_BEFORE_AP   = 3;       // Re-open setup portal after 3 failures

// ============================================================================
// BILLING, CALENDAR & FLASH ENDURANCE CONSTANTS
// ============================================================================
#define DEFAULT_BILL_DAY        24      // 24 for prototype demo; change to 1 for retail
#define DEFAULT_INTERVAL_DAYS   30
#define DEFAULT_RATE_PHP        12.00f
#define PH_TZ_INFO              "PHT-8" // Philippines UTC+8 (no DST)
#define MIN_VALID_EPOCH         1704067200LL // Jan 1, 2024 UTC

constexpr unsigned long CHECKPOINT_INTERVAL_MS = 15UL * 60UL * 1000UL; // 15 min NVS wear protection
constexpr unsigned long OLED_AUTOSLEEP_MS      = 5UL * 60UL * 1000UL;  // 5 min inactivity OLED sleep
constexpr unsigned long TOAST_DURATION_MS      = 1600UL;
constexpr unsigned long SAMPLE_INTERVAL_MS     = 120UL;
constexpr unsigned long DISPLAY_INTERVAL_MS    = 250UL;

// ============================================================================
// LITTLEFS ROLLING ARCHIVE RETENTION LIMITS
// ============================================================================
constexpr uint32_t MAX_HOURLY_RECORDS = 35040UL; // ~4 years of hourly records (~840 KB)
constexpr uint32_t MAX_DAILY_RECORDS  = 5475UL;  // ~15 years of daily records (~131 KB)

// ============================================================================
// ACQUISITION & CALIBRATION CONSTANTS
// ============================================================================
constexpr int   SAMPLES                 = 128; // 64 samples/cycle x 2 cycles @ 60 Hz
constexpr float DEFAULT_V_PER_COUNT     = 230.0f / (1350.0f * 0.70710678f);
constexpr float DEFAULT_A_PER_COUNT     = 1.0f / 19.31f;
constexpr float V_PER_COUNT             = DEFAULT_V_PER_COUNT;
constexpr float A_PER_COUNT             = DEFAULT_A_PER_COUNT;
constexpr int   MAX_APPLIANCES          = 5;
constexpr int   MAX_OLED_APPLIANCE_ROWS = 3;

// ============================================================================
// BLE COMPANION LINK & PRODUCTION NILM / CALIBRATION CONSTANTS
// ============================================================================
// Set 0 in Wokwi (Wokwi does not emulate the ESP32 BLE controller; use Serial
// BLE: commands to test). Set 1 before flashing physical ESP32 hardware.
#define ENABLE_BLE_RADIO 0

#define BLE_SERVICE_UUID         "c47a0001-e532-4a6b-9c1d-100000000001"
#define BLE_CHAR_TELEMETRY_UUID  "c47a0002-e532-4a6b-9c1d-100000000001"
#define BLE_CHAR_APPLIANCES_UUID "c47a0003-e532-4a6b-9c1d-100000000001"
#define BLE_CHAR_WIFI_PROV_UUID  "c47a0004-e532-4a6b-9c1d-100000000001"
#define BLE_CHAR_SETTINGS_UUID   "c47a0005-e532-4a6b-9c1d-100000000001"

constexpr unsigned long BLE_NOTIFY_INTERVAL_MS = 1000UL;

constexpr float DEFAULT_PHASE_CAL_DEG = 0.0f;   // Bench phase compensation (deg)
constexpr float DEFAULT_NOISE_FLOOR_W = 3.0f;   // Zero-load ADC jitter floor (W)
constexpr float NILM_EVENT_DP_THRESH  = 18.0f;  // Min real-power step (W)
constexpr float NILM_EVENT_DQ_THRESH  = 15.0f;  // Min reactive-power step (VAR)