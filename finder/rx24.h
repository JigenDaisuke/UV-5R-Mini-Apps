// The radio's own Bluetooth receiver as a 2.4 GHz receiver, as in 2.4G SCOPE (scope24/scope24.c, where it is explained; a change there
// belongs here too). Receive only: every register is put back after each recording, with the interrupts off meanwhile (0.6 ms).
#define R(a)      (*(volatile uint32_t *)(uintptr_t)(a))
#define A(n)      R(0x1E1900u + (n))       // the analog block, WLA_CON0 on
#define B(n)      R(0x1CFC00u + (n))       // the baseband
#define DUMP_CON  B(0xB4)                  // samples << 16 to start (busy while the high half is not 0)
#define DUMP_ADR  B(0xB8)

static uint32_t *s_buf;                     // the system's scratch memory
static uint8_t  s_bank[128];               // 2390 + i: the VCO's bank, 0xFF not looked for yet
static uint32_t s_lock, s_done;             // recordings so far

static const uint8_t SAVE_A[] = { 0x00, 0x04, 0x08, 0x0C, 0x10, 0x14, 0x18, 0x1C, 0x24, 0x28, 0x2C, 0x30, 0x34, 0x50, 0x54 };
static const uint8_t SAVE_B[] = { 0x00, 0x24, 0x7C, 0xA0, 0xB8 };

// bits 1-2 of 0x1E1978: 0 the bank holds this frequency, 1 it is too low, 2 too high
static unsigned pll_try(unsigned bank)
{
	A(0x2C) = (A(0x2C) & ~0x1FC00000u) | bank << 22;
	A(0x24) &= ~128u;
	SYSTEM_DelayUs(8);
	A(0x24) |= 128u;
	SYSTEM_DelayUs(110);
	return ((A(0x78) | A(0x78) | A(0x78)) >> 1) & 3u;
}

static unsigned find_bank(unsigned mhz)
{
	unsigned lo = 0, hi = 127, m = 64, r;

	A(0x2C) = 0x0DD527FDu;
	A(0x30) = 0xD100u | ((mhz - 2321u) & 255u);
	A(0x28) |= 32u;
	A(0x54) = (A(0x54) & ~0x380u) | 128u;
	while (lo < hi) {
		m = (lo + hi) / 2u;
		r = pll_try(m);
		if (!r)
			break;
		if (r == 1u) {                       // as JieLi's scan: 1 ends the range at its top, higher frequencies are lower banks
			if (!m)
				break;
			hi = m - 1u;
		} else
			lo = m + 1u;
		m = lo;
	}
	A(0x28) &= ~32u;
	return m;
}

// true: recorded. The controller's own listening has to be over first (bit 1 of BLE_BUSY): cut off in the middle it never ends, and
// closing Bluetooth waits for it until the watchdog restarts the radio. No use to wait here: the main loop ends it. Ask again
#define BLE_BUSY  R(0x1C8038u)
static bool capture(unsigned mhz, unsigned n)
{
	uint32_t sa[sizeof SAVE_A], sb[sizeof SAVE_B], w;
	unsigned i, bank;

	w = IRQ_Save();
	if (BLE_BUSY & 2u) {
		IRQ_Restore(w);
		return false;
	}
	for (i = 0; i < sizeof SAVE_A; i++)
		sa[i] = A(SAVE_A[i]);
	for (i = 0; i < sizeof SAVE_B; i++)
		sb[i] = B(SAVE_B[i]);
	A(0x50) = 0;                         // the analog part by these registers, not by the baseband's timing
	A(0x54) = 128u;
	A(0x00) = 0x448725u;
	A(0x04) = 0x0C1C0000u;
	A(0x08) = 0x0F717A80u;
	A(0x0C) = 0x3A3A4B25u;
	A(0x10) = 0x219u;
	A(0x14) = 0x8B60BCEu;
	A(0x18) = 0x1FFFF4E0u;
	A(0x1C) = 0;
	A(0x24) |= 0xA1BA0E0u;
	A(0x28) = 0x24FC000Au;
	SYSTEM_DelayUs(150);                     // between two windows this part sleeps: with no wait half the tunings do not lock
	bank = mhz >= 2390u && mhz < 2518u ? s_bank[mhz - 2390u] : 255u;
	if (bank == 255u) {
		bank = find_bank(mhz);
		if (mhz >= 2390u && mhz < 2518u)
			s_bank[mhz - 2390u] = (uint8_t)bank;
	}
	// whole MHz, as the search for the bank has it: with the settings of JieLi's own receiver the frequency byte does nothing
	A(0x2C) = bank << 22 | 0x1527FDu;
	A(0x30) = 0xD100u | ((mhz - 2321u) & 255u);
	A(0x24) &= ~128u;
	SYSTEM_DelayUs(8);
	A(0x24) |= 128u;
	// the receiver on, its samples to the recorder
	A(0x04) = (sa[1] & 0x3FFFFu) | 0xC1C0000u;   // the DC trim stays the controller's; bit 19: the antenna's amplifier
	B(0x7C) |= 2u;
	B(0xA0) |= 0x10000u;
	B(0x7C) |= 16u;
	B(0x00) &= ~0xC000000u;
	A(0x28) |= 32u;                          // the lock detector
	SYSTEM_DelayUs(300);
	s_lock = A(0x78) >> 1 & 3u;              // 0: locked
	A(0x28) &= ~32u;
	if (s_lock && mhz >= 2390u && mhz < 2518u)
		s_bank[mhz - 2390u] = 255u;          // look for it again the next time
	DUMP_ADR = (uint32_t)(uintptr_t)s_buf;
	DUMP_CON = (uint32_t)n << 16;
	for (i = 0; i < 200000u && DUMP_CON > 0xFFFFu; i++)
		;
	for (i = 0; i < sizeof SAVE_B; i++)
		B(SAVE_B[i]) = sb[i];
	for (i = sizeof SAVE_A; i--; )           // the switch between registers and timing last but one
		A(SAVE_A[i]) = sa[i];
	IRQ_Restore(w);
	s_done++;
	return true;
}

// the power below 1 MHz of a run, in half dB: averages of 6 samples, the loudest quarter of the run
static unsigned level(void)
{
	uint32_t best = 0;
	unsigned v = 0;

	for (unsigned q = 0; q < 4u; q++) {
		int32_t sum = 0;
		uint32_t sq = 0;
		for (unsigned i = 0; i < 64u; i++) {
			const uint32_t *w = &s_buf[1u + q * 192u + i * 3u];
			int32_t a = ((int16_t)w[0] + (int16_t)(w[0] >> 16) + (int16_t)w[1] + (int16_t)(w[1] >> 16) + (int16_t)w[2] + (int16_t)(w[2] >> 16)) / 3;
			sum += a;
			sq += (uint32_t)(a * a) / 16u;
		}
		int32_t m = sum / 64;
		uint32_t dc = (uint32_t)(m * m) / 16u * 64u;
		sq = sq > dc ? sq - dc : 0;
		if (sq > best)
			best = sq;
	}
	while (best >= 16u) {                    // 6 half dB for each doubling
		best >>= 1;
		v += 6u;
	}
	return v + (best >= 14u ? 5u : best >= 12u ? 3u : best >= 10u ? 2u : 0u);
}
