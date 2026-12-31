// Random FP instructions through the C reference (tools/scratch/rvfd.h),
// written out with their results for check.js to replay through odnet.js.
//   cc -O2 -I tools/scratch -o fpu_gen tests/scratch_fpu/gen.c -lm
//   ./fpu_gen 200000 > cases.txt && node tests/scratch_fpu/check.js cases.txt
#include <stdio.h>
#include <stdlib.h>
#include "rvfd.h"

static uint64_t s = 0x9e3779b97f4a7c15ull;
static uint32_t rnd(void) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (uint32_t)(s >> 16); }

static const uint64_t D[] = {
	0, 0x8000000000000000ull, 0x3ff0000000000000ull, 0xbff0000000000000ull,
	0x7ff0000000000000ull, 0xfff0000000000000ull, 0x7ff8000000000000ull, 0x7ff4000000000000ull,
	0x0000000000000001ull, 0x800fffffffffffffull, 0x4004000000000000ull /*2.5*/, 0xc004000000000000ull,
	0x3ff8000000000000ull /*1.5*/, 0x41dfffffffc00000ull /*2^31-1*/, 0xc1e0000000000000ull /*-2^31*/,
	0x41efffffffe00000ull /*2^32-1*/, 0x41f0000000000000ull, 0x3fe0000000000000ull /*0.5*/,
	0xbfe0000000000000ull, 0x7fefffffffffffffull, 0x36a0000000000000ull /*tiny*/ };
static const uint32_t S[] = {
	0, 0x80000000u, 0x3f800000u, 0xbf800000u, 0x7f800000u, 0xff800000u, 0x7fc00000u, 0x7fa00000u,
	1, 0x807fffffu, 0x40200000u, 0xc0200000u, 0x3fc00000u, 0x4f000000u, 0xcf000000u, 0x4f800000u,
	0x3f000000u, 0xbf000000u, 0x7f7fffffu, 0x33800000u, 0x4b7fffffu };

static uint64_t fval(void) {
	switch (rnd() % 6) {
	case 0: return D[rnd() % (sizeof D / 8)];
	case 1: return 0xffffffff00000000ull | S[rnd() % (sizeof S / 4)];
	case 2: return ((uint64_t)rnd() << 32) | rnd();                       // any double
	case 3: return 0xffffffff00000000ull | rnd();                          // any single
	case 4: { double d = (double)(int32_t)rnd() / (1 + rnd() % 1000); return rvfd_db(d); }
	default: { float f = (float)(int32_t)rnd() / (float)(1 + rnd() % 1000); return rvfd_sb(f); }
	}
}

int main(int argc, char **argv) {
	int n = argc > 1 ? atoi(argv[1]) : 100000;
	const uint32_t base = 0x80000000u, size = 64;
	static const uint32_t f7s[] = { 0x00, 0x04, 0x08, 0x0c, 0x2c, 0x10, 0x14, 0x20, 0x60, 0x70, 0x50, 0x68, 0x78 };
	for (int c = 0; c < n; c++) {
		struct RVFD F; uint32_t x[32] = {0}; uint8_t ram[64];
		for (int i = 0; i < 8; i++) F.f[i] = fval();
		for (int i = 8; i < 32; i++) F.f[i] = 0;
		for (int i = 1; i < 8; i++) x[i] = rnd() % 3 ? rnd() : base + rnd() % 72;
		if (rnd() % 2) x[1 + rnd() % 7] = (uint32_t)(int32_t)(int)(rnd() % 7) - 3;
		for (int i = 0; i < 64; i++) ram[i] = (uint8_t)rnd();
		F.frm = rnd() % 5; F.fflags = 0;
		uint32_t rd = rnd() % 8, r1 = rnd() % 8, r2 = rnd() % 8, r3 = rnd() % 8, ir;
		uint32_t kind = rnd() % 10;
		if (kind < 6) {
			uint32_t f7 = f7s[rnd() % 13] | (rnd() % 4 == 0 ? 0 : (rnd() & 1));
			uint32_t f3 = rnd() % 8;
			if (rnd() % 3) { if ((f7 & ~1u) == 0x2c) r2 = 0; if ((f7 & ~1u) == 0x60 || (f7 & ~1u) == 0x68 || f7 == 0x20 || f7 == 0x21) r2 = rnd() % 2; }
			if (rnd() % 20 == 0) f7 = rnd() & 0x7f;
			ir = 0x53 | rd << 7 | f3 << 12 | r1 << 15 | r2 << 20 | f7 << 25;
		} else if (kind < 8) {
			uint32_t op = (uint32_t[]){0x43, 0x47, 0x4b, 0x4f}[rnd() % 4];
			ir = op | rd << 7 | (rnd() % 8) << 12 | r1 << 15 | r2 << 20 | (rnd() % 3 ? rnd() % 2 : rnd() % 4) << 25 | r3 << 27;
		} else {
			uint32_t f3 = rnd() % 5 ? 2 + rnd() % 2 : rnd() % 8;
			int32_t imm = (int32_t)(rnd() % 80) - 8;
			x[r1 ? r1 : (r1 = 1)] = base + rnd() % 64;
			if (kind == 8) ir = 0x07 | rd << 7 | f3 << 12 | r1 << 15 | ((uint32_t)imm & 0xfff) << 20;
			else ir = 0x27 | ((uint32_t)imm & 31) << 7 | f3 << 12 | r1 << 15 | r2 << 20 | (((uint32_t)imm >> 5) & 0x7f) << 25;
		}
		x[0] = 0;
		// in: ir frm x[1..7] f[0..7] ram
		printf("%08x %u", ir, F.frm);
		for (int i = 1; i < 8; i++) printf(" %08x", x[i]);
		for (int i = 0; i < 8; i++) printf(" %016llx", (unsigned long long)F.f[i]);
		printf(" ");
		for (int i = 0; i < 64; i++) printf("%02x", ram[i]);
		uint32_t rval = 0; int wi = 0, dirty = 0;
		uint32_t trap = rvfd_exec(&F, ir, x, ram, base, size, &rval, &wi, &dirty);
		// out: trap wroteInt rval dirty f[0..7] ram
		printf(" | %u %d %08x %d", trap, !trap && wi, (trap == 6 || trap == 8 || (!trap && wi)) ? rval : 0, trap ? 0 : dirty);
		for (int i = 0; i < 8; i++) printf(" %016llx", (unsigned long long)F.f[i]);
		printf(" ");
		for (int i = 0; i < 64; i++) printf("%02x", ram[i]);
		printf("\n");
	}
	return 0;
}
