#include <stdint.h>

#include "machine.h"
#include "memory.h"
#include "debugging.h"

void Memory::put(Device &dev, address base, size_t extent) {
	Device **d = _pages + base/page_size;

	unsigned size = pages(extent);
	while (size--)
		*d++ = &dev;

	dev.base(base);
}

void Memory::Devices::put(Device &dev, address base) {
	unsigned slot = base / device_size;
	Device **d = &_devices[slot];

	unsigned ds = slots(&dev);
	while (ds--)
		*d++ = &dev;

	dev.base(base);
}

uint8_t Memory::Null::read(address offset) {
	DBG_MEM("< Null: %04x", offset);
	return 0;
}

void Memory::Null::write(address offset, uint8_t b) {
	DBG_MEM("> Null: %04x %02x", offset, b);
}

uint8_t Memory::Devices::read(address offset) {
	unsigned slot = offset / device_size;
	DBG_MEM("< Devices: %d %04x", slot, offset);
	Device *d = _devices[slot];
	return d->read(offset - d->base());
}

void Memory::Devices::write(address offset, uint8_t b) {
	unsigned slot = offset / device_size;
	DBG_MEM("> Devices: %d %04x %02x", slot, offset, b);
	Device *d = _devices[slot];
	d->write(offset - d->base(), b);
}

void Memory::Devices::checkpoint(Checkpoint &c) {

	for (size_t i = 0; i < page_size / device_size; i++) {
		Device *dev = _devices[i];
		if (dev->base() == i * device_size)
			dev->checkpoint(c);
	}
}

void Memory::Devices::restore(Checkpoint &c) {

	for (size_t i = 0; i < page_size / device_size; i++) {
		Device *dev = _devices[i];
		if (dev->base() == i * device_size)
			dev->restore(c);
	}
}

void Memory::checkpoint(Checkpoint &c) {

	for (address addr = 0; addr < address_size; addr += page_size) {
		Device *dev = get(addr);
		if (dev->base() == addr)
			dev->checkpoint(c);
		_machine->yield();
	}
}

void Memory::restore(Checkpoint &c) {

	for (address addr = 0; addr < address_size; addr += page_size) {
		Device *dev = get(addr);
		if (dev->base() == addr)
			dev->restore(c);
		_machine->yield();
	}
}
