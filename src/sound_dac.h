#pragma once

#include <stdint.h>
#include <hardware.h>

#if defined(DAC_SOUND) && defined(ARDUINO_ARCH_ESP32)
#include <driver/dac.h>
#endif

class DAC {
public:
	DAC(unsigned pin, unsigned header = 0);

	void begin(unsigned freq);
	const uint8_t *play(const uint8_t *bytes, unsigned size);
	void on_tick();

private:
	const volatile uint8_t *_bytes = 0;
	volatile unsigned _size = 0, _off = 0;

#if defined(DAC_SOUND)
	dac_channel_t _channel;
#endif
	const unsigned _header;
};
