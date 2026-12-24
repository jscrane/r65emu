#pragma once

class prom: public Memory::Device {
public:
	prom(const uint8_t *mem, size_t size): Memory::Device(size), _mem(mem) {}

	uint8_t read(Memory::address a) override { return pgm_read_byte(_mem + a); }
	void write(Memory::address, uint8_t) override {}

	uint16_t read_le(Memory::address a) override { return pgm_read_byte(_mem + a) | (pgm_read_byte(_mem + a + 1) << 8); }
	void write_le(Memory::address a, uint16_t w) override {}

	uint16_t read_be(Memory::address a) override { return pgm_read_byte(_mem + a + 1) | (pgm_read_byte(_mem + a) << 8); }
	void write_be(Memory::address a, uint16_t w) override {}

	void checkpoint(Checkpoint &) override {};
	void restore(Checkpoint &) override {};
private:
	const uint8_t *_mem;
};
