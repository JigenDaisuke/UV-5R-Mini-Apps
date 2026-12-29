// P25 Phase 1, all four levels, from the demodulated samples of an FM receiver. See c4fm.c
#ifndef C4FM_H
#define C4FM_H
#include <stdbool.h>
#include <stdint.h>

// the kinds of frame (DUID)
enum { P25_HDU = 0, P25_TDU = 3, P25_LDU1 = 5, P25_TSDU = 7, P25_LDU2 = 10, P25_PDU = 12, P25_TDULC = 15 };

typedef struct {
	uint32_t syncs, nids, nid_bad, tsbk_ok, tsbk_bad, ldus, lost;   // lost: samples the main loop was too slow for
	uint16_t nac;
	uint8_t  duid;
	float    dev, off, eye;          // last frame: a level's size and the middle, in samples' units; eye: mean error in levels
} C4fm_t;
extern C4fm_t gC4fm;

#define C4FM_ROOM 7200u
void C4FM_Reset(void *room);                              // C4FM_ROOM bytes, aligned; 0: off
void C4FM_Feed24(const int16_t *x, uint32_t n);           // in the interrupt: samples at 24 000 a second (the receive wire)
void C4FM_Poll(void);                                     // in the main loop

// the app's
void C4FM_Tsbk(const uint8_t m[10]);                      // a checked message of the control channel
void C4FM_Voice(const uint8_t bits[18]);                  // a voice frame: 144 bits, the first one highest, wrong ones put right
void C4FM_Lc(const uint8_t lc[9]);                        // link control (LDU1): format, maker, options, 1, talkgroup 2, source 3
void C4FM_Head(const uint8_t h[15]);                      // a call's header, checked: the indicator 9, maker, algorithm (0x80: clear), key 2, talkgroup 2
// a voice unit, before its nine C4FM_Voice: second: LDU2; gap: samples since the last one's or the header's end; es, right if ok, of the second:
// the next pair's indicator 9, algorithm, key 2
void C4FM_Unit(bool second, uint32_t gap, const uint8_t es[12], bool ok);
#endif
