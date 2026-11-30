// Tiny stand-in for Arduino.h so the screen layouts can be drawn on a PC (previews).
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
static inline uint32_t millis() { return 0; }
