#pragma once
#include <Arduino.h>

void initDisplayAndLeds();
void writeRgbChannel(uint8_t pin, bool on);
void setAllLedsOff();
void updateStatusLeds();

void playRetroBootAnimation();
void playRetroShutdownAnimation();

void enterDisplaySleep();
void wakeDisplay();
void enterSoftPowerOff();
void powerOnDevice();
void triggerDeviceRestart();

void renderOLED();
