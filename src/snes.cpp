#include <Arduino.h>

#include "hardware.h"
#include "snes.h"

#if defined(USE_SNES)
SNES::SNES(): SNES(SNES_DATA, SNES_LATCH, SNES_CLOCK) {}

void SNES::begin() {
	pinMode(_data, INPUT_PULLUP);
	pinMode(_latch, OUTPUT);
	pinMode(_clock, OUTPUT);

	digitalWrite(_latch, LOW);
	digitalWrite(_clock, LOW);
}

uint16_t SNES::read() {
	uint16_t buttons = 0;

	digitalWrite(_latch, HIGH);
	delayMicroseconds(12);
	digitalWrite(_latch, LOW);

	for (uint8_t i = 0; i < 16; ++i) {
		if (digitalRead(_data) == LOW)
			buttons |= (1u << i);

		digitalWrite(_clock, HIGH);
		delayMicroseconds(6);
		digitalWrite(_clock, LOW);
		delayMicroseconds(6);
	}

	return buttons;
}
#endif
