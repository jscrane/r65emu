// FIXME: does this really belong in the core library?
// it only works on esp32 and rp2040 and is only used by invaders

#include "hardware.h"

#if defined(DAC_SOUND) && (defined(ARDUINO_ARCH_ESP32) || defined(ARDUINO_ARCH_RP2040))
#pragma message "DAC enabled"

#include <Arduino.h>
#include "sound_dac.h"

#if defined(ARDUINO_ARCH_ESP32)

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR timer_callback(void *arg) {

	portENTER_CRITICAL_ISR(&mux);
	((DAC *)arg)->on_tick();
	portEXIT_CRITICAL_ISR(&mux);
}

#define DAC_LOCK()	portENTER_CRITICAL(&mux)
#define DAC_UNLOCK()	portEXIT_CRITICAL(&mux)
#define DAC_ISR		IRAM_ATTR

#else // RP2040

#include <hardware/pwm.h>

static bool __not_in_flash_func(timer_callback)(repeating_timer_t *t) {

	((DAC *)t->user_data)->on_tick();
	return true;	// keep repeating
}

#define DAC_LOCK()	noInterrupts()
#define DAC_UNLOCK()	interrupts()
#define DAC_ISR

#endif

void DAC_ISR DAC::on_tick() {

	if (_bytes && _off < _size) {
		uint8_t v = pgm_read_byte((const uint8_t *)_bytes + _off);
#if defined(ARDUINO_ARCH_ESP32)
		dac_output_voltage(_channel, v);
#else
		pwm_set_gpio_level(_pin, v);
#endif
		_off = _off + 1;
	} else if (_bytes) {
		_bytes = 0;
#if defined(ARDUINO_ARCH_ESP32)
		dac_output_disable(_channel);
#else
		pwm_set_gpio_level(_pin, 0);
#endif
	}
}

DAC::DAC(unsigned pin, unsigned header): _header(header) {

#if defined(ARDUINO_ARCH_ESP32)
	if (pin == 25)
		_channel = DAC_CHAN_0;
	else if (pin == 26)
		_channel = DAC_CHAN_1;
#else
	_pin = pin;
#endif
}

void DAC::begin(unsigned freq) {

#if defined(ARDUINO_ARCH_ESP32)
	hw_timer_t *sample_timer = timerBegin(1000000);
	timerAttachInterruptArg(sample_timer, &timer_callback, this);
	timerAlarm(sample_timer, 1000000 / freq, true, 0);	// auto-reload
#else
	// 8-bit PWM at clk_sys/256: far above the audio band
	unsigned slice = pwm_gpio_to_slice_num(_pin);
	gpio_set_function(_pin, GPIO_FUNC_PWM);
	pwm_set_wrap(slice, 255);
	pwm_set_gpio_level(_pin, 0);
	pwm_set_enabled(slice, true);

	// negative delay: fixed interval between starts. Call from core 0 so
	// that the timer interrupt lands on the emulation core
	add_repeating_timer_us(-(int64_t)(1000000 / freq), timer_callback, this, &_timer);
#endif
}

const uint8_t *DAC::play(const uint8_t *bytes, unsigned size) {

	DAC_LOCK();
	const uint8_t *play = (const uint8_t *)_bytes;
	if (_off >= _size) {
		_bytes = bytes;
		_size = size;
		_off = _header;
#if defined(ARDUINO_ARCH_ESP32)
		dac_output_enable(_channel);
#endif
		play = bytes;
	}
	DAC_UNLOCK();
	return play;
}

#else
#pragma message "No DAC"
#endif
