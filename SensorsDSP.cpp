#include "SensorsDSP.h"
#include "AppState.h"
#include "Billing.h"
#include "StorageFS.h"
#include <SPI.h>
#include <WiFi.h>
#include <math.h>
#include <string.h>

// ============================================================================
// APPLIANCE SIGNATURE LIBRARY (P, Q, PF, ODD HARMONICS H3/H1, H5/H1, H7/H1)
// ============================================================================
struct ApplianceSignature {
  const char *name;
  float pMin, pNom, pMax;       // Real power envelope (Watts)
  float qMin, qNom, qMax;       // Fundamental reactive power (+inductive VAR)
  float pfMin, pfMax;           // Expected single-appliance PF
  float h3RatioMin, h3RatioNom; // H3 / H1 ratio (0.0 .. 1.0)
  float h5RatioMin, h5RatioNom; // H5 / H1 ratio (0.0 .. 1.0)
  float h7RatioNom;             // H7 / H1 ratio (0.0 .. 1.0)
};

// Matches indices 0..4 in AppState.cpp appliances[]
static const ApplianceSignature APPLIANCE_PROFILES[MAX_APPLIANCES] = {
  // 0: Elec Kettle (Pure resistive heater: high P, Q ~ 0, PF ~ 1.0, low THD)
  { "Elec Kettle",  750.0f, 1100.0f, 2200.0f,  -40.0f,   0.0f,  40.0f, 0.96f, 1.00f, 0.00f, 0.01f, 0.00f, 0.01f, 0.01f },
  // 1: Stand Fan (Small inductive motor: 25-120W, +Q lag, PF 0.65-0.90, moderate H3)
  { "Stand Fan",     25.0f,   55.0f,  120.0f,   12.0f,  35.0f,  85.0f, 0.65f, 0.91f, 0.04f, 0.16f, 0.00f, 0.02f, 0.01f },
  // 2: Laptop SMPS (Non-linear switched-mode PSU: strong H3 & H5, low Q)
  { "Laptop SMPS",   30.0f,  110.0f,  260.0f,  -30.0f,   0.0f,  30.0f, 0.45f, 0.95f, 0.14f, 0.28f, 0.14f, 0.35f, 0.04f },
  // 3: AC Unit (Compressor / inverter: high P + strong inductive Q)
  { "AC Unit",      450.0f,  950.0f, 1900.0f,  140.0f, 420.0f, 950.0f, 0.72f, 0.95f, 0.02f, 0.08f, 0.00f, 0.04f, 0.02f },
  // 4: Refrig. (Medium inductive compressor: 120-360W, moderate +Q)
  { "Refrig.",      120.0f,  190.0f,  360.0f,   55.0f, 135.0f, 260.0f, 0.58f, 0.89f, 0.02f, 0.10f, 0.00f, 0.03f, 0.01f }
};

// ============================================================================
// HYBRID EVENT-DETECTION STATE (SLIDING BASELINE & SETTLING FILTER)
// ============================================================================
static bool  nilmInitialized   = false;
static float baseP             = 0.0f;
static float baseQ             = 0.0f;
static float baseH1            = 0.0f;
static float baseH3            = 0.0f;
static float baseH5            = 0.0f;
static float baseH7            = 0.0f;

static bool  eventPending      = false;
static float candP             = 0.0f;
static float candQ             = 0.0f;
static uint8_t settleCount     = 0;

static float trackedQ[MAX_APPLIANCES] = {0};

// ============================================================================
// SENSOR INIT & BENCH CALIBRATION (NVS PERSISTED)
// ============================================================================
void initSensors() {
  pinMode(CS_PIN, OUTPUT);
  digitalWrite(CS_PIN, HIGH);

  SPI.begin(18, 19, 23, CS_PIN);
  SPI.setFrequency(1000000); // 1 MHz: lowers V/I read skew on MCP3208
}

void loadCalibrationFromNVS() {
  calVPerCount   = prefs.getFloat("calV", V_PER_COUNT);
  calAPerCount   = prefs.getFloat("calI", A_PER_COUNT);
  calPhaseDeg    = constrain(prefs.getFloat("calPh", DEFAULT_PHASE_CAL_DEG), -15.0f, 15.0f);
  calNoiseFloorW = constrain(prefs.getFloat("calNF", DEFAULT_NOISE_FLOOR_W), 0.0f, 25.0f);

  // Sanity guard against corrupted or zero values
  if (calVPerCount <= 0.001f || calVPerCount > 5.0f) calVPerCount = V_PER_COUNT;
  if (calAPerCount <= 0.001f || calAPerCount > 5.0f) calAPerCount = A_PER_COUNT;
}

void saveCalibrationToNVS() {
  prefs.putFloat("calV", calVPerCount);
  prefs.putFloat("calI", calAPerCount);
  prefs.putFloat("calPh", calPhaseDeg);
  prefs.putFloat("calNF", calNoiseFloorW);
}

void resetCalibrationToDefault() {
  calVPerCount   = V_PER_COUNT;
  calAPerCount   = A_PER_COUNT;
  calPhaseDeg    = DEFAULT_PHASE_CAL_DEG;
  calNoiseFloorW = DEFAULT_NOISE_FLOOR_W;
  saveCalibrationToNVS();
}

bool calibrateVoltageAgainstRef(float actualVrms) {
  if (actualVrms < 80.0f || actualVrms > 280.0f || vRms < 20.0f) return false;
  calVPerCount *= (actualVrms / vRms);
  saveCalibrationToNVS();
  return true;
}

bool calibrateCurrentAgainstRef(float actualIrms) {
  if (actualIrms < 0.1f || actualIrms > 100.0f || iRms < 0.05f) return false;
  calAPerCount *= (actualIrms / iRms);
  saveCalibrationToNVS();
  return true;
}

void setPhaseCalibrationDeg(float deg) {
  calPhaseDeg = constrain(deg, -15.0f, 15.0f);
  saveCalibrationToNVS();
}

bool calibratePhaseOnResistiveLoad() {
  // Requires an active pure resistive load (e.g., electric kettle) >= 150 W
  if (realWatts < 150.0f) return false;
  float errRad = atan2f(reactiveVar, realWatts);
  float errDeg = errRad * (180.0f / PI);
  calPhaseDeg = constrain(calPhaseDeg - errDeg, -15.0f, 15.0f);
  saveCalibrationToNVS();
  return true;
}

// ============================================================================
// MCP3208 SPI READ & COMPLEX DFT HARMONIC HELPERS
// ============================================================================
uint16_t readMCP3208(uint8_t channel) {
  uint8_t cmd1 = 0x06 | ((channel & 0x04) >> 2);
  uint8_t cmd2 = (channel & 0x03) << 6;

  digitalWrite(CS_PIN, LOW);
  SPI.transfer(cmd1);
  uint8_t highByte = SPI.transfer(cmd2);
  uint8_t lowByte  = SPI.transfer(0x00);
  digitalWrite(CS_PIN, HIGH);

  return ((highByte & 0x0F) << 8) | lowByte;
}

static void computeHarmonicComplex(const float *sig, int binK, float &outRe, float &outIm) {
  float re = 0.0f, im = 0.0f;
  const float factor = 2.0f * PI * (float)binK / (float)SAMPLES;
  for (int n = 0; n < SAMPLES; n++) {
    float angle = factor * (float)n;
    re += sig[n] * cosf(angle);
    im -= sig[n] * sinf(angle);
  }
  const float scale = 2.0f / (float)SAMPLES;
  outRe = re * scale;
  outIm = im * scale;
}

static void computeHarmonicComplexFreq(const float *sig, float targetFreqHz, float dtSec, float &outRe, float &outIm) {
  float re = 0.0f, im = 0.0f;
  const float twoPiOverN = 2.0f * PI / (float)SAMPLES;
  const float omegaStep  = 2.0f * PI * targetFreqHz * dtSec;
  for (int n = 0; n < SAMPLES; n++) {
    float win   = 0.5f * (1.0f - cosf(twoPiOverN * (float)n)); // Hann window
    float angle = omegaStep * (float)n;
    float val   = sig[n] * win;
    re += val * cosf(angle);
    im -= val * sinf(angle);
  }
  const float scale = 4.0f / (float)SAMPLES; // Compensates for 0.5 Hann coherent gain
  outRe = re * scale;
  outIm = im * scale;
}

static float computeHarmonicMagFreq(const float *sig, float targetFreqHz, float dtSec) {
  float re = 0.0f, im = 0.0f;
  computeHarmonicComplexFreq(sig, targetFreqHz, dtSec, re, im);
  return sqrtf(re * re + im * im);
}

float computeHarmonicMag(const float *sig, int binK) {
  float re = 0.0f, im = 0.0f;
  computeHarmonicComplex(sig, binK, re, im);
  return sqrtf(re * re + im * im);
}

// ============================================================================
// PRODUCTION HYBRID NILM CLASSIFIER (EVENT dP/dQ + HARMONIC RECONCILIATION)
// ============================================================================
static void clearAllAppliances() {
  for (int i = 0; i < MAX_APPLIANCES; i++) {
    appliances[i].name       = APPLIANCE_PROFILES[i].name;
    appliances[i].active     = false;
    appliances[i].watts      = 0.0f;
    appliances[i].confidence = 0;
    trackedQ[i]              = 0.0f;
  }
  recognizedCount = 0;
}

static void recomputeApplianceTotals() {
  recognizedCount = 0;
  float sumW = 0.0f;
  for (int i = 0; i < MAX_APPLIANCES; i++) {
    if (appliances[i].active) {
      recognizedCount++;
      sumW += appliances[i].watts;
    }
  }
  float resid = realWatts - sumW;
  unknownLoadWatts = (resid > 12.0f) ? resid : 0.0f;
}

// Score how well a single ON step-change (dP, dQ, harmonic ratios) fits profile idx
static float scoreApplianceMatch(int idx, float dP, float dQ, float r3, float r5, float r7) {
  const ApplianceSignature &s = APPLIANCE_PROFILES[idx];
  if (dP < s.pMin * 0.75f || dP > s.pMax * 1.25f) return 1e6f;
  if (dQ < s.qMin - 35.0f || dQ > s.qMax + 45.0f) return 1e6f;

  float dS  = sqrtf(dP * dP + dQ * dQ);
  float dPf = (dS > 1.0f) ? constrain(dP / dS, 0.0f, 1.0f) : 1.0f;

  // Hard physics gate for Laptop SMPS vs resistive/motor loads
  if (idx == 2 && (r5 < 0.10f && r3 < 0.14f)) return 1e6f;
  if (idx == 0 && (fabsf(dQ) > 55.0f || r5 > 0.12f)) return 1e6f;
  if (idx == 1 && dQ < 12.0f) return 1e6f;
  if (idx == 3 && dQ < 110.0f) return 1e6f;
  if (idx == 4 && dQ < 45.0f) return 1e6f;

  float eP  = (dP - s.pNom) / max(40.0f, s.pNom * 0.45f);
  float eQ  = (dQ - s.qNom) / max(25.0f, fabsf(s.qNom) * 0.50f + 20.0f);
  float eH3 = (r3 - s.h3RatioNom) / 0.12f;
  float eH5 = (r5 - s.h5RatioNom) / 0.12f;
  float eH7 = (r7 - s.h7RatioNom) / 0.10f;

  float pfPen = 0.0f;
  if (dPf < s.pfMin) pfPen = (s.pfMin - dPf) * 8.0f;
  else if (dPf > s.pfMax) pfPen = (dPf - s.pfMax) * 8.0f;

  return (eP * eP * 1.2f) + (eQ * eQ * 1.8f) + (eH3 * eH3 * 1.1f) +
         (eH5 * eH5 * 1.6f) + (eH7 * eH7 * 0.4f) + (pfPen * pfPen);
}

// Steady-state harmonic & Q decomposition (handles boot-up & simultaneous multi-load jumps)
static void reconcileSteadyStateLoads() {
  clearAllAppliances();

  if (realWatts < 18.0f) {
    unknownLoadWatts = (realWatts >= calNoiseFloorW) ? realWatts : 0.0f;
    return;
  }

  float remP = realWatts;
  float remQ = reactiveVar;
  float r3   = (h1 > 0.06f) ? (h3 / h1) : 0.0f;
  float r5   = (h1 > 0.06f) ? (h5 / h1) : 0.0f;
  float r7   = (h1 > 0.06f) ? (h7 / h1) : 0.0f;

  // 1. Detect Non-Linear SMPS (Laptop SMPS) via strong 5th + 3rd harmonic current
  if (h5 >= 0.08f && h3 >= 0.08f && remP >= 30.0f) {
    float smpsW = constrain(h5 * 415.0f, 35.0f, min(remP, 240.0f));
    // If no heavy resistive or inductive base exists, attribute full load to Laptop SMPS
    if (remP <= 260.0f && remQ < 15.0f) {
      smpsW = remP;
    }
    appliances[2].active     = true;
    appliances[2].watts      = smpsW;
    appliances[2].confidence = (uint8_t)constrain((int)(84 + min(13.0f, thdPct * 0.25f)), 72, 97);
    trackedQ[2]              = 0.0f;
    remP = max(0.0f, remP - smpsW);
  }

  // 2. Detect Heavy Inductive Compressor (AC Unit)
  if (remP >= 450.0f && remQ >= 140.0f) {
    float acW = (remP <= 1900.0f && remQ >= 140.0f) ? remP : min(remP, 1100.0f);
    appliances[3].active     = true;
    appliances[3].watts      = acW;
    appliances[3].confidence = 90;
    trackedQ[3]              = remQ;
    remP = max(0.0f, remP - acW);
    remQ = 0.0f;
  }

  // 3. Detect Medium Inductive Compressor (Refrig.)
  if (remP >= 120.0f && remP <= 420.0f && remQ >= 55.0f && remQ <= 260.0f) {
    float refW = min(remP, 360.0f);
    appliances[4].active     = true;
    appliances[4].watts      = refW;
    appliances[4].confidence = 88;
    trackedQ[4]              = remQ;
    remP = max(0.0f, remP - refW);
    remQ = 0.0f;
  }

  // 4. Detect Small Inductive Motor (Stand Fan) via +Q and 3rd harmonic signature
  // Works both solo (Mode 2) AND running beneath a Kettle (Mode 4, Q ~ +32 VAR, PF ~ 1.0)
  if (remQ >= 14.0f && remQ <= 90.0f && remP >= 25.0f) {
    float fanW;
    if (remP <= 130.0f) {
      fanW = remP;
    } else {
      // Estimate active power of inductive fan from its reactive power Q (PF ~ 0.80 -> P ~ 1.38 * Q)
      fanW = constrain(remQ * 1.40f, 30.0f, min(remP, 115.0f));
    }
    uint8_t conf = (h3 >= 0.03f) ? 91 : 85;
    appliances[1].active     = true;
    appliances[1].watts      = fanW;
    appliances[1].confidence = conf;
    trackedQ[1]              = remQ;
    remP = max(0.0f, remP - fanW);
    remQ = 0.0f;
  }

  // 5. Detect High-Power Pure Resistive Heater (Elec Kettle)
  if (remP >= 750.0f && fabsf(remQ) <= 55.0f) {
    appliances[0].active     = true;
    appliances[0].watts      = remP;
    appliances[0].confidence = (powerFactor >= 0.98f) ? 96 : 92;
    trackedQ[0]              = remQ;
    remP = 0.0f;
    remQ = 0.0f;
  }

  // Fallback single-load nearest-profile scoring if nothing matched above
  if (!appliances[0].active && !appliances[1].active && !appliances[2].active &&
      !appliances[3].active && !appliances[4].active) {
    int bestIdx = -1;
    float bestDist = 1e6f;
    for (int i = 0; i < MAX_APPLIANCES; i++) {
      float d = scoreApplianceMatch(i, realWatts, reactiveVar, r3, r5, r7);
      if (d < bestDist) {
        bestDist = d;
        bestIdx = i;
      }
    }
    if (bestIdx >= 0 && bestDist < 12.0f) {
      appliances[bestIdx].active     = true;
      appliances[bestIdx].watts      = realWatts;
      appliances[bestIdx].confidence = (uint8_t)constrain((int)(96.0f - bestDist * 3.0f), 65, 96);
      trackedQ[bestIdx]              = reactiveVar;
    }
  }

  recomputeApplianceTotals();
}

static void runProductionNilmClassifier() {
  // Boot initialization: decompose whatever loads are already running
  if (!nilmInitialized) {
    nilmInitialized = true;
    baseP  = realWatts;
    baseQ  = reactiveVar;
    baseH1 = h1;
    baseH3 = h3;
    baseH5 = h5;
    baseH7 = h7;
    reconcileSteadyStateLoads();
    snprintf(lastNilmEventType, sizeof(lastNilmEventType), "SYNC");
    snprintf(lastNilmEventApp, sizeof(lastNilmEventApp), "%s",
             recognizedCount > 0 ? "SteadyState" : "Standby");
    return;
  }

  // Standby floor check
  if (realWatts < 15.0f) {
    if (recognizedCount > 0) {
      snprintf(lastNilmEventType, sizeof(lastNilmEventType), "OFF");
      snprintf(lastNilmEventApp, sizeof(lastNilmEventApp), "All Loads");
      lastNilmDeltaP = realWatts - baseP;
      lastNilmDeltaQ = reactiveVar - baseQ;
    }
    clearAllAppliances();
    unknownLoadWatts = (realWatts >= calNoiseFloorW) ? realWatts : 0.0f;
    baseP = realWatts; baseQ = reactiveVar;
    baseH1 = h1; baseH3 = h3; baseH5 = h5; baseH7 = h7;
    eventPending = false;
    settleCount = 0;
    return;
  }

  float dP = realWatts - baseP;
  float dQ = reactiveVar - baseQ;
  bool stepDetected = (fabsf(dP) >= NILM_EVENT_DP_THRESH) || (fabsf(dQ) >= NILM_EVENT_DQ_THRESH);

  if (stepDetected) {
    if (!eventPending) {
      eventPending = true;
      candP = realWatts;
      candQ = reactiveVar;
      settleCount = 1;
      return; // Wait 1 more burst to confirm transition settled (inrush guard)
    }

    // Confirm load settled near candidate (not mid-transient)
    if (fabsf(realWatts - candP) < 30.0f && fabsf(reactiveVar - candQ) < 25.0f) {
      settleCount++;
    } else {
      candP = realWatts;
      candQ = reactiveVar;
      settleCount = 1;
      return;
    }

    if (settleCount < 2) return;

    // Settled step event confirmed! Compute delta harmonic ratios
    float dH1 = fabsf(h1 - baseH1);
    float dH3 = fabsf(h3 - baseH3);
    float dH5 = fabsf(h5 - baseH5);
    float dH7 = fabsf(h7 - baseH7);
    float r3  = (dH1 > 0.05f) ? (dH3 / dH1) : ((h1 > 0.06f) ? (h3 / h1) : 0.0f);
    float r5  = (dH1 > 0.05f) ? (dH5 / dH1) : ((h1 > 0.06f) ? (h5 / h1) : 0.0f);
    float r7  = (dH1 > 0.05f) ? (dH7 / dH1) : ((h1 > 0.06f) ? (h7 / h1) : 0.0f);

    lastNilmDeltaP = dP;
    lastNilmDeltaQ = dQ;
    bool handledSingleEvent = false;

    if (dP >= NILM_EVENT_DP_THRESH) {
      // --- ON EVENT ---
      int bestIdx = -1;
      float bestDist = 1e6f;
      for (int i = 0; i < MAX_APPLIANCES; i++) {
        if (appliances[i].active) continue;
        float dist = scoreApplianceMatch(i, dP, dQ, r3, r5, r7);
        if (dist < bestDist) {
          bestDist = dist;
          bestIdx = i;
        }
      }
      if (bestIdx >= 0 && bestDist < 10.0f) {
        appliances[bestIdx].active     = true;
        appliances[bestIdx].watts      = dP;
        appliances[bestIdx].confidence = (uint8_t)constrain((int)(97.0f - bestDist * 3.0f), 65, 97);
        trackedQ[bestIdx]              = dQ;
        snprintf(lastNilmEventType, sizeof(lastNilmEventType), "ON");
        snprintf(lastNilmEventApp, sizeof(lastNilmEventApp), "%s", appliances[bestIdx].name);
        handledSingleEvent = true;
      }
    } else if (dP <= -NILM_EVENT_DP_THRESH) {
      // --- OFF EVENT ---
      float dropP = -dP;
      float dropQ = -dQ;
      int bestIdx = -1;
      float bestErr = 1e6f;
      for (int i = 0; i < MAX_APPLIANCES; i++) {
        if (!appliances[i].active) continue;
        float eP = fabsf(appliances[i].watts - dropP) / max(30.0f, appliances[i].watts * 0.35f);
        float eQ = fabsf(trackedQ[i] - dropQ) / max(20.0f, fabsf(trackedQ[i]) * 0.50f + 15.0f);
        float err = eP * eP + eQ * eQ;
        if (err < bestErr) {
          bestErr = err;
          bestIdx = i;
        }
      }
      if (bestIdx >= 0 && bestErr < 6.0f) {
        snprintf(lastNilmEventType, sizeof(lastNilmEventType), "OFF");
        snprintf(lastNilmEventApp, sizeof(lastNilmEventApp), "%s", appliances[bestIdx].name);
        appliances[bestIdx].active     = false;
        appliances[bestIdx].watts      = 0.0f;
        appliances[bestIdx].confidence = 0;
        trackedQ[bestIdx]              = 0.0f;
        handledSingleEvent = true;
      }
    }

    recomputeApplianceTotals();

    // If multiple appliances changed simultaneously (e.g., Mode 0 -> Mode 4 or Kettle -> Fan),
    // reconcile full steady-state state against measured P, Q, and harmonics.
    float sumActiveW = 0.0f;
    float sumActiveQ = 0.0f;
    for (int i = 0; i < MAX_APPLIANCES; i++) {
      if (appliances[i].active) {
        sumActiveW += appliances[i].watts;
        sumActiveQ += trackedQ[i];
      }
    }
    if (!handledSingleEvent ||
        fabsf(realWatts - sumActiveW) > 35.0f ||
        fabsf(reactiveVar - sumActiveQ) > 25.0f) {
      reconcileSteadyStateLoads();
      snprintf(lastNilmEventType, sizeof(lastNilmEventType), "SYNC");
      snprintf(lastNilmEventApp, sizeof(lastNilmEventApp), "MultiLoad");
    }

    Serial.printf("{\"nilm_evt\":\"%s\",\"app\":\"%s\",\"dP\":%.1f,\"dQ\":%.1f,\"rec\":%d}\n",
                  lastNilmEventType, lastNilmEventApp, dP, dQ, recognizedCount);

    // Update sliding baseline to new steady state
    baseP  = realWatts;
    baseQ  = reactiveVar;
    baseH1 = h1;
    baseH3 = h3;
    baseH5 = h5;
    baseH7 = h7;
    eventPending = false;
    settleCount  = 0;
  } else {
    // Slow exponential baseline tracking during steady operation
    eventPending = false;
    settleCount  = 0;
    const float alpha = 0.12f;
    baseP  += alpha * (realWatts   - baseP);
    baseQ  += alpha * (reactiveVar - baseQ);
    baseH1 += alpha * (h1          - baseH1);
    baseH3 += alpha * (h3          - baseH3);
    baseH5 += alpha * (h5          - baseH5);
    baseH7 += alpha * (h7          - baseH7);
  }
}

// ============================================================================
// WAVEFORM DSP & ENERGY INTEGRATION
// ============================================================================
void processWaveforms() {
  float vMean = 0.0f, iMean = 0.0f;
  for (int n = 0; n < SAMPLES; n++) {
    vMean += rawV[n];
    iMean += rawI[n];
  }
  vMean /= SAMPLES;
  iMean /= SAMPLES;

  float vRawSig[SAMPLES];
  float iSig[SAMPLES];
  for (int n = 0; n < SAMPLES; n++) {
    vRawSig[n] = (rawV[n] - vMean) * calVPerCount;
    iSig[n]    = (rawI[n] - iMean) * calAPerCount;
  }

  // Apply fractional-sample phase-angle compensation to voltage waveform
  float vSig[SAMPLES];
  if (fabsf(calPhaseDeg) > 0.01f && actualSamplePeriodSec > 0.0f) {
    float freqRef = hasValidFreq ? gridFreqHz : 60.0f;
    float samplesPerCycle = 1.0f / (freqRef * actualSamplePeriodSec);
    float shift = (calPhaseDeg / 360.0f) * samplesPerCycle;
    for (int n = 0; n < SAMPLES; n++) {
      float idx = (float)n + shift;
      while (idx < 0.0f) idx += (float)SAMPLES;
      while (idx >= (float)SAMPLES) idx -= (float)SAMPLES;
      int i0 = (int)idx;
      int i1 = (i0 + 1) % SAMPLES;
      float frac = idx - (float)i0;
      vSig[n] = (1.0f - frac) * vRawSig[i0] + frac * vRawSig[i1];
    }
  } else {
    memcpy(vSig, vRawSig, sizeof(vSig));
  }

  float sumV2 = 0.0f, sumI2 = 0.0f, sumP = 0.0f;
  int risingCrossings = 0;
  float firstCrossF = -1.0f, lastCrossF = -1.0f;
  float prevV = 0.0f;

  for (int n = 0; n < SAMPLES; n++) {
    float v = vSig[n];
    float i = iSig[n];

    sumV2 += v * v;
    sumI2 += i * i;
    sumP  += v * i;

    if (n > 0 && prevV < 0.0f && v >= 0.0f) {
      float denom = v - prevV;
      float frac  = (denom > 1e-6f) ? (-prevV / denom) : 0.0f;
      float pos   = (float)(n - 1) + frac;
      if (risingCrossings == 0) firstCrossF = pos;
      lastCrossF = pos;
      risingCrossings++;
    }
    prevV = v;
  }

  vRms = sqrtf(sumV2 / SAMPLES);
  iRms = sqrtf(sumI2 / SAMPLES);
  float rawRealW = fabsf(sumP / SAMPLES);
  realWatts = (rawRealW >= calNoiseFloorW) ? rawRealW : 0.0f;
  apparentVA = vRms * iRms;
  powerFactor = (apparentVA > 1.0f) ? constrain(realWatts / apparentVA, 0.0f, 1.0f) : 1.0f;

  if (risingCrossings >= 2 && lastCrossF > firstCrossF && vRms > 50.0f) {
    float spanSec = (lastCrossF - firstCrossF) * actualSamplePeriodSec;
    float measuredHz = (float)(risingCrossings - 1) / spanSec;
    if (measuredHz >= 45.0f && measuredHz <= 65.0f) {
      gridFreqHz = measuredHz;
      hasValidFreq = true;
    }
  } else {
    hasValidFreq = false;
  }

  // Frequency-locked Hann DFT (prevents harmonic leakage from sample-period drift)
  float f0    = hasValidFreq ? gridFreqHz : 60.0f;
  float dtUse = (actualSamplePeriodSec > 0.00005f) ? actualSamplePeriodSec : 0.000260f;

  auto dftHann = [&](const float *sig, float targetHz, float &outRe, float &outIm) {
    float re = 0.0f, im = 0.0f;
    const float twoPiOverN = 2.0f * PI / (float)SAMPLES;
    const float omegaStep  = 2.0f * PI * targetHz * dtUse;
    for (int n = 0; n < SAMPLES; n++) {
      float win   = 0.5f * (1.0f - cosf(twoPiOverN * (float)n));
      float angle = omegaStep * (float)n;
      float val   = sig[n] * win;
      re += val * cosf(angle);
      im -= val * sinf(angle);
    }
    const float scale = 4.0f / (float)SAMPLES;
    outRe = re * scale;
    outIm = im * scale;
  };

  // Fundamental complex DFT for signed Reactive Power Q1 (+inductive, -capacitive)
  float vRe = 0.0f, vIm = 0.0f, iRe = 0.0f, iIm = 0.0f;
  dftHann(vSig, f0, vRe, vIm);
  dftHann(iSig, f0, iRe, iIm);
  reactiveVar = (realWatts > 0.0f) ? (0.5f * (vIm * iRe - vRe * iIm)) : 0.0f;

  // Odd current harmonics (1st, 3rd, 5th, 7th)
  float h3Re = 0.0f, h3Im = 0.0f;
  float h5Re = 0.0f, h5Im = 0.0f;
  float h7Re = 0.0f, h7Im = 0.0f;
  dftHann(iSig, 3.0f * f0, h3Re, h3Im);
  dftHann(iSig, 5.0f * f0, h5Re, h5Im);
  dftHann(iSig, 7.0f * f0, h7Re, h7Im);

  h1 = sqrtf(iRe * iRe + iIm * iIm);
  h3 = sqrtf(h3Re * h3Re + h3Im * h3Im);
  h5 = sqrtf(h5Re * h5Re + h5Im * h5Im);
  h7 = sqrtf(h7Re * h7Re + h7Im * h7Im);

  if (h1 > 0.08f) {
    thdPct = (sqrtf(h3 * h3 + h5 * h5 + h7 * h7) / h1) * 100.0f;
    hasValidThd = true;
  } else {
    thdPct = 0.0f;
    hasValidThd = false;
  }

  // Run Production Hybrid NILM Classifier
  runProductionNilmClassifier();

  // Integrate energy into Today, Current Bill, and LittleFS hourly history
  unsigned long nowMs = millis();
  if (lastEnergyIntegrateMs > 0) {
    double dtHours = (double)(nowMs - lastEnergyIntegrateMs) / 3600000.0;
    double deltaKwh = ((double)realWatts / 1000.0) * dtHours;
    if (deltaKwh > 0.0) {
      todayKwh    += deltaKwh;
      currBillKwh += deltaKwh;
      billingDirty = true;
      recordEnergySampleForHistory(deltaKwh, deltaKwh * (double)ratePhpPerKwh, realWatts);
    }
    todayCostPhp = (float)(todayKwh * (double)ratePhpPerKwh);
  }
  lastEnergyIntegrateMs = nowMs;

  hasValidSample = true;
}

void sampleAndProcessStep(unsigned long nowMs) {
  if (nowMs - lastSampleMs < SAMPLE_INTERVAL_MS) return;
  lastSampleMs = nowMs;

  uint32_t startBurstUs = micros();
  uint32_t nextSampleUs = startBurstUs;
  for (int i = 0; i < SAMPLES; i++) {
    while ((int32_t)(micros() - nextSampleUs) < 0) {}
    nextSampleUs += 260;
    rawV[i] = readMCP3208(0);
    rawI[i] = readMCP3208(1);
  }
  uint32_t endBurstUs = micros();
  actualSamplePeriodSec = (float)(endBurstUs - startBurstUs) / (SAMPLES * 1000000.0f);

  processWaveforms();
  packetCount++;

  if (devicePoweredOn) {
    Serial.printf("{\"pkt\":%lu,\"V\":%.1f,\"I\":%.2f,\"W\":%.0f,\"Q\":%.1f,\"PF\":%.2f,\"Hz\":%.1f,\"THD\":%.1f,\"todayKwh\":%.4f,\"billPhp\":%.2f,\"rec\":%d}\n",
                  (unsigned long)packetCount, vRms, iRms, realWatts, reactiveVar,
                  powerFactor, gridFreqHz, thdPct, todayKwh, getCurrentBillPhp(),
                  recognizedCount);
  }
}