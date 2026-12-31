// M-extension cases for odnet.js's mulDiv: "ir a b result", the result
// computed as mini-rv32ima computes it.
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

static uint32_t s = 88172645u;
static uint32_t rnd(void) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
static const uint32_t pool[] = {0, 1, 2, 0xffffffffu, 0xfffffffeu, 0x80000000u, 0x7fffffffu,
                                0x80000001u, 0x10000u, 0xffffu, 0x12345678u, 0xdeadbeefu};
static uint32_t opnd(void) {
    uint32_t r = rnd();
    if ((r & 3) == 0) return pool[(r >> 2) % 12];
    if ((r & 3) == 1) return (rnd() & 0xff) * ((r & 4) ? 0xffffffffu : 1u);
    return rnd();
}
static uint32_t exec(int f3, uint32_t rs1, uint32_t rs2) {
    switch (f3) {
    case 0: return rs1 * rs2;
    case 1: return (uint32_t)(((int64_t)(int32_t)rs1 * (int64_t)(int32_t)rs2) >> 32);
    case 2: return (uint32_t)(((int64_t)(int32_t)rs1 * (uint64_t)rs2) >> 32);
    case 3: return (uint32_t)(((uint64_t)rs1 * (uint64_t)rs2) >> 32);
    case 4: if (rs2 == 0) return 0xffffffffu;
            if ((int32_t)rs1 == INT32_MIN && (int32_t)rs2 == -1) return rs1;
            return (uint32_t)((int32_t)rs1 / (int32_t)rs2);
    case 5: return rs2 ? rs1 / rs2 : 0xffffffffu;
    case 6: if (rs2 == 0) return rs1;
            if ((int32_t)rs1 == INT32_MIN && (int32_t)rs2 == -1) return 0;
            return (uint32_t)((int32_t)rs1 % (int32_t)rs2);
    default: return rs2 ? rs1 % rs2 : rs1;
    }
}
int main(int argc, char** argv) {
    int n = argc > 1 ? atoi(argv[1]) : 100000;
    for (int i = 0; i < n; i++) {
        int f3 = i & 7;
        uint32_t ir = 0x02000033u | (uint32_t)f3 << 12 | (rnd() & 0xf8f80u), a = opnd(), b = opnd();
        printf("%08x %08x %08x %08x\n", ir, a, b, exec(f3, a, b));
    }
    return 0;
}
