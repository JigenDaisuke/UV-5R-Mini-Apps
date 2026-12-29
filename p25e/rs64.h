// Reed-Solomon over six-bit words, see rs64.c
#ifndef RS64_H
#define RS64_H
#include <stdint.h>
#define RS64_MOST 28u                                       // of check
int RS64_Fix(uint8_t *w, unsigned n, unsigned check);        // n words of which check (8, 16 or 28) are the check, the first highest: how many were put right, -1: too many
#endif
