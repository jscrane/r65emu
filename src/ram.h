#pragma once

template<size_t N = 1024>
class ram: public Memory::Device {
public:
	static const size_t page_size = N;

	ram(): Memory::Device(N) {}

	uint8_t read(Memory::address a) override { return _mem[a]; }
	void write(Memory::address a, uint8_t b) override { _mem[a] = b; }

	uint16_t read_le(Memory::address a) override { return _mem[a] | (_mem[a+1] << 8); }
	void write_le(Memory::address a, uint16_t w) override { _mem[a] = (w & 0xff); _mem[a+1] = (w >> 8); }

	uint16_t read_be(Memory::address a) override { return _mem[a+1] | (_mem[a] << 8); }
	void write_be(Memory::address a, uint16_t w) override { _mem[a+1] = (w & 0xff); _mem[a] = (w >> 8); }

	void checkpoint(Checkpoint &s) override { s.write(_mem, N); }
	void restore(Checkpoint &s) override { s.read(_mem, N); }

private:
	uint8_t _mem[N];
};
