#pragma once

#define STR_HELPER(x) #x
#define STR(x) STR_HELPER(x)

#if defined(HARDWARE_H)
#include HARDWARE_H

#elif defined(BOARD) && __has_include(STR(hw/BOARD.h))
#include STR(hw/BOARD.h)

#elif defined(ARDUINO_TTGO_T7_V14_Mini32)
#include "hw/ttgo-t7-v14-mini32.h"

#elif defined(ARDUINO_ESP32_SBC_FABGL)
#include "hw/esp32-sbc-fabgl.h"

#elif defined(ARDUINO_ADAFRUIT_FEATHER_RP2040_DVI)
#include "hw/adafruit_feather_dvi.h"

#else
#include "hw/user.h"
#endif
