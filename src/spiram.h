#pragma once

class SpiRAM;

class spiram: public Memory::Device {
public:
	spiram(SpiRAM &sram, size_t bytes): Memory::Device(bytes), spiRam(sram) {}

	virtual void checkpoint(Checkpoint &c) override { checkpoint(c, 0, extent()); }
	virtual void restore(Checkpoint &c) override { restore(c, 0, extent()); }

	void begin(uint8_t cs, int module);

	class Block: public Memory::Device {
	public:
		Block(spiram &sr, size_t size): Memory::Device(size), _sr(sr) {
			_block_offset = _sr.allocate(size);
		}

		void write(Memory::address a, uint8_t c) override {
			_sr.write(a + _block_offset, c);
		}

		uint8_t read(Memory::address a) override {
			return _sr.read(a + _block_offset);
		}

		void checkpoint(Checkpoint &c) override {
			_sr.checkpoint(c, _block_offset, extent());
		}

		void restore(Checkpoint &c) override {
			_sr.restore(c, _block_offset, extent());
		}

	private:
		Memory::address _block_offset;

		spiram &_sr;
	};

private:
	void write(Memory::address offset, uint8_t c) override;
	uint8_t read(Memory::address offset) override;

	void checkpoint(Checkpoint &, Memory::address, size_t);
	void restore(Checkpoint &, Memory::address, size_t);

	Memory::address _next_block = 0;

	Memory::address allocate(size_t size) {
		Memory::address offset = _next_block;
		_next_block += size;
		return offset;
	}

	SpiRAM &spiRam;
};

extern class spiram sram;
