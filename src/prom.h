#pragma once

class prom: public Memory::Device {
public:
	prom(const uint8_t *mem, size_t size): Memory::Device(size), _mem(mem) {}

	void write(Memory::address, uint8_t) override {}
	uint8_t read(Memory::address a) override { return pgm_read_byte(_mem + a); }

	void checkpoint(Checkpoint &) override {};
	void restore(Checkpoint &) override {};
private:
	const uint8_t *_mem;
};
