// RV32F + RV32D for mini-rv32ima: the reference the Scratch FPU in
// tools/scratch/odnet.js is checked against. Same simplifications as there:
// arithmetic rounds to nearest even whatever the rounding mode says, the
// fused multiply-adds round twice, NaN results are canonical, and fflags is
// a plain register nothing sets. Conversions to integer honour every mode.
#ifndef RVFD_H
#define RVFD_H
#include <stdint.h>
#include <string.h>
#include <math.h>

struct RVFD { uint64_t f[32]; uint32_t fflags, frm; };

static inline double rvfd_d(uint64_t b) { double d; memcpy(&d, &b, 8); return d; }
static inline uint64_t rvfd_db(double d) { uint64_t b; if (d != d) return 0x7ff8000000000000ull; memcpy(&b, &d, 8); return b; }
static inline float rvfd_s(uint64_t b) {
	if ((b >> 32) != 0xffffffffu) b = 0xffffffff7fc00000ull;
	uint32_t w = (uint32_t)b; float f; memcpy(&f, &w, 4); return f;
}
static inline uint64_t rvfd_sb(float f) {
	uint32_t w; if (f != f) w = 0x7fc00000u; else memcpy(&w, &f, 4);
	return 0xffffffff00000000ull | w;
}
static inline uint32_t rvfd_sbits(uint64_t b) { return ((b >> 32) != 0xffffffffu) ? 0x7fc00000u : (uint32_t)b; }

static double rvfd_round(double x, int rm) {
	switch (rm) {
	case 1: return trunc(x);
	case 2: return floor(x);
	case 3: return ceil(x);
	case 4: return round(x);       // to nearest, ties away
	default: {                     // to nearest, ties to even
		double r = floor(x), d = x - r;
		if (d > 0.5 || (d == 0.5 && fmod(r, 2.0) != 0.0)) r += 1.0;
		return r;
	}
	}
}

static uint32_t rvfd_toint(double x, int rm, int uns) {
	if (x != x) return uns ? 0xffffffffu : 0x7fffffffu;
	double r = rvfd_round(x, rm);
	if (uns) { if (r <= 0) return 0; if (r >= 4294967295.0) return 0xffffffffu; return (uint32_t)r; }
	if (r >= 2147483647.0) return 0x7fffffffu;
	if (r <= -2147483648.0) return 0x80000000u;
	return (uint32_t)(int32_t)r;
}

static uint32_t rvfd_class(int dbl, uint64_t b) {
	int sign, exp_all1, exp_zero, mant_zero, quiet;
	if (dbl) {
		sign = (int)(b >> 63); uint32_t e = (uint32_t)(b >> 52) & 0x7ff; uint64_t m = b & 0xfffffffffffffull;
		exp_all1 = e == 0x7ff; exp_zero = e == 0; mant_zero = m == 0; quiet = (int)((m >> 51) & 1);
	} else {
		uint32_t w = rvfd_sbits(b);
		sign = (int)(w >> 31); uint32_t e = (w >> 23) & 0xff, m = w & 0x7fffff;
		exp_all1 = e == 0xff; exp_zero = e == 0; mant_zero = m == 0; quiet = (int)((m >> 22) & 1);
	}
	if (exp_all1) return mant_zero ? (sign ? 1u << 0 : 1u << 7) : (quiet ? 1u << 9 : 1u << 8);
	if (exp_zero) return mant_zero ? (sign ? 1u << 3 : 1u << 4) : (sign ? 1u << 2 : 1u << 5);
	return sign ? 1u << 1 : 1u << 6;
}

// Returns 0 or a mini-rv32ima trap code (3 illegal, 6 load fault, 8 store
// fault; *rval then holds the address). *wrote_int says whether *rval goes to
// integer register rd. *dirty is set when an f register was written.
static uint32_t rvfd_exec(struct RVFD *F, uint32_t ir, const uint32_t *x, uint8_t *ram,
                          uint32_t ramBase, uint32_t ramSize, uint32_t *rval, int *wrote_int, int *dirty)
{
	uint32_t op = ir & 0x7f, rd = (ir >> 7) & 31, f3 = (ir >> 12) & 7;
	uint32_t r1 = (ir >> 15) & 31, r2 = (ir >> 20) & 31, f7 = ir >> 25;
	*wrote_int = 0;
	if (op == 0x07 || op == 0x27) {
		int32_t imm = op == 0x07 ? ((int32_t)ir >> 20) : (((int32_t)ir >> 25) << 5) | (int32_t)rd;
		uint32_t a = x[r1] + (uint32_t)imm - ramBase;
		uint32_t n = f3 == 2 ? 4 : f3 == 3 ? 8 : 0;
		if (!n) return 3;
		if (a > ramSize - n) { *rval = a + ramBase; return op == 0x07 ? 6 : 8; }
		if (op == 0x07) {
			if (n == 4) { uint32_t w; memcpy(&w, ram + a, 4); F->f[rd] = 0xffffffff00000000ull | w; }
			else memcpy(&F->f[rd], ram + a, 8);
			*dirty = 1;
		} else {
			if (n == 4) { uint32_t w = (uint32_t)F->f[r2]; memcpy(ram + a, &w, 4); }
			else memcpy(ram + a, &F->f[r2], 8);
		}
		return 0;
	}
	if (op == 0x43 || op == 0x47 || op == 0x4b || op == 0x4f) {
		uint32_t fmt = f7 & 3, r3 = ir >> 27;
		if (fmt > 1) return 3;
		double a, b, c;
		if (fmt) { a = rvfd_d(F->f[r1]); b = rvfd_d(F->f[r2]); c = rvfd_d(F->f[r3]); }
		else { a = rvfd_s(F->f[r1]); b = rvfd_s(F->f[r2]); c = rvfd_s(F->f[r3]); }
		volatile double p = a * b;     // rounded once here, again below: not fused
		double r = op == 0x43 ? p + c : op == 0x47 ? p - c : op == 0x4b ? -p + c : -p - c;
		F->f[rd] = fmt ? rvfd_db(r) : rvfd_sb((float)r);
		*dirty = 1;
		return 0;
	}
	if (op != 0x53) return 3;
	int dbl = f7 & 1;
	if ((f7 & 2)) return 3;
	double a = dbl ? rvfd_d(F->f[r1]) : rvfd_s(F->f[r1]);
	double b = dbl ? rvfd_d(F->f[r2]) : rvfd_s(F->f[r2]);
	double r;
	int rm = f3 == 7 ? (int)(F->frm & 7) : (int)f3;
	switch (f7 >> 2) {
	case 0x00: r = a + b; break;
	case 0x01: r = a - b; break;
	case 0x02: r = a * b; break;
	case 0x03: r = a / b; break;
	case 0x0b: if (r2) return 3; r = sqrt(a); break;
	case 0x04: {   // sign injection, on the bits
		if (dbl) {
			uint64_t x1 = F->f[r1], s2 = F->f[r2] & 0x8000000000000000ull;
			if (f3 == 1) s2 ^= 0x8000000000000000ull; else if (f3 == 2) s2 ^= x1 & 0x8000000000000000ull; else if (f3) return 3;
			F->f[rd] = (x1 & 0x7fffffffffffffffull) | s2;
		} else {
			uint32_t x1 = rvfd_sbits(F->f[r1]), s2 = rvfd_sbits(F->f[r2]) & 0x80000000u;
			if (f3 == 1) s2 ^= 0x80000000u; else if (f3 == 2) s2 ^= x1 & 0x80000000u; else if (f3) return 3;
			F->f[rd] = 0xffffffff00000000ull | (x1 & 0x7fffffffu) | s2;
		}
		*dirty = 1; return 0;
	}
	case 0x05: {   // min, max
		if (f3 > 1) return 3;
		if (a != a && b != b) r = NAN;
		else if (a != a) r = b;
		else if (b != b) r = a;
		else if (a == b) r = (f3 == 0) == (signbit(a) != 0) ? a : b;  // -0 below +0
		else r = (f3 == 0) == (a < b) ? a : b;
		break;
	}
	case 0x08: {   // fcvt between formats
		if (dbl && r2 == 0) { F->f[rd] = rvfd_db(rvfd_s(F->f[r1])); *dirty = 1; return 0; }
		if (!dbl && r2 == 1) { F->f[rd] = rvfd_sb((float)rvfd_d(F->f[r1])); *dirty = 1; return 0; }
		return 3;
	}
	case 0x14: {   // compare
		if (f3 == 2) *rval = a == b; else if (f3 == 1) *rval = a < b; else if (f3 == 0) *rval = a <= b; else return 3;
		*wrote_int = 1; return 0;
	}
	case 0x18:     // fcvt.w[u].fmt
		if (r2 > 1) return 3;
		*rval = rvfd_toint(a, rm, (int)r2); *wrote_int = 1; return 0;
	case 0x1a: {   // fcvt.fmt.w[u]
		if (r2 > 1) return 3;
		double v = r2 ? (double)x[r1] : (double)(int32_t)x[r1];
		F->f[rd] = dbl ? rvfd_db(v) : rvfd_sb((float)v);
		*dirty = 1; return 0;
	}
	case 0x1c:     // fmv.x.w, fclass
		if (f3 == 0 && !dbl && r2 == 0) { *rval = (uint32_t)F->f[r1]; *wrote_int = 1; return 0; }
		if (f3 == 1 && r2 == 0) { *rval = rvfd_class(dbl, F->f[r1]); *wrote_int = 1; return 0; }
		return 3;
	case 0x1e:     // fmv.w.x
		if (f3 || dbl || r2) return 3;
		F->f[rd] = 0xffffffff00000000ull | x[r1]; *dirty = 1; return 0;
	default: return 3;
	}
	F->f[rd] = dbl ? rvfd_db(r) : rvfd_sb((float)r);
	*dirty = 1;
	return 0;
}
#endif
