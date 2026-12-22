#pragma once

// dram -- heap-allocated ram (e.g., psram)
//
template<size_t N>
class dram: public Memory::Device {
public:
	dram(): Memory::Device(N) {}

	void begin() {
		_mem = (uint8_t *)malloc(N);
	}

	virtual ~dram() {
		if (_mem) free(_mem);
	}

	void checkpoint(Checkpoint &s) override { s.write(_mem, N); }
	void restore(Checkpoint &s) override { s.read(_mem, N); }

	void write(Memory::address a, uint8_t b) override { _mem[a] = b; }
	uint8_t read(Memory::address a) override { return _mem[a]; }

private:
	uint8_t *_mem;
};
