#include <Arduino.h>
#include "Config.h"
#include "AppState.h"
#include "Billing.h"
#include "StorageFS.h"
#include "LocalSync.h"
#include "SensorsDSP.h"
#include "DisplayUI.h"
#include "InputControl.h"

void processSerialCommands() {
  static String rxBuf;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c != '\n') {
      if (rxBuf.length() < 128) rxBuf += c;
      continue;
    }

    String cmd = rxBuf;
    rxBuf = "";
    cmd.trim();
    if (cmd.length() == 0) continue;

    if (cmd.equalsIgnoreCase("BLE:CONNECT")) {
      bleConnected = true;
      updateStatusLeds();
      renderOLED();
      Serial.println("{\"ble\":\"CONNECTED_SIM\"}");
    } else if (cmd.equalsIgnoreCase("BLE:DISCONNECT")) {
      bleConnected = false;
      updateStatusLeds();
      renderOLED();
      Serial.println("{\"ble\":\"DISCONNECTED_SIM\"}");
    } else if (cmd.equalsIgnoreCase("BLE:STATUS")) {
      Serial.printf("{\"ble_telemetry\":{\"V\":%.1f,\"I\":%.2f,\"W\":%.0f,\"kWh\":%.4f,\"bill\":%.2f}}\n",
                    vRms, iRms, realWatts, todayKwh, todayCostPhp);
    } else if (cmd.equalsIgnoreCase("BLE:APPS")) {
      Serial.print("{\"ble_appliances\":[");
      bool first = true;
      for (int i = 0; i < MAX_APPLIANCES; i++) {
        if (!appliances[i].active) continue;
        if (!first) Serial.print(",");
        Serial.printf("{\"name\":\"%s\",\"W\":%.0f}", appliances[i].name, appliances[i].watts);
        first = false;
      }
      Serial.println("]}");
    } else if (cmd.startsWith("BLE:WIFI ")) {
      String rest = cmd.substring(9);
      int sep1 = rest.indexOf('|');
      int sep2 = (sep1 >= 0) ? rest.indexOf('|', sep1 + 1) : -1;
      if (sep1 < 0 || sep2 < 0) {
        Serial.println("{\"ble_wifi\":\"ERR_FORMAT_USE_SSID|PASS|KEY\"}");
      } else {
        String ssid = rest.substring(0, sep1);
        String pass = rest.substring(sep1 + 1, sep2);
        String key  = rest.substring(sep2 + 1);
        key.trim();
        key.toUpperCase();
        if (key != String(deviceSetupKey)) {
          Serial.println("{\"ble_wifi\":\"ERR_INVALID_KEY\"}");
        } else {
          connectToHouseholdWiFi(ssid.c_str(), pass.c_str());
        }
      }
    } else if (cmd.startsWith("WIFI:CONNECT ")) {
      String rest = cmd.substring(13);
      int sep = rest.indexOf('|');
      String ssid = (sep >= 0) ? rest.substring(0, sep) : rest;
      String pass = (sep >= 0) ? rest.substring(sep + 1) : "";
      connectToHouseholdWiFi(ssid.c_str(), pass.c_str());
    } else if (cmd.equalsIgnoreCase("CAL:SHOW")) {
      Serial.printf("{\"cal\":{\"vPerCount\":%.6f,\"aPerCount\":%.6f,\"phaseDeg\":%.2f,\"noiseW\":%.1f,\"V\":%.1f,\"I\":%.2f,\"W\":%.0f,\"Q\":%.1f}}\n",
                    calVPerCount, calAPerCount, calPhaseDeg, calNoiseFloorW, vRms, iRms, realWatts, reactiveVar);
    } else if (cmd.startsWith("CAL:V ")) {
      float targetV = cmd.substring(6).toFloat();
      if (calibrateVoltageAgainstRef(targetV)) {
        Serial.printf("{\"cal_v\":\"OK\",\"targetV\":%.1f,\"vPerCount\":%.6f}\n", targetV, calVPerCount);
      } else {
        Serial.println("{\"cal_v\":\"ERR_INVALID\"}");
      }
    } else if (cmd.startsWith("CAL:I ")) {
      float targetI = cmd.substring(6).toFloat();
      if (calibrateCurrentAgainstRef(targetI)) {
        Serial.printf("{\"cal_i\":\"OK\",\"targetI\":%.2f,\"aPerCount\":%.6f}\n", targetI, calAPerCount);
      } else {
        Serial.println("{\"cal_i\":\"ERR_INVALID\"}");
      }
    } else if (cmd.equalsIgnoreCase("CAL:PHASE AUTO")) {
      if (calibratePhaseOnResistiveLoad()) {
        Serial.printf("{\"cal_phase_auto\":\"OK\",\"phaseDeg\":%.2f}\n", calPhaseDeg);
      } else {
        Serial.println("{\"cal_phase_auto\":\"ERR_NO_RESISTIVE_LOAD\"}");
      }
    } else if (cmd.startsWith("CAL:PHASE ")) {
      float deg = cmd.substring(10).toFloat();
      setPhaseCalibrationDeg(deg);
      Serial.printf("{\"cal_phase\":\"OK\",\"phaseDeg\":%.2f}\n", calPhaseDeg);
    } else if (cmd.equalsIgnoreCase("CAL:RESET")) {
      resetCalibrationToDefault();
      Serial.println("{\"cal\":\"RESET_DEFAULT\"}");
    } else if (cmd.equalsIgnoreCase("NILM:SHOW")) {
      Serial.printf("{\"nilm\":{\"evt\":\"%s\",\"app\":\"%s\",\"dP\":%.1f,\"dQ\":%.1f,\"rec\":%d,\"unknownW\":%.0f}}\n",
                    lastNilmEventType, lastNilmEventApp, lastNilmDeltaP, lastNilmDeltaQ, recognizedCount, unknownLoadWatts);
    } else {
      Serial.printf("{\"cmd_unknown\":\"%s\"}\n", cmd.c_str());
    }
  }
}

void setup() {
  Serial.begin(115200);

  setenv("TZ", PH_TZ_INFO, 1);
  tzset();

  prefs.begin("catalyst", false);
  loadAllBillingFromNVS();
  loadCalibrationFromNVS();
  initStorageFS();

  initDisplayAndLeds();
  initSensors();
  initInputs();
  initLocalSync();

  powerOnMillis      = millis();
  lastUserActivityMs = millis();
  lastCheckpointMs   = millis();
  playRetroBootAnimation();
  lastEnergyIntegrateMs = millis();
  renderOLED();
}

void loop() {
  processSerialCommands();
  unsigned long nowMs = millis();

  updateStatusLeds();
  billingTick(nowMs);
  storageTick(nowMs);
  localSyncTick(nowMs);
  processInputs(nowMs);
  sampleAndProcessStep(millis());

  nowMs = millis();
  if (devicePoweredOn && !displayAsleep && (nowMs - lastDisplayMs >= DISPLAY_INTERVAL_MS)) {
    lastDisplayMs = nowMs;
    renderOLED();
  }
}