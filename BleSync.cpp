#include "BleSync.h"
#include "AppState.h"
#include "Billing.h"
#include "LocalSync.h"
#include "SensorsDSP.h"
#include <WiFi.h>
#include <string.h>
#include <stdlib.h>

#if ENABLE_BLE_RADIO
  #include <BLEDevice.h>
  #include <BLEServer.h>
  #include <BLEUtils.h>
  #include <BLE2902.h>
  #include <esp_bt.h>
#endif

// ============================================================================
// THREAD-SAFE COMMAND QUEUE (BLE TASK -> ARDUINO MAIN LOOP)
// ============================================================================
enum BlePendingCmdType : uint8_t {
  BLE_CMD_NONE        = 0,
  BLE_CMD_WIFI_PROV   = 1,
  BLE_CMD_WIFI_SCAN   = 2,
  BLE_CMD_WIFI_FORGET = 3,
  BLE_CMD_SETTINGS    = 4
};

static portMUX_TYPE bleMux = portMUX_INITIALIZER_UNLOCKED;
static volatile BlePendingCmdType pendingBleCmd = BLE_CMD_NONE;
static char pendingBlePayload[192] = {0};

static unsigned long lastBleNotifyMs = 0;
static uint8_t       lastReportedWifiState = 0xFF;
static bool          bleScanRequested = false;

static char serialCmdBuf[160] = {0};
static size_t serialCmdLen = 0;

// ============================================================================
// COMPACT JSON BUILDERS FOR OFFLINE BLE TELEMETRY & APPLIANCE ACTIVITY
// ============================================================================
static void buildBleTelemetryJson(char *out, size_t outSize) {
  snprintf(out, outSize,
    "{\"V\":%.1f,\"I\":%.2f,\"W\":%.1f,\"Q\":%.1f,\"VA\":%.1f,\"PF\":%.2f,"
    "\"Hz\":%.1f,\"THD\":%.1f,\"todayKwh\":%.4f,\"todayPhp\":%.2f,"
    "\"billKwh\":%.4f,\"billPhp\":%.2f,\"rate\":%.2f,\"budget\":%.2f,"
    "\"rec\":%d,\"unkW\":%.1f,\"wifi\":%d,\"ip\":\"%s\"}",
    vRms, iRms, realWatts, reactiveVar, apparentVA, powerFactor,
    gridFreqHz, thdPct, todayKwh, todayCostPhp,
    currBillKwh, getCurrentBillPhp(), ratePhpPerKwh, dailyBudgetPhp,
    recognizedCount, unknownLoadWatts, wifiConnected ? 1 : 0, localIpStr
  );
}

static void buildBleAppliancesJson(char *out, size_t outSize) {
  int off = snprintf(out, outSize,
    "{\"rec\":%d,\"unkW\":%.1f,\"evt\":\"%s\",\"evtApp\":\"%s\","
    "\"dP\":%.1f,\"dQ\":%.1f,\"apps\":[",
    recognizedCount, unknownLoadWatts, lastNilmEventType, lastNilmEventApp,
    lastNilmDeltaP, lastNilmDeltaQ
  );

  bool first = true;
  for (int i = 0; i < MAX_APPLIANCES && off < (int)outSize - 64; i++) {
    if (!appliances[i].active) continue;
    off += snprintf(out + off, outSize - off,
                    "%s{\"n\":\"%s\",\"w\":%.1f,\"c\":%u}",
                    first ? "" : ",",
                    appliances[i].name,
                    appliances[i].watts,
                    appliances[i].confidence);
    first = false;
  }
  snprintf(out + off, outSize - off, "]}");
}

static void buildBleSettingsJson(char *out, size_t outSize) {
  snprintf(out, outSize,
    "{\"rate\":%.4f,\"budget\":%.2f,\"trackMode\":%u,\"billDay\":%u,"
    "\"intervalDays\":%u,\"epoch\":%lld,\"calV\":%.6f,\"calI\":%.6f,"
    "\"calPh\":%.2f,\"wifiState\":%u}",
    ratePhpPerKwh, dailyBudgetPhp, trackMode, billDay, intervalDays,
    (long long)time(nullptr), calVPerCount, calAPerCount, calPhaseDeg,
    wifiProvState
  );
}

static void queueBleCommand(BlePendingCmdType type, const char *payload) {
  portENTER_CRITICAL(&bleMux);
  pendingBleCmd = type;
  if (payload) {
    strncpy(pendingBlePayload, payload, sizeof(pendingBlePayload) - 1);
    pendingBlePayload[sizeof(pendingBlePayload) - 1] = '\0';
  } else {
    pendingBlePayload[0] = '\0';
  }
  portEXIT_CRITICAL(&bleMux);
}

// Extract a value from simple JSON ("key":"val") or key=val strings
static bool extractField(const char *src, const char *key, char *dst, size_t dstSize) {
  if (!src || !key || !dst || dstSize == 0) return false;
  dst[0] = '\0';

  // 1. Try JSON format: "key":"value" or "key":value
  char pattern[32];
  snprintf(pattern, sizeof(pattern), "\"%s\"", key);
  const char *p = strstr(src, pattern);
  if (p) {
    p += strlen(pattern);
    while (*p == ' ' || *p == ':') p++;
    bool quoted = (*p == '"');
    if (quoted) p++;
    size_t i = 0;
    while (*p && i + 1 < dstSize) {
      if (quoted && *p == '"') break;
      if (!quoted && (*p == ',' || *p == '}' || *p == ' ')) break;
      dst[i++] = *p++;
    }
    dst[i] = '\0';
    return i > 0;
  }

  // 2. Try key=value format separated by '&', ';', or ','
  snprintf(pattern, sizeof(pattern), "%s=", key);
  p = strstr(src, pattern);
  if (p) {
    p += strlen(pattern);
    size_t i = 0;
    while (*p && *p != '&' && *p != ';' && *p != ',' && *p != '\r' && *p != '\n' && i + 1 < dstSize) {
      dst[i++] = *p++;
    }
    dst[i] = '\0';
    return i > 0;
  }
  return false;
}

// ============================================================================
// REAL ESP32 BLE GATT SERVER (ACTIVE WHEN ENABLE_BLE_RADIO == 1)
// ============================================================================
#if ENABLE_BLE_RADIO
static BLEServer         *pBleServer      = nullptr;
static BLECharacteristic *pCharTelemetry  = nullptr;
static BLECharacteristic *pCharAppliances = nullptr;
static BLECharacteristic *pCharWifiProv   = nullptr;
static BLECharacteristic *pCharSettings   = nullptr;

class CatalystServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer *pServer) override {
    (void)pServer;
    bleConnected = true;
    Serial.println("{\"ble\":\"CONNECTED\"}");
  }
  void onDisconnect(BLEServer *pServer) override {
    bleConnected = false;
    Serial.println("{\"ble\":\"DISCONNECTED\"}");
    pServer->getAdvertising()->start();
  }
};

class WifiProvCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *pChar) override {
    #if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
      String raw = pChar->getValue();
      const char *cstr = raw.c_str();
    #else
      std::string raw = pChar->getValue();
      const char *cstr = raw.c_str();
    #endif
    if (!cstr || cstr[0] == '\0') return;

    if (strncmp(cstr, "SCAN", 4) == 0) {
      queueBleCommand(BLE_CMD_WIFI_SCAN, "");
    } else if (strncmp(cstr, "FORGET", 6) == 0) {
      queueBleCommand(BLE_CMD_WIFI_FORGET, cstr);
    } else {
      queueBleCommand(BLE_CMD_WIFI_PROV, cstr);
    }
  }
};

class SettingsCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *pChar) override {
    #if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
      String raw = pChar->getValue();
      const char *cstr = raw.c_str();
    #else
      std::string raw = pChar->getValue();
      const char *cstr = raw.c_str();
    #endif
    if (!cstr || cstr[0] == '\0') return;
    queueBleCommand(BLE_CMD_SETTINGS, cstr);
  }
};
#endif

// ============================================================================
// PUBLIC NOTIFICATION HELPER (CALLED ON WIFI PROVISIONING STATE CHANGES)
// ============================================================================
void notifyBleWifiProvisionStatus(const char *state, const char *detail) {
  char buf[192];
  snprintf(buf, sizeof(buf),
           "{\"state\":\"%s\",\"ip\":\"%s\",\"hostname\":\"%s.local\",\"detail\":\"%s\"}",
           state ? state : "unknown",
           localIpStr,
           MDNS_HOSTNAME,
           detail ? detail : "");

  Serial.printf("{\"ble_wifi_status\":%s}\n", buf);

  #if ENABLE_BLE_RADIO
    if (pCharWifiProv) {
      pCharWifiProv->setValue((uint8_t *)buf, strlen(buf));
      if (bleConnected) {
        pCharWifiProv->notify();
      }
    }
  #endif
}

// ============================================================================
// COMMAND EXECUTORS (ALWAYS RUN SAFELY ON MAIN ARDUINO LOOP)
// ============================================================================
static void handleBleWifiProvisionPayload(const char *payload) {
  char ssid[34] = {0};
  char pass[66] = {0};
  char pin[16]  = {0};

  // Accept either JSON {"ssid":"..","pass":"..","pin":".."} or pipe SSID|PASS|PIN
  if (payload[0] == '{') {
    extractField(payload, "ssid", ssid, sizeof(ssid));
    if (!extractField(payload, "pass", pass, sizeof(pass))) {
      extractField(payload, "password", pass, sizeof(pass));
    }
    extractField(payload, "pin", pin, sizeof(pin));
  } else {
    const char *p1 = strchr(payload, '|');
    if (p1) {
      size_t sLen = min((size_t)(p1 - payload), sizeof(ssid) - 1);
      memcpy(ssid, payload, sLen);
      ssid[sLen] = '\0';

      const char *p2 = strchr(p1 + 1, '|');
      if (p2) {
        size_t pLen = min((size_t)(p2 - (p1 + 1)), sizeof(pass) - 1);
        memcpy(pass, p1 + 1, pLen);
        pass[pLen] = '\0';

        strncpy(pin, p2 + 1, sizeof(pin) - 1);
        pin[sizeof(pin) - 1] = '\0';
      } else {
        strncpy(pass, p1 + 1, sizeof(pass) - 1);
        pass[sizeof(pass) - 1] = '\0';
      }
    }
  }

  char errBuf[64] = {0};
  if (provisionWifiFromBle(ssid, pass, pin, errBuf, sizeof(errBuf))) {
    notifyBleWifiProvisionStatus("connecting", ssid);
  } else {
    notifyBleWifiProvisionStatus("error", errBuf);
  }
}

static void handleBleWifiForgetPayload(const char *payload) {
  char pin[16] = {0};
  const char *sep = strchr(payload, '|');
  if (sep) {
    strncpy(pin, sep + 1, sizeof(pin) - 1);
  } else {
    extractField(payload, "pin", pin, sizeof(pin));
  }

  char errBuf[64] = {0};
  if (forgetWifiFromBle(pin, errBuf, sizeof(errBuf))) {
    notifyBleWifiProvisionStatus("forgotten", "Credentials cleared");
  } else {
    notifyBleWifiProvisionStatus("error", errBuf);
  }
}

static void handleBleSettingsPayload(const char *payload) {
  char val[24];
  bool changed = false;

  if (extractField(payload, "epoch", val, sizeof(val))) {
    time_t ep = (time_t)strtoll(val, nullptr, 10);
    if ((int64_t)ep >= MIN_VALID_EPOCH) {
      syncTimeFromEpoch(ep);
      checkMidnightAndRollover();
      changed = true;
    }
  }
  if (extractField(payload, "rate", val, sizeof(val))) {
    float r = atof(val);
    if (r > 0.0f && r <= 200.0f) {
      ratePhpPerKwh = r;
      todayCostPhp  = (float)(todayKwh * (double)ratePhpPerKwh);
      changed = true;
    }
  }
  if (extractField(payload, "budget", val, sizeof(val))) {
    float b = atof(val);
    if (b >= 0.0f && b <= 50000.0f) {
      dailyBudgetPhp   = b;
      budgetAlertMuted = false;
      changed = true;
    }
  }
  if (extractField(payload, "billArrived", val, sizeof(val)) && strcmp(val, "1") == 0) {
    triggerBillArrived();
    changed = true;
  }

  if (changed) {
    saveAllBillingToNVS();
    Serial.println("{\"ble_settings\":\"SAVED\"}");
  }
}

// ============================================================================
// SERIAL BENCH & WOKWI BLE TEST CONSOLE (NON-BLOCKING)
// ============================================================================
static void processSerialCommandLine(char *line) {
  // Trim trailing whitespace
  size_t len = strlen(line);
  while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n' || line[len - 1] == ' ')) {
    line[--len] = '\0';
  }
  if (len == 0) return;

  // --- BLE Simulator / Diagnostics ---
  if (strcmp(line, "BLE:CONNECT") == 0) {
    bleConnected = true;
    Serial.println("{\"ble\":\"CONNECTED_SIM\"}");
  } else if (strcmp(line, "BLE:DISCONNECT") == 0) {
    bleConnected = false;
    Serial.println("{\"ble\":\"DISCONNECTED_SIM\"}");
  } else if (strncmp(line, "BLE:WIFI ", 9) == 0) {
    handleBleWifiProvisionPayload(line + 9);
  } else if (strncmp(line, "BLE:FORGET ", 11) == 0) {
    handleBleWifiForgetPayload(line + 11);
  } else if (strncmp(line, "BLE:SET ", 8) == 0) {
    handleBleSettingsPayload(line + 8);
  } else if (strcmp(line, "BLE:STATUS") == 0) {
    char buf[320];
    buildBleTelemetryJson(buf, sizeof(buf));
    Serial.printf("{\"ble_telemetry\":%s}\n", buf);
  } else if (strcmp(line, "BLE:APPS") == 0) {
    char buf[320];
    buildBleAppliancesJson(buf, sizeof(buf));
    Serial.printf("{\"ble_appliances\":%s}\n", buf);

  // --- Sensor Bench Calibration Commands ---
  } else if (strcmp(line, "CAL:SHOW") == 0) {
    Serial.printf("{\"cal\":{\"vPerCount\":%.6f,\"aPerCount\":%.6f,\"phaseDeg\":%.2f,\"noiseFloorW\":%.1f,\"V\":%.2f,\"I\":%.3f,\"P\":%.1f,\"Q\":%.1f,\"PF\":%.3f}}\n",
                  calVPerCount, calAPerCount, calPhaseDeg, calNoiseFloorW,
                  vRms, iRms, realWatts, reactiveVar, powerFactor);
  } else if (strncmp(line, "CAL:V ", 6) == 0) {
    float refV = atof(line + 6);
    bool ok = calibrateVoltageAgainstRef(refV);
    Serial.printf("{\"cal_v\":\"%s\",\"vPerCount\":%.6f}\n", ok ? "OK" : "ERR", calVPerCount);
  } else if (strncmp(line, "CAL:I ", 6) == 0) {
    float refI = atof(line + 6);
    bool ok = calibrateCurrentAgainstRef(refI);
    Serial.printf("{\"cal_i\":\"%s\",\"aPerCount\":%.6f}\n", ok ? "OK" : "ERR", calAPerCount);
  } else if (strcmp(line, "CAL:PHASE AUTO") == 0) {
    bool ok = calibratePhaseOnResistiveLoad();
    Serial.printf("{\"cal_phase_auto\":\"%s\",\"phaseDeg\":%.2f}\n", ok ? "OK" : "ERR", calPhaseDeg);
  } else if (strncmp(line, "CAL:PHASE ", 10) == 0) {
    float deg = atof(line + 10);
    setPhaseCalibrationDeg(deg);
    Serial.printf("{\"cal_phase\":\"OK\",\"phaseDeg\":%.2f}\n", calPhaseDeg);
  } else if (strcmp(line, "CAL:RESET") == 0) {
    resetCalibrationToDefault();
    Serial.println("{\"cal\":\"RESET_DEFAULT\"}");
  } else if (strcmp(line, "NILM:DUMP") == 0) {
    char buf[320];
    buildBleAppliancesJson(buf, sizeof(buf));
    Serial.printf("{\"nilm\":{\"P\":%.1f,\"Q\":%.1f,\"PF\":%.3f,\"h1\":%.3f,\"h3\":%.3f,\"h5\":%.3f,\"h7\":%.3f,\"thd\":%.1f,\"state\":%s}}\n",
                  realWatts, reactiveVar, powerFactor, h1, h3, h5, h7, thdPct, buf);
  }
}

static void pollSerialConsole() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (serialCmdLen > 0) {
        serialCmdBuf[serialCmdLen] = '\0';
        processSerialCommandLine(serialCmdBuf);
        serialCmdLen = 0;
      }
    } else if (serialCmdLen + 1 < sizeof(serialCmdBuf)) {
      serialCmdBuf[serialCmdLen++] = c;
    }
  }
}

// ============================================================================
// PUBLIC LIFECYCLE
// ============================================================================
void initBleSync() {
  uint64_t mac = ESP.getEfuseMac();
  char bleName[24];
  snprintf(bleName, sizeof(bleName), "CATALYST-%04X", (uint16_t)(mac >> 32));

  #if ENABLE_BLE_RADIO
    // Free ~36 KB DRAM used by Classic BT so Wi-Fi + BLE coexist cleanly
    esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);

    BLEDevice::init(bleName);
    BLEDevice::setMTU(512);

    pBleServer = BLEDevice::createServer();
    pBleServer->setCallbacks(new CatalystServerCallbacks());

    BLEService *pService = pBleServer->createService(BLEUUID(BLE_SERVICE_UUID), 24);

    pCharTelemetry = pService->createCharacteristic(
      BLE_CHAR_TELEMETRY_UUID,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
    );
    pCharTelemetry->addDescriptor(new BLE2902());

    pCharAppliances = pService->createCharacteristic(
      BLE_CHAR_APPLIANCES_UUID,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
    );
    pCharAppliances->addDescriptor(new BLE2902());

    pCharWifiProv = pService->createCharacteristic(
      BLE_CHAR_WIFI_PROV_UUID,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_NOTIFY
    );
    pCharWifiProv->addDescriptor(new BLE2902());
    pCharWifiProv->setCallbacks(new WifiProvCallbacks());

    pCharSettings = pService->createCharacteristic(
      BLE_CHAR_SETTINGS_UUID,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE
    );
    pCharSettings->setCallbacks(new SettingsCallbacks());

    pService->start();

    BLEAdvertising *pAdv = BLEDevice::getAdvertising();
    pAdv->addServiceUUID(BLE_SERVICE_UUID);
    pAdv->setScanResponse(true);
    pAdv->setMinPreferred(0x06);
    BLEDevice::startAdvertising();

    Serial.printf("{\"ble\":\"ADVERTISING\",\"name\":\"%s\"}\n", bleName);
  #else
    Serial.printf("{\"ble\":\"SIM_READY\",\"name\":\"%s\",\"hint\":\"Set ENABLE_BLE_RADIO 1 for hardware\"}\n", bleName);
  #endif
}

void bleSyncTick(unsigned long nowMs) {
  pollSerialConsole();

  // 1. Drain any pending command written from the BLE task
  BlePendingCmdType cmd = BLE_CMD_NONE;
  char payloadCopy[192] = {0};
  portENTER_CRITICAL(&bleMux);
  if (pendingBleCmd != BLE_CMD_NONE) {
    cmd = pendingBleCmd;
    pendingBleCmd = BLE_CMD_NONE;
    strncpy(payloadCopy, pendingBlePayload, sizeof(payloadCopy) - 1);
  }
  portEXIT_CRITICAL(&bleMux);

  if (cmd == BLE_CMD_WIFI_PROV) {
    handleBleWifiProvisionPayload(payloadCopy);
  } else if (cmd == BLE_CMD_WIFI_FORGET) {
    handleBleWifiForgetPayload(payloadCopy);
  } else if (cmd == BLE_CMD_SETTINGS) {
    handleBleSettingsPayload(payloadCopy);
  } else if (cmd == BLE_CMD_WIFI_SCAN) {
    WiFi.scanDelete();
    WiFi.scanNetworks(true);
    bleScanRequested = true;
    notifyBleWifiProvisionStatus("scanning", "Scanning nearby 2.4GHz Wi-Fi");
  }

  // 2. Complete BLE-initiated async Wi-Fi scan if requested
  if (bleScanRequested) {
    int n = WiFi.scanComplete();
    if (n >= 0) {
      bleScanRequested = false;
      char scanJson[384];
      int off = snprintf(scanJson, sizeof(scanJson), "{\"state\":\"scan\",\"ssids\":[");
      int count = min(n, 8);
      for (int i = 0; i < count && off < (int)sizeof(scanJson) - 48; i++) {
        String s = WiFi.SSID(i);
        off += snprintf(scanJson + off, sizeof(scanJson) - off, "%s\"%s\"",
                        (i == 0) ? "" : ",", s.c_str());
      }
      snprintf(scanJson + off, sizeof(scanJson) - off, "]}");
      WiFi.scanDelete();
      Serial.printf("{\"ble_scan\":%s}\n", scanJson);
      #if ENABLE_BLE_RADIO
        if (pCharWifiProv) {
          pCharWifiProv->setValue((uint8_t *)scanJson, strlen(scanJson));
          if (bleConnected) pCharWifiProv->notify();
        }
      #endif
    }
  }

  // 3. Push Wi-Fi provisioning status changes automatically to connected BLE app
  if (wifiProvState != lastReportedWifiState) {
    lastReportedWifiState = wifiProvState;
    if (bleConnected) {
      const char *st = "setup";
      if (wifiProvState == WIFI_PROV_CONNECTING)        st = "connecting";
      else if (wifiProvState == WIFI_PROV_CONNECTED)    st = "connected";
      else if (wifiProvState == WIFI_PROV_RECONNECTING) st = "reconnecting";
      else if (wifiProvState == WIFI_PROV_FAILED_AP)    st = "failed";
      notifyBleWifiProvisionStatus(st, wifiStatusReason);
    }
  }

  // 4. Push periodic Nearby Offline Telemetry & Appliance notifications (1 Hz)
  #if ENABLE_BLE_RADIO
    if (nowMs - lastBleNotifyMs >= BLE_NOTIFY_INTERVAL_MS) {
      lastBleNotifyMs = nowMs;

      char telBuf[320];
      char appBuf[320];
      char setBuf[220];
      buildBleTelemetryJson(telBuf, sizeof(telBuf));
      buildBleAppliancesJson(appBuf, sizeof(appBuf));
      buildBleSettingsJson(setBuf, sizeof(setBuf));

      if (pCharTelemetry) {
        pCharTelemetry->setValue((uint8_t *)telBuf, strlen(telBuf));
        if (bleConnected) pCharTelemetry->notify();
      }
      if (pCharAppliances) {
        pCharAppliances->setValue((uint8_t *)appBuf, strlen(appBuf));
        if (bleConnected) pCharAppliances->notify();
      }
      if (pCharSettings) {
        pCharSettings->setValue((uint8_t *)setBuf, strlen(setBuf));
      }
    }
  #else
    (void)nowMs;
  #endif
}