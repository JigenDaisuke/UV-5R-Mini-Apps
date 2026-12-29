/* An SBC decoder for A2DP: 8 subbands, 4 to 16 blocks, all channel modes, both bit allocations. The two channels come out as one: what plays it
 * is one speaker, and mixing before the filter halves the work. */
#ifndef SBCDEC_H
#define SBCDEC_H
#include <stdint.h>
#include <stdbool.h>

typedef struct {
	float   v[320];                      /* the last 10 matrix results of 16, twice over */
	uint8_t pos;                         /* where the newest begins, in 16 */
} SbcDec_t;

/* the length of the frame that begins at d, with n bytes to look at; 0: not a frame (or one with 4 subbands) */
unsigned SBCD_Size(const uint8_t *d, unsigned n);
unsigned SBCD_Rate(const uint8_t *d);    /* samples a second */
/* one frame of n bytes to mono samples (at most 128); returns how many, 0: it is damaged */
unsigned SBCD_Decode(SbcDec_t *s, const uint8_t *d, unsigned n, int16_t *out);

#endif
