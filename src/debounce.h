#pragma once

#include <stdint.h>

class Debounce {
public:
	Debounce(uint32_t delay_ms = 30): _delay(delay_ms * 1000) {}
	bool update(bool raw);

private:
	uint32_t _delay;
	uint32_t _changed_at = 0;
	bool _candidate = false;
	bool _state = false;
};
