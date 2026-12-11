#pragma once
#include <Arduino.h>

void     initSensors();
uint16_t readMCP3208(uint8_t channel);
float    computeHarmonicMag(const float *sig, int binK);
void     processWaveforms();
void     sampleAndProcessStep(unsigned long nowMs);

// Physical Hardware Bench Calibration (persisted in ESP32 NVS)
void loadCalibrationFromNVS();
void saveCalibrationToNVS();
void resetCalibrationToDefault();
bool calibrateVoltageAgainstRef(float actualVrms);
bool calibrateCurrentAgainstRef(float actualIrms);
void setPhaseCalibrationDeg(float deg);
bool calibratePhaseOnResistiveLoad();