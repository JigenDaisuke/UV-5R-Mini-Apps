// The received sound without the receive-audio wire: the radio chip's audio and the right output of the processor's DAC meet before the
// volume knob. With that output let go of, the converter reads the sound there, from inside (its channel 15).
// Found by cvhviz in Bandit (docs/RE-NOTES.md "The received sound on the DAC's output", tests/soundpin_app.c), on one NRF radio.
// No pin is driven or pulled. While it is let go of, the DAC's own sounds (key beeps) are not heard. Included by sstv.c only.
#ifndef SSTV_DAC_H
#define SSTV_DAC_H

#include "bsp/ac695n.h"
#include "driver/wire.h"
#include "platform/jl_sdk/bt_le.h"
#include "platform/jl_sdk/fmrx.h"

#ifndef DAC_HOST                         // tests/app_host.c has words of its own
#define DAC_ADC   REG32(0x001E3100u)     // the converter, as driver/wire.c
#define DAC_MUX   REG32(0x001E19ECu)     // bits 24-30: the DAC outputs' switches to channel 15, 0x73 all off
#define DAC_CON1  REG32(0x001E19C4u)     // the DAC's analog side
#define DAC_PLL   REG32(0x001E0044u)     // bit 18, and the next two's bits 6 and 19, P33 4 bit 0: the channel's other sources
#define DAC_WLA4  REG32(0x001E1910u)
#define DAC_WLA25 REG32(0x001E1964u)
#define DAC_P33()    P33_Read(4)
#define DAC_P33_SET(v) P33_Write(4, (v))
#endif
#define DAC_RIGHT (1u << 25 | 1u << 21)  // the right output's two enables
#define DAC_WORD  0x0F4Au                // channel 15, 4 us a conversion

// Two ways to let go of it, bits turned off in DAA_CON1. Where it rests and how far the noise swings it, of 1023:
//   both enables     NRF 402, 107 to 698    NRFB 987, the upper half cut off
//   bit 21 alone     NRF 132 to 671         NRFB 414, 276 to 550 (2026-12-28: a whole Robot 36 picture)
static const uint32_t DAC_WAY[] = { DAC_RIGHT, 1u << 21 };
#define DAC_WAYS (sizeof DAC_WAY / sizeof DAC_WAY[0])
#define DAC_BEST 1u
static uint8_t  s_dac_way;               // set before dac_start
static uint32_t s_dac_con1;              // DAA_CON1 as it was
static int16_t *s_dac_ring;
static uint32_t s_dac_n, s_dac_w;
static int16_t  s_dac_last;
static volatile uint32_t s_dac_turns;    // times the battery reading had turned the converter back to PC6
static uint32_t s_dac_was[4];            // the mux and the other sources as they were
static uint8_t  s_dac_p33;
static bool     s_dac_on;

static void dac_point(void)
{
	DAC_ADC = DAC_WORD;
	DAC_ADC |= 0x10u;
	DAC_ADC |= 0x40u;
}

// In the wire's interrupt. The system reads the battery with the same converter and gives it back to PC6: then this block is PC6's,
// in part at least. The last good sample stands in for it, 1.3 ms
static void dac_tap(const int16_t *x, uint32_t n)
{
	bool good = (DAC_ADC >> 8 & 15u) == 15u;

	if (!good) {
		dac_point();
		s_dac_turns++;
	}
	for (uint32_t i = 0; i < n; i++) {
		s_dac_ring[s_dac_w] = good ? x[i] : s_dac_last;
		s_dac_w = s_dac_w + 1u == s_dac_n ? 0 : s_dac_w + 1u;
	}
	if (good && n)
		s_dac_last = x[n - 1u];
}

// Before the app's Bluetooth starts: opening the DAC under Bluetooth can restart the radio (fmrx.c, FMRX_BeepOff). Normally it is open
static bool dac_ready(void)
{
	if (!(DAC_CON1 & DAC_RIGHT) && gBtLe.step)
		return false;
	return FMRX_BeepPrepare();           // false: the FM radio has it
}

static void dac_let_go(void)
{
	s_dac_con1 = DAC_CON1;
	DAC_CON1 &= ~DAC_WAY[s_dac_way];
}

static void dac_next(void)
{
	DAC_CON1 = s_dac_con1;
	s_dac_way = (uint8_t)((s_dac_way + 1u) % DAC_WAYS);
	dac_let_go();
}

static bool dac_start(int16_t *ring, uint32_t n)
{
	if (s_dac_on || !(DAC_CON1 & DAC_RIGHT))
		return false;
	s_dac_ring = ring;
	s_dac_n = n;
	s_dac_w = 0;
	s_dac_last = (int16_t)((402 - 512) * 16);   // where it rested on that radio
	s_dac_turns = 0;
	if (!WIRE_Start(dac_tap))
		return false;
	s_dac_on = true;
	s_dac_was[0] = DAC_MUX;
	s_dac_was[1] = DAC_PLL;
	s_dac_was[2] = DAC_WLA4;
	s_dac_was[3] = DAC_WLA25;
	s_dac_p33 = DAC_P33();
	if (s_dac_p33 & 1u) DAC_P33_SET((uint8_t)(s_dac_p33 & ~1u));   // Bluetooth's too: written only if there is something to turn off
	if (s_dac_was[1] & 1u << 18) DAC_PLL &= ~(1u << 18);
	if (s_dac_was[2] & 1u << 6) DAC_WLA4 &= ~(1u << 6);
	if (s_dac_was[3] & 1u << 19) DAC_WLA25 &= ~(1u << 19);
	DAC_MUX = (DAC_MUX & ~(0x7Fu << 24)) | 0x71u << 24;
	dac_let_go();
	return true;                         // the first block finds the converter on PC6 and turns it
}

// The system's own internal input (RX AUDIO, driver/wire.c) is the same place, but it always turns both enables off: the first way, which
// cut the upper half off on an NRFB radio. After it has started, the enable that s_dac_way leaves alone is turned on again. The system
// puts both back when it stops. con1: DAA_CON1 from before it started
static void dac_lent(uint32_t con1)
{
	s_dac_con1 = con1;
	s_dac_on = true;
	DAC_CON1 |= con1 & DAC_RIGHT & ~DAC_WAY[s_dac_way];
}

static void dac_lent_back(void) { s_dac_on = false; }

static void dac_tick(void)               // opened again behind our back
{
	if (s_dac_on && (DAC_CON1 & DAC_WAY[s_dac_way]))
		DAC_CON1 &= ~DAC_WAY[s_dac_way];
}

static void dac_stop(void)
{
	if (!s_dac_on)
		return;
	s_dac_on = false;
	WIRE_Stop();
	DAC_CON1 = s_dac_con1;
	DAC_MUX = (DAC_MUX & ~(0x7Fu << 24)) | (s_dac_was[0] & 0x7Fu << 24);
	if (s_dac_was[1] & 1u << 18) DAC_PLL |= 1u << 18;
	if (s_dac_was[2] & 1u << 6) DAC_WLA4 |= 1u << 6;
	if (s_dac_was[3] & 1u << 19) DAC_WLA25 |= 1u << 19;
	if (s_dac_p33 & 1u) DAC_P33_SET(s_dac_p33);
}

#endif
