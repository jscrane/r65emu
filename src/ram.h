#pragma once

template<size_t N = 1024>
class ram: public Memory::Device {
public:
	static const size_t page_size = N;

	ram(): Memory::Device(N) {}

	inline void set(Memory::address a, uint8_t b) { _mem[a] = b; }
	inline uint8_t get(Memory::address a) { return _mem[a]; }

	const uint8_t *fast_read_ptr() override { return _mem; }
	uint8_t *fast_write_ptr() override { return _mem; }

	void operator= (uint8_t c) override { set(_acc, c); }
	operator uint8_t() override { return get(_acc); }

	void checkpoint(Checkpoint &s) override { s.write(_mem, N); }
	void restore(Checkpoint &s) override { s.read(_mem, N); }

private:
	uint8_t _mem[N];
};
