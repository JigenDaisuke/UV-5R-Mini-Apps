// Sends P25 voice that the app's web page makes (from P25 TALK). The page encodes the microphone and posts finished
// symbols as lines, "d <base64>", at the speed they are spoken. SPDX-License-Identifier: GPL-3.0-or-later
#include <stddef.h>
#include "app/userapp.h"
#include "app/monitor.h"
#include "bt/bt.h"
#include "driver/bk4819.h"
#include "driver/irq.h"
#include "driver/system.h"
#include "radio/radio.h"
#include "store/calib.h"
#include "talk.h"

#define RING 1728u                       // 0.7 s of symbols (apps have 1536 bytes of RAM together)
#define CAB 1024u                        // the cable, while on the air
#define START 432u                       // two voice units (360 ms) before keying
#define GIVEUP_MS 700u                   // this long with nothing: the talker stopped
#define MAX_MS 60000u                    // never keyed longer
#define GAINS { 38, 61, 73, 86 }         // tone gain of -3 -1 +1 +3, from the curve measured on air
#define TALK_MID_10HZ 405u               // the middle of the four levels above the carrier

static const uint8_t SYNC[6] = { 0xFF, 0xF3, 0xF0, 0x00, 0x33, 0x00 };

typedef struct {
	volatile uint32_t in, out;       // bytes put and taken, never wrapped back
	uint16_t old[3];
	uint8_t power, n;
	char line[160];
	uint8_t cab[CAB];
	uint8_t ring[RING];
} Talk_t;
static Talk_t *s_t;                      // lent by p25.c while talking: the decoder leaves no heap to spare
#define S (*s_t)

static void put(const uint8_t *d, uint16_t len)
{
	for (uint16_t i = 0; i < len && S.in - S.out < RING; i++) {
		S.ring[S.in % RING] = d[i];
		S.in++;
	}
}

// "d <base64>" from the page
bool TALK_Line(const char *s)
{
	uint32_t acc = 0, bits = 0;

	if (!s_t || s[0] != 'd' || s[1] != ' ')
		return false;
	for (s += 2; *s && *s != '='; s++) {
		const char c = *s;
		uint32_t v = c >= 'A' && c <= 'Z' ? (uint32_t)(c - 'A') : c >= 'a' && c <= 'z' ? (uint32_t)(c - 'a') + 26u
		           : c >= '0' && c <= '9' ? (uint32_t)(c - '0') + 52u : c == '+' ? 62u : 63u;
		acc = acc << 6 | v;
		bits += 6;
		if (bits >= 8) {
			uint8_t b;
			bits -= 8;
			b = (uint8_t)(acc >> bits);
			put(&b, 1);
		}
	}
	return true;
}

// Runs the Bluetooth stack: the site's lines come in through the monitor, into from_page.
static void pump(void)
{
	BT_LeReport_t r;
	(void)BT_LePoll(&r);
}

// The cable while on the air. The system reads it from its main loop, which waits while this app transmits, so the app
// points the UART's receive DMA at its own buffer (driver/uart.c has the steps). The system takes it back by itself at
// its next look at the cable, or when the app writes a line.
#define UART_REG(o) (*(volatile uint32_t *)(0x1E2100u + (o)))
static void cab_arm(void)
{
	UART_REG(0) |= 0x1000u;                      // empty the receiver
	UART_REG(28) = (uint32_t)(uintptr_t)S.cab;
	UART_REG(32) = (uint32_t)(uintptr_t)S.cab + CAB;
	UART_REG(36) = CAB;
	UART_REG(16) = 48000000u / 115200u * 20u;    // about two characters of silence ends a burst
}
static void cab_poll(void)
{
	uint32_t n;

	if (!(UART_REG(0) & 0x4800u))                // nothing: neither a pause after bytes nor a full buffer
		return;
	UART_REG(0) |= 0x0080u;                      // latch the count
	UART_REG(0) |= 0x0400u;
	__asm__ volatile("nop");
	n = UART_REG(40);
	if (n > CAB)
		n = CAB;
	for (uint32_t i = 0; i < n; i++) {             // the same lines the monitor would have taken
		const char c = (char)S.cab[i];
		if (c == '\r' || c == '\n') {
			S.line[S.n] = 0;
			if (S.line[0] == '!' && S.line[1] == 'a' && S.line[2] == 'p' && S.line[3] == 'p' && S.line[4] == ' ')
				(void)TALK_Line(S.line + 5);
			S.n = 0;
		} else if (S.n < sizeof S.line - 1u)
			S.line[S.n++] = c;
	}
	cab_arm();
}

static bool synced(void)
{
	while (S.in - S.out >= sizeof SYNC) {
		unsigned i = 0;
		while (i < sizeof SYNC && S.ring[(S.out + i) % RING] == SYNC[i])
			i++;
		if (i == sizeof SYNC)
			return true;
		S.out++;                 // not the start of a frame: never keyed by stray bytes
	}
	return false;
}

const char *TALK_Send(void)
{
	static const uint8_t g[4] = GAINS;
	static const uint8_t REG[3] = { 0x2B, 0x9B, 0x40 };
	static const uint16_t VAL[3] = { 0xC007, 0x21EB, 0x36D2 };   // transmit filters off, more deviation
	const uint32_t per = SYSTEM_TicksPerSec(), ms = per / 1000u;
	uint32_t t0, t, n = 0, k = 0, dry = 0, frac = 0;
	const char *why;
	const bool cable = !BT_IsConnected();

	APP_OwnSide();                               // dual watch moves the radio between the sides
	why = RADIO_TxRefusal();
	S.power = gVfo.power;
	RADIO_Apply();
	if (why || !RADIO_StartTx()) {
		gVfo.power = S.power;
		RADIO_Apply();
		S.out = S.in;
		return why ? why : "REFUSED";
	}
	for (unsigned i = 0; i < 3u; i++) {
		S.old[i] = BK4819_ReadRegister(REG[i]);
		BK4819_WriteRegister(REG[i], VAL[i]);
	}
	// The tone frozen: from here its gain is the frequency. The chip does not reset the tone's phase, so its transmit
	// side is switched off and on first: then the tone starts the same way every time, and 1.25 ms later it is at its
	// peak (measured). A level only ever adds to the carrier, so the carrier goes down by the middle of the levels.
	{
		uint32_t f = (uint32_t)BK4819_ReadRegister(0x39) << 16 | BK4819_ReadRegister(0x38);    // as the radio tuned it
		f -= TALK_MID_10HZ;
		BK4819_WriteRegister(0x38, (uint16_t)f);
		BK4819_WriteRegister(0x39, (uint16_t)(f >> 16));
	}
	BK4819_WriteRegister(0x72, 0);
	BK4819_WriteRegister(0x70, 0);
	BK4819_WriteRegister(0x71, 0);
	BK4819_WriteRegister(0x30, 0);
	SYSTEM_DelayUs(1000);
	BK4819_WriteRegister(0x30, 0xC1FEu);
	SYSTEM_DelayUs(3000);
	{
	const uint32_t irq = IRQ_Save();             // a later freeze is a different level
	BK4819_WriteRegister(0x71, 10324u);
	BK4819_WriteRegister(0x70, (uint16_t)(0x8000u | (uint32_t)g[1] << 8));
	BK4819_WriteRegister(0x30, 0xC3FAu);
	SYSTEM_DelayUs(1250);
	BK4819_WriteRegister(0x71, 0);
	IRQ_Restore(irq);
	}
	if (cable) {
		MON_Event("msg", "on");              // the page holds the rest until it hears this
		S.n = 0;
		cab_arm();
	}
	for (t = SYSTEM_Ms(); SYSTEM_Ms() - t < 60u;) {
		pump();
		if (cable)
			cab_poll();
	}

	t0 = SYSTEM_Ms();
	t = SYSTEM_Raw();
	while (SYSTEM_Ms() - t0 < MAX_MS) {
		uint32_t due = t + per / 4800u;

		frac += per % 4800u;                 // the clock does not divide by 4800: the rest is carried
		if (frac >= 4800u) {
			frac -= 4800u;
			due++;
		}

		t = due;
		if (S.in != S.out) {
			uint32_t s = S.ring[S.out % RING] >> (2u * k) & 3u;
			BK4819_WriteRegister(0x70, (uint16_t)(0x8000u | (uint32_t)g[s] << 8));
			dry = 0;
			if (++k == 4u) {
				k = 0;
				S.out++;
			}
		} else {                             // nothing yet: hold the carrier and wait
			if (!dry)
				dry = SYSTEM_Ms() | 1u;
			if (SYSTEM_Ms() - dry > GIVEUP_MS)
				break;
		}
		if (cable)
			cab_poll();
		pump();
		if ((int32_t)(SYSTEM_Raw() - due) > (int32_t)(2u * ms))
			t = SYSTEM_Raw();            // far behind: don't send a burst to catch up
		while ((int32_t)(SYSTEM_Raw() - due) < 0)
			;
		if (!(++n & 127u))
			SYSTEM_WatchdogClear();
	}
	BK4819_WriteRegister(0x70, 0);
	BK4819_WriteRegister(0x71, 0);
	for (unsigned i = 3u; i--;)
		BK4819_WriteRegister(REG[i], S.old[i]);
	RADIO_EndTx();
	gVfo.power = S.power;
	RADIO_Apply();
	S.out = S.in;                                // a part of a frame left over is no use
	if (cable)
		MON_Event("msg", "done");            // writing also hands the cable back to the system
	return 0;
}


void TALK_Open(void *room)
{
	s_t = room;
	s_t->in = s_t->out = s_t->n = 0;
}

void TALK_Close(void) { s_t = 0; }

bool TALK_Ready(void)
{
	return s_t && S.in - S.out >= START && synced() && S.in - S.out >= START;
}
