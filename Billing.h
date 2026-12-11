#pragma once
#include <Arduino.h>
#include <time.h>

double  getCurrentBillPhp();
bool    getValidLocalTime(struct tm &t);
int     daysInMonth(int year, int month1to12);
int32_t prevYearMonth(int year, int month1to12);
void    syncTimeFromEpoch(time_t epoch);

void    saveBillingCheckpointToNVS();
void    saveAllBillingToNVS();
void    loadAllBillingFromNVS();

void    performBillRollover();
void    setDayOfMonthMode(uint8_t day);
void    setEveryNDaysMode(uint8_t days);
void    triggerBillArrived();
void    resetTrackingToDefault();

void    checkMidnightAndRollover();
void    billingTick(unsigned long nowMs);
void    showToast(const char *line1, const char *line2 = "");

void    resetTodaySessionData();
void    resetAllFactoryData();
