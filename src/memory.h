#pragma once

#include <stddef.h>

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
		virtual void access(address a) { _acc = a-_base; }
		void base(address a) { _base = a; }
		address base() const { return _base; }

		virtual void operator=(uint8_t) =0;
		virtual operator uint8_t() =0;

		// Plain memory, which reads and writes without side effects, can return a
		// pointer to its first byte so that a CPU can access it directly instead of
		// through operator[]. nullptr (the default) means "use operator[]".
		virtual const uint8_t *fast_read_ptr() { return nullptr; }
		virtual uint8_t *fast_write_ptr() { return nullptr; }

	protected:
		address _acc = 0, _base = 0;

	private:
		size_t _extent;
	};

	class Null: public Device {
	public:
		Null(size_t extent): Device(extent) {}

		void operator=(uint8_t) override;
		operator uint8_t() override;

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

		void operator=(uint8_t) override;
		operator uint8_t() override;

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

	Device &operator[](address a) const {
		a &= address_mask;
		Device *d = get(a);
		d->access(a);
		return *d;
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
