#pragma once

#include <hardware.h>

#if defined(DAC_SOUND)
#include <driver/dac.h>
#endif

class DAC {
public:
	DAC(unsigned pin, unsigned header = 0);

	void begin(unsigned freq);
	const uint8_t *play(const uint8_t *bytes, unsigned size);
	void on_tick();

private:
	volatile const uint8_t *_bytes;
	volatile unsigned _size, _off;

#if defined(DAC_SOUND)
	dac_channel_t _channel;
#endif
	const unsigned _header;
};
