#include "debounce.h"
#include "machine.h"

bool Debounce::update(bool raw) {

	uint32_t now = _machine->microseconds();

	if (raw != _candidate) {
		_candidate = raw;
		_changed_at = now;
	}

	if (_candidate != _state && now - _changed_at >= _delay) {
		_state = _candidate;
		return _state;
	}

	return false;
}
