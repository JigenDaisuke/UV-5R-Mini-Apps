// The ciphers of digital voice as a key stream, see cipher.c. The same file in every app with -E in its name; ciphers.h says which an app has
#ifndef CIPHER_H
#define CIPHER_H
#include <stdbool.h>
#include <stdint.h>
#include "ciphers.h"                                         // C_DES, C_3DES, C_RC4, C_AES, C_SCR15: 1 in, 0 out; C_DMR, C_M17: their own ones too
                                                             // K_ALGS: the app's, a list; K_KID_MAX: the highest key ID, 0: it has none

// a call's algorithm, by P25's numbers (ALGID) where it has one, else by ours
enum { CIPH_SCR15 = 0x01, CIPH_BASIC = 0x02, CIPH_H40 = 0x03, CIPH_H128 = 0x04, CIPH_H256 = 0x05, CIPH_SCR8 = 0x11, CIPH_SCR16 = 0x12, CIPH_SCR24 = 0x13,
       CIPH_CLEAR = 0x80, CIPH_DES = 0x81, CIPH_3DES2 = 0x82, CIPH_3DES3 = 0x83, CIPH_AES256 = 0x84, CIPH_AES192 = 0x88, CIPH_AES128 = 0x89, CIPH_ADP = 0xAA };

#define CIPH_BYTES 213u                                     // of a P25 superframe
#define CIPH_ROOM  384u
// where a P25 voice frame's 11 bytes are: k 0 to 8, of the first voice unit or the second. 11 come before (link control), two before each ninth
#define CIPH_AT(second, k) (((second) ? 101u : 0u) + 11u + 11u * (k) + ((k) == 8u ? 2u : 0u))

unsigned    CIPH_Len(uint8_t alg);                           // its key's bytes, 0: not one we have
unsigned    CIPH_Max(uint8_t alg);                           // its key is a number from 1 to this; 0: it is not
const char *CIPH_Name(uint8_t alg);                          // 0: not known
void        CIPH_Step(uint8_t mi[9], bool back);             // the next superframe's indicator, or the one before (P25)
void        CIPH_Step4(uint8_t alg, uint8_t mi[4]);          // the next superframe's (DMR)
bool        CIPH_Stream(uint8_t alg, const uint8_t *key, const uint8_t mi[9], uint8_t out[CIPH_BYTES], void *room);   // room: CIPH_ROOM bytes
bool        CIPH_Frame(uint8_t alg, const uint8_t *key, const uint8_t *meta, unsigned fn, uint8_t out[16], void *room, uint32_t st[3]);
                                                             // M17: a stream frame's. room: 256 bytes; st: the scrambler's place, zeros to begin with
#endif
