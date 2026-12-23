#pragma once

#include <stddef.h>
#include <stdint.h>

class Checkpoint;

class Checkpointable {
public:
	virtual void checkpoint(Checkpoint &) =0;
	virtual void restore(Checkpoint &) =0;
};

// Address-space geometry is compile-time so page/device tables remain static.
#ifndef MEMORY_ADDRESS_WIDTH
#define MEMORY_ADDRESS_WIDTH 16
#endif

#ifndef MEMORY_PAGE_WIDTH
#define MEMORY_PAGE_WIDTH (MEMORY_ADDRESS_WIDTH / 2)
#endif

#ifndef MEMORY_DEVICE_WIDTH
#define MEMORY_DEVICE_WIDTH (MEMORY_ADDRESS_WIDTH / 4)
#endif

class Memory: public Checkpointable {
public:
	typedef uint32_t address;

	static const unsigned address_bits = MEMORY_ADDRESS_WIDTH;
	static const unsigned page_bits = MEMORY_PAGE_WIDTH;

	static const size_t address_size = (1 << address_bits);
	static const size_t page_size = (1 << page_bits);

	static const unsigned address_mask = address_size - 1;

	class Device: public Checkpointable {
	public:
		Device(size_t extent): _extent(extent) {}
		virtual ~Device() {}

		size_t extent() const { return _extent; }
		void base(address a) { _base = a; }
		address base() const { return _base; }

		// offset is relative to base()
		virtual uint8_t read(address offset) =0;
		virtual void write(address offset, uint8_t b) =0;

		virtual uint16_t read_le(address offset) {
			return read(offset) | (read(offset + 1) << 8);
		}

		virtual void write_le(address offset, uint16_t w) {
			write(offset, w & 0xff);
			write(offset + 1, w >> 8);
		}

		virtual uint16_t read_be(address offset) {
			return read(offset + 1) | (read(offset) << 8);
		}

		virtual void write_be(address offset, uint16_t w) {
			write(offset + 1, w & 0xff);
			write(offset, w >> 8);
		}

	protected:
		address _base = 0;

	private:
		size_t _extent;
	};

	class Null: public Device {
	public:
		Null(size_t extent): Device(extent) {}

		uint8_t read(address offset) override;
		void write(address offset, uint8_t b) override;

		void checkpoint(Checkpoint &) override {};
		void restore(Checkpoint &) override {};
	};

	class Devices: public Device {
	public:
		static const unsigned device_bits = MEMORY_DEVICE_WIDTH;
		static const size_t device_size = (1 << device_bits);

		Devices(): Device(page_size), _nd(page_size) {
			put(_nd, 0);
		}

		uint8_t read(address offset) override;
		void write(address offset, uint8_t b) override;

		void checkpoint(Checkpoint &) override;
		void restore(Checkpoint &) override;

		void put(Device &d, address at);

	private:
		size_t slots(Device *dev) const {
			size_t e = dev->extent();
			return e / device_size + (e % device_size? 1: 0);
		}

		Device *_devices[page_size / device_size];
		Null _nd;
	};

	void put(Device &d, address base, size_t extent);

	void put(Device &d, address base) { put(d, base, d.extent()); }

	virtual Device *get(address a) const { return _pages[a / page_size]; }

	size_t pages(size_t extent) const {
		return extent / page_size + (extent % page_size? 1: 0);
	}

	uint8_t read(address a) const {
		a &= address_mask;
		Device *d = get(a);
		return d->read(a - d->base());
	}

	void write(address a, uint8_t b) const {
		a &= address_mask;
		Device *d = get(a);
		d->write(a - d->base(), b);
	}

	uint16_t read_le(address a) const {
		a &= address_mask;
		Device *d = get(a);
		address off = a - d->base();
		if (off + 1 < d->extent())
			return d->read_le(off);
		uint8_t lo = d->read(off), hi = get(a+1)->read(0);
		return lo | (hi << 8);
	}

	void write_le(address a, uint16_t w) const {
		a &= address_mask;
		Device *d = get(a);
		address off = a - d->base();
		if (off + 1 == d->extent()) {
			d->write(off, w & 0xff);
			get(a+1)->write(0, w >> 8);
		} else
			d->write_le(off, w);
	}

	uint16_t read_be(address a) const {
		a &= address_mask;
		Device *d = get(a);
		address off = a - d->base();
		if (off + 1 < d->extent())
			return d->read_be(off);
		uint8_t hi = d->read(off), lo = get(a+1)->read(0);
		return lo | (hi << 8);
	}

	void write_be(address a, uint16_t w) const {
		a &= address_mask;
		Device *d = get(a);
		address off = a - d->base();
		if (off + 1 == d->extent()) {
			d->write(off, w >> 8);
			get(a+1)->write(0, w & 0xff);
		} else
			d->write_be(off, w);
	}

	Memory(): _nd(address_size) {
		put(_nd, 0x0000);
	}

	virtual ~Memory() {}

	void checkpoint(Checkpoint &) override;

	void restore(Checkpoint &) override;

private:
	Device *_pages[address_size / page_size];

	Null _nd;
};
