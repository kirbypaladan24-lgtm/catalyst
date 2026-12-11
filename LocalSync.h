#pragma once
#include <Arduino.h>

void initLocalSync();
void localSyncTick(unsigned long nowMs);
void forceSoftApSetupMode();
void disableSoftApSetupMode();

// Zero-Switch BLE Wi-Fi Provisioning hooks
bool provisionWifiFromBle(const char *ssid, const char *pass, const char *pin, char *errOut, size_t errSize);
bool forgetWifiFromBle(const char *pin, char *errOut, size_t errSize);
void connectToHouseholdWiFi(const char *ssid, const char *pass);