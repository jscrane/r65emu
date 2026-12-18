#pragma once

#include <CPU.h>

class m68k: public CPU {
public:
	m68k(Memory &mem): CPU(mem) {}

	void run(unsigned) override;
	void reset() override;

	void status(bool hdr=false) override;
	const char *name() const { return "m68k"; }

	void checkpoint(Checkpoint &) override;
	void restore(Checkpoint &) override;

	inline uint32_t d(uint8_t n) const { return D[n]; }
	inline uint32_t a(uint8_t n) const { return n == 7? (is_set(S_FLAG)? _ssp: _usp): A[n]; }
	inline uint32_t usp() const { return _usp; }
	inline uint32_t ssp() const { return _ssp; }
	inline uint16_t sr() const { return _sr; }
	inline uint8_t ccr() const { return _sr & 0xff; }
	inline uint32_t pc() const { return PC; }
	inline uint32_t base_pc() const { return _fault_pc_base; }
	inline uint32_t sp() const { return a(7); }
	inline bool stopped() const { return _stopped; }

	inline void d(uint8_t n, uint32_t v) { D[n] = v; }
	inline void a(uint8_t n, uint32_t v) {
		if (n < 7) A[n] = v;
		else if (is_set(S_FLAG)) _ssp = v;
		else _usp = v;
	}
	inline void usp(uint32_t v) { _usp = v; }
	inline void ssp(uint32_t v) { _ssp = v; }
	inline void sr(uint16_t v) { _sr = v; }
	inline void pc(Memory::address v) { PC = v; }

	void set_reset_instruction_handler(std::function<void(void)> fn) {
		_reset_instruction_handler = fn;
	}

	// handler can return special vectors: 15 (uninitialised) or 24 (spurious)
	void set_interrupt_acknowledge_handler(std::function<uint8_t(uint8_t)> fn) {
		_iack = fn;
	}

	inline void set_interrupt_level(uint8_t ipl) {
		if (ipl < 8) {
			if (ipl == 7 && _ipl != 7) _nmi = true;		// edge into level 7
			_ipl = ipl;
		}
	}
private:
	void begin_instruction();
	void decode_execute(uint16_t op);

	struct EA {	// Effective Address
		enum Kind { RegD, RegA, Mem, Imm } kind;
		int reg = 0;		// valid if kind==Reg
		uint32_t addr = 0;	// valid if kind==Mem
		uint32_t value = 0;	// used only when kind == Imm
		// (An)+ only: increment is deferred until the caller confirms this
		// operand's own access succeeded -- -(An) has no such field since it
		// always commits unconditionally (has to happen before the address
		// is even computed)
		bool has_postinc = false;
		int  postinc_reg = 0;
		int  postinc_step = 0;
		uint8_t cycles;		// 68000 clocks to compute and read this operand, excluding the instruction's own base cost
	};

	static constexpr uint32_t ADDRESS_MASK = (1u << MEMORY_ADDRESS_WIDTH) - 1;
	inline EA mem_ea(uint32_t addr) { return EA{ EA::Mem, 0, addr }; }
	inline uint32_t bus_addr(uint32_t addr) const { return addr & ADDRESS_MASK; }

	EA decode_ea_inner(int mode, int reg, int size, bool is_destination, bool is_move_destination);
	EA decode_ea(int mode, int reg, int size, bool is_destination = false, bool is_move_destination = false);
	void commit_postinc(const EA &);
	uint8_t read_byte(const EA &);
	void write_byte(const EA &, uint8_t);
	uint16_t read_word(const EA &);
	void write_word(const EA &, uint16_t);
	uint32_t read_long(const EA &);
	void write_long(const EA &, uint32_t);

	uint32_t read_long_predec(int reg);
	uint32_t read_long_predec_x(int reg);
	uint32_t read_long_postinc(int reg);
	void write_long_predec(int reg, uint32_t v);
	void write_long_postinc(int reg, uint32_t v);

	inline uint16_t fetch16() {
		uint16_t hi = read8(PC++);
		uint16_t lo = read8(PC++);
		return (hi << 8) | lo;
	}

	inline uint32_t fetch32() {
		uint32_t hi = fetch16(), lo = fetch16();
		return (hi << 16) | lo;
	}

	// direct pointers to plain memory, one per 4kB page, built on reset();
	// pages without one go through Memory::operator[]
	static const unsigned FAST_PAGE_BITS = 12;
	static const unsigned FAST_PAGES = 1u << (MEMORY_ADDRESS_WIDTH > FAST_PAGE_BITS? MEMORY_ADDRESS_WIDTH - FAST_PAGE_BITS: 0);
	const uint8_t *_rfast[FAST_PAGES];
	uint8_t *_wfast[FAST_PAGES];
	void build_fast_pages();

	uint8_t read8(uint32_t);
	uint16_t read16(uint32_t);
	uint32_t read32(uint32_t);
	void write8(uint32_t, uint8_t);
	void write16(uint32_t, uint16_t);
	void write32(uint32_t, uint32_t);

	inline uint32_t read_movem_reg(int r) const {
		return (r >= 8)? a(r - 8): d(r);
	}
	inline void write_movem_reg(int r, uint32_t val) {
		if (r >= 8) a(r - 8, val); else d(r, val);
	}

	static constexpr int INITIAL_SSP = 0;
	static constexpr int INITIAL_PC = 1;
	static constexpr int BUS_ERROR = 2;			// not implemented
	static constexpr int ADDRESS_ERROR = 3;
	static constexpr int ILLEGAL_INSTRUCTION = 4;
	static constexpr int DIVIDE_BY_ZERO = 5;
	static constexpr int CHECK = 6;
	static constexpr int TRAPV = 7;
	static constexpr int PRIVILEGE_VIOLATION = 8;
	static constexpr int TRACE = 9;
	static constexpr int LINE_A_EXCEPTION = 10;
	static constexpr int LINE_F_EXCEPTION = 11;
	static constexpr int UNINITIALIZED_INTERRUPT = 15;
	static constexpr int AUTO_VECTORS = 24;
	static constexpr int TRAP_VECTORS = 32;
	static constexpr int USER_VECTORS = 64;
	uint8_t _ipl = 0;
	bool _nmi = false;
	bool _stopped = false;
	std::function<uint8_t(uint8_t)> _iack;

	inline bool is_interrupted() const {
		uint8_t mask = (_sr >> 8) & 7;
		return _nmi || (_ipl < 7 && _ipl > mask);
	}

	bool check_aligned(uint32_t addr, bool is_read);
	void trap_address_error(uint32_t fault_addr, bool is_read, bool is_instr_fetch = false);
	inline bool jump_to(uint32_t addr) {
		if (addr & 1) {
			trap_address_error(addr, true, true);
			return false;
		}
		pc(addr);
		return true;
	}
	inline uint32_t read_vector(int num) {
		return read32(num * 4);
	}
	inline void jump_to_vector(int num) {
		pc(read_vector(num));
	}
	inline void raise_exception(uint8_t v) {
		uint16_t sr = _sr;
		set_flag(S_FLAG);
		clr_flag(T_FLAG);
		push32(pc());
		push16(sr);
		jump_to_vector(v);
	}
	inline void take_interrupt(uint8_t level) {
		uint16_t sr = _sr;
		set_flag(S_FLAG);
		clr_flag(T_FLAG);
		push32(pc());
		push16(sr);
		_sr = (_sr & ~0x0700) | (level << 8);
		jump_to_vector(_iack? _iack(level): AUTO_VECTORS + level);
	}

	// per-instruction state --- ignored by checkpoint()/restore()
	bool _trapped = false;
	uint16_t _current_op = 0;
	Memory::address _fault_pc_base = 0;
	int _fault_pc_words = 0, _fault_data = 0, _fault_idle = 0;
	uint64_t _cyc_start;
	bool _src_needed_ea_computation = false;

	inline void push16(uint16_t v) {
		uint32_t sp = a(7) - 2;
		a(7, sp);
		write16(sp, v);
	}
	inline uint16_t pop16() {
		uint32_t sp = a(7);
		uint16_t v = read16(sp);
		a(7, sp + 2);
		return v;
	}
	inline void push32(uint32_t v) {
		push16((uint16_t)(v & 0xffff));
		push16((uint16_t)(v >> 16));
	}
	inline uint32_t pop32() {
		uint32_t hi = pop16();
		uint32_t lo = pop16();
		return (hi << 16) | lo;
	}

	void immediate(uint16_t op);
	void moveb(uint16_t op);
	void movew(uint16_t op);
	void movel(uint16_t op);
	void moveq(uint16_t op);
	void quick(uint16_t op);
	void misc(uint16_t op);
	void bcc(uint16_t op);
	void add(uint16_t op);
	void addx(uint16_t op);
	void sub(uint16_t op);
	void subx(uint16_t op);
	void exg(uint16_t op);
	void divu(uint16_t op);
	void divs(uint16_t op);
	void mulu(uint16_t op);
	void muls(uint16_t op);
	void abcd(uint16_t op);
	void sbcd(uint16_t op);
	void bit_and(uint16_t op);
	void bit_or(uint16_t op);
	void bit_eor(uint16_t op);
	void cmp(uint16_t op);

	void shift_rotate_memory(uint16_t op);
	void shift_rotate_register(uint16_t op);
	void asr_reg(int dreg, uint8_t size, uint8_t shift_count);
	void lsr_reg(int dreg, uint8_t size, uint8_t shift_count);
	void roxr_reg(int dreg, uint8_t size, uint8_t shift_count);
	void ror_reg(int dreg, uint8_t size, uint8_t shift_count);
	void asl_reg(int dreg, uint8_t size, uint8_t shift_count);
	void lsl_reg(int dreg, uint8_t size, uint8_t shift_count);
	void roxl_reg(int dreg, uint8_t size, uint8_t shift_count);
	void rol_reg(int dreg, uint8_t size, uint8_t shift_count);
	void bit_operation(bool is_dynamic, uint8_t mode, uint8_t reg, uint32_t bit_num, uint8_t type);

	bool eval_cc(uint8_t cond);
	void illegal(uint16_t op);

	std::function<void(void)> _reset_instruction_handler;
	uint32_t D[8], A[7];
	uint32_t _usp, _ssp;

	inline void set_flag(uint16_t flag) { _sr |= flag; }
	inline void clr_flag(uint16_t flag) { _sr &= ~flag; }
	inline void set_nz(int v) {
		clr_flag(N_FLAG | Z_FLAG);
		if (v == 0) set_flag(Z_FLAG);
		if (v < 0) set_flag(N_FLAG);
	}
	inline void clr_vc() { clr_flag(V_FLAG | C_FLAG); }
	inline void set_flag(uint16_t flag, bool cond) {
		if (cond) set_flag(flag);
		else clr_flag(flag);
	}
	inline void update_ccr(uint16_t flags) {
		_sr = (_sr & 0xffe0) | (flags & 0x001f);
	}
	inline void update_sr(uint16_t flags) {
		_sr = flags & 0xa71f;   // reserved bits (5-7,11,12,14) always force to 0 on write
	}
	inline bool is_set(uint16_t flags) const {
		return (_sr & flags) != 0;
	}

	uint16_t _sr;
	static constexpr uint16_t C_FLAG = (1u << 0);
	static constexpr uint16_t V_FLAG = (1u << 1);
	static constexpr uint16_t Z_FLAG = (1u << 2);
	static constexpr uint16_t N_FLAG = (1u << 3);
	static constexpr uint16_t X_FLAG = (1u << 4);
	static constexpr uint16_t S_FLAG = (1u << 13);
	static constexpr uint16_t T_FLAG = (1u << 15);
};
