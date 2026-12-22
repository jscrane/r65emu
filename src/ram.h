#pragma once

template<size_t N = 1024>
class ram: public Memory::Device {
public:
	static const size_t page_size = N;

	ram(): Memory::Device(N) {}

	void write(Memory::address a, uint8_t b) override { _mem[a] = b; }
	uint8_t read(Memory::address a) override { return _mem[a]; }

	void checkpoint(Checkpoint &s) override { s.write(_mem, N); }
	void restore(Checkpoint &s) override { s.read(_mem, N); }

private:
	uint8_t _mem[N];
};
