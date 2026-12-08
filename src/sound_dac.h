#pragma once

#include <stdint.h>
#include <hardware.h>

#if defined(DAC_SOUND) && defined(ARDUINO_ARCH_ESP32)
#include <driver/dac.h>
#elif defined(DAC_SOUND) && defined(ARDUINO_ARCH_RP2040)
#include <pico/time.h>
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

#if defined(DAC_SOUND) && defined(ARDUINO_ARCH_ESP32)
	dac_channel_t _channel;
#elif defined(DAC_SOUND) && defined(ARDUINO_ARCH_RP2040)
	unsigned _pin;
	repeating_timer_t _timer;
#endif
	const unsigned _header;
};
