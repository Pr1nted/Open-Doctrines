/* Linux on Scratch: the atomics RV32IMA cannot do inline, for a machine with
 * one hart and a C library with no threads.
 *
 * GCC calls __atomic_*_1/_2/_8 for byte, halfword and 64-bit atomics on RV32
 * (the A extension covers 32-bit words only) and expects libatomic to answer.
 * Buildroot builds no libatomic without threads. With a single thread and no
 * atomics in signal handlers, a plain load or store already is atomic, so
 * these are the operations themselves. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#pragma GCC diagnostic ignored "-Wbuiltin-declaration-mismatch"

#define OD_ATOMIC_N(N, T)                                                             \
    T __atomic_load_##N(const volatile void* p, int m) { (void)m; return *(const volatile T*)p; } \
    void __atomic_store_##N(volatile void* p, T v, int m) { (void)m; *(volatile T*)p = v; } \
    T __atomic_exchange_##N(volatile void* p, T v, int m) {                           \
        (void)m; T o = *(volatile T*)p; *(volatile T*)p = v; return o; }               \
    bool __atomic_compare_exchange_##N(volatile void* p, void* e, T d, bool w, int s, int f) { \
        (void)w; (void)s; (void)f;                                                     \
        T cur = *(volatile T*)p;                                                       \
        if (cur == *(T*)e) { *(volatile T*)p = d; return true; }                       \
        *(T*)e = cur; return false; }                                                  \
    T __atomic_fetch_add_##N(volatile void* p, T v, int m) { (void)m; T o = *(volatile T*)p; *(volatile T*)p = o + v; return o; } \
    T __atomic_fetch_sub_##N(volatile void* p, T v, int m) { (void)m; T o = *(volatile T*)p; *(volatile T*)p = o - v; return o; } \
    T __atomic_fetch_and_##N(volatile void* p, T v, int m) { (void)m; T o = *(volatile T*)p; *(volatile T*)p = o & v; return o; } \
    T __atomic_fetch_or_##N(volatile void* p, T v, int m)  { (void)m; T o = *(volatile T*)p; *(volatile T*)p = o | v; return o; } \
    T __atomic_fetch_xor_##N(volatile void* p, T v, int m) { (void)m; T o = *(volatile T*)p; *(volatile T*)p = o ^ v; return o; } \
    T __atomic_add_fetch_##N(volatile void* p, T v, int m) { (void)m; return *(volatile T*)p += v; } \
    T __atomic_sub_fetch_##N(volatile void* p, T v, int m) { (void)m; return *(volatile T*)p -= v; }

OD_ATOMIC_N(1, uint8_t)
OD_ATOMIC_N(2, uint16_t)
OD_ATOMIC_N(8, uint64_t)

/* Any size, for std::atomic of a struct. */
void __atomic_load(unsigned n, const volatile void* p, void* r, int m) { (void)m; memcpy(r, (const void*)p, n); }
void __atomic_store(unsigned n, volatile void* p, void* v, int m) { (void)m; memcpy((void*)p, v, n); }
void __atomic_exchange(unsigned n, volatile void* p, void* v, void* r, int m) {
    (void)m; memcpy(r, (const void*)p, n); memcpy((void*)p, v, n); }
bool __atomic_compare_exchange(unsigned n, volatile void* p, void* e, void* d, int s, int f) {
    (void)s; (void)f;
    if (memcmp((const void*)p, e, n) == 0) { memcpy((void*)p, d, n); return true; }
    memcpy(e, (const void*)p, n); return false; }
bool __atomic_is_lock_free(unsigned n, const volatile void* p) { (void)n; (void)p; return true; }
