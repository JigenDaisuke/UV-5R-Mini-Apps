// The receiver's own small tools
#ifndef DMRI_H
#define DMRI_H
#include "dmr.h"

void *memset(void *to, int v, __SIZE_TYPE__ n);

static inline int  bit(const uint8_t *b, unsigned i) { return b[i >> 3] >> (7u - (i & 7u)) & 1; }
static inline void put(uint8_t *b, unsigned i, int v) { if (v) b[i >> 3] |= (uint8_t)(0x80u >> (i & 7u)); else b[i >> 3] &= (uint8_t)~(0x80u >> (i & 7u)); }
static inline uint32_t field(const uint8_t *b, unsigned at, unsigned n)
{
	uint32_t v = 0;
	while (n--)
		v = v << 1 | (uint32_t)bit(b, at++);
	return v;
}
#endif
