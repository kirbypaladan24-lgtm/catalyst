#pragma once
#include <Arduino.h>

void initInputs();
void clearPendingInputs();
void handleKeyPress(char key);
void processInputs(unsigned long nowMs);
