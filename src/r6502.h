#pragma once

#undef PC
#undef cli
#undef sei

#include <CPU.h>

class r6502: public CPU {
public:
	r6502(Memory &m);

	// irq handling: each interrupting device needs its own id
	inline void raise(uint8_t device_id) { _irq |= (1 << device_id); }
	inline void lower(uint8_t device_id) { _irq &= ~(1 << device_id); }
	inline void interrupt(bool assert, uint8_t device_id) { if (assert) raise(device_id); else lower(device_id); }
	void nmi();

	void run(unsigned) override;
	void reset() override;

	void status(bool hdr=false) override;
	const char *name() const override { return "r6502"; }

	void checkpoint(Checkpoint &) override;
	void restore(Checkpoint &) override;

	void set_illegal_instruction_handler(std::function<void(void)> fn) {
		_illegal_instruction_handler = fn;
	}

	uint8_t s() const { return S; }
	uint8_t a() const { return A; }
	uint8_t x() const { return X; }
	uint8_t y() const { return Y; }
	uint8_t p() const { return P.flags; }

private:
	/* registers */
	uint8_t S, A, X, Y;
	uint8_t N, V, B, D, I, Z, C;
	union {
		struct {
			unsigned C:1;
			unsigned Z:1;
			unsigned I:1;
			unsigned D:1;
			unsigned B:1;
			unsigned _:1;		// unused
			unsigned V:1;
			unsigned N:1;
		} bits;
		uint8_t flags;
	} P;
	uint8_t _irq;				// sources which have /IRQ asserted

	void irq();
	uint8_t flags();
	void flags(uint8_t);

	std::function<void(void)> _illegal_instruction_handler;

	/* stack */
	inline void pusha(Memory::address ret) {
		_mem.write(0x0100+S--, ret >> 8);
		_mem.write(0x0100+S--, ret & 0xff);
	}

	inline void pushb(uint8_t b) {
		_mem.write(0x0100+S--, b);
	}

	inline uint8_t popb() {
		return _mem.read(++S+0x0100);
	}

	inline Memory::address popa() {
		uint8_t b = popb();
		return (popb() << 8) | b;
	}

	static const Memory::address nmivec = 0xfffa;
	static const Memory::address resvec = 0xfffc;
	static const Memory::address ibvec = 0xfffe;
	
	inline Memory::address vector(Memory::address v) {
		return (_mem.read(v+1) << 8) | _mem.read(v);
	}

	inline bool page_change(Memory::address a, Memory::address b) {
		return (a & 0xff00) != (b & 0xff00);
	}

	/* operators */
	inline void _cmp(uint8_t a) { Z=N=A-a; C=(A>=a); }
	inline void _cpx(uint8_t a) { Z=N=X-a; C=(X>=a); }
	inline void _cpy(uint8_t a) { Z=N=Y-a; C=(Y>=a); }
	inline void _and(uint8_t a) { Z=N=A&=a; }
	inline void _eor(uint8_t a) { Z=N=A^=a; }
	inline void _ora(uint8_t a) { Z=N=A|=a; }
	inline void _lda(uint8_t a) { Z=N=A=a; }
	inline void _ldx(uint8_t a) { Z=N=X=a; }
	inline void _ldy(uint8_t a) { Z=N=Y=a; }

	/* modes */
	inline Memory::address _a() {
		Memory::address a = _mem.read(PC++);
		return a | (_mem.read(PC++) << 8);
	}
	inline Memory::address _ax() { return _a()+X; }
	inline Memory::address _ay() { return _a()+Y; }
	inline Memory::address _ap(uint8_t o) {
		Memory::address a = _a(), b = a+o;
		if (page_change(a, b)) cycles(1);
		return b;
	}
	inline Memory::address _axp() { return _ap(X); }
	inline Memory::address _ayp() { return _ap(Y); }
	inline Memory::address _z() { return _mem.read(PC++); }
	inline Memory::address _zx() { return (_z()+X) & 0xff; }
	inline Memory::address _zy() { return (_z()+Y) & 0xff; }
	inline Memory::address _i(Memory::address a) {
		return (_mem.read(a+1)<<8)|_mem.read(a);
	}
	inline Memory::address _ix() { return _i(_zx()); }
	inline Memory::address _iy() { return _i(_z())+Y; }
	inline Memory::address _iyp() {
		Memory::address a = _i(_z()), b = a+Y;
		if (page_change(a, b)) cycles(1);
		return b;
	}

	void _adc(uint8_t a);
	void _sbc(uint8_t a) {
		if (P.bits.D) sbcd(a); else _adc(~a);
	}
	void sbcd(uint8_t a);

	inline uint8_t __ror(uint8_t b) {
		N=b>>1; if (C) N|=0x80; C=b&1; return Z=N;
	}
	inline void _ror(Memory::address a) {
		_mem.write(a, __ror(_mem.read(a)));
	}
	inline uint8_t __rol(uint8_t b) {
		N=b<<1; if (C) N|=1; C=(b&0x80)!=0; return Z=N;
	}
	inline void _rol(Memory::address a) {
		_mem.write(a, __rol(_mem.read(a)));
	}
	inline uint8_t __asl(uint8_t b) {
		C=(b&0x80)!=0; return Z=N=b<<1;
	}
	inline void _asl(Memory::address a) {
		_mem.write(a, __asl(_mem.read(a)));
	}
	inline uint8_t __lsr(uint8_t b) {
		C=b&1; Z=b>>1; N=0; return Z;
	}
	inline void _lsr(Memory::address a) {
		_mem.write(a, __lsr(_mem.read(a)));
	}
	inline void _inc(Memory::address a) {
		Z=N=1+_mem.read(a); _mem.write(a, Z);
	}
	inline void _dec(Memory::address a) {
		Z=N=_mem.read(a)-1; _mem.write(a, Z);
	}
	inline void _dcp(Memory::address a) { _dec(a); _cmp(_mem.read(a)); }
	inline void _isb(Memory::address a) { _inc(a); _sbc(_mem.read(a)); }
	inline void _bit(uint8_t z) {
		V=((z & 0x40)!=0); N=(z & 0x80); Z=(A & z);
	}
	inline void _bra() {
		Memory::address pc = PC;
		uint8_t b = _mem.read(PC), c = 1;
		PC += b;
		if (b > 127) PC -= 0x0100;
		if (page_change(pc, PC)) c++;
		cycles(c);
	}

	/* operations */
	inline void brk();
	inline void ora_ix() { _ora(_mem.read(_ix())); }
	inline void ill();
	inline void nop2() { PC++; }
	inline void ora_z() { _ora(_mem.read(_z())); }
	inline void asl_z() { _asl(_z()); }
	inline void php() { P.bits.B = 1; pushb(flags()); }
	inline void ora_() { _ora(_mem.read(PC++)); }
	inline void asl() { C=(A&0x80)!=0; Z=N=A<<=1; }
	inline void nop3() { PC+=2; }
	inline void ora_a() { _ora(_mem.read(_a())); }
	inline void asl_a() { _asl(_a()); }
	// 10
	inline void bpl() { if (!(N & 0x80)) _bra(); PC++; }
	inline void ora_iy() { _ora(_mem.read(_iyp())); }
	inline void ora_zx() { _ora(_mem.read(_zx())); }
	inline void asl_zx() { _asl(_zx()); }
	inline void clc() { C=0; }
	inline void ora_ay() { _ora(_mem.read(_ayp())); }
	inline void nop() {}
	inline void ora_ax() { _ora(_mem.read(_axp())); }
	inline void asl_ax() { _asl(_ax()); }
	// 20
	inline void jsr() { pusha(PC+1); PC = vector(PC); }
	inline void and_ix() { _and(_mem.read(_ix())); }
	inline void bit_z() { _bit(_mem.read(_z())); }
	inline void and_z() { _and(_mem.read(_z())); }
	inline void rol_z() { _rol(_z()); }
	inline void plp() { flags(popb()); }
	inline void and_() { _and(_mem.read(PC++)); }
	inline void rol() { A=__rol(A); }
	inline void bit_a() { _bit(_mem.read(_a())); }
	inline void and_a() { _and(_mem.read(_a())); }
	inline void rol_a() { _rol(_a()); }
	// 30
	inline void bmi() { if (N & 0x80) _bra(); PC++; }
	inline void and_iy() { _and(_mem.read(_iyp())); }
	inline void and_zx() { _and(_mem.read(_zx())); }
	inline void rol_zx() { _rol(_zx()); }
	inline void sec() { C=1; }
	inline void and_ay() { _and(_mem.read(_ayp())); }
	inline void and_ax() { _and(_mem.read(_axp())); }
	inline void rol_ax() { _rol(_ax()); }
	// 40
	inline void rti() { flags(popb()); PC = popa(); }
	inline void eor_ix() { _eor(_mem.read(_ix())); }
	inline void eor_z() { _eor(_mem.read(_z())); }
	inline void lsr_z() { _lsr(_z()); }
	inline void pha() { pushb(A); }
	inline void eor_() { _eor(_mem.read(PC++)); }
	inline void lsr_() { A=__lsr(A); }
	inline void jmp() { PC = _a(); }
	inline void eor_a() { _eor(_mem.read(_a())); }
	inline void lsr_a() { _lsr(_a()); }
	// 50
	inline void bvc() { if (!V) _bra(); PC++; }
	inline void eor_iy() { _eor(_mem.read(_iyp())); }
	inline void eor_zx() { _eor(_mem.read(_zx())); }
	inline void lsr_zx() { _lsr(_zx()); }
	inline void cli() { P.bits.I = 0; }
	inline void eor_ay() { _eor(_mem.read(_ayp())); }
	inline void eor_ax() { _eor(_mem.read(_axp())); }
	inline void lsr_ax() { _lsr(_ax()); }
	// 60
	inline void rts() { PC = popa()+1; }
	inline void adc_ix() { _adc(_mem.read(_ix())); }
	inline void adc_z() { _adc(_mem.read(_z())); }
	inline void ror_z() { _ror(_z()); }
	inline void pla() { Z=N=A=popb(); }
	inline void adc_() { _adc(_mem.read(PC++)); }
	inline void ror_() { A=__ror(A); }
	inline void jmp_i() { PC = _i(_a()); }
	inline void adc_a() { _adc(_mem.read(_a())); }
	inline void ror_a() { _ror(_a()); }
	// 70
	inline void bvs() { if (V) _bra(); PC++; }
	inline void adc_iy() { _adc(_mem.read(_iyp())); }
	inline void adc_zx() { _adc(_mem.read(_zx())); }
	inline void ror_zx() { _ror(_zx()); }
	inline void sei() { P.bits.I = 1; }
	inline void adc_ay() { _adc(_mem.read(_ayp())); }
	inline void adc_ax() { _adc(_mem.read(_axp())); }
	inline void ror_ax() { _ror(_ax()); }
	// 80
	inline void sta_ix() { _mem.write(_ix(), A); }
	inline void sax_ix() { _mem.write(_ix(), (A & X)); }
	inline void sty_z() { _mem.write(_z(), Y); }
	inline void sta_z() { _mem.write(_z(), A); }
	inline void stx_z() { _mem.write(_z(), X); }
	inline void sax() { _mem.write(_z(), (A & X)); }
	inline void dey() { Z=N=--Y; }
	inline void txa() { Z=N=A=X; }
	inline void sty_a() { _mem.write(_a(), Y); }
	inline void sta_a() { _mem.write(_a(), A); }
	inline void stx_a() { _mem.write(_a(), X); }
	inline void sax_a() { _mem.write(_a(), (A & X)); }
	// 90
	inline void bcc() { if (!C) _bra(); PC++; }
	inline void sta_iy() { _mem.write(_iy(), A); }
	inline void sty_zx() { _mem.write(_zx(), Y); }
	inline void sta_zx() { _mem.write(_zx(), A); }
	inline void stx_zy() { _mem.write(_zy(), X); }
	inline void sax_y() { _mem.write(_zy(), (A & X)); }
	inline void tya() { Z=N=A=Y; }
	inline void sta_ay() { _mem.write(_ay(), A); }
	inline void txs() { S=X; }
	inline void sta_ax() { _mem.write(_ax(), A); }
	// a0
	inline void ldy_() { _ldy(_mem.read(PC++)); }
	inline void lda_ix() { _lda(_mem.read(_ix())); }
	inline void ldx_() { _ldx(_mem.read(PC++)); }
	inline void lax_ix() { lda_ix(); X=A; }
	inline void ldy_z() { _ldy(_mem.read(_z())); }
	inline void lda_z() { _lda(_mem.read(_z())); }
	inline void ldx_z() { _ldx(_mem.read(_z())); }
	inline void lax_z() { lda_z(); X=A; }
	inline void tay() { Z=N=Y=A; }
	inline void lda_() { _lda(_mem.read(PC++)); }
	inline void tax() { Z=N=X=A; }
	inline void ldy_a() { _ldy(_mem.read(_a())); }
	inline void lda_a() { _lda(_mem.read(_a())); }
	inline void ldx_a() { _ldx(_mem.read(_a())); }
	inline void lax_a() { lda_a(); X=A; }
	// b0
	inline void bcs() { if (C) _bra(); PC++; }
	inline void lda_iy() { _lda(_mem.read(_iyp())); }
	inline void lax_iy() { lda_iy(); X=A; }
	inline void ldy_zx() { _ldy(_mem.read(_zx())); }
	inline void lda_zx() { _lda(_mem.read(_zx())); }
	inline void ldx_zy() { _ldx(_mem.read(_zy())); }
	inline void lax_zy() { ldx_zy(); A=X; }
	inline void clv() { V=0; }
	inline void lda_ay() { _lda(_mem.read(_ayp())); }
	inline void tsx() { Z=N=X=S; }
	inline void ldy_ax() { _ldy(_mem.read(_ax())); }
	inline void lda_ax() { _lda(_mem.read(_axp())); }
	inline void ldx_ay() { _ldx(_mem.read(_ayp())); }
	inline void lax_ay() { ldx_ay(); A=X; }
	// c0
	inline void cpy_() { _cpy(_mem.read(PC++)); }
	inline void cmp_ix() { _cmp(_mem.read(_ix())); }
	inline void cpy_z() { _cpy(_mem.read(_z())); }
	inline void cmp_z() { _cmp(_mem.read(_z())); }
	inline void dec_z() { _dec(_z()); }
	inline void iny() { Z=N=++Y; }
	inline void cmp_() { _cmp(_mem.read(PC++)); }
	inline void dex() { Z=N=--X; }
	inline void cpy_a() { _cpy(_mem.read(_a())); }
	inline void cmp_a() { _cmp(_mem.read(_a())); }
	inline void dec_a() { _dec(_a()); }
	inline void dcp_ix() { _dcp(_ix()); }
	inline void dcp_z() { _dcp(_z()); }
	inline void dcp_a() { _dcp(_a()); }
	// d0
	inline void bne() { if (Z) _bra(); PC++; }
	inline void cmp_iy() { _cmp(_mem.read(_iyp())); }
	inline void cmp_zx() { _cmp(_mem.read(_zx())); }
	inline void dec_zx() { _dec(_zx()); }
	inline void cld() { P.bits.D = 0; }
	inline void cmp_ay() { _cmp(_mem.read(_ayp())); }
	inline void cmp_ax() { _cmp(_mem.read(_axp())); }
	inline void dec_ax() { _dec(_ax()); }
	inline void dcp_iy() { _dcp(_iy()); }
	inline void dcp_zx() { _dcp(_zx()); }
	inline void dcp_ay() { _dcp(_ay()); }
	inline void dcp_ax() { _dcp(_ax()); }
	// e0
	inline void cpx_() { _cpx(_mem.read(PC++)); }
	inline void sbc_ix() { _sbc(_mem.read(_ix())); }
	inline void cpx_z() { _cpx(_mem.read(_z())); }
	inline void sbc_z() { _sbc(_mem.read(_z())); }
	inline void inc_z() { _inc(_z()); }
	inline void inx() { Z=N=++X; }
	inline void sbc_() { _sbc(_mem.read(PC++)); }
	inline void cpx_a() { _cpx(_mem.read(_a())); }
	inline void sbc_a() { _sbc(_mem.read(_a())); }
	inline void inc_a() { _inc(_a()); }
	inline void isc_ix() { _isb(_ix()); }
	inline void isc_z() { _isb(_z()); }
	inline void isc_a() { _isb(_a()); }
	// f0
	inline void beq() { if (!Z) _bra(); PC++; }
	inline void sbc_iy() { _sbc(_mem.read(_iyp())); }
	inline void sbc_zx() { _sbc(_mem.read(_zx())); }
	inline void inc_zx() { _inc(_zx()); }
	inline void sed() { P.bits.D = 1; }
	inline void sbc_ay() { _sbc(_mem.read(_ayp())); }
	inline void sbc_ax() { _sbc(_mem.read(_axp())); }
	inline void inc_ax() { _inc(_ax()); }
	inline void isc_iy() { _isb(_iy()); }
	inline void isc_zx() { _isb(_zx()); }
	inline void isc_ay() { _isb(_ay()); }
	inline void isc_ax() { _isb(_ax()); }
};
