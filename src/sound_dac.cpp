// FIXME: does this really belong in the core library?
// it only works on esp32 and is only used by invaders

#include "hardware.h"

#if defined(DAC_SOUND) && defined(ARDUINO_ARCH_ESP32)
#pragma message "DAC enabled"

#include <Arduino.h>
#include <driver/timer.h>
#include "sound_dac.h"

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR timer_callback(void *arg) {

	portENTER_CRITICAL_ISR(&mux);
	((DAC *)arg)->on_tick();
	portEXIT_CRITICAL_ISR(&mux);
}

void IRAM_ATTR DAC::on_tick() {
	if (_bytes && _off < _size) {
		dac_output_voltage(_channel, _bytes[_off]);
		_off = _off + 1;
	} else if (_bytes) {
		_bytes = 0;
		dac_output_disable(_channel);
	}
}

DAC::DAC(unsigned pin, size_t header): _header(header) {

	if (pin == 25)
		_channel = DAC_CHAN_0;
	else if (pin == 26)
		_channel = DAC_CHAN_1;
}

void DAC::begin(unsigned freq) {

	hw_timer_t *sample_timer = timerBegin(1000000);
	timerAttachInterruptArg(sample_timer, &timer_callback, this);
	timerAlarm(sample_timer, 1000000 / freq, true, 0);	// auto-reload
}

const uint8_t *DAC::play(const uint8_t *bytes, unsigned size) {

	portENTER_CRITICAL(&mux);
	const uint8_t *play = (const uint8_t *)_bytes;
	if (_off == _size) {
		_bytes = bytes;
		_size = size;
		_off = _header;
		dac_output_enable(_channel);
		play = bytes;
	}
	portEXIT_CRITICAL(&mux);
	return play;
}

#else
#pragma message "No DAC"

// does nothing by default
void DAC::begin(unsigned pin, unsigned freq) {
}

const uint8_t *DAC::play(const uint8_t *bytes, unsigned size) {
	return 0;
}
#endif
