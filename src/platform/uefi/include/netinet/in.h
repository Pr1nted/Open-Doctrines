/* UEFI: the byte-order helpers a libc's netinet/in.h has, for the DOS
 * stand-in of the same name to add the address types to. x86-64 only. */
#pragma once
#include <stdint.h>
static inline uint16_t htons(uint16_t x) { return __builtin_bswap16(x); }
static inline uint16_t ntohs(uint16_t x) { return __builtin_bswap16(x); }
static inline uint32_t htonl(uint32_t x) { return __builtin_bswap32(x); }
static inline uint32_t ntohl(uint32_t x) { return __builtin_bswap32(x); }
