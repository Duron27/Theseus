// byteorder.h: Theseus's data files (XIP, XPR/XBX, meshes, fonts) are the
// original Xbox's, little-endian. On a big-endian host (the Xbox 360) each
// field is swapped once, as it is read; elsewhere these are no-ops.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "platform.h"

// The Xbox 360 build alone swaps: every other build (desktop, PS4, the XBE)
// compiles these to nothing.
#if defined(THESEUS_HOST_X360)
#  define THESEUS_BIG_ENDIAN 1
#else
#  define THESEUS_BIG_ENDIAN 0
#endif

static inline uint16_t LE16(uint16_t v) { return THESEUS_BIG_ENDIAN ? __builtin_bswap16(v) : v; }
static inline uint32_t LE32(uint32_t v) { return THESEUS_BIG_ENDIAN ? __builtin_bswap32(v) : v; }

// In place, for any 2- or 4-byte field (signed, unsigned, float).
template <typename T> static inline void LEFix(T& v)
{
	static_assert(sizeof(T) == 2 || sizeof(T) == 4, "LEFix: 2 or 4 byte fields");
#if THESEUS_BIG_ENDIAN
	if (sizeof(T) == 2) { uint16_t u; __builtin_memcpy(&u, &v, 2); u = __builtin_bswap16(u); __builtin_memcpy(&v, &u, 2); }
	else                { uint32_t u; __builtin_memcpy(&u, &v, 4); u = __builtin_bswap32(u); __builtin_memcpy(&v, &u, 4); }
#else
	(void)v;
#endif
}

// A run of 16- or 32-bit words (index buffers; vertex buffers made of floats
// and D3DCOLORs). Trailing bytes short of a word are left alone.
static inline void LEFix16Array(void* p, size_t bytes)
{
#if THESEUS_BIG_ENDIAN
	uint8_t* b = (uint8_t*)p;
	for (size_t i = 0; i + 1 < bytes; i += 2) { uint8_t t = b[i]; b[i] = b[i + 1]; b[i + 1] = t; }
#else
	(void)p; (void)bytes;
#endif
}
static inline void LEFix32Array(void* p, size_t bytes)
{
#if THESEUS_BIG_ENDIAN
	uint8_t* b = (uint8_t*)p;
	for (size_t i = 0; i + 3 < bytes; i += 4) {
		uint8_t t0 = b[i], t1 = b[i + 1];
		b[i] = b[i + 3]; b[i + 1] = b[i + 2]; b[i + 2] = t1; b[i + 3] = t0;
	}
#else
	(void)p; (void)bytes;
#endif
}
