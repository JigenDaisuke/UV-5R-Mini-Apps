/* ACARS (VHF ARINC 618) decoder core: 2400 bit/s MSK on AM audio, 24 kHz int16 samples.
 * Receive only. No radio dependencies: the app and the host tests both use this. */
#ifndef ACARS_CORE_H
#define ACARS_CORE_H

#include <stdint.h>
#include <stdbool.h>

#define ACARS_KEEP        8u
#define ACARS_TEXT_MAX    220u
#define ACARS_RING_SIZE   2048u     /* 85 ms at 24 kHz, power of two */
#define ACARS_FRAME_MAX   240u

typedef struct {
	char     reg[8];                /* aircraft registration, padding removed */
	char     label[3];              /* two characters */
	char     msn[5];                /* downlink message sequence number, 4 chars */
	char     flight[7];             /* downlink flight id, 6 chars */
	char     text[ACARS_TEXT_MAX + 1];   /* message body, MSN/flight removed for downlinks */
	uint8_t  text_len;
	uint8_t  mode;
	char     bid;                   /* block id: digit = downlink, letter = uplink */
	char     ack;                   /* '!' for NAK, else the character */
	uint8_t  dir;                   /* 0 downlink, 1 uplink, 2 other */
	uint8_t  more;                  /* ETB: more blocks follow */
	uint16_t raw_len;               /* bytes in the block body, mode through suffix */
	uint32_t seq;                   /* 1, 2, 3... valid blocks decoded */
} AcarsMsg;

typedef struct AcarsDecoder {
	/* quadrature downconverter at 1800 Hz + 17-tap low-pass */
	float    fi[17], fq[17];
	uint8_t  fi_idx;
	float    osc_i, osc_si;
	uint32_t osc_n;
	float    pI, pQ;
	uint8_t  have;
	/* bit clock and FM discriminator */
	float    phase, acc, env;
	int8_t   state, pending;
	uint8_t  active, prev_bit;
	/* framer */
	uint64_t hist;
	uint8_t  hist_n;
	uint8_t  collect, inv, bitn, curbyte;
	uint8_t  frame[ACARS_FRAME_MAX];
	uint16_t frame_len, body_len;
	uint8_t  after;                 /* 0 body, 1 BCS low, 2 BCS high, 3 DEL */
	uint8_t  suffix_more;
	/* decoded message ring */
	AcarsMsg msg[ACARS_KEEP];
	uint8_t  head;                  /* newest message index */
	uint8_t  nmsg;
	uint32_t good, bad;             /* valid blocks / blocks with a bad CRC or structure */
	/* sample ring, filled by the radio's receive-audio interrupt (ring_push) */
	int16_t  ring[ACARS_RING_SIZE];
	volatile uint16_t ring_head, ring_tail;
	/* callback, in main-loop context from decode_samples */
	void   (*on_msg)(void *user, const AcarsMsg *m);
	void    *user;
} AcarsDecoder;

/* Initializes everything; messages start empty. */
void acars_decoder_init(AcarsDecoder *d, void (*on_msg)(void *user, const AcarsMsg *m), void *user);
/* ISR side: append samples (called with the 32-sample blocks of the wire tap). */
void acars_decoder_ring_push(AcarsDecoder *d, const int16_t *x, uint32_t n);
/* Main-loop side: decode what is in the sample ring. Returns samples consumed. */
uint32_t acars_decoder_ring_process(AcarsDecoder *d, uint32_t max_samples);
/* Direct decoder feed (host tests and ring_process). */
void acars_decoder_feed(AcarsDecoder *d, const int16_t *x, uint32_t n);
/* Forget demodulator/framer state (e.g. on retune) but keep decoded messages. */
void acars_decoder_flush(AcarsDecoder *d);
/* Newest message with back=0, older with back=1...; NULL past nmsg. */
const AcarsMsg *acars_msg(const AcarsDecoder *d, unsigned back);
/* CRC-16/KERMIT: reflected 0x8408, init 0, no final XOR. "123456789" -> 0x2189. */
uint16_t acars_crc_kermit(uint16_t crc, const uint8_t *p, uint32_t n);

#endif
