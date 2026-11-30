// FIXME: does this really belong in the core library?
// it only works on esp32 and is only used by invaders

#include <Arduino.h>

#include "hardware.h"
#include "sound_dac.h"

#if defined(DAC_SOUND) && defined(ARDUINO_ARCH_ESP32)
#pragma message "DAC enabled"

static DAC *s;

#include <driver/timer.h>
#include <driver/dac.h>

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static dac_channel_t channel;

static void IRAM_ATTR timer_callback() {
	s->on_tick();
}

void IRAM_ATTR DAC::on_tick() {

	portENTER_CRITICAL_ISR(&mux);
	if (_bytes && _off < _size) {
		dac_output_voltage(channel, _bytes[_off]);
		_off = _off + 1;
	} else if (_bytes) {
		_bytes = 0;
		dac_output_disable(channel);
	}
	portEXIT_CRITICAL_ISR(&mux);
}

void DAC::begin(unsigned pin, unsigned freq) {

	if (pin == 25)
		channel = DAC_CHAN_0;
	else if (pin == 26)
		channel = DAC_CHAN_1;

	s = this;
	hw_timer_t *sample_timer = timerBegin(1000000);
	timerAttachInterrupt(sample_timer, &timer_callback);
	timerAlarm(sample_timer, 1000000 / freq, true, 0);	// auto-reload
}

const uint8_t *DAC::play(const uint8_t *bytes, unsigned size) {

	portENTER_CRITICAL(&mux);
	const uint8_t *play = (const uint8_t *)_bytes;
	if (_off == _size) {
		_bytes = bytes;
		_size = size;
		_off = 0;
		dac_output_enable(channel);
		play = bytes;
	}
	portEXIT_CRITICAL(&mux);
	return play;
}

#else
#pragma message "No DAC"

// does nothing by default
void DAC::begin(unsigned channel, unsigned freq) {
}

const uint8_t *DAC::play(const uint8_t *bytes, unsigned size) {
	return 0;
}
#endif
