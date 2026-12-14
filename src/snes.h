#pragma once

#include <stdint.h>

class SNES {
public:
	enum Button : uint16_t {
		B	= 1 << 0,
		Y	= 1 << 1,
		SELECT	= 1 << 2,
		START	= 1 << 3,
		UP	= 1 << 4,
		DOWN	= 1 << 5,
		LEFT	= 1 << 6,
		RIGHT	= 1 << 7,
		A	= 1 << 8,
		X	= 1 << 9,
		L	= 1 << 10,
		R	= 1 << 11
	};

	SNES(uint8_t data, uint8_t latch, uint8_t clock): 
		_data(data), _latch(latch), _clock(clock) {}
	SNES();

	void begin();
	uint16_t read();
	bool is_pressed(Button button) { return (read() & button) != 0; }

private:
	uint8_t _data;
	uint8_t _latch;
	uint8_t _clock;
};
