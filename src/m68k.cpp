#include <cstdint>
#include <cstdio>

#include "compat.h"
#include "machine.h"
#include "memory.h"
#include "CPU.h"
#include "m68k.h"
#include "debugging.h"

// M68K_IN_IRAM: on the ESP32, put the core's hot functions in IRAM so they don't
// run from flash through the cache (about 1.6x faster on a TTGO VGA32)
#if defined(M68K_IN_IRAM) && defined(ARDUINO_ARCH_ESP32)
#include <esp_attr.h>
#define M68K_HOT IRAM_ATTR
#else
#define M68K_HOT
#endif

// Direct pointers to plain memory, one per fast page: a page qualifies when a single
// device covers all of it and offers a pointer (Memory::Device::fast_read_ptr/fast_write_ptr).
// Built on reset(), so devices must be mapped before the CPU is reset.
void m68k::build_fast_pages() {
	const uint32_t page = 1u << FAST_PAGE_BITS;
	for (unsigned p = 0; p < FAST_PAGES; p++) {
		_rfast[p] = nullptr;
		_wfast[p] = nullptr;

		uint32_t start = p * page;
		Memory::Device *dev = _mem.get(start);
		if (!dev || start < dev->base() || start + page > dev->base() + dev->extent())
			continue;

		bool same = true;
		for (uint32_t a = start; a < start + page && same; a += Memory::page_size)
			same = (_mem.get(a) == dev);
		if (!same)
			continue;

		uint32_t off = start - dev->base();
		const uint8_t *r = dev->fast_read_ptr();
		uint8_t *w = dev->fast_write_ptr();
		_rfast[p] = r? r + off: nullptr;
		_wfast[p] = w? w + off: nullptr;
	}
}

void m68k::reset() {

	build_fast_pages();
	_halted = false;
	_nmi = false;
	_stopped = false;

	ssp(read_vector(INITIAL_SSP));
	pc(read_vector(INITIAL_PC));
	sr(0x2700);
}

M68K_HOT void m68k::begin_instruction() {

	_trapped = false;
	_fault_pc_words = _fault_data = _fault_idle = 0;
	_cyc_start = cycles();
	_fault_pc_base = PC;			// address of the opcode itself, pre-fetch
	_src_needed_ea_computation = false;	// "no EA-computing source seen yet" -- the right default for ADDQ, ADD Dn,<ea>, etc.
}

M68K_HOT void m68k::run(unsigned instructions) {

	while (!halted() && instructions--) {

		begin_instruction();
		if (is_interrupted()) {
			uint8_t level = _nmi? 7: _ipl;
			_nmi = _stopped = false;
			take_interrupt(level);
			cycles(44);
			begin_instruction();	// fresh state for the interrupt's first instruction

		} else if (_stopped) {
			cycles(4);
			continue;
		}

		bool traced = _sr & T_FLAG;	// sampled at instruction start, after any interrupt entry
		_current_op = fetch16();
		decode_execute(_current_op);

		if (traced && !halted() && !_trapped) {
			raise_exception(TRACE);
			cycles(34);		// datasheet figure, unverified
		}
	}
}

M68K_HOT void m68k::illegal(uint16_t op) {
	PC -= 2;
	raise_exception(ILLEGAL_INSTRUCTION);
	cycles(34);
}

M68K_HOT inline bool is_x_shape(uint16_t op) {
	return ((op >> 6) & 7) >= 0b100 && ((op >> 6) & 7) <= 0b110 && (op & 0x30) == 0;
}

M68K_HOT inline bool is_exg(uint16_t op) {
        uint16_t fields = op & 0x01F8;
        return (fields == 0x0140) || (fields == 0x0148) || (fields == 0x0188);
}

M68K_HOT void m68k::decode_execute(uint16_t op) {
	switch((op >> 12) & 0x0f) {
	case 0b0000:		// immediate
		immediate(op);
		break;
	case 0b0001:		// move byte
		moveb(op);
		break;
	case 0b0010:		// move long
		movel(op);
		break;
	case 0b0011:		// move word
		movew(op);
		break;
	case 0b0100:
		misc(op);	// miscellaneous
		break;
	case 0b0101:		// ADDQ / SUBQ / Scc / DBcc
		quick(op);
		break;
	case 0b0110:		// Bcc / BSR / BRA
		bcc(op);
		break;
	case 0b0111:		// MOVEQ
		moveq(op);
		break;
	case 0b1000:		// OR / DIVU / DIVS / SBCD
		if ((op & 0x01c0) == 0x00c0)
			divu(op);
		else if ((op & 0x01c0) == 0x01c0)
			divs(op);
		else if ((op & 0x01f0) == 0x0100)
			sbcd(op);
		else
			bit_or(op);
		break;
	case 0b1001:		// SUB / SUBX
		if (is_x_shape(op))
			subx(op);
		else
			sub(op);
		break;
	case 0b1010:
		PC -= 2;
		raise_exception(LINE_A_EXCEPTION);
		cycles(34);
		break;
	case 0b1011:		// EOR / CMP / CMPA
		if (!(op & 0x0100) || (op & 0x00c0) == 0x00c0)
			cmp(op);		// CMP.b/w/l, CMPA.w/l
		else if ((op & 0x0038) == 0x0008)
			cmp(op);		// CMPM.b/w/l -- mode==001 within opmode 100/101/110
		else
			bit_eor(op);
		break;
	case 0b1100:		// EXG / AND / MULU / MULS / ABCD
		if (is_exg(op))
			exg(op);
		else if ((op & 0x01c0) == 0x00c0)
			mulu(op);
		else if ((op & 0x01c0) == 0x01c0)
			muls(op);
		else if ((op & 0x01f0) == 0x0100)
			abcd(op);
		else
			bit_and(op);
		break;
	case 0b1101:		// ADD / ADDX
		if (is_x_shape(op))
			addx(op);
		else
			add(op);
		break;
	case 0b1110:		// ASL / ASR / LSL / LSR / ROL / ROR / ROXL / ROXR
		if ((op & 0x00c0) == 0x00c0)
			shift_rotate_memory(op);
		else
			shift_rotate_register(op);
		break;
	case 0b1111:
		PC -= 2;
		raise_exception(LINE_F_EXCEPTION);
		cycles(34);
		break;
	}
}

// modes
static constexpr uint8_t DataReg = 0;		// Dn
static constexpr uint8_t AddrReg = 1;		// An
static constexpr uint8_t Indirect = 2;		// (An)
static constexpr uint8_t PostInc = 3;		// (An)+
static constexpr uint8_t PreDec = 4;		// -(An)
static constexpr uint8_t Disp16 = 5;		// (d16, An)
static constexpr uint8_t Index8 = 6;		// (d8, An, Dn)
static constexpr uint8_t Absolute = 7;

// EA register within Absolute mode
static constexpr uint8_t AbsoluteW = 0;		// <addr>.w
static constexpr uint8_t AbsoluteL = 1;		// <addr>.l
static constexpr uint8_t PCDisp16 = 2;		// (d16, PC)
static constexpr uint8_t PCIndex8 = 3;		// (d8, Dn, PC)
static constexpr uint8_t Immediate = 4;		// #<data>

// size
static constexpr uint8_t SizeByte = 0b00;
static constexpr uint8_t SizeWord = 0b01;
static constexpr uint8_t SizeLong = 0b10;
static constexpr uint8_t SizeIllegal = 0b11;

M68K_HOT static int fault_pc_words_for_mode(int mode, int reg, int size, bool is_destination, bool is_move_destination) {
	switch (mode) {
	case DataReg: case AddrReg: case Indirect: return 0;
	case PostInc: return 0;							// (An)+ -- true count, both src and dst
	case PreDec: return is_destination && is_move_destination? 1: 0;	// -(An) -- phantom only as destination
	case Disp16: case Index8: return 1;
	case Absolute:
		switch (reg) {
		case AbsoluteW: return 1;			// (xxx).w
		case AbsoluteL: return is_destination? 1: 2;	// (xxx).l -- asymmetric, verified
		case PCDisp16: case PCIndex8: return 1;
		case Immediate: return size == 4? 2: 1;		// #imm
		}
	}
	return 0;
}

// These are just bus cycles (4 each) plus idle, e.g. (d8,An,Xn).w = ext-word fetch 4
// + index idle 2 + operand read 4 = 10.  Verified against 47,423 ADD/SUB/AND/OR/CMP
// <ea>,Dn vectors (.b/.w/.l); EA cost is instruction-independent.
M68K_HOT static uint8_t ea_cycles(int mode, int reg, int size) {
	static const uint8_t w[]  = { 0, 0, 4, 4, 6, 8, 10 };		// modes 0-6, byte/word
	static const uint8_t l[]  = { 0, 0, 8, 8, 10, 12, 14 };		// modes 0-6, long
	static const uint8_t w7[] = { 8, 12, 8, 10, 4 };		// (xxx).w (xxx).l (d16,PC) (d8,PC,Xn) #imm
	static const uint8_t l7[] = { 12, 16, 12, 14, 8 };
	if (mode != Absolute)
		return (size == 4? l: w)[mode];
	return reg <= Immediate? (size == 4? l7: w7)[reg]: 0;
}

// indexed by ctl_index(): (An) (d16,An) (d8,An,Xn) (xxx).w (xxx).l (d16,PC) (d8,PC,Xn)
static const uint8_t lea_c[] = {  4,  8, 12,  8, 12,  8, 12 };
static const uint8_t pea_c[] = { 12, 16, 20, 16, 20, 16, 20 };
static const uint8_t jmp_c[] = {  8, 10, 14, 10, 12, 10, 14 };
static const uint8_t jsr_c[] = { 16, 18, 22, 18, 20, 18, 22 };

M68K_HOT static int ctl_index(int mode, int reg) {
	switch (mode) {
	case 2: return 0;
	case 5: return 1;
	case 6: return 2;
	default: return 3 + reg;	// mode 7: reg 0..3 = (xxx).w (xxx).l (d16,PC) (d8,PC,Xn)
	}
}

M68K_HOT static uint8_t move_dst_cycles(int mode, int reg, int size) {
	static const uint8_t w[] = { 4, 4,  8,  8,  8, 12, 14 };	// Dn An (An) (An)+ -(An) (d16,An) (d8,An,Xn)
	static const uint8_t l[] = { 4, 4, 12, 12, 12, 16, 18 };
	if (mode == Absolute)
		return (size == 4? 16: 12) + 4 * reg;		// (xxx).w, (xxx).l
	return (size == 4? l: w)[mode];
}

M68K_HOT static uint8_t movem_base(bool to_regs, int mode, int reg) {
	//                              Dn An (An) (An)+ -(An) (d16,An) (d8,An,Xn)
	static const uint8_t rm[]  = {  0, 0,  8,   0,    8,    12,      14 };
	static const uint8_t mr[]  = {  0, 0, 12,  12,    0,    16,      18 };
	static const uint8_t rm7[] = { 12, 16 };			// (xxx).w (xxx).l
	static const uint8_t mr7[] = { 16, 20, 16, 18 };		// (xxx).w (xxx).l (d16,PC) (d8,PC,Xn)
	if (mode == Absolute)
		return (to_regs? mr7: rm7)[reg];
	return (to_regs? mr: rm)[mode];
}

M68K_HOT static inline uint8_t ea_idle(int mode, int reg, bool move_dst) {
	return ((mode == PreDec && !move_dst) || mode == Index8 || (mode == Absolute && reg == PCIndex8))? 2: 0;
}

M68K_HOT m68k::EA m68k::decode_ea_inner(int mode, int reg, int size, bool is_destination, bool is_move_destination) {

	if (!is_destination) {
		// Dn, An, #imm need no address-computation unit at all
		_src_needed_ea_computation = !(mode == DataReg || mode == AddrReg || (mode == Absolute && reg == Immediate));
	}

	int words;
	if (is_destination && mode == Absolute && reg == AbsoluteL) {
		// (xxx).l as destination: cross-operand rule, verified 100%
		words = _src_needed_ea_computation ? 1 : 2;
	} else {
		words = fault_pc_words_for_mode(mode, reg, size, is_destination, is_move_destination);
	}
	_fault_pc_words += words;
	_fault_idle += ea_idle(mode, reg, is_move_destination);

	switch (mode) {
	case DataReg: return EA{ EA::RegD, reg };
	case AddrReg: return EA{ EA::RegA, reg };

	case Indirect: // (An)
		return mem_ea(a(reg));

	case PostInc: { // (An)+  -- increment deferred; only commits if the access succeeds
		uint32_t addr = a(reg);
		int step = (reg == 7 && size == 1) ? 2 : size;
		EA e = mem_ea(addr);
		e.has_postinc  = true;
		e.postinc_reg  = reg;
		e.postinc_step = step;
		return e;
	}
	case PreDec: { // -(An)  -- same A7 rule, decrement happens before use
		uint32_t addr = a(reg);
		int step = (reg == 7 && size == 1) ? 2 : size;
		a(reg, addr - step);
		return mem_ea(a(reg));
	}
	case Disp16: { // (d16,An)
		int16_t disp = (int16_t)fetch16();
		return mem_ea(a(reg) + disp);
	}
	case Index8: { // (d8,An,Xn)
		uint16_t ext = fetch16();
		int  xreg  = (ext >> 12) & 7;
		bool xIsA  = (ext >> 15) & 1;
		bool xLong = (ext >> 11) & 1;
		int8_t disp8 = (int8_t)(ext & 0xff);
		int32_t xval = xIsA ? (int32_t)a(xreg) : (int32_t)d(xreg);
		if (!xLong) xval = (int16_t)xval;   // word-sized index sign-extends
		return mem_ea(a(reg) + xval + disp8);
	}
	case Absolute:
		switch (reg) {
		case AbsoluteW: { // (xxx).w -- sign-extended to 32 bits per the 68k spec
			int16_t w = (int16_t)fetch16();
			return mem_ea((uint32_t)(int32_t)w);
		}
		case AbsoluteL: { // (xxx).l
			return mem_ea(fetch32());
		}
		case PCDisp16: { // (d16,PC) -- base is the extension word's OWN address
			Memory::address ext_addr = pc();
			int16_t disp = (int16_t)fetch16();
			return mem_ea(ext_addr + disp);
		}
		case PCIndex8: { // (d8,PC,Xn) -- same PC-relative base rule
			Memory::address ext_addr = pc();
			uint16_t ext = fetch16();
			int  xreg  = (ext >> 12) & 7;
			bool xIsA  = (ext >> 15) & 1;
			bool xLong = (ext >> 11) & 1;
			int8_t disp8 = (int8_t)(ext & 0xff);
			int32_t xval = xIsA ? (int32_t)a(xreg) : (int32_t)d(xreg);
			if (!xLong) xval = (int16_t)xval;
			return mem_ea(ext_addr + xval + disp8);
		}
		case Immediate: { // #imm -- size-dependent: byte/word need one word, long needs two
			if (size == 4) {
				return EA{ EA::Imm, 0, 0, fetch32() };
			}
			uint16_t w = fetch16();   // byte immediate: low byte of this word; word immediate: the whole word
			return EA{ EA::Imm, 0, 0, w };
		}
		}
	}
	illegal(0);		// unreachable for a correctly-built decode table
	return EA{};
}

M68K_HOT m68k::EA m68k::decode_ea(int mode, int reg, int size, bool is_destination, bool is_move_destination) {
	EA e = decode_ea_inner(mode, reg, size, is_destination, is_move_destination);
	e.cycles = ea_cycles(mode, reg, size);
	return e;
}

M68K_HOT void m68k::commit_postinc(const EA &e) {
	if (e.has_postinc)
		a(e.postinc_reg, a(e.postinc_reg) + e.postinc_step);
}

M68K_HOT uint8_t m68k::read_byte(const EA &e) {
	switch (e.kind) {
	case EA::RegD: return (uint8_t)d(e.reg);
	case EA::RegA: return (uint8_t)a(e.reg);   // shouldn't occur for .b
	case EA::Mem:  return read8(e.addr);
	case EA::Imm:  return (uint8_t)e.value;
	}
	return 0;
}

M68K_HOT uint16_t m68k::read_word(const EA &e) {
	switch (e.kind) {
	case EA::RegD: return (uint16_t)d(e.reg);
	case EA::RegA: return (uint16_t)a(e.reg);   // shouldn't occur for .w
	case EA::Mem:  return read16(e.addr);
	case EA::Imm:  return (uint16_t)e.value;
	}
	return 0;
}

M68K_HOT uint32_t m68k::read_long(const EA &e) {
	switch (e.kind) {
	case EA::RegD: return (uint32_t)d(e.reg);
	case EA::RegA: return (uint32_t)a(e.reg);   // shouldn't occur for .l
	case EA::Mem:  return read32(e.addr);
	case EA::Imm:  return (uint32_t)e.value;
	}
	return 0;
}

M68K_HOT void m68k::write_byte(const EA &e, uint8_t v) {
	switch (e.kind) {
	case EA::RegD: d(e.reg, (d(e.reg) & 0xffffff00) | v); break;	// upper 24 bits untouched
	case EA::RegA: break;   // illegal target for .b, never called
	case EA::Mem:  write8(e.addr, v); break;
	case EA::Imm:  break;   // illegal target
	}
}

M68K_HOT void m68k::write_word(const EA &e, uint16_t v) {
	switch (e.kind) {
	case EA::RegD: d(e.reg, (d(e.reg) & 0xffff0000) | v); break;	// upper 16 bits untouched
	case EA::RegA: break;	// never called (movea)
	case EA::Mem:  write16(e.addr, v); break;
	case EA::Imm:  break;   // illegal target
	}
}

M68K_HOT void m68k::write_long(const EA &e, uint32_t v) {
	switch (e.kind) {
	case EA::RegD: d(e.reg, v); break;   // full 32 bits -- no masking, unlike byte/word
	case EA::RegA: break;	// never called (movea)
	case EA::Mem:  write32(e.addr, v); break;
	case EA::Imm:  break;
	}
}

// LONG-sized -(An)/(An)+ do NOT decrement/increment by 4 in one step --
// verified empirically: real 68000 does two separate word transactions,
// each with its own 2-byte register step. For -(An), the LOW-order word
// is written first (at addr-2), then the HIGH-order word (at addr-4) --
// final memory layout is normal big-endian, only the transaction ORDER is
// reversed. For (An)+, by symmetry, HIGH-order word first (at the
// original address), then LOW-order word (at addr+2).
//
// Since addr and addr+/-2 always share the same parity, a LONG auto-inc/dec
// access either succeeds completely or faults entirely on the FIRST
// sub-transaction -- there's no partial-success case.
M68K_HOT uint32_t m68k::read_long_predec(int reg) {
	// no _fault_pc_words contribution -- source reads are their true count (0), verified
	_src_needed_ea_computation = true;
	_fault_idle += 2;
	uint32_t addr = a(reg) - 4;
	a(reg, addr);		// full decrement commits unconditionally, upfront
	uint32_t hi = read16(addr);
	if (_trapped) return 0;
	uint32_t lo = read16(addr + 2);
	if (_trapped) return 0;
	return (hi << 16) | lo;
}

M68K_HOT uint32_t m68k::read_long_predec_x(int reg) {
	// no _fault_pc_words contribution -- source reads are their true count (0), verified
	_src_needed_ea_computation = true;
	uint32_t addr = a(reg) - 2;
	a(reg, addr);		// first sub-decrement commits unconditionally
	uint32_t lo = read16(addr);
	if (_trapped) return 0;
	addr -= 2;
	a(reg, addr);
	uint32_t hi = read16(addr);
	if (_trapped) return 0;
	return (hi << 16) | lo;
}

M68K_HOT uint32_t m68k::read_long_postinc(int reg) {
	// no _fault_pc_words contribution -- source reads are their true count (0), verified
	_src_needed_ea_computation = true;
	uint32_t addr = a(reg);
	a(reg, addr + 4);	// full increment commits unconditionally, upfront
	uint32_t hi = read16(addr);
	if (_trapped) return 0;
	uint32_t lo = read16(addr + 2);
	if (_trapped) return 0;
	return (hi << 16) | lo;
}

M68K_HOT void m68k::write_long_predec(int reg, uint32_t v) {
	uint32_t addr = a(reg) - 2;
	a(reg, addr);                              // predec always commits, even on fault
	write16(addr, (uint16_t)(v & 0xffff));     // low word first
	if (_trapped) return;
	addr -= 2;
	a(reg, addr);
	write16(addr, (uint16_t)(v >> 16));        // high word second
	if (_trapped) return;
}

M68K_HOT void m68k::write_long_postinc(int reg, uint32_t v) {
	uint32_t addr = a(reg);
	write16(addr, (uint16_t)(v >> 16));        // high word first, at original address
	if (_trapped) return;                      // write-postinc: only commit on success
	a(reg, addr + 2);
	addr += 2;
	write16(addr, (uint16_t)(v & 0xffff));     // low word second
	if (_trapped) return;
	a(reg, addr + 2);
}

// write-back to memory cycles
M68K_HOT static inline int wb(int mode) { return mode == DataReg? 0: 4; }

M68K_HOT static inline bool ea_is_reg_or_imm(int mode, int reg) { return mode == DataReg || mode == AddrReg || (mode == Absolute && reg == Immediate); }

M68K_HOT void m68k::immediate(uint16_t op) {

	switch (op) {
	case 0x003c: {	// ORItoCCR
		uint8_t imm = (uint8_t)fetch16();
		update_ccr(imm | ccr());
		cycles(20);
		return;
	}
	case 0x007c:	// ORItoSR
		if (!is_set(S_FLAG)) {
			raise_exception(PRIVILEGE_VIOLATION);
			cycles(34);
			return;
		}
		update_sr(fetch16() | sr());
		cycles(20);
		return;
	case 0x023c: {	// ANDItoCCR
		uint8_t imm = (uint8_t)fetch16();
		update_ccr(imm & ccr());
		cycles(20);
		return;
	}
	case 0x027c:	// ANDItoSR
		if (!is_set(S_FLAG)) {
			raise_exception(PRIVILEGE_VIOLATION);
			cycles(34);
			return;
		}
		update_sr(fetch16() & sr());
		cycles(20);
		return;
	case 0x0a3c: {	// EORItoCCR
		uint8_t imm = (uint8_t)fetch16();
		update_ccr(imm ^ ccr());
		cycles(20);
		return;
	}
	case 0x0a7c:	// EORItoSR
		if (!is_set(S_FLAG)) {
			raise_exception(PRIVILEGE_VIOLATION);
			cycles(34);
			return;
		}
		update_sr(fetch16() ^ sr());
		cycles(20);
		return;
	}

	int reg = op & 7;

	if ((op & 0xf138) == 0x0108) {	// MOVEP
		uint8_t dreg = (op >> 9) & 7, mode = (op >> 6) & 7;
		uint32_t addr = a(reg) + (int16_t)fetch16();
		uint32_t val = d(dreg);

		switch (mode) {
		case 0b100: {	// MOVEP.w Memory to Register
			uint8_t b0 = read8(addr), b1 = read8(addr + 2);
			d(dreg, (val & 0xffff0000) | ((uint16_t)b0 << 8) | b1);
			cycles(16);
			return;
		}
		case 0b110: {	// MOVEP.w Register to Memory
			write8(addr, (val >> 8) & 0xff);
			write8(addr + 2, val & 0xff);
			cycles(16);
			return;
		}
		case 0b101: {	// MOVEP.l Memory to Register
			uint8_t b0 = read8(addr), b1 = read8(addr + 2), b2 = read8(addr + 4), b3 = read8(addr + 6);
			d(dreg, ((uint32_t)b0 << 24) | ((uint32_t)b1 << 16) | ((uint32_t)b2 << 8) | b3);
			cycles(24);
			return;
		}
		case 0b111: {	// MOVEP.l Register to Memory
			write8(addr, (val >> 24) & 0xff);
			write8(addr + 2, (val >> 16) & 0xff);
			write8(addr + 4, (val >> 8) & 0xff);
			write8(addr + 6, val & 0xff);
			cycles(24);
			return;
		}
		default:
			illegal(op);
			return;
		}
	}

	int mode = (op >> 3) & 7;

	uint16_t dbop = (op & 0x0140);		// dynamic bit operations
	if (dbop == 0x0100 || dbop == 0x0140 || dbop == 0x0180 || dbop == 0x01c0) {
		uint8_t type = (op >> 6) & 3;	// 0=BTST, 1=BCHG, 2=BCLR, 3=BSET
		uint32_t bit = d((op >> 9) & 7);
		bit_operation(true, mode, reg, bit, type);
		return;
	}

	if ((op & 0x0f00) == 0x0800) {		// static bit operations
		uint8_t type = (op >> 6) & 3;	// 0=BTST, 1=BCHG, 2=BCLR, 3=BSET
		uint32_t bit = fetch16() & 0xff;
		bit_operation(false, mode, reg, bit, type);
		return;
	}

	switch (op & 0xffc0) {
	case 0x0000: {	// ORI.b
		uint8_t imm = (uint8_t)fetch16();
		EA ea = decode_ea(mode, reg, 1, true);
		uint8_t dest = read_byte(ea);
		commit_postinc(ea);
		uint8_t v = (dest | imm);
		write_byte(ea, v);
		set_nz((int8_t)v);
		clr_vc();
		cycles(8 + ea.cycles + wb(mode));
		return;
	}
	case 0x0040: {	// ORI.w
		_fault_pc_words += 1;
		_src_needed_ea_computation = false;
		uint16_t imm = fetch16();
		EA ea = decode_ea(mode, reg, 2, true);
		uint16_t dest = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint16_t v = (dest | imm);
			write_word(ea, v);
			set_nz((int16_t)v);
			clr_vc();
			cycles(8 + ea.cycles + wb(mode));
		}
		return;
	}
	case 0x0080: {	// ORI.l
		_fault_pc_words += 2;
		_src_needed_ea_computation = false;
		uint32_t imm = fetch32();
		EA ea = decode_ea(mode, reg, 4, true);
		uint32_t dest = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t v = (dest | imm);
			write_long(ea, v);
			set_nz((int32_t)v);
			clr_vc();
			cycles(16 + ea.cycles + wb(mode));
		}
		return;
	}
	case 0x0200: {	// ANDI.b
		uint8_t imm = (uint8_t)fetch16();
		EA ea = decode_ea(mode, reg, 1, true);
		uint8_t dest = read_byte(ea);
		commit_postinc(ea);
		uint8_t v = (dest & imm);
		write_byte(ea, v);
		set_nz((int8_t)v);
		clr_vc();
		cycles(8 + ea.cycles + wb(mode));
		return;
	}
	case 0x0240: {	// ANDI.w
		_fault_pc_words += 1;
		_src_needed_ea_computation = false;
		uint16_t imm = fetch16();
		EA ea = decode_ea(mode, reg, 2, true);
		uint16_t dest = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint16_t v = (dest & imm);
			write_word(ea, v);
			set_nz((int16_t)v);
			clr_vc();
			cycles(8 + ea.cycles + wb(mode));
		}
		return;
	}
	case 0x0280: {	// ANDI.l
		_fault_pc_words += 2;
		_src_needed_ea_computation = false;
		uint32_t imm = fetch32();
		EA ea = decode_ea(mode, reg, 4, true);
		uint32_t dest = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t v = (dest & imm);
			write_long(ea, v);
			set_nz((int32_t)v);
			clr_vc();
			cycles(16 + ea.cycles + wb(mode));
		}
		return;
	}
	case 0x0400: {	// SUBI.b
		uint8_t imm = (uint8_t)fetch16();
		EA ea = decode_ea(mode, reg, 1, true);
		uint8_t dest = read_byte(ea);
		commit_postinc(ea);
		int16_t v = (int16_t)dest - (int16_t)imm;
		uint8_t res = (uint8_t)v;
		write_byte(ea, res);
		set_nz((int8_t)res);
		bool imm_neg = (imm & 0x80), dest_neg = (dest & 0x80), res_neg = (res & 0x80);
		set_flag(V_FLAG, (dest_neg != imm_neg) && (res_neg == imm_neg));
		set_flag(C_FLAG | X_FLAG, v < 0);
		cycles(8 + ea.cycles + wb(mode));
		return;
	}
	case 0x0440: {	// SUBI.w
		_fault_pc_words += 1;
		_src_needed_ea_computation = false;
		uint16_t imm = fetch16();
		EA ea = decode_ea(mode, reg, 2, true);
		uint16_t dest = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			int32_t v = (int32_t)dest - (int32_t)imm;
			uint16_t res = (uint16_t)v;
			write_word(ea, res);
			set_nz((int16_t)res);
			bool imm_neg = (imm & 0x8000), dest_neg = (dest & 0x8000), res_neg = (res & 0x8000);
			set_flag(V_FLAG, (dest_neg != imm_neg) && (res_neg == imm_neg));
			set_flag(C_FLAG | X_FLAG, v < 0);
			cycles(8 + ea.cycles + wb(mode));
		}
		return;
	}
	case 0x0480: {	// SUBI.l
		_fault_pc_words += 2;
		_src_needed_ea_computation = false;
		uint32_t imm = fetch32();
		EA ea = decode_ea(mode, reg, 4, true);
		uint32_t dest = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			int64_t v = (int64_t)dest - (int64_t)imm;
			uint32_t res = (uint32_t)v;
			write_long(ea, res);
			set_nz((int32_t)res);
			bool imm_neg = (imm & 0x80000000), dest_neg = (dest & 0x80000000), res_neg = (res & 0x80000000);
			set_flag(V_FLAG, (dest_neg != imm_neg) && (res_neg == imm_neg));
			set_flag(C_FLAG | X_FLAG, v < 0);
			cycles(16 + ea.cycles + wb(mode));
		}
		return;
	}
	case 0x0600: {	// ADDI.b
		uint8_t imm = (uint8_t)fetch16();
		EA ea = decode_ea(mode, reg, 1, true);
		uint8_t dest = read_byte(ea);
		commit_postinc(ea);
		int16_t v = (int16_t)dest + (int16_t)imm;
		uint8_t res = (uint8_t)v;
		write_byte(ea, res);
		set_nz((int8_t)res);
		bool imm_neg = (imm & 0x80), dest_neg = (dest & 0x80), res_neg = (res & 0x80);
		set_flag(V_FLAG, (dest_neg == imm_neg) && (res_neg != imm_neg));
		set_flag(C_FLAG | X_FLAG, v & 0x100);
		cycles(8 + ea.cycles + wb(mode));
		return;
	}
	case 0x0640: {	// ADDI.w
		_fault_pc_words += 1;
		_src_needed_ea_computation = false;
		uint16_t imm = fetch16();
		EA ea = decode_ea(mode, reg, 2, true);
		uint16_t dest = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			int32_t v = (int32_t)dest + (int32_t)imm;
			uint16_t res = (uint16_t)v;
			write_word(ea, res);
			set_nz((int16_t)res);
			bool imm_neg = (imm & 0x8000), dest_neg = (dest & 0x8000), res_neg = (res & 0x8000);
			set_flag(V_FLAG, (dest_neg == imm_neg) && (res_neg != imm_neg));
			set_flag(C_FLAG | X_FLAG, v & 0x10000);
			cycles(8 + ea.cycles + wb(mode));
		}
		return;
	}
	case 0x0680: {	// ADDI.l
		_fault_pc_words += 2;			// .l immediate = 2 words, bypasses decode_ea entirely
		_src_needed_ea_computation = false;	// immediate source -- never needs EA computation,
		uint32_t imm = fetch32();
		EA ea = decode_ea(mode, reg, 4, true);
		uint32_t dest = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			int64_t v = (int64_t)dest + (int64_t)imm;
			uint32_t res = (uint32_t)v;
			write_long(ea, res);
			set_nz((int32_t)res);
			bool imm_neg = (imm & 0x80000000), dest_neg = (dest & 0x80000000), res_neg = (res & 0x80000000);
			set_flag(V_FLAG, (dest_neg == imm_neg) && (res_neg != imm_neg));
			set_flag(C_FLAG | X_FLAG, v & 0x100000000);
			cycles(16 + ea.cycles + wb(mode));
		}
		return;
	}
	case 0x0a00: {	// EORI.b
		uint8_t imm = (uint8_t)fetch16();
		EA ea = decode_ea(mode, reg, 1, true);
		uint8_t dest = read_byte(ea);
		commit_postinc(ea);
		uint8_t v = (dest ^ imm);
		write_byte(ea, v);
		set_nz((int8_t)v);
		clr_vc();
		cycles(8 + ea.cycles + wb(mode));
		return;
	}
	case 0x0a40: {	// EORI.w
		_fault_pc_words += 1;
		_src_needed_ea_computation = false;
		uint16_t imm = fetch16();
		EA ea = decode_ea(mode, reg, 2, true);
		uint16_t dest = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint16_t v = (dest ^ imm);
			write_word(ea, v);
			set_nz((int16_t)v);
			clr_vc();
			cycles(8 + ea.cycles + wb(mode));
		}
		return;
	}
	case 0x0a80: {	// EORI.l
		_fault_pc_words += 2;
		_src_needed_ea_computation = false;
		uint32_t imm = fetch32();
		EA ea = decode_ea(mode, reg, 4, true);
		uint32_t dest = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t v = (dest ^ imm);
			write_long(ea, v);
			set_nz((int32_t)v);
			clr_vc();
			cycles(16 + ea.cycles + wb(mode));
		}
		return;
	}
	case 0x0c00: {	// CMPI.b
		uint8_t imm = (uint8_t)fetch16();
		EA ea = decode_ea(mode, reg, 1, true);
		uint8_t dest = read_byte(ea);
		commit_postinc(ea);
		int16_t v = (int16_t)dest - (int16_t)imm;
		uint8_t res = (uint8_t)v;
		set_nz((int8_t)res);
		bool imm_neg = (imm & 0x80), dest_neg = (dest & 0x80), res_neg = (res & 0x80);
		set_flag(V_FLAG, (dest_neg != imm_neg) && (res_neg == imm_neg));
		set_flag(C_FLAG, dest < imm);
		cycles(8 + ea.cycles);
		return;
	}
	case 0x0c40: {	// CMPI.w
		_fault_pc_words += 1;
		_src_needed_ea_computation = false;
		uint16_t imm = fetch16();
		EA ea = decode_ea(mode, reg, 2, true);
		uint16_t dest = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			int32_t v = (int32_t)dest - (int32_t)imm;
			uint16_t res = (uint16_t)v;
			set_nz((int16_t)res);
			bool imm_neg = (imm & 0x8000), dest_neg = (dest & 0x8000), res_neg = (res & 0x8000);
			set_flag(V_FLAG, (dest_neg != imm_neg) && (res_neg == imm_neg));
			set_flag(C_FLAG, dest < imm);
			cycles(8 + ea.cycles);
		}
		return;
	}
	case 0x0c80: {	// CMPI.l
		_fault_pc_words += 2;
		_src_needed_ea_computation = false;
		uint32_t imm = fetch32();
		EA ea = decode_ea(mode, reg, 4, true);
		uint32_t dest = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t res = dest - imm;
			set_nz((int32_t)res);
			bool imm_neg = (imm & 0x80000000), dest_neg = (dest & 0x80000000), res_neg = (res & 0x80000000);
			set_flag(V_FLAG, (dest_neg != imm_neg) && (res_neg != dest_neg));
			set_flag(C_FLAG, dest < imm);
			cycles(6 + ea.cycles + (ea_is_reg_or_imm(mode, reg)? 8: 6));
		}
		return;
	}
	}
}

M68K_HOT void m68k::bit_operation(bool is_dynamic, uint8_t mode, uint8_t reg, uint32_t bit_num, uint8_t type) {

	if (mode == DataReg) {	// destination is Dn (long)
		uint32_t val = d(reg);
		bit_num &= 31;
		uint32_t bit = (1U << bit_num);
		set_flag(Z_FLAG, (val & bit) == 0);
		switch (type) {
		case 0:		// BTST
			cycles(is_dynamic? 6: 10);
			break;
		case 1:		// BCHG
			d(reg, val ^ bit);
			cycles((is_dynamic? 6: 10) + (bit_num & 16? 2: 0));
			break;
		case 2:		// BCLR
			d(reg, val & ~bit);
			cycles((is_dynamic? 8: 12) + (bit_num & 16? 2: 0));
			break;
		case 3:		// BSET
			d(reg, val | bit);
			cycles((is_dynamic? 6: 10) + (bit_num & 16? 2: 0));
			break;
		}
	} else {		// destination is memory (byte)
		EA ea = decode_ea(mode, reg, 1);
		uint8_t val = read_byte(ea);
		bit_num &= 7;
		uint8_t bit = (1 << bit_num);
		set_flag(Z_FLAG, (val & bit) == 0);
		switch (type) {
		case 0:		// BTST
			cycles((is_dynamic? 4: 8) + (ea.kind == EA::Imm? 2: 0) + ea.cycles);
			break;
		case 1:		// BCHG
			write_byte(ea, val ^ bit);
			cycles((is_dynamic? 8: 12) + ea.cycles);
			break;
		case 2:		// BCLR
			write_byte(ea, val & ~bit);
			cycles((is_dynamic? 8: 12) + ea.cycles);
			break;
		case 3:		// BSET
			write_byte(ea, val | bit);
			cycles((is_dynamic? 8: 12) + ea.cycles);
			break;
		}
		commit_postinc(ea);
	}
}

M68K_HOT void m68k::moveb(uint16_t op) {
	int dreg  = (op >> 9) & 7, dmode = (op >> 6) & 7;
	int smode = (op >> 3) & 7, sreg  =  op	   & 7;

	EA src = decode_ea(smode, sreg, 1);	// consumes source extension word(s)
	uint8_t v = read_byte(src);
	commit_postinc(src);
	cycles(ea_cycles(smode, sreg, 1) + move_dst_cycles(dmode, dreg, 1));

	set_nz((int8_t)v);
	clr_vc();

	EA dst = decode_ea(dmode, dreg, 1);	// consumes dest extension word(s)
	write_byte(dst, v);
	commit_postinc(dst);
}

M68K_HOT void m68k::movew(uint16_t op) {
	int dreg  = (op >> 9) & 7, dmode = (op >> 6) & 7;
	int smode = (op >> 3) & 7, sreg  =  op       & 7;

	EA src = decode_ea(smode, sreg, 2);
	uint16_t v = read_word(src);
	commit_postinc(src);			// unconditional -- a read's postinc commits even if the read faults
	if (_trapped) return;

	cycles(ea_cycles(smode, sreg, 2) + move_dst_cycles(dmode, dreg, 2));

	if (dmode == AddrReg) {			// MOVEA.w
		a(dreg, (uint32_t)(int16_t)v);
		return;
	}

	set_nz((int16_t)v);
	clr_vc();

	EA dst = decode_ea(dmode, dreg, 2, true, true);
	write_word(dst, v);
	if (_trapped) return;
	commit_postinc(dst);			// conditional -- a write's postinc only commits on success
}

M68K_HOT void m68k::movel(uint16_t op) {
	int dreg  = (op >> 9) & 7, dmode = (op >> 6) & 7;
	int smode = (op >> 3) & 7, sreg  =  op       & 7;

	uint32_t v;
	if (smode == PostInc)
		v = read_long_postinc(sreg);
	else if (smode == PreDec)
		v = read_long_predec(sreg);
	else {
		EA src = decode_ea(smode, sreg, 4);
		v = read_long(src);
		commit_postinc(src);
	}
	if (_trapped) return;

	cycles(ea_cycles(smode, sreg, 4) + move_dst_cycles(dmode, dreg, 4));

	if (dmode == AddrReg) {			// MOVEA.l
		a(dreg, v);
		return;
	}

	set_nz((int32_t)v);
	clr_vc();

	if (dmode == PostInc)
		write_long_postinc(dreg, v);
	else if (dmode == PreDec) {
		_fault_pc_words += 1;
		write_long_predec(dreg, v);
	} else {
		EA dst = decode_ea(dmode, dreg, 4, true, true);
		write_long(dst, v);
		if (_trapped) return;
		commit_postinc(dst);
	}
}

M68K_HOT void m68k::moveq(uint16_t op) {
	// MOVE.q
	int dreg = (op >> 9) & 7;
	uint8_t v = (op & 0xff);
	set_nz((int8_t)v);
	clr_vc();
	d(dreg, (uint32_t)(int32_t)(int8_t)v);
	cycles(4);
}

M68K_HOT void m68k::quick(uint16_t op) {

	// ADDQ / SUBQ
	int quick_data = (op >> 9) & 7;
	if (quick_data == 0) quick_data = 8;

	int mode = (op >> 3) & 7;
	int reg = op & 7;

	switch (op & 0xf1c0) {
	case 0x5000: {	// ADDQ.b
		EA ea = decode_ea(mode, reg, 1, true);
		uint8_t u = read_byte(ea);
		uint16_t v = (uint16_t)u + quick_data;
		commit_postinc(ea);
		write_byte(ea, (uint8_t)v);
		set_nz((int8_t)v);
		set_flag(V_FLAG, !(u & 0x80) && is_set(N_FLAG));
		set_flag(C_FLAG | X_FLAG, v & 0x0100);
		cycles(4 + ea.cycles + wb(mode));
		return;
	}
	case 0x5040: {	// ADDQ.w
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);
		uint32_t v = (uint32_t)u + quick_data;
		commit_postinc(ea);
		if (_trapped) return;

		if (mode == AddrReg) {
			// the whole address register is used, whatever the size
			a(reg, a(reg) + quick_data);
			cycles(8);
			return;
		}

		write_word(ea, (uint16_t)v);
		set_nz((int16_t)v);
		set_flag(V_FLAG, !(u & 0x8000) && is_set(N_FLAG));
		set_flag(C_FLAG | X_FLAG, v & 0x00010000);
		cycles(4 + ea.cycles + wb(mode));
		return;
	}
	case 0x5080: {	// ADDQ.l
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);
		uint64_t v = (uint64_t)u + quick_data;
		commit_postinc(ea);
		if (_trapped) return;

		if (mode == AddrReg) {
			a(reg, (uint32_t)v);
			cycles(6);
			return;
		}

		write_long(ea, (uint32_t)v);
		set_nz((int32_t)v);
		set_flag(V_FLAG, !(u & 0x80000000) && is_set(N_FLAG));
		set_flag(C_FLAG | X_FLAG, v & 0x100000000ULL);
		cycles(8 + ea.cycles + wb(mode));
		return;
	}
	case 0x50c0:
	case 0x51c0: {	// Scc / DBcc
		int condition = (op >> 8) & 0x0f;

		if ((op & 0x0038) != 0x0008) {	// Scc
			EA dst = decode_ea(mode, reg, 1, true);
			bool cond = eval_cc(condition);
			write_byte(dst, condition != 1 && cond? 0xff: 0x00);
			commit_postinc(dst);
			cycles(mode == DataReg? (cond? 6: 4): 8 + dst.cycles);
			return;
		}
		// DBcc
		uint32_t base = pc();
		int16_t offset = (int16_t)fetch16();
		if (!eval_cc(condition)) {
			uint16_t count = d(reg);
			count--;
			d(reg, (d(reg) & 0xffff0000) | count);
			if (count != 0xffff) {
				jump_to(base + offset);
				cycles(10);
			}
		} else
			cycles(12);
		return;
	}
	case 0x5100: {	// SUBQ.b
		EA ea = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(ea);
		uint16_t v = (uint16_t)u - quick_data;
		commit_postinc(ea);
		write_byte(ea, (uint8_t)v);
		set_nz((int8_t)v);
		set_flag(V_FLAG, (u & 0x80) && !is_set(N_FLAG));
		set_flag(C_FLAG | X_FLAG, v & 0x0100);
		cycles(4 + ea.cycles + wb(mode));
		return;
	}
	case 0x5140: {	// SUBQ.w
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);

		uint32_t v = (uint32_t)u - quick_data;
		commit_postinc(ea);
		if (_trapped) return;

		if (mode == AddrReg) {
			// the whole address register is used, whatever the size
			a(reg, a(reg) - quick_data);
			cycles(8);
			return;
		}

		write_word(ea, (uint16_t)v);
		set_nz((int16_t)v);
		set_flag(V_FLAG, (u & 0x8000) && !is_set(N_FLAG));
		set_flag(C_FLAG | X_FLAG, v & 0x00010000);
		cycles(4 + ea.cycles + wb(mode));
		return;
	}
	case 0x5180: {	// SUBQ.l
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);

		uint64_t v = (uint64_t)u - quick_data;
		commit_postinc(ea);
		if (_trapped) return;

		if (mode == AddrReg) {
			a(reg, (uint32_t)v);
			cycles(6);
			return;
		}

		write_long(ea, (uint32_t)v);
		set_nz((int32_t)v);
		set_flag(V_FLAG, (u & 0x80000000) && !is_set(N_FLAG));
		set_flag(C_FLAG | X_FLAG, v & 0x100000000ULL);
		cycles(8 + ea.cycles + wb(mode));
		return;
	}
	}
	illegal(op);
}

M68K_HOT void m68k::misc(uint16_t op) {
	switch (op) {
	case 0x4e70:	// RESET
		if (!(_sr & S_FLAG)) {
			raise_exception(PRIVILEGE_VIOLATION);
			cycles(34);
			return;
		}
		// pulses external RESET* line to peripherals -- no CPU-visible state
		// change beyond normal instruction completion; confirmed against real
		// vectors (register/memory state identical before/after)
		if (_reset_instruction_handler)
			_reset_instruction_handler();
		cycles(132);
		return;
	case 0x4e71:	// NOP
		cycles(4);
		return;
	case 0x4e72:	// STOP
		if (!(_sr & S_FLAG)) {
			raise_exception(PRIVILEGE_VIOLATION);
			cycles(34);
			return;
		}
		update_sr(fetch16());
		_stopped = true;
		cycles(4);
		return;
	case 0x4e75:	// RTS
		cycles(16);
		jump_to(pop32());
		return;
	case 0x4e73: {	// RTE
		if (!is_set(S_FLAG)) {
			raise_exception(PRIVILEGE_VIOLATION);
			cycles(34);
			return;
		}
		uint16_t sr = pop16();
		uint32_t target = pop32();
		update_sr(sr);
		cycles(20);
		jump_to(target);
		return;
	}
	case 0x4e76:	// TRAPV
		if (is_set(V_FLAG)) {
			raise_exception(TRAPV);
			cycles(34);
			return;
		}
		cycles(4);
		return;
	case 0x4e77:	// RTR
		update_ccr(pop16());
		cycles(20);
		jump_to(pop32());
		return;
	case 0x4afa:	// internal #1
	case 0x4afb:	// internal #2
	case 0x4afc:	// ILLEGAL (public)
		illegal(op);
		return;
	}

	int reg = op & 7;

	switch (op & 0xfff8) {
	case 0x4840: {	// SWAP
		uint32_t v = d(reg);
		v = (v << 16) | (v >> 16);
		d(reg, v);
		set_nz((int32_t)v);
		clr_vc();
		cycles(4);
		return;
	}
	case 0x4880: {	// EXT.w
		uint32_t old = d(reg);
		int16_t v = (int8_t)(old & 0xff);	// sign-extend low byte to 16 bits
		d(reg, (old & 0xffff0000) | (uint16_t)v);
		set_nz(v);
		clr_vc();
		cycles(4);
		return;
	}
	case 0x48c0: {	// EXT.l
		int32_t v = (int16_t)d(reg);		// sign-extend low word to 32 bits
		d(reg, (uint32_t)v);
		set_nz(v);
		clr_vc();
		cycles(4);
		return;
	}
	case 0x4e50: {	// LINK An, #disp
		int16_t disp = (int16_t)fetch16();
		uint32_t val = a(reg);
		if (reg == 7) val -= 4;
		push32(val);
		uint32_t sp = a(7);
		a(reg, sp);
		a(7, sp + disp);
		cycles(16);
		return;
	}
	case 0x4e58: {	// UNLINK An
		a(7, a(reg));
		a(reg, pop32());
		cycles(12);
		return;
	}
	case 0x4e60:	// MOVEtoUSP
		if (!is_set(S_FLAG)) {
			raise_exception(PRIVILEGE_VIOLATION);
			cycles(34);
			return;
		}
		_usp = a(reg);
		cycles(4);
		return;
	case 0x4e68:	// MOVEfromUSP
		if (!is_set(S_FLAG)) {
			raise_exception(PRIVILEGE_VIOLATION);
			cycles(34);
			return;
		}
		a(reg, _usp);
		cycles(4);
		return;
	}

	if ((op & 0xfff0) == 0x4e40) {	// TRAP
		raise_exception(TRAP_VECTORS + (op & 0x0f));
		cycles(34);
		return;
	}

	int mode = (op >> 3) & 7;

	switch (op & 0xf1c0) {
	case 0x4180: {	// CHK <ea>, Dn
		if (mode == AddrReg) {
			illegal(op);
			return;
		}
		EA src = decode_ea(mode, reg, 2);
		int16_t bound = (int16_t)read_word(src);
		commit_postinc(src);	// unconditional
		if (_trapped) return;

		int dreg = (op >> 9) & 7;
		int16_t dn = (int16_t)d(dreg);
		clr_flag(Z_FLAG | V_FLAG | C_FLAG);
		if (dn < 0) {
			set_flag(N_FLAG);
			raise_exception(CHECK);
			cycles((dn > bound? 38: 40) + src.cycles);
		} else if (dn > bound) {
			clr_flag(N_FLAG);
			raise_exception(CHECK);
			cycles(38 + src.cycles);
		} else
			cycles(10 + src.cycles);
		return;
	}
	case 0x41c0: {	// LEA
		if (mode == DataReg || mode == AddrReg || mode == PostInc || mode == PreDec) {
			illegal(op);
			return;
		}
		EA src = decode_ea(mode, reg, 4);
		a((op >> 9) & 7, src.addr);
		cycles(lea_c[ctl_index(mode, reg)]);
		return;
	}
	}

	switch (op & 0xffc0) {
	case 0x4000: {	// NEGX.b
		EA src = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(src);
		commit_postinc(src);
		bool x = is_set(X_FLAG);
		uint8_t v = (uint8_t)(-(int)(int8_t)u - (x ? 1 : 0));
		write_byte(src, v);
		set_flag(N_FLAG, (int8_t)v < 0);
		if (v != 0) clr_flag(Z_FLAG);	// sticky -- only ever cleared, never forced set
		set_flag(V_FLAG, u == 0x80 && !x);
		set_flag(C_FLAG | X_FLAG, !(u == 0x00 && !x));
		cycles(4 + src.cycles + wb(mode));
		return;
	}
	case 0x4040: {	// NEGX.w
		EA src = decode_ea(mode, reg, 2);
		uint16_t u = read_word(src);
		commit_postinc(src);
		if (!_trapped) {
			bool x = is_set(X_FLAG);
			uint16_t v = (uint16_t)(-(int)(int16_t)u - (x ? 1 : 0));
			write_word(src, v);
			set_flag(N_FLAG, (int16_t)v < 0);
			if (v != 0) clr_flag(Z_FLAG);
			set_flag(V_FLAG, u == 0x8000 && !x);
			set_flag(C_FLAG | X_FLAG, !(u == 0x0000 && !x));
			cycles(4 + src.cycles + wb(mode));
		}
		return;
	}
	case 0x4080: {	// NEGX.l
		EA src = decode_ea(mode, reg, 4);
		uint32_t u = read_long(src);
		commit_postinc(src);
		if (!_trapped) {
			bool x = is_set(X_FLAG);
			uint32_t v = (uint32_t)(-(int64_t)(int32_t)u - (x ? 1 : 0));
			write_long(src, v);
			set_flag(N_FLAG, (int32_t)v < 0);
			if (v != 0) clr_flag(Z_FLAG);
			set_flag(V_FLAG, u == 0x80000000u && !x);
			set_flag(C_FLAG | X_FLAG, !(u == 0x00000000u && !x));
			cycles(6 + src.cycles + (mode == DataReg? 0: 6));
		}
		return;
	}
	case 0x40c0: {	// MOVEfromSR (unprivileged on 68000/68008, privileged on 68010/60020 etc.)
		EA dst = decode_ea(mode, reg, 2, true);
		write_word(dst, _sr);
		commit_postinc(dst);	// unconditional here -- unlike a normal MOVE's write side, confirmed empirically: real hardware commits this even when the write faults
		if (!_trapped)
			cycles(6 + dst.cycles + (mode == DataReg? 0: 2));
		return;
	}
	case 0x4200: {	// CLR.b
		EA dst = decode_ea(mode, reg, 1, true);
		write_byte(dst, 0);
		commit_postinc(dst);
		set_nz(0);
		clr_vc();
		cycles(4 + dst.cycles + wb(mode));
		return;
	}
	case 0x4240: {	// CLR.w
		EA dst = decode_ea(mode, reg, 2, true);
		write_word(dst, 0);
		commit_postinc(dst);
		if (!_trapped) {
			set_nz(0);
			clr_vc();
			cycles(4 + dst.cycles + wb(mode));
		}
		return;
	}
	case 0x4280: {	// CLR.l
		EA dst = decode_ea(mode, reg, 4, true);
		write_long(dst, 0);
		commit_postinc(dst);
		if (!_trapped) {
			set_nz(0);
			clr_vc();
			cycles(6 + dst.cycles + (mode == DataReg? 0: 6));
		}
		return;
	}
	case 0x4400: {	// NEG.b
		EA src = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(src);
		commit_postinc(src);
		uint8_t v = (uint8_t)(-u);
		write_byte(src, v);
		set_nz((int32_t)(int8_t)v);
		set_flag(V_FLAG, u == 0x80);
		set_flag(C_FLAG | X_FLAG, u != 0x00);
		cycles(4 + src.cycles + wb(mode));
		return;
	}
	case 0x4440: {	// NEG.w
		EA src = decode_ea(mode, reg, 2);
		uint16_t u = read_word(src);
		commit_postinc(src);
		if (!_trapped) {
			uint16_t v = (uint16_t)(-u);
			write_word(src, v);
			set_nz((int32_t)(int16_t)v);
			set_flag(V_FLAG, u == 0x8000);
			set_flag(C_FLAG | X_FLAG, u != 0x00);
			cycles(4 + src.cycles + wb(mode));
		}
		return;
	}
	case 0x4480: {	// NEG.l
		EA src = decode_ea(mode, reg, 4);
		uint32_t u = read_long(src);
		commit_postinc(src);
		if (!_trapped) {
			uint32_t v = (uint32_t)(-u);
			write_long(src, v);
			set_nz((int32_t)v);
			set_flag(V_FLAG, u == 0x80000000);
			set_flag(C_FLAG | X_FLAG, u != 0x00);
			cycles(6 + src.cycles + (mode == DataReg? 0: 6));
		}
		return;
	}
	case 0x44c0: {	// MOVEtoCCR
		EA src = decode_ea(mode, reg, 2);
		uint16_t v = read_word(src);
		commit_postinc(src);
		if (!_trapped) {
			update_ccr(v);
			cycles(12 + src.cycles);
		}
		return;
	}
	case 0x4600: {	// NOT.b
		EA src = decode_ea(mode, reg, 1);
		uint8_t v = read_byte(src);
		commit_postinc(src);
		v ^= ~(uint8_t)0;
		write_byte(src, v);
		set_nz((int32_t)(int8_t)v);
		clr_vc();
		cycles(4 + src.cycles + wb(mode));
		return;
	}
	case 0x4640: {	// NOT.w
		EA src = decode_ea(mode, reg, 2);
		uint16_t v = read_word(src);
		commit_postinc(src);
		if (!_trapped) {
			v ^= ~(uint16_t)0;
			write_word(src, v);
			set_nz((int32_t)(int16_t)v);
			clr_vc();
			cycles(4 + src.cycles + wb(mode));
		}
		return;
	}
	case 0x4680: {	// NOT.l
		EA src = decode_ea(mode, reg, 4);
		uint32_t v = read_long(src);
		commit_postinc(src);
		if (!_trapped) {
			v ^= ~(uint32_t)0;
			write_long(src, v);
			set_nz((int32_t)v);
			clr_vc();
			cycles(6 + src.cycles + (mode == DataReg? 0: 6));
		}
		return;
	}
	case 0x46c0: {	// MOVEtoSR
		if (!is_set(S_FLAG)) {
			raise_exception(PRIVILEGE_VIOLATION);
			cycles(34);
			return;
		}
		EA src = decode_ea(mode, reg, 2);
		uint16_t v = read_word(src);
		commit_postinc(src);
		if (!_trapped) {
			update_sr(v);
			cycles(12 + src.cycles);
		}
		return;
	}
	case 0x4800: {	// NBCD
		EA src = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(src);
		commit_postinc(src);

		int x = (_sr & X_FLAG) ? 1 : 0;
		int unadjusted = 0 - u - x;			// full-width reference, NOT nibble-masked
		int lo = 0 - (u & 0xf) - x;
		int lo_c = (lo < 0) ? lo - 6 : lo;
		int top = 0 - (u & 0xf0);
		int result = lo_c + top - ((unadjusted < 0) ? 0x60 : 0);
		uint8_t res = (uint8_t)result;

		write_byte(src, res);
		set_flag(N_FLAG, res & 0x80);
		if (res != 0) _sr &= ~Z_FLAG;			// sticky, unchanged from before
		set_flag(V_FLAG, unadjusted & ~result & 0x80);	// NOW DEFINITIVE, not a guess
		set_flag(C_FLAG | X_FLAG, unadjusted < 0);
		cycles((mode == DataReg? 6: 8) + src.cycles);
		return;
	}
	case 0x4840: {	// PEA
		if (mode == DataReg || mode == AddrReg || mode == PostInc || mode == PreDec) {
			illegal(op);
			return;
		}
		EA src = decode_ea(mode, reg, 4);
		if (!_trapped) {
			push32(src.addr);
			cycles(pea_c[ctl_index(mode, reg)]);
		}
		return;
	}
	case 0x4880: {	// MOVEM.w Register to Memory
		_fault_pc_words += 1;		// mask word bypasses decode_ea, same gap as ADDI's immediate
		uint16_t mask = fetch16();
		EA ea = decode_ea(mode, reg, 2);
		if (mode == PreDec) {
			_fault_idle = 0;
			for (int r = 0; r < 16; r++)
				if (mask & (1 << r)) {
					uint16_t val;
					if (r < 8) {
						uint8_t ar = 7-r;
						val = (uint16_t)a(ar);
						if (ar == reg) val += 2;
					} else
						val = (uint16_t)d(15 - r);
					write16(ea.addr, val);
					if (_trapped) break;
					ea.addr -= 2;
				}
			a(reg, ea.addr + 2);
		} else
			for (int r = 0; r < 16; r++)
				if (mask & (1 << r)) {
					write16(ea.addr, read_movem_reg(r));
					if (_trapped) break;
					ea.addr += 2;
				}
		if (!_trapped)
			cycles(movem_base(false, mode, reg) + __builtin_popcount(mask) * 4);
		return;
	}
	case 0x48c0: {	// MOVEM.l Register to Memory
		_fault_pc_words += 1;			// mask word bypasses decode_ea, same gap as ADDI's immediate
		uint16_t mask = fetch16();
		if (mode == PreDec) {
			uint32_t addr = a(reg);
			uint32_t orig_val = addr;	// captured BEFORE any decrement, for the self-reference case below
			for (int r = 0; r < 16; r++)
				if (mask & (1 << r)) {
					uint32_t val;
					if (r < 8) {
						uint8_t ar = 7-r;
						val = (ar == reg)? orig_val: a(ar);	// self-reference: ALWAYS the pre-instruction value, not loop-position-dependent
					} else
						val = d(15 - r);
					write_long_predec(reg, val);
					if (_trapped) { a(reg, orig_val); return; }
				}
		} else {
			EA ea = decode_ea(mode, reg, 4);
			for (int r = 0; r < 16; r++)
				if (mask & (1 << r)) {
					write32(ea.addr, read_movem_reg(r));
					if (_trapped) break;
					ea.addr += 4;
				}
		}
		if (!_trapped)
			cycles(movem_base(false, mode, reg) + __builtin_popcount(mask) * 8);
		return;
	}
	case 0x4c80: {	// MOVEM.w Memory to Register
		_fault_pc_words += 1;
		uint16_t mask = fetch16();
		EA ea = decode_ea(mode, reg, 2);
		for (int r = 0; r < 16; r++)
			if (mask & (1 << r)) {
				uint32_t val = (uint32_t)(int32_t)(int16_t)read16(ea.addr);
				ea.addr += 2;
				if (_trapped) break;
				write_movem_reg(r, val);
			}
		if (mode == PostInc)
			a(reg, ea.addr);
		if (!_trapped)
			cycles(movem_base(true, mode, reg) + __builtin_popcount(mask) * 4);
		return;
	}
	case 0x4cc0: {	// MOVEM.l Memory to Register
		_fault_pc_words += 1;
		uint16_t mask = fetch16();
		EA ea = decode_ea(mode, reg, 4);
		for (int r = 0; r < 16; r++)
			if (mask & (1 << r)) {
				uint32_t val = read32(ea.addr);
				ea.addr += 2;
				if (_trapped) break;
				ea.addr += 2;
				write_movem_reg(r, val);
			}
		if (mode == PostInc)
			a(reg, ea.addr);
		if (!_trapped)
			cycles(movem_base(true, mode, reg) + __builtin_popcount(mask) * 8);
		return;
	}
	case 0x4a00: {	// TST.b
		EA src = decode_ea(mode, reg, 1);
		uint8_t v = read_byte(src);
		commit_postinc(src);
		set_nz((int32_t)(int8_t)v);
		clr_vc();
		cycles(4 + src.cycles);
		return;
	}
	case 0x4a40: {	// TST.w
		EA src = decode_ea(mode, reg, 2);
		uint16_t v = read_word(src);
		commit_postinc(src);
		if (!_trapped) {
			set_nz((int32_t)(int16_t)v);
			clr_vc();
			cycles(4 + src.cycles);
		}
		return;
	}
	case 0x4a80: {	// TST.l
		EA src = decode_ea(mode, reg, 4);
		uint32_t v = read_long(src);
		commit_postinc(src);
		if (!_trapped) {
			set_nz((int32_t)v);
			clr_vc();
			cycles(4 + src.cycles);
		}
		return;
	}
	case 0x4ac0: {	// TAS
		EA src = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(src);
		commit_postinc(src);
		set_nz((int8_t)u);
		clr_vc();
		write_byte(src, u | 0x80);
		cycles((mode == DataReg? 4: 10) + src.cycles);
		return;
	}
	case 0x4e80: {	// JSR
		if (mode == DataReg || mode == AddrReg || mode == PostInc || mode == PreDec) {
			illegal(op);
			return;
		}
		EA src = decode_ea(mode, reg, 4);
		uint32_t ret = pc();
		cycles(jsr_c[ctl_index(mode, reg)]);
		if (jump_to(src.addr))
			push32(ret);
		return;
	}
	case 0x4ec0: {	// JMP
		if (mode == DataReg || mode == AddrReg || mode == PostInc || mode == PreDec) {
			illegal(op);
			return;
		}
		EA src = decode_ea(mode, reg, 4);
		cycles(jmp_c[ctl_index(mode, reg)]);
		jump_to(src.addr);
		return;
	}
	}

	illegal(op);
}

M68K_HOT bool m68k::eval_cc(uint8_t cond) {

	switch (cond) {
	case 0b0000:	// BRA
		return true;
	case 0b0001:	// F
		return false;
	case 0b0010:	// BHI
		return !is_set(C_FLAG) && !is_set(Z_FLAG);
	case 0b0011:	// BLS
		return is_set(C_FLAG | Z_FLAG);
	case 0b0100:	// BCC
		return !is_set(C_FLAG);
	case 0b0101:	// BCS
		return is_set(C_FLAG);
	case 0b0110:	// BNE
		return !is_set(Z_FLAG);
	case 0b0111:	// BEQ
		return is_set(Z_FLAG);
	case 0b1000:	// BVC
		return !is_set(V_FLAG);
	case 0b1001:	// BVS
		return is_set(V_FLAG);
	case 0b1010:	// BPL
		return !is_set(N_FLAG);
	case 0b1011:	// BMI
		return is_set(N_FLAG);
	case 0b1100:	// BGE
		return is_set(N_FLAG) == is_set(V_FLAG);
	case 0b1101:	// BLT
		return is_set(N_FLAG) != is_set(V_FLAG);
	case 0b1110:	// BGT
		return (is_set(N_FLAG) == is_set(V_FLAG)) && !is_set(Z_FLAG);
	case 0b1111:	// BLE
		return (is_set(N_FLAG) != is_set(V_FLAG)) || is_set(Z_FLAG);
	}
	return false;
}

M68K_HOT void m68k::bcc(uint16_t op) {

	// must capture BEFORE fetch16() -- this is the extension word's own address,
	//  same PC-relative base convention as (d16,PC) addressing elsewhere in decode_ea
	uint32_t base = pc();

	// must consume extension word (if present) even if cond evaluates to false
	int8_t disp8 = (int8_t)(op & 0xff);
	int16_t offset = disp8? (int16_t)disp8: (int16_t)fetch16();

	uint8_t cond = ((op >> 8) & 0x0f);

	if (cond == 1) {
		push32(pc());		// BSR
		cycles(18);
		jump_to(base + offset);

	} else if (eval_cc(cond)) {	// Bcc
		cycles(10);
		jump_to(base + offset);
	} else
		cycles(disp8? 8: 12);
}

M68K_HOT void m68k::cmp(uint16_t op) {

	int dreg = (op >> 9) & 7;
	int opmode = (op >> 6) & 7;
	int mode = (op >> 3) & 7;
	int reg = op & 7;

	switch (opmode) {
	case 0b000: {	// CMP.b <ea>, Dn
		EA ea = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(ea);
		uint8_t val = d(dreg);
		commit_postinc(ea);
		int16_t v = (int16_t)val - (int16_t)u;
		uint8_t res = (uint8_t)v;
		set_nz((int8_t)res);
		bool u_neg = (u & 0x80), val_neg = (val & 0x80), res_neg = (res & 0x80);
		set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
		set_flag(C_FLAG, v < 0);
		cycles(4 + ea.cycles);
		return;
	}
	case 0b001: {	// CMP.w <ea>, Dn
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);
		uint16_t val = d(dreg);
		commit_postinc(ea);
		if (!_trapped) {
			int32_t v = (int32_t)val - (int32_t)u;
			uint16_t res = (uint16_t)v;
			set_nz((int16_t)res);
			bool u_neg = (u & 0x8000), val_neg = (val & 0x8000), res_neg = (res & 0x8000);
			set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
			set_flag(C_FLAG, v < 0);
			cycles(4 + ea.cycles);
		}
		return;
	}
	case 0b010: {	// CMP.l <ea>, Dn
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);
		uint32_t val = d(dreg);
		commit_postinc(ea);
		if (!_trapped) {
			int64_t v = (int64_t)val - (int64_t)u;
			uint32_t res = (uint32_t)v;
			set_nz((int32_t)res);
			bool u_neg = (u & 0x80000000), val_neg = (val & 0x80000000), res_neg = (res & 0x80000000);
			set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
			set_flag(C_FLAG, v < 0);
			cycles(6 + ea.cycles);
		}
		return;
	}
	case 0b011: {	// CMPA.w <ea>, An
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);
		uint32_t val = a(dreg);
		commit_postinc(ea);
		if (!_trapped) {
			int32_t extended_u = (int32_t)(int16_t)u;
			int64_t v = (int64_t)val - (int64_t)extended_u;
			uint32_t res = (uint32_t)v;
			set_nz((int32_t)res);
			bool u_neg = (extended_u & 0x80000000), val_neg = (val & 0x80000000), res_neg = (res & 0x80000000);
			set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
			set_flag(C_FLAG, val < (uint32_t)v);
			cycles(6 + ea.cycles);
		}
		return;
	}
	case 0b100: {	// CMPM.b (Ay)+,(Ax)+
		int reg_step = (reg == 7) ? 2 : 1;
		int dreg_step = (dreg == 7) ? 2 : 1;

		uint8_t u = read8(a(reg));
		a(reg, a(reg) + reg_step);	// Post-increment Ay
		uint8_t val = read8(a(dreg));
		a(dreg, a(dreg) + dreg_step);	// Post-increment Ax

		int16_t v = (int16_t)val - (int16_t)u;
		uint8_t res = (uint8_t)v;
		set_nz((int8_t)res);
		bool u_neg = (u & 0x80), val_neg = (val & 0x80), res_neg = (res & 0x80);
		set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
		set_flag(C_FLAG, v < 0);
		cycles(12);
		return;
	}
	case 0b101: {	// CMPM.w (Ay)+,(Ax)+
		uint16_t u = read16(a(reg));
		a(reg, a(reg) + 2);
		if (_trapped) return;
		uint16_t val = read16(a(dreg));
		a(dreg, a(dreg) + 2);
		if (_trapped) return;

		int32_t v = (int32_t)val - (int32_t)u;
		uint16_t res = (uint16_t)v;
		set_nz((int16_t)res);
		bool u_neg = (u & 0x8000), val_neg = (val & 0x8000), res_neg = (res & 0x8000);
		set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
		set_flag(C_FLAG, v < 0);
		cycles(12);
		return;
	}
	case 0b110: {	// CMPM.l (Ay)+,(Ax)+
		uint32_t u = read32(a(reg));
		a(reg, a(reg) + 4);
		if (_trapped) return;
		uint32_t val = read32(a(dreg));
		a(dreg, a(dreg) + 4);
		if (_trapped) return;

		uint64_t v = (uint64_t)val - (uint64_t)u;
		uint32_t res = (uint32_t)v;
		set_nz((int32_t)res);
		bool u_neg = (u & 0x80000000), val_neg = (val & 0x80000000), res_neg = (res & 0x80000000);
		set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
		set_flag(C_FLAG, val < u);
		cycles(20);
		return;
	}
	case 0b111: {   // CMPA.l <ea>, An
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);
		uint32_t val = a(dreg);
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t res = val - u;
			set_nz((int32_t)res);
			bool u_neg = (u & 0x80000000), val_neg = (val & 0x80000000), res_neg = (res & 0x80000000);
			set_flag(V_FLAG, (u_neg != val_neg) && (res_neg != val_neg));
			set_flag(C_FLAG, val < u);
			cycles(6 + ea.cycles);
		}
		return;
	}
	}
}

M68K_HOT void m68k::sub(uint16_t op) {

	int dreg = (op >> 9) & 7;
	int opmode = (op >> 6) & 7;
	int mode = (op >> 3) & 7;
	int reg = op & 7;

	switch (opmode) {
	case 0b000: {	// SUB.b <ea>, Dn
		EA ea = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(ea);
		uint8_t val = d(dreg);
		int16_t v = (int16_t)val - (int16_t)u;
		commit_postinc(ea);
		uint8_t res = (uint8_t)v;
		d(dreg, (d(dreg) & 0xffffff00) | res);
		set_nz((int8_t)res);
		bool u_neg = (u & 0x80), val_neg = (val & 0x80), res_neg = (res & 0x80);
		set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
		set_flag(C_FLAG | X_FLAG, v < 0);
		cycles(4 + ea.cycles);
		return;
	}
	case 0b001: {	// SUB.w <ea>, Dn
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);
		uint16_t val = d(dreg);
		int32_t v = (int32_t)val - (int32_t)u;
		commit_postinc(ea);
		if (!_trapped) {
			uint16_t res = (uint16_t)v;
			d(dreg, (d(dreg) & 0xffff0000) | res);
			set_nz((int16_t)res);
			bool u_neg = (u & 0x8000), val_neg = (val & 0x8000), res_neg = (res & 0x8000);
			set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
			set_flag(C_FLAG | X_FLAG, v < 0);
			cycles(4 + ea.cycles);
		}
		return;
	}
	case 0b010: {	// SUB.l <ea>, Dn
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);
		uint32_t val = d(dreg);
		int64_t v = (int64_t)val - (int64_t)u;
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t res = (uint32_t)v;
			d(dreg, res);
			set_nz((int32_t)res);
			bool u_neg = (u & 0x80000000), val_neg = (val & 0x80000000), res_neg = (res & 0x80000000);
			set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
			set_flag(C_FLAG | X_FLAG, v < 0);
			cycles(ea.cycles + (ea_is_reg_or_imm(mode, reg)? 8: 6));
		}
		return;
	}
	case 0b011: {	// SUBA.w
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			a(dreg, a(dreg) - (int32_t)(int16_t)u);
			cycles(8 + ea.cycles);
		}
		return;
	}
	case 0b100: {	// SUB.b Dn, <ea>
		EA ea = decode_ea(mode, reg, 1);
		uint8_t u = d(dreg);
		uint8_t val = read_byte(ea);
		int16_t v = (int16_t)val -(int16_t)u;
		commit_postinc(ea);
		uint8_t res = (uint8_t)v;
		write_byte(ea, res);
		set_nz((int8_t)res);
		bool u_neg = (u & 0x80), val_neg = (val & 0x80), res_neg = (res & 0x80);
		set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
		set_flag(C_FLAG | X_FLAG, v < 0);
		cycles(8 + ea.cycles);
		return;
	}
	case 0b101: {	// SUB.w Dn, <ea>
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = d(dreg);
		uint16_t val = read_word(ea);
		int32_t v = (int32_t)val - (int32_t)u;
		commit_postinc(ea);
		if (!_trapped) {
			uint16_t res = (uint16_t)v;
			write_word(ea, res);
			set_nz((int16_t)res);
			bool u_neg = (u & 0x8000), val_neg = (val & 0x8000), res_neg = (res & 0x8000);
			set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
			set_flag(C_FLAG | X_FLAG, v < 0);
			cycles(8 + ea.cycles);
		}
		return;
	}
	case 0b110: {	// SUB.l Dn, <ea>
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = d(dreg);
		uint32_t val = read_long(ea);
		int64_t v = (int64_t)val - (int64_t)u;
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t res = (uint32_t)v;
			write_long(ea, res);
			set_nz((int32_t)res);
			bool u_neg = (u & 0x80000000), val_neg = (val & 0x80000000), res_neg = (res & 0x80000000);
			set_flag(V_FLAG, (u_neg != val_neg) && (u_neg == res_neg));
			set_flag(C_FLAG | X_FLAG, v < 0);
			cycles(12 + ea.cycles);
		}
		return;
	}
	case 0b111: {	// SUBA.l
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			a(dreg, a(dreg) - u);
			cycles(ea.cycles + (ea_is_reg_or_imm(mode, reg)? 8: 6));
		}
		return;
	}
	}
}

M68K_HOT void m68k::add(uint16_t op) {

	int dreg = (op >> 9) & 7;
	int opmode = (op >> 6) & 7;
	int mode = (op >> 3) & 7;
	int reg = op & 7;

	switch (opmode) {
	case 0b000: {	// ADD.b <ea>, Dn
		EA ea = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(ea);
		uint8_t val = d(dreg);
		uint16_t v = (uint16_t)u + (uint16_t)val;
		commit_postinc(ea);
		uint8_t res = (uint8_t)v;
		d(dreg, (d(dreg) & 0xffffff00) | res);
		set_nz((int8_t)res);
		bool u_neg = (u & 0x80), val_neg = (val & 0x80), res_neg = (res & 0x80);
		set_flag(V_FLAG, (u_neg == val_neg) && (u_neg != res_neg));
		set_flag(C_FLAG | X_FLAG, v & 0x100);
		cycles(4 + ea.cycles);
		return;
	}
	case 0b001: {	// ADD.w <ea>, Dn
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);
		uint16_t val = d(dreg);
		uint32_t v = (uint32_t)u + (uint32_t)val;
		commit_postinc(ea);
		if (!_trapped) {
			uint16_t res = (uint16_t)v;
			d(dreg, (d(dreg) & 0xffff0000) | res);
			set_nz((int16_t)res);
			bool u_neg = (u & 0x8000), val_neg = (val & 0x8000), res_neg = (res & 0x8000);
			set_flag(V_FLAG, (u_neg == val_neg) && (u_neg != res_neg));
			set_flag(C_FLAG | X_FLAG, v & 0x10000);
			cycles(4 + ea.cycles);
		}
		return;
	}
	case 0b010: {	// ADD.l <ea>, Dn
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);
		uint32_t val = d(dreg);
		uint64_t v = (uint64_t)u + (uint64_t)val;
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t res = (uint32_t)v;
			d(dreg, res);
			set_nz((int32_t)res);
			bool u_neg = (u & 0x80000000), val_neg = (val & 0x80000000), res_neg = (res & 0x80000000);
			set_flag(V_FLAG, (u_neg == val_neg) && (u_neg != res_neg));
			set_flag(C_FLAG | X_FLAG, v & 0x100000000);
			cycles(ea.cycles + (ea_is_reg_or_imm(mode, reg)? 8: 6));
		}
		return;
	}
	case 0b011: {	// ADDA.w <ea>, An
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			a(dreg, a(dreg) + (int32_t)(int16_t)u);
			cycles(8 + ea.cycles);
		}
		return;
	}
	case 0b100: {	// ADD.b Dn, <ea>
		EA ea = decode_ea(mode, reg, 1);
		uint8_t u = d(dreg);
		uint8_t val = read_byte(ea);
		uint16_t v = (uint16_t)u + (uint16_t)val;
		commit_postinc(ea);
		uint8_t res = (uint8_t)v;
		write_byte(ea, res);
		set_nz((int8_t)res);
		bool u_neg = (u & 0x80), val_neg = (val & 0x80), res_neg = (res & 0x80);
		set_flag(V_FLAG, (u_neg == val_neg) && (u_neg != res_neg));
		set_flag(C_FLAG | X_FLAG, v & 0x100);
		cycles(8 + ea.cycles);
		return;
	}
	case 0b101: {	// ADD.w Dn, <ea>
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = d(dreg);
		uint16_t val = read_word(ea);
		uint32_t v = (uint32_t)u + (uint32_t)val;
		commit_postinc(ea);
		if (!_trapped) {
			uint16_t res = (uint16_t)v;
			write_word(ea, res);
			set_nz((int16_t)res);
			bool u_neg = (u & 0x8000), val_neg = (val & 0x8000), res_neg = (res & 0x8000);
			set_flag(V_FLAG, (u_neg == val_neg) && (u_neg != res_neg));
			set_flag(C_FLAG | X_FLAG, v & 0x10000);
			cycles(8 + ea.cycles);
		}
		return;
	}
	case 0b110: {	// ADD.l Dn, <ea>
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = d(dreg);
		uint32_t val = read_long(ea);
		uint64_t v = (uint64_t)u + (uint64_t)val;
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t res = (uint32_t)v;
			write_long(ea, res);
			set_nz((int32_t)res);
			bool u_neg = (u & 0x80000000), val_neg = (val & 0x80000000), res_neg = (res & 0x80000000);
			set_flag(V_FLAG, (u_neg == val_neg) && (u_neg != res_neg));
			set_flag(C_FLAG | X_FLAG, v & 0x100000000);
			cycles(12 + ea.cycles);
		}
		return;
	}
	case 0b111: {	// ADDA.l
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			a(dreg, a(dreg) + u);
			cycles(ea.cycles + (ea_is_reg_or_imm(mode, reg)? 8: 6));
		}
		return;
	}
	}
}

M68K_HOT void m68k::subx(uint16_t op) {

	int rx_reg = (op >> 9) & 7, ry_reg = op & 7;
	int size = (op >> 6) & 3;
	int rm_mode = (op >> 3) & 1;	// 0=Dn,Dn 1=-(An),-(An)
	bool x = is_set(X_FLAG);

	switch (size) {
	case SizeByte: {	// SUBX.b
		uint8_t src, val;
		if (rm_mode == 0) {
			src = (uint8_t)d(ry_reg);
			val = (uint8_t)d(rx_reg);
		} else {
			int step_y = (ry_reg == 7)? 2: 1;
			a(ry_reg, a(ry_reg) - step_y);
			src = read8(a(ry_reg));
			int step_x = (rx_reg == 7)? 2: 1;
			a(rx_reg, a(rx_reg) - step_x);
			val = read8(a(rx_reg));
		}
		int16_t v = (int16_t)val - (int16_t)src - (x? 1: 0);
		uint8_t res = (uint8_t)v;
		if (rm_mode == 0) {
			d(rx_reg, (d(rx_reg) & 0xffffff00) | res);
			cycles(4);
		} else {
			write8(a(rx_reg), res);
			cycles(18);
		}

		bool src_neg = (src & 0x80), val_neg = (val & 0x80), res_neg = (res & 0x80);
		set_flag(N_FLAG, res_neg);
		if (res != 0) clr_flag(Z_FLAG);	// sticky -- only ever cleared, never forced set
		set_flag(V_FLAG, (val_neg != src_neg) && (res_neg == src_neg));
		set_flag(C_FLAG | X_FLAG, v < 0);
		return;
	}
	case SizeWord: {	// SUBX.w
		uint16_t src, val;
		if (rm_mode == 0) {
			src = (uint16_t)d(ry_reg);
			val = (uint16_t)d(rx_reg);
		} else {
			a(ry_reg, a(ry_reg) - 2);
			src = read16(a(ry_reg));
			if (_trapped) { cycles(2); return; }
			a(rx_reg, a(rx_reg) - 2);
			val = read16(a(rx_reg));
			if (_trapped) { cycles(2); return; }
		}
		int32_t v = (int32_t)val - (int32_t)src - (x? 1: 0);
		uint16_t res = (uint16_t)v;
		if (rm_mode == 0) {
			d(rx_reg, (d(rx_reg) & 0xffff0000) | res);
			cycles(4);
		} else {
			write16(a(rx_reg), res);
			cycles(18);
		}

		bool src_neg = (src & 0x8000), val_neg = (val & 0x8000), res_neg = (res & 0x8000);
		set_flag(N_FLAG, res_neg);
		if (res != 0) clr_flag(Z_FLAG);	// sticky -- only ever cleared, never forced set
		set_flag(V_FLAG, (val_neg != src_neg) && (res_neg == src_neg));
		set_flag(C_FLAG | X_FLAG, v < 0);
		return;
	}
	case SizeLong: {	// SUBX.l
		uint32_t src, val;
		if (rm_mode == 0) {
			src = (uint32_t)d(ry_reg);
			val = (uint32_t)d(rx_reg);
		} else {
			src = read_long_predec_x(ry_reg);
			if (_trapped) { cycles(2); return; }
			val = read_long_predec_x(rx_reg);
			if (_trapped) { cycles(2); return; }
		}
		int64_t v = (int64_t)val - (int64_t)src - (x? 1: 0);
		uint32_t res = (uint32_t)v;
		if (rm_mode == 0) {
			d(rx_reg, res);
			cycles(8);
		} else {
			write32(a(rx_reg), res);
			cycles(30);
		}

		bool src_neg = (src & 0x80000000), val_neg = (val & 0x80000000), res_neg = (res & 0x80000000);
		set_flag(N_FLAG, res_neg);
		if (res != 0) clr_flag(Z_FLAG);	// sticky -- only ever cleared, never forced set
		set_flag(V_FLAG, (val_neg != src_neg) && (res_neg == src_neg));
		set_flag(C_FLAG | X_FLAG, v < 0);
		return;
	}
	}
}

M68K_HOT void m68k::addx(uint16_t op) {

	int rx_reg = (op >> 9) & 7, ry_reg = op & 7;
	int size = (op >> 6) & 3;
	int rm_mode = (op >> 3) & 1;	// 0=Dn,Dn 1=-(An),-(An)
	bool x = is_set(X_FLAG);

	switch (size) {
	case SizeByte: {	// ADDX.b
		uint8_t src, val;
		if (rm_mode == 0) {
			src = (uint8_t)d(ry_reg);
			val = (uint8_t)d(rx_reg);
		} else {
			int step_y = (ry_reg == 7)? 2: 1;
			a(ry_reg, a(ry_reg) - step_y);
			src = read8(a(ry_reg));
			int step_x = (rx_reg == 7)? 2: 1;
			a(rx_reg, a(rx_reg) - step_x);
			val = read8(a(rx_reg));
		}
		uint16_t v = (uint16_t)src + (uint16_t)val + (x? 1: 0);
		uint8_t res = (uint8_t)v;
		if (rm_mode == 0) {
			d(rx_reg, (d(rx_reg) & 0xffffff00) | res);
			cycles(4);
		} else {
			write8(a(rx_reg), res);
			cycles(18);
		}

		bool src_neg = (src & 0x80), val_neg = (val & 0x80), res_neg = (res & 0x80);
		set_flag(N_FLAG, res_neg);
		if (res != 0) clr_flag(Z_FLAG);	// sticky -- only ever cleared, never forced set
		set_flag(V_FLAG, (val_neg == src_neg) && (res_neg != src_neg));
		set_flag(C_FLAG | X_FLAG, v & 0x100);
		return;
	}
	case SizeWord: {	// ADDX.w
		uint16_t src, val;
		if (rm_mode == 0) {
			src = (uint16_t)d(ry_reg);
			val = (uint16_t)d(rx_reg);
		} else {
			a(ry_reg, a(ry_reg) - 2);
			src = read16(a(ry_reg));
			if (_trapped) { cycles(2); return; }
			a(rx_reg, a(rx_reg) - 2);
			val = read16(a(rx_reg));
			if (_trapped) { cycles(2); return; }
		}
		uint32_t v = (uint32_t)src + (uint32_t)val + (x? 1: 0);
		uint16_t res = (uint16_t)v;
		if (rm_mode == 0) {
			d(rx_reg, (d(rx_reg) & 0xffff0000) | res);
			cycles(4);
		} else {
			write16(a(rx_reg), res);
			cycles(18);
		}

		bool src_neg = (src & 0x8000), val_neg = (val & 0x8000), res_neg = (res & 0x8000);
		set_flag(N_FLAG, res_neg);
		if (res != 0) clr_flag(Z_FLAG);	// sticky -- only ever cleared, never forced set
		set_flag(V_FLAG, (val_neg == src_neg) && (res_neg != src_neg));
		set_flag(C_FLAG | X_FLAG, v & 0x10000);
		return;
	}
	case SizeLong: {	// ADDX.l
		uint32_t src, val;
		if (rm_mode == 0) {
			src = d(ry_reg);
			val = d(rx_reg);
		} else {
			src = read_long_predec_x(ry_reg);
			if (_trapped) { cycles(2); return; }
			val = read_long_predec_x(rx_reg);
			if (_trapped) { cycles(2); return; }
		}
		uint64_t v = (uint64_t)src + (uint64_t)val + (x? 1: 0);
		uint32_t res = (uint32_t)v;
		if (rm_mode == 0) {
			d(rx_reg, res);
			cycles(8);
		} else {
			write32(a(rx_reg), res);
			cycles(30);
		}

		bool src_neg = (src & 0x80000000), val_neg = (val & 0x80000000), res_neg = (res & 0x80000000);
		set_flag(N_FLAG, res_neg);
		if (res != 0) clr_flag(Z_FLAG);	// sticky -- only ever cleared, never forced set
		set_flag(V_FLAG, (val_neg == src_neg) && (res_neg != src_neg));
		set_flag(C_FLAG | X_FLAG, v & 0x100000000);
		return;
	}
	}
}

M68K_HOT void m68k::bit_eor(uint16_t op) {

	int dreg = (op >> 9) & 7;
	int opmode = (op >> 6) & 7;
	int mode = (op >> 3) & 7;
	int reg = op & 7;

	switch (opmode) {
	case 0b100: {	// EOR.b Dn, <ea>
		EA ea = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(ea);
		commit_postinc(ea);
		uint8_t v = (u ^ d(dreg));
		write_byte(ea, v);
		set_nz((int8_t)v);
		clr_vc();
		cycles(4 + ea.cycles + wb(mode));
		return;
	}
	case 0b101: {	// EOR.w Dn, <ea>
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint16_t v = (u ^ d(dreg));
			write_word(ea, v);
			set_nz((int16_t)v);
			clr_vc();
			cycles(4 + ea.cycles + wb(mode));
		}
		return;
	}
	case 0b110: {	// EOR.l Dn, <ea>
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t v = (u ^ d(dreg));
			write_long(ea, v);
			set_nz((int32_t)v);
			clr_vc();
			cycles(8 + ea.cycles + wb(mode));
		}
		return;
	}
	}
}

M68K_HOT void m68k::bit_or(uint16_t op) {

	int dreg = (op >> 9) & 7;
	int opmode = (op >> 6) & 7;
	int mode = (op >> 3) & 7;
	int reg = op & 7;

	switch (opmode) {
	case 0b000: {	// OR.b <ea>, Dn
		EA ea = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(ea);
		commit_postinc(ea);
		uint8_t v = (u | d(dreg));
		d(dreg, (d(dreg) & 0xffffff00) | v);
		set_nz((int8_t)v);
		clr_vc();
		cycles(4 + ea.cycles);
		return;
	}
	case 0b001: {	// OR.w <ea>, Dn
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint16_t v = (u | d(dreg));
			d(dreg, (d(dreg) & 0xffff0000) | v);
			set_nz((int16_t)v);
			clr_vc();
			cycles(4 + ea.cycles);
		}
		return;
	}
	case 0b010: {	// OR.l <ea>, Dn
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t v = (u | d(dreg));
			d(dreg, v);
			set_nz((int32_t)v);
			clr_vc();
			cycles(ea.cycles + (ea_is_reg_or_imm(mode, reg)? 8: 6));
		}
		return;
	}
	case 0b100: {	// OR.b Dn, <ea>
		EA ea = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(ea);
		commit_postinc(ea);
		uint8_t v = (u | d(dreg));
		write_byte(ea, v);
		set_nz((int8_t)v);
		clr_vc();
		cycles(8 + ea.cycles);
		return;
	}
	case 0b101: {	// OR.w Dn, <ea>
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint16_t v = (u | d(dreg));
			write_word(ea, v);
			set_nz((int16_t)v);
			clr_vc();
			cycles(8 + ea.cycles);
		}
		return;
	}
	case 0b110: {	// OR.l Dn, <ea>
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t v = (u | d(dreg));
			write_long(ea, v);
			set_nz((int32_t)v);
			clr_vc();
			cycles(12 + ea.cycles);
		}
		return;
	}
	}
}

M68K_HOT void m68k::exg(uint16_t op) {

	int dreg = (op >> 9) & 7;
	int opmode = (op >> 6) & 7;
	int mode = (op >> 3) & 7;
	int reg = op & 7;

	switch (opmode) {
	case 0b101: {	// Dn, Dm and An, Am
		if (mode == DataReg) {
			uint32_t tmp = d(dreg);
			d(dreg, d(reg));
			d(reg, tmp);
		} else if (mode == AddrReg) {
			uint32_t tmp = a(dreg);
			a(dreg, a(reg));
			a(reg, tmp);
		}
		cycles(6);
		return;
	}
	case 0b110: {	// Dn, An
		if (mode == AddrReg) {
			uint32_t tmp = d(dreg);
			d(dreg, a(reg));
			a(reg, tmp);
		}
		cycles(6);
		return;
	}
	}
}

M68K_HOT void m68k::divu(uint16_t op) {
	uint8_t dreg = (op >> 9) & 7;
	uint8_t mode = (op >> 3) & 7;
	uint8_t reg = op & 7;
	EA ea = decode_ea(mode, reg, 2);
	uint16_t divisor = read_word(ea);
	commit_postinc(ea);
	if (_trapped) return;

	if (divisor == 0) {
		// confirmed against real vectors: divide-by-zero trap entry clears
		// N/Z/C/V as part of the trap sequence itself, distinct from the
		// normal computation path -- NOT a general "DIVU always starts by clearing these"
		// behavior (that placement was tried and regresses
		// every address-error-faulting DIVU case instead)
		clr_flag(N_FLAG | Z_FLAG | C_FLAG | V_FLAG);
		pc(base_pc());
		raise_exception(DIVIDE_BY_ZERO);
		cycles(38 + ea.cycles);
		return;
	}
	uint32_t dividend = d(dreg);
	uint32_t upper_word = dividend >> 16;
	if (upper_word >= divisor) {
		set_flag(V_FLAG, true);
		clr_flag(C_FLAG);
		cycles(10 + ea.cycles);
		return;
	}
	uint32_t quotient = dividend / divisor;
	uint32_t remainder = dividend % divisor;
	uint32_t res = (remainder << 16) | (quotient & 0xffff);
	d(dreg, res);
	set_nz((int16_t)(uint16_t)quotient);
	clr_vc();

	// when divisor < 0x8000, there is an exact closed-form for the cost,
	// otherwise choose the testsuite median rather than an expensive loop.
	cycles(ea.cycles + (divisor >= 0x8000? 112:
				136 - 2*__builtin_popcount(quotient >> 1)));
}

M68K_HOT void m68k::divs(uint16_t op) {
	uint8_t dreg = (op >> 9) & 7;
	uint8_t mode = (op >> 3) & 7;
	uint8_t reg = op & 7;
	EA ea = decode_ea(mode, reg, 2);
	int16_t divisor = (int16_t)read_word(ea);

	commit_postinc(ea);
	if (_trapped) return;

	if (divisor == 0) {
		// see comment above
		clr_flag(N_FLAG | Z_FLAG | C_FLAG | V_FLAG);
		pc(base_pc());
		raise_exception(DIVIDE_BY_ZERO);
		cycles(38 + ea.cycles);
		return;
	}
	int32_t dividend = (int32_t)d(dreg);
	int32_t q = dividend / (int32_t)divisor;
	uint8_t neg = dividend < 0;
	if (q < -32768 || q > 32767) {
		set_flag(V_FLAG, true);
		clr_flag(C_FLAG);
		cycles(16 + (neg? 2: 0) + ea.cycles);
		return;
	}
	int16_t quotient = (int16_t)q;
	int16_t remainder = dividend % divisor;
	uint32_t res = ((uint32_t)(uint16_t)remainder << 16) | (uint32_t)(uint16_t)quotient;
	d(dreg, res);
	set_nz(quotient);
	clr_vc();

	uint32_t aq = quotient < 0? -(uint32_t)quotient: quotient;			// |quotient|
	int adj = divisor >= 0? (neg? 1: -1): 0;
	cycles(ea.cycles + 2*(76 + neg + adj - __builtin_popcount(aq >> 1)));
}

M68K_HOT void m68k::mulu(uint16_t op) {
	uint8_t dreg = (op >> 9) & 7;
	uint8_t mode = (op >> 3) & 7;
	uint8_t reg = op & 7;
	EA ea = decode_ea(mode, reg, 2);
	uint16_t u = read_word(ea);

	commit_postinc(ea);
	if (!_trapped) {
		uint16_t v = (uint16_t)(d(dreg) & 0xffff);
		uint32_t res = (uint32_t)u * (uint32_t)v;
		d(dreg, res);
		set_nz(res);
		clr_vc();
		cycles(38 + 2*__builtin_popcount(u) + ea.cycles);
	}
}

M68K_HOT void m68k::muls(uint16_t op) {
	uint8_t dreg = (op >> 9) & 7;
	uint8_t mode = (op >> 3) & 7;
	uint8_t reg = op & 7;
	EA ea = decode_ea(mode, reg, 2);
	uint16_t u = read_word(ea);

	commit_postinc(ea);
	if (!_trapped) {
		uint16_t v = (uint16_t)(d(dreg) & 0xffff);
		int32_t res = (int32_t)(int16_t)u * (int32_t)(int16_t)v;
		d(dreg, res);
		set_nz(res);
		clr_vc();

		// Booth's multiplication algorithm complexity
		// https://en.wikipedia.org/wiki/Booth%27s_multiplication_algorithm
		int n = __builtin_popcount((u ^ (u << 1)) & 0xffff);
		cycles(38 + 2*n + ea.cycles);
	}
}

M68K_HOT void m68k::sbcd(uint16_t op) {
	uint8_t dreg = (op >> 9) & 7;
	uint8_t reg = op & 7;
	bool is_mem = (op >> 3) & 1;
	uint8_t src, dst;
	EA dea;

	if (is_mem) {
		EA sea = decode_ea(4, reg, 1);
		src = read_byte(sea);
		dea = decode_ea(4, dreg, 1);
		dst = read_byte(dea);
	} else {
		src = (uint8_t)d(reg);
		dst = (uint8_t)d(dreg);
	}
	int x = is_set(X_FLAG)? 1: 0;
	int unadjusted = dst - src - x;
	int lo = (dst & 0xf) - (src & 0xf) - x;
	int lo_c, xc_bits;
	if (lo & 0xf0) {
		lo_c = lo - 6;
		xc_bits = (unadjusted - 6) & 0x300;
	} else {
		lo_c = lo;
		xc_bits = unadjusted & 0x300;
	}
	int top = (dst & 0xf0) - (src & 0xf0);
	if (unadjusted & 0x100) top -= 0x60;
	int result = lo_c + top;
	uint8_t res = (uint8_t)result;

	if (is_mem) {
		write_byte(dea, res);
		cycles(18);
	} else {
		d(dreg, (d(dreg) & 0xffffff00) | res);
		cycles(6);
	}

	set_flag(N_FLAG, res & 0x80);
	if (res != 0) clr_flag(Z_FLAG);		// sticky: only clears
	set_flag(V_FLAG, unadjusted & ~result & 0x80);
	set_flag(C_FLAG | X_FLAG, xc_bits);
}

M68K_HOT void m68k::abcd(uint16_t op) {
	uint8_t dreg = (op >> 9) & 7;
	uint8_t reg = op & 7;
	bool is_mem = (op >> 3) & 1;
	uint8_t src, dst;
	EA dea;

	if (is_mem) {
		EA sea = decode_ea(4, reg, 1);
		src = read_byte(sea);
		dea = decode_ea(4, dreg, 1);
		dst = read_byte(dea);
	} else {
		src = (uint8_t)d(reg);
		dst = (uint8_t)d(dreg);
	}
	int x = is_set(X_FLAG)? 1: 0;
	int unadjusted = dst + src + x;
	int lo = (dst & 0xf) + (src & 0xf) + x;
	int lo_c = (lo > 9) ? lo + 6 : lo;
	int top = (dst & 0xf0) + (src & 0xf0);
	int result = lo_c + top + ((unadjusted > 0x99) ? 0x60 : 0);
	uint8_t res = (uint8_t)result;

	if (is_mem) {
		write_byte(dea, res);
		cycles(18);
	} else {
		d(dreg, (d(dreg) & 0xffffff00) | res);
		cycles(6);
	}

	set_flag(N_FLAG, res & 0x80);
	if (res != 0) clr_flag(Z_FLAG);		// sticky: only clears
	set_flag(V_FLAG, ~unadjusted & result & 0x80);
	set_flag(C_FLAG | X_FLAG, unadjusted > 0x99);
}

M68K_HOT void m68k::bit_and(uint16_t op) {

	int dreg = (op >> 9) & 7;
	int opmode = (op >> 6) & 7;
	int mode = (op >> 3) & 7;
	int reg = op & 7;

	switch (opmode) {
	case 0b000: {	// AND.b <ea>, Dn
		EA ea = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(ea);
		commit_postinc(ea);
		uint8_t v = (u & d(dreg));
		d(dreg, (d(dreg) & 0xffffff00) | v);
		set_nz((int8_t)v);
		clr_vc();
		cycles(4 + ea.cycles);
		return;
	}
	case 0b001: {	// AND.w <ea>, Dn
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint16_t v = (u & d(dreg));
			d(dreg, (d(dreg) & 0xffff0000) | v);
			set_nz((int16_t)v);
			clr_vc();
			cycles(4 + ea.cycles);
		}
		return;
	}
	case 0b010: {	// AND.l <ea>, Dn
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t v = (u & d(dreg));
			d(dreg, v);
			set_nz((int32_t)v);
			clr_vc();
			cycles(ea.cycles + (ea_is_reg_or_imm(mode, reg)? 8: 6));
		}
		return;
	}
	case 0b100: {	// AND.b Dn, <ea>
		EA ea = decode_ea(mode, reg, 1);
		uint8_t u = read_byte(ea);
		commit_postinc(ea);
		uint8_t v = (u & (uint8_t)d(dreg));
		write_byte(ea, v);
		set_nz((int8_t)v);
		clr_vc();
		cycles(8 + ea.cycles);
		return;
	}
	case 0b101: {	// AND.w Dn, <ea>
		EA ea = decode_ea(mode, reg, 2);
		uint16_t u = read_word(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint16_t v = (u & (uint16_t)d(dreg));
			write_word(ea, v);
			set_nz((int16_t)v);
			clr_vc();
			cycles(8 + ea.cycles);
		}
		return;
	}
	case 0b110: {	// AND.l Dn, <ea>
		EA ea = decode_ea(mode, reg, 4);
		uint32_t u = read_long(ea);
		commit_postinc(ea);
		if (!_trapped) {
			uint32_t v = (u & d(dreg));
			write_long(ea, v);
			set_nz((int32_t)v);
			clr_vc();
			cycles(12 + ea.cycles);
		}
		return;
	}
	}
}

M68K_HOT void m68k::shift_rotate_memory(uint16_t op) {

	uint8_t mode = (op >> 3) & 7, reg = op & 7;

	if (mode == DataReg || mode == AddrReg || (mode == Absolute && reg == Immediate)) {
		illegal(op);
		return;
	}

	uint8_t type = (op >> 8) & 7;

	EA ea = decode_ea(mode, reg, 2);
	uint16_t val = read_word(ea);
	commit_postinc(ea);
	if (_trapped) return;

	cycles(8 + ea.cycles);

	switch (type) {
	case 0b000: {	// ASR
		uint16_t res = ((int16_t)val >> 1);
		write_word(ea, res);
		set_nz((int16_t)res);
		clr_flag(V_FLAG);
		set_flag(C_FLAG | X_FLAG, val & 1);
		return;
	}
	case 0b001: {	// ASL
		uint16_t res = ((int16_t)val << 1);
		write_word(ea, res);
		set_nz((int16_t)res);
		// 1-bit overflow rule: set V if bit 15 and bit 14 of the original value differed
		set_flag(V_FLAG, (val ^ res) & 0x8000);
		// carry/extend rule: left shifts push the highest bit (bit 15) out
		set_flag(C_FLAG | X_FLAG, (val >> 15) & 1);
		return;
	}
	case 0b010: {	// LSR
		uint16_t res = (val >> 1);
		write_word(ea, res);
		set_nz((int16_t)res);
		clr_flag(V_FLAG);
		set_flag(C_FLAG | X_FLAG, val & 1);
		return;
	}
	case 0b011: {	// LSL
		uint16_t res = (val << 1);
		write_word(ea, res);
		set_nz((int16_t)res);
		clr_flag(V_FLAG);
		set_flag(C_FLAG | X_FLAG, (val >> 15) & 1);
		return;
	}
	case 0b100: {	// ROXR
		uint16_t low_bit = val & 1;
		bool x = is_set(X_FLAG);
		uint16_t res = (x? 1 << 15: 0) | (val >> 1);
		write_word(ea, res);
		set_nz((int16_t)res);
		clr_flag(V_FLAG);
		set_flag(C_FLAG | X_FLAG, low_bit);
		return;
	}
	case 0b101: {	// ROXL
		uint16_t high_bit = (val >> 15) & 1;
		bool x = is_set(X_FLAG);
		uint16_t res = (val << 1) | (x? 1: 0);
		write_word(ea, res);
		set_nz((int16_t)res);
		clr_flag(V_FLAG);
		set_flag(C_FLAG | X_FLAG, high_bit);
		return;
	}
	case 0b110: {	// ROR
		uint16_t low_bit = val & 1;
		uint16_t res = (val >> 1) | (low_bit << 15);
		write_word(ea, res);
		set_nz((int16_t)res);
		clr_flag(V_FLAG);
		set_flag(C_FLAG, low_bit);
		return;
	}
	case 0b111: {	// ROL
		uint16_t high_bit = (val >> 15) & 1;
		uint16_t res = (val << 1) | high_bit;
		write_word(ea, res);
		set_nz((int16_t)res);
		clr_flag(V_FLAG);
		set_flag(C_FLAG, high_bit);
		return;
	}
	}

	illegal(op);
}

M68K_HOT void m68k::shift_rotate_register(uint16_t op) {

	int size = (op >> 6) & 3;

	if (size == SizeIllegal) {
		illegal(op);
		return;
	}

	int dir = (op >> 8) & 1;	// 0: right, 1: left
	int family = (op >> 3) & 3;	// 0: arith, 1: logical, 2: rotate-x, 3: rotate

	int count = (op >> 9) & 7, sreg = count;
	int is_reg = (op >> 5) & 1; 	// 0: imm, 1: reg
	int shift_count = is_reg? d(sreg) & 0x3f: count == 0? 8: count;
	int dreg = op & 7;

	cycles((size == SizeLong? 8: 6) + 2 * shift_count);

	switch ((dir << 2) | family) {
	case 0b000:
		asr_reg(dreg, size, shift_count);
		return;
	case 0b001:
		lsr_reg(dreg, size, shift_count);
		return;
	case 0b010:
		roxr_reg(dreg, size, shift_count);
		return;
	case 0b011:
		ror_reg(dreg, size, shift_count);
		return;
	case 0b100:
		asl_reg(dreg, size, shift_count);
		return;
	case 0b101:
		lsl_reg(dreg, size, shift_count);
		return;
	case 0b110:
		roxl_reg(dreg, size, shift_count);
		return;
	case 0b111:
		rol_reg(dreg, size, shift_count);
		return;
	}

	illegal(op);
}

M68K_HOT void m68k::roxr_reg(int dreg, uint8_t size, uint8_t shift_count) {

	uint32_t v = d(dreg);
	bool x = is_set(X_FLAG);

	switch (size) {
	case SizeByte: {	// ROXR.b
		uint8_t val = (uint8_t)v;
		uint32_t state = ((uint32_t)(x ? 1 : 0) << 8) | val;
		shift_count = shift_count % 9;
		uint32_t rotated = shift_count
			? (((state >> shift_count) | (state << (9 - shift_count))) & 0x1ff)
			: state;

		uint8_t res = (uint8_t)(rotated & 0xff);
		x = rotated & 0x100;

		d(dreg, (v & 0xffffff00) | res);
		set_nz((int8_t)res);
		break;
	}
	case SizeWord: {	// ROXR.w
		uint16_t val = (uint16_t)v;
		uint32_t state = ((uint32_t)(x ? 1 : 0) << 16) | val;
		shift_count = shift_count % 17;
		uint32_t rotated = shift_count
			? (((state >> shift_count) | (state << (17 - shift_count))) & 0x1ffff)
			: state;

		uint16_t res = (uint16_t)(rotated & 0xffff);
		x = rotated & 0x10000;

		d(dreg, (v & 0xffff0000) | res);
		set_nz((int16_t)res);
		break;
	}
	case SizeLong: {	// ROXR.l
		uint32_t val = v;
		uint64_t state = ((uint64_t)(x ? 1 : 0) << 32) | val;
		shift_count = shift_count % 33;
		uint64_t rotated = shift_count
			? (((state >> shift_count) | (state << (33 - shift_count))) & 0x1ffffffff)
			: state;

		uint32_t res = (uint32_t)(rotated & 0xffffffff);
		x = rotated & 0x100000000;

		d(dreg, res);
		set_nz((int32_t)res);
		break;
	}
	}
	clr_flag(V_FLAG);
	set_flag(C_FLAG | X_FLAG, x);
}

M68K_HOT void m68k::roxl_reg(int dreg, uint8_t size, uint8_t shift_count) {

	uint32_t v = d(dreg);
	bool x = is_set(X_FLAG);

	switch (size) {
	case SizeByte: {	// ROXL.b
		uint8_t val = (uint8_t)v;

		// model as a 9-bit value: X in bit8, the byte in bits7-0.
		// rotate the WHOLE 9-bit thing left by (shift_count % 9) -- confirmed
		// exact against real vectors, this is genuinely a 9-bit rotation,
		// not an 8-bit rotation with X handled separately.
		uint32_t state = ((uint32_t)(x ? 1 : 0) << 8) | val;
		shift_count = shift_count % 9;
		uint32_t rotated = shift_count
			? (((state << shift_count) | (state >> (9 - shift_count))) & 0x1ff)
			: state;

		uint8_t res = (uint8_t)(rotated & 0xff);
		x = rotated & 0x100;

		d(dreg, (v & 0xffffff00) | res);
		set_nz((int8_t)res);
		break;
	}
	case SizeWord: {	// ROXL.w
		uint16_t val = (uint16_t)v;
		uint32_t state = ((uint32_t)(x ? 1 : 0) << 16) | val;
		shift_count = shift_count % 17;
		uint32_t rotated = shift_count
			? (((state << shift_count) | (state >> (17 - shift_count))) & 0x1ffff)
			: state;

		uint16_t res = (uint16_t)(rotated & 0xffff);
		x = rotated & 0x10000;

		d(dreg, (v & 0xffff0000) | res);
		set_nz((int16_t)res);
		break;
	}
	case SizeLong: {	// ROXL.l
		uint32_t val = v;
		uint64_t state = ((uint64_t)(x ? 1 : 0) << 32) | val;
		shift_count = shift_count % 33;
		uint64_t rotated = shift_count
			? (((state << shift_count) | (state >> (33 - shift_count))) & 0x1ffffffff)
			: state;

		uint32_t res = (uint32_t)(rotated & 0xffffffff);
		x = rotated & 0x100000000;

		d(dreg, res);
		set_nz((int32_t)res);
		break;
	}
	}
	clr_flag(V_FLAG);
	set_flag(C_FLAG | X_FLAG, x);
}

M68K_HOT void m68k::ror_reg(int dreg, uint8_t size, uint8_t shift_count) {

	uint32_t v = d(dreg);
	bool cflag = false;

	if (shift_count == 0) {
		if (size == SizeByte) set_nz((int8_t)v);
		else if (size == SizeWord) set_nz((int16_t)v);
		else set_nz((int32_t)v);
		clr_vc();
		return;
	}

	switch (size) {
	case SizeByte: {	// ROR.b
		uint8_t val = (uint8_t)v, res;

		shift_count = shift_count % 8;
		if (shift_count == 0) {
			res = val;
			cflag = (val >> 7) & 1;
		} else {
			res = (val >> shift_count) | (val << (8 - shift_count));
			cflag = (val >> (shift_count - 1)) & 1;
		}
		d(dreg, (v & 0xffffff00) | res);
		set_nz((int8_t)res);
		break;
	}
	case SizeWord: {	// ROR.w
		uint16_t val = (uint16_t)v, res;

		shift_count = shift_count % 16;
		if (shift_count == 0) {
			res = val;
			cflag = (val >> 15) & 1;
		} else {
			res = (val >> shift_count) | (val << (16 - shift_count));
			cflag = (val >> (shift_count - 1)) & 1;
		}
		d(dreg, (v & 0xffff0000) | res);
		set_nz((int16_t)res);
		break;
	}
	case SizeLong: {	// ROR.l
		uint32_t val = v, res;

		shift_count = shift_count % 32;
		if (shift_count == 0) {
			res = val;
			cflag = (val >> 31) & 1;
		} else {
			res = (val >> shift_count) | (val << (32 - shift_count));
			cflag = (val >> (shift_count - 1)) & 1;
		}
		d(dreg, res);
		set_nz((int32_t)res);
		break;
	}
	}
	clr_flag(V_FLAG);
	set_flag(C_FLAG, cflag);
}

M68K_HOT void m68k::rol_reg(int dreg, uint8_t size, uint8_t shift_count) {

	uint32_t v = d(dreg);
	bool cflag = false;

	if (shift_count == 0) {
		if (size == 0) set_nz((int8_t)v);
		else if (size == 1) set_nz((int16_t)v);
		else set_nz((int32_t)v);
		clr_vc();
		return;
	}

	switch (size) {
	case SizeByte: {	// ROL.b
		uint8_t val = (uint8_t)v, res;

		shift_count = shift_count % 8;
		if (shift_count == 0) {
			res = val;
			cflag = val & 1;
		} else {
			res = (val << shift_count) | (val >> (8 - shift_count));
			cflag = (val >> (8 - shift_count)) & 1;
		}
		d(dreg, (v & 0xffffff00) | res);
		set_nz((int8_t)res);
		break;
	}
	case SizeWord: {	// ROL.w
		uint16_t val = (uint16_t)v, res;

		shift_count = shift_count % 16;
		if (shift_count == 0) {
			res = val;
			cflag = val & 1;
		} else {
			res = (val << shift_count) | (val >> (16 - shift_count));
			cflag = (val >> (16 - shift_count)) & 1;
		}
		d(dreg, (v & 0xffff0000) | res);
		set_nz((int16_t)res);
		break;
	}
	case SizeLong: {	// ROL.l
		uint32_t val = v, res;

		shift_count = shift_count % 32;
		if (shift_count == 0) {
			res = val;
			cflag = val & 1;
		} else {
			res = (val << shift_count) | (val >> (32 - shift_count));
			cflag = (val >> (32 - shift_count)) & 1;
		}
		d(dreg, res);
		set_nz((int32_t)res);
		break;
	}
	}
	clr_flag(V_FLAG);
	set_flag(C_FLAG, cflag);
}

M68K_HOT void m68k::lsl_reg(int dreg, uint8_t size, uint8_t shift_count) {

	uint32_t v = d(dreg);
	bool cxflag = false;

	if (shift_count == 0) {
		if (size == 0) set_nz((int8_t)v);
		else if (size == 1) set_nz((int16_t)v);
		else set_nz((int32_t)v);
		clr_vc();
		return;
	}

	switch (size) {
	case SizeByte: {	// LSL.b
		uint8_t val = (uint8_t)v, res;

		if (shift_count < 8) {
			res = val << shift_count;
			cxflag = (val >> (8 - shift_count)) & 1;
		} else {
			res = 0;
			cxflag = (shift_count == 8) && (val & 1);
		}
		d(dreg, (v & 0xffffff00) | res);
		set_nz((int8_t)res);
		break;
	}
	case SizeWord: {	// LSL.w
		uint16_t val = (uint16_t)v, res;

		if (shift_count < 16) {
			res = val << shift_count;
			cxflag = (val >> (16 - shift_count)) & 1;
		} else {
			res = 0;
			cxflag = (shift_count == 16) && (val & 1);
		}
		d(dreg, (v & 0xffff0000) | res);
		set_nz((int16_t)res);
		break;
	}
	case SizeLong: {	// LSL.l
		uint32_t val = v, res;

		if (shift_count < 32) {
			res = val << shift_count;
			cxflag = (val >> (32 - shift_count)) & 1;
		} else {
			res = 0;
			cxflag = (shift_count == 32) && (val & 1);
		}
		d(dreg, res);
		set_nz((int32_t)res);
		break;
	}
	}
	clr_flag(V_FLAG);
	set_flag(C_FLAG | X_FLAG, cxflag);
}

M68K_HOT void m68k::lsr_reg(int dreg, uint8_t size, uint8_t shift_count) {

	uint32_t v = d(dreg);
	bool cxflag = false;

	if (shift_count == 0) {
		if (size == 0) set_nz((int8_t)v);
		else if (size == 1) set_nz((int16_t)v);
		else set_nz((int32_t)v);
		clr_vc();
		return;
	}

	switch (size) {
	case SizeByte: {	// LSR.b
		uint8_t val = (uint8_t)v, res;

		if (shift_count < 8) {
			res = val >> shift_count;
			cxflag = (val >> (shift_count - 1)) & 1;
		} else {
			res = 0;
			cxflag = (shift_count == 8) && ((val >> 7) & 1);
		}
		d(dreg, (v & 0xffffff00) | res);
		set_nz((int8_t)res);
		break;
	}
	case SizeWord: {	// LSR.w
		uint16_t val = (uint16_t)v, res;

		if (shift_count < 16) {
			res = val >> shift_count;
			cxflag = (val >> (shift_count - 1)) & 1;
		} else {
			res = 0;
			cxflag = (shift_count == 16) && ((val >> 15) & 1);
		}
		d(dreg, (v & 0xffff0000) | res);
		set_nz((int16_t)res);
		break;
	}
	case SizeLong: {	// LSR.l
		uint32_t val = v, res;

		if (shift_count < 32) {
			res = val >> shift_count;
			cxflag = (val >> (shift_count - 1)) & 1;
		} else {
			res = 0;
			cxflag = (shift_count == 32) && ((val >> 31) & 1);
		}
		d(dreg, res);
		set_nz((int32_t)res);
		break;
	}
	}
	clr_flag(V_FLAG);
	set_flag(C_FLAG | X_FLAG, cxflag);
}

M68K_HOT void m68k::asl_reg(int dreg, uint8_t size, uint8_t shift_count) {

	uint32_t v = d(dreg);
	bool overflow = false, cxflag = false;

	if (shift_count == 0) {
		if (size == 0) set_nz((int8_t)v);
		else if (size == 1) set_nz((int16_t)v);
		else set_nz((int32_t)v);
		clr_vc();
		return;
	}

	switch (size) {
	case SizeByte: {	// ASL.b
		uint8_t val = (uint8_t)v, res;

		if (shift_count < 8) {
			res = val << shift_count;
			// 68k overflow (V) rule: set if the sign bit changes at any
			// intermediate step. we can catch this by seeing if the upper
			// (shift_count + 1) bits of the original value were all identical.
			// a simple mask check validates if any bits flipped past the sign.
			uint8_t mask = (0xff << (7 - shift_count)) & 0xff;
			uint8_t sign_bits = val & mask;
			overflow = (sign_bits != 0 && sign_bits != mask);
			cxflag = (val >> (8 - shift_count)) & 1;
		} else {
			// shifting a byte left by 8 or more always results in 0
			res = 0;
			overflow = (val != 0);
			cxflag = (shift_count == 8) && (val & 1);
		}
		d(dreg, (v & 0xffffff00) | res);
		set_nz((int8_t)res);
		break;
	}
	case SizeWord: {	// ASL.w
		uint16_t val = (uint16_t)v, res;

		if (shift_count < 16) {
			res = val << shift_count;
			// V: sign bit changes at ANY point during the shift sequence,
			// not just comparing initial vs final sign -- confirmed against
			// real vectors, a mask-based shortcut here is NOT equivalent
			// and fails ~11% of cases
			overflow = false;
			uint16_t x = val;
			for (int i = 0; i < shift_count; i++) {
				uint16_t newx = x << 1;
				if ((x ^ newx) & 0x8000)
					overflow = true;
				x = newx;
			}
			cxflag = (val >> (16 - shift_count)) & 1;
		} else {
			res = 0;
			overflow = (val != 0);
			cxflag = (shift_count == 16) && (val & 1);
		}
		d(dreg, (v & 0xffff0000) | res);
		set_nz((int16_t)res);
		break;
	}
	case SizeLong: {	// ASL.l
		uint32_t val = v, res;

		if (shift_count < 32) {
			res = val << shift_count;
			// 68k overflow (V) rule for longwords:
			// set if the sign bit (bit 31) changes at any intermediate shift step.
			// we create a mask for all bits shifting through or past bit 31.
			// guard against shifting by 32 on the mask generation by subtracting 1.
			uint32_t mask = (0xffffffff >> (31 - shift_count)) << (31 - shift_count);
			uint32_t sign_bits = val & mask;
			overflow = (sign_bits != 0 && sign_bits != mask);
			cxflag = (val >> (32 - shift_count)) & 1;
		} else {
			res = 0;
			overflow = (val != 0);
			cxflag = (shift_count == 32) && (val & 1);
		}
		d(dreg, res);
		set_nz((int32_t)res);
		break;
	}
	}
	set_flag(V_FLAG, overflow);
	set_flag(C_FLAG | X_FLAG, cxflag);
}

M68K_HOT void m68k::asr_reg(int dreg, uint8_t size, uint8_t shift_count) {

	uint32_t v = d(dreg);
	bool cxflag = false;

	if (shift_count == 0) {
		if (size == 0) set_nz((int8_t)v);
		else if (size == 1) set_nz((int16_t)v);
		else set_nz((int32_t)v);
		clr_vc();
		return;
	}

	switch (size) {
	case SizeByte: {	// ASR.b
		uint8_t val = (uint8_t)v;
		bool is_neg = val & 0x80;
		uint8_t res = shift_count < 8? (int8_t)val >> shift_count: is_neg? 0xff: 0x00;
		d(dreg, (v & 0xffffff00) | res);
		set_nz((int8_t)res);
		if (shift_count <= 8)
			cxflag = (val >> (shift_count - 1)) & 1;
		break;
	}
	case SizeWord: {	// ASR.w
		uint16_t val = (uint16_t)v;
		bool is_neg = val & 0x8000;
		uint16_t res = shift_count < 16? (int16_t)val >> shift_count: is_neg? 0xffff: 0x0000;
		d(dreg, (v & 0xffff0000) | res);
		set_nz((int16_t)res);
		if (shift_count <= 16)
			cxflag = (val >> (shift_count - 1)) & 1;
		break;
	}
	case SizeLong: {	// ASR.l
		uint32_t val = v;
		bool is_neg = val & 0x80000000;
		uint32_t res = shift_count < 32? (int32_t)val >> shift_count: is_neg? 0xffffffff: 0x00000000;
		d(dreg, res);
		set_nz((int32_t)res);
		if (shift_count <= 32)
			cxflag = (val >> (shift_count - 1)) & 1;
		break;
	}
	}
	clr_flag(V_FLAG);
	set_flag(C_FLAG | X_FLAG, cxflag);
}

M68K_HOT void m68k::trap_address_error(uint32_t fault_addr, bool is_read, bool is_instr_fetch) {
	uint16_t old_sr = _sr;
	bool was_supervisor = is_set(S_FLAG);

	uint16_t pre = 4 * _fault_pc_words + _fault_data + _fault_idle;
	if (is_instr_fetch)
		_cycles += ((_current_op & 0xffc0) == 0x4e80)? 34: 42;	// 50 minus the 8 (JSR: 16) that never happened
	else
		_cycles = _cyc_start + 50 + pre;	// overwrite: discards whatever the instruction's table already added

	// SSW: bit4 = R/W, bit3 = I/N, bits2-0 = function code (supervisor/user,
	// data/program space). All computed and confirmed exact against real
	// vectors except bit4 (R/W), which only correlates ~87-90% -- left
	// unexplained, same bucket as the bits5-7 residual below (see issue #173).
	uint16_t fc  = (was_supervisor ? 0b100 : 0b000) | (is_instr_fetch ? 0b010 : 0b001);
	uint16_t ssw = ((uint16_t)(_current_op & 0xff00))   // high byte = opcode's own high byte, confirmed 100%
		| (is_read ? (1u << 4) : 0)
		| (is_instr_fetch ? (1u << 3) : 0)
		| fc;
	// bits 5-7 of the low byte are architecturally undefined on real hardware
	// (even Musashi's source labels this "undefined behavior") -- accepted
	// gap, not chased further. See issue #173.

	// return_pc: for instruction-fetch faults (JMP/Bcc/BSR targeting an odd
	// address), this is exact and deterministic -- confirmed against
	// thousands of real vectors with zero exceptions: return_pc = fault_addr - 4.
	//
	// For data-access faults, return_pc = _fault_pc_base + 2*_fault_pc_words,
	// where _fault_pc_words is accumulated per-instruction by decode_ea and
	// by each caller of the raw fetch16()/fetch32()/read_long_predec/
	// write_long_predec family (anything that consumes instruction-stream
	// words without going through decode_ea's own tracking needs its own
	// explicit contribution -- ADDI's immediate, MOVEM's mask word, etc).
	// Confirmed exact (100%, tens of thousands of real vectors) across
	// MOVE/MOVEA, ADD/SUB/AND/OR/EOR (register and immediate forms), and
	// MOVEM, including several real contribution rules that aren't obvious
	// from the addressing mode alone:
	//   - auto-inc/dec as a SOURCE: true count (0)
	//   - auto-inc/dec as MOVE/MOVEA's DESTINATION specifically: phantom +1
	//   - auto-inc/dec as a read-modify-write instruction's destination
	//     (ADD/SUB/AND/OR/EOR and their immediate forms): true count (0),
	//     no phantom -- confirmed this does NOT match MOVE's rule
	//   - (xxx).l as destination: phantom 1 word if the source needed real
	//     address computation, else its true count (2) -- cross-operand,
	//     depends on the OTHER operand's mode, not just its own
	// Not yet verified: ADDX/SUBX/CMPM's memory forms (LINK is resolved,
	// not data-access-fault-shaped at all -- it never faults in this corpus).
	Memory::address return_pc = is_instr_fetch ? (fault_addr - 4) : (_fault_pc_base + 2 * _fault_pc_words);

	set_flag(S_FLAG);               // exceptions always enter supervisor mode
	clr_flag(T_FLAG);               // exception entry always clears Trace

	push32(return_pc);
	push16(old_sr);
	push16(_current_op);
	push32(fault_addr);
	push16(ssw);

	jump_to_vector(ADDRESS_ERROR);
	_trapped = true;
}

M68K_HOT bool m68k::check_aligned(uint32_t addr, bool is_read) {
	if (addr & 1) {
		trap_address_error(addr, is_read);
		return false;
	}
	return true;
}

M68K_HOT uint8_t m68k::read8(uint32_t addr) {
	uint32_t a = bus_addr(addr);
	const uint8_t *p = _rfast[a >> FAST_PAGE_BITS];
	if (p)
		return p[a & ((1u << FAST_PAGE_BITS) - 1)];
	return _mem[a];
}

M68K_HOT uint16_t m68k::read16(uint32_t addr) {
	if (!check_aligned(addr, true))
		return 0;
	_fault_data += 4;
	uint16_t hi = read8(addr);
	uint16_t lo = read8(addr+1);
	return (hi << 8) | lo;
}

M68K_HOT uint32_t m68k::read32(uint32_t addr) {
	if (!check_aligned(addr, true))
		return 0;
	uint32_t hi = read16(addr);
	uint32_t lo = read16(addr+2);
	return (hi << 16) | lo;
}

M68K_HOT void m68k::write8(uint32_t addr, uint8_t v) {
	uint32_t a = bus_addr(addr);
	uint8_t *p = _wfast[a >> FAST_PAGE_BITS];
	if (p) {
		p[a & ((1u << FAST_PAGE_BITS) - 1)] = v;
		return;
	}
	_mem[a] = v;
}

M68K_HOT void m68k::write16(uint32_t addr, uint16_t v) {
	if (!check_aligned(addr, false))
		return;
	_fault_data += 4;
	write8(addr, v >> 8);
	write8(addr+1, v & 0xff);
}

M68K_HOT void m68k::write32(uint32_t addr, uint32_t v) {
	if (!check_aligned(addr, false))
		return;
	write16(addr, (uint16_t)(v >> 16));
	write16(addr+2, (uint16_t)(v & 0xffff));
}

void m68k::status(bool hdr) {
#if DEBUGGING & DEBUG_CPU
	if (hdr)
		DBG_CPU("--pc-- -op- --sp-- -sr-   -ccr-");

	Memory::address addr = bus_addr(pc());
	uint16_t op = read16(addr);
	DBG_CPU("%06x %04x %06x %04x %c%c%c%c%c%c%c",
		addr, op, bus_addr(sp()), sr(),
		is_set(T_FLAG)? 'T':'-',
		is_set(S_FLAG)? 'S':'-',
		is_set(X_FLAG)? 'X':'-',
		is_set(N_FLAG)? 'N':'-',
		is_set(Z_FLAG)? 'Z':'-',
		is_set(V_FLAG)? 'V':'-',
		is_set(C_FLAG)? 'C':'-');
#endif
}

void m68k::checkpoint(Checkpoint &c) {
	CPU::checkpoint(c);
	c.write(D[0]);
	c.write(D[1]);
	c.write(D[2]);
	c.write(D[3]);
	c.write(D[4]);
	c.write(D[5]);
	c.write(D[6]);
	c.write(D[7]);
	c.write(A[0]);
	c.write(A[1]);
	c.write(A[2]);
	c.write(A[3]);
	c.write(A[4]);
	c.write(A[5]);
	c.write(A[6]);
	c.write(_usp);
	c.write(_ssp);
	c.write(_sr);
	c.write(_nmi);
	c.write(_ipl);
	c.write(_stopped);
}

void m68k::restore(Checkpoint &c) {
	CPU::restore(c);
	c.read(D[0]);
	c.read(D[1]);
	c.read(D[2]);
	c.read(D[3]);
	c.read(D[4]);
	c.read(D[5]);
	c.read(D[6]);
	c.read(D[7]);
	c.read(A[0]);
	c.read(A[1]);
	c.read(A[2]);
	c.read(A[3]);
	c.read(A[4]);
	c.read(A[5]);
	c.read(A[6]);
	c.read(_usp);
	c.read(_ssp);
	c.read(_sr);
	c.read(_nmi);
	c.read(_ipl);
	c.read(_stopped);
}
