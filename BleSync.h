#pragma once
#include <Arduino.h>

void initBleSync();
void bleSyncTick(unsigned long nowMs);
void notifyBleWifiProvisionStatus(const char *state, const char *detail);