// DMR (ETSI TS 102 361: two time slots, 4-level FSK at 4800 symbols a second) from 24 000 demodulated samples a second.
// The voice is AMBE+2 (avoice.c). See dmrrx.c.
#ifndef DMR_H
#define DMR_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {                          // one of the two time slots as they come
	bool     on;                      // bursts are coming
	bool     voice;                   // a call's voice is coming
	bool     known;                   // src and dst are this (or the last) call's
	bool     group, emerg;
	bool     enc;                     // encrypted, and the key is not here (or how is not known yet): not to be heard
	uint8_t  alg;                     // the call's cipher (cipher.h), CIPH_CLEAR: none, 0: not known
	uint8_t  kid;                     // and its key's ID
	uint8_t  slot;                    // 1 or 2 (from the base station's CACH, or a direct-mode sync); 0 not known
	uint32_t src, dst;                // radio IDs, 24 bits; dst a talkgroup when group
	uint32_t calls;                   // up with every new call heard
} DmrSlot_t;

typedef struct {
	uint32_t syncs, vsync, dsync;     // frame syncs found: all, voice, data
	uint32_t st_ok, st_bad;           // slot types of data bursts
	uint32_t emb_ok, emb_bad;         // the middles of voice bursts B..F
	uint32_t lc_ok, lc_bad;           // link control: who calls whom (headers, terminators, and the one spread over a voice call)
	uint32_t csbk_ok, csbk_bad;       // control blocks
	uint32_t voice, lost;             // AMBE+2 frames; samples dropped
	uint8_t  cc;                      // colour code, 0..15; 0xFF not seen yet
	bool     inv, sure;               // the levels come upside down; a checksum has agreed with that
	float    dev, mid;                // the last burst's level size and middle, in samples' units
	DmrSlot_t t[2];
	uint8_t  errs;                    // how noisy the last voice was: percent of its protected bits wrong, plus 1; 0 none yet
} Dmr_t;
extern Dmr_t gDmr;

#define DMR_ROOM 10240u
void DMR_Reset(void *room);                       // DMR_ROOM bytes, aligned; 0: off
void DMR_Push(const int16_t *x, uint32_t n);      // samples at 24 000 a second
void DMR_Poll(void);

const uint8_t *DMR_Key(uint8_t alg, uint8_t kid);  // the app's: that key, 0: not here
void DMR_Voice(unsigned t, const uint8_t *bits);   // the app's: one AMBE+2 frame of gDmr.t[t], AVOICE_BITS bytes (avoice.h)
#endif
