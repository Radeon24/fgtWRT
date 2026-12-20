/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * np6xlite-devlink.h — devlink view of the host protection engine (HPE) and
 * of the fp-anomaly checks of the NP6XLite
 * lot G).
 *
 * Defaults: the fp-anomaly bank (0x7080..) is never written at probe; only a
 * user request (devlink trap set) writes, and only the action bit of a check
 * that was on at probe.: the HPE block is initialised at
 * probe (np6xlite-hpe.h, 40F board, hpe_init parameter), the shaper left
 * off (fail-open); the hpe_shaper parameter turns it on and off, the
 * policers 1..12 set the thresholds.
 *
 * fp-anomaly bank: words l3v4aps_ctrl 0x7080, l3v6aps_ctrl
 * 0x7088, l4aps_ctrl 0x7090; bit i = check i on, bit 16 + i = its action
 * (1 = drop, 0 = trap to the host). The other words (l3v4chk.. l4chk) have no
 * established encoding: never written here.
 *
 * Pure helpers (no kernel object) so that an off-target test can check them.
 */
#ifndef NP6XLITE_DEVLINK_H
#define NP6XLITE_DEVLINK_H

#include "np6xlite-hpe.h"	/* HPE registers, sequences and guard */

#define NP6X_FPA_BASE		0x7080u
#define NP6X_FPA_STRIDE		8u
#define NP6X_FPA_NW		3u	/* l3v4aps, l3v6aps, l4aps */
#define NP6X_FPA_NBITS		16u
#define NP6X_FPA_NTRAPS		(NP6X_FPA_NW * NP6X_FPA_NBITS)

/* DCE0 entry DROP_TPE_HPE: frames dropped by the HPE (cleared when read) */
#define NP6X_DCE0_TPE_HPE	96u

/* word index of a bank offset, -1 outside the three words */
static inline int fnp6x_fpa_word(u32 off)
{
	if (off < NP6X_FPA_BASE || off >= NP6X_FPA_BASE + NP6X_FPA_NW * NP6X_FPA_STRIDE)
		return -1;
	if ((off - NP6X_FPA_BASE) % NP6X_FPA_STRIDE)
		return -1;
	return (off - NP6X_FPA_BASE) / NP6X_FPA_STRIDE;
}

static inline u32 fnp6x_fpa_off(unsigned int w)
{
	return NP6X_FPA_BASE + w * NP6X_FPA_STRIDE;
}

/* the action bits a user may change: those of the checks on at probe */
static inline u32 fnp6x_fpa_act_mask(u32 boot)
{
	return (boot & 0xffffu) << 16;
}

/* check <bit> of a word value: on? */
static inline int fnp6x_fpa_on(u32 v, unsigned int bit)
{
	return bit < NP6X_FPA_NBITS && (v >> bit) & 1;
}

/* its action: 1 = drop, 0 = trap */
static inline int fnp6x_fpa_drop(u32 v, unsigned int bit)
{
	return bit < NP6X_FPA_NBITS && (v >> (16 + bit)) & 1;
}

/* the word with the action of check <bit> set to drop (1) or trap (0) */
static inline u32 fnp6x_fpa_set(u32 old, unsigned int bit, int drop)
{
	if (bit >= NP6X_FPA_NBITS)
		return old;
	return drop ? old | (1u << (16 + bit)) : old & ~(1u << (16 + bit));
}

/*
 * Write guard of the bank (beside fnp6x_wr_allowed, which it never widens):
 * armed by the devlink action setter only; one of the three words; against
 * the value read at probe, only the action bits of the checks on at probe
 * may differ (enable bits, other action bits, other words: refused).
 */
static inline int fnp6x_fpa_wr_allowed(u32 off, u32 val, int armed, const u32 *boot)
{
	int w = fnp6x_fpa_word(off);

	if (!armed || w < 0 || !boot)
		return 0;
	return !((val ^ boot[w]) & ~fnp6x_fpa_act_mask(boot[w]));
}

/*
 * Interface with np6xlite-core.c: the core keeps the window, the guards and
 * the DCE0 reader; this side only asks.
 */
struct device;
struct fnp6x_dl;

struct fnp6x_dl_hw {
	struct device *dev;
	void *ctx;
	const u32 *fpa_boot;			/* the three words, read at probe */
	u32 (*rd)(void *ctx, u32 off);		/* fnp6x_rd */
	int (*fpa_wr)(void *ctx, u32 off, u32 val);	/* armed write + read back */
	u64 (*hpe_drops)(void *ctx);		/* HPE drops: DCE0 entry 96 + DCE2 entry 150, sums */
	const struct fnp6x_hpe_io *hpe;		/* HPE initialised at probe, else NULL (read only) */
};

#ifdef __KERNEL__
#if IS_ENABLED(CONFIG_NET_DEVLINK)
struct fnp6x_dl *fnp6x_dl_create(const struct fnp6x_dl_hw *hw);
void fnp6x_dl_destroy(struct fnp6x_dl *dl);
#else
static inline struct fnp6x_dl *fnp6x_dl_create(const struct fnp6x_dl_hw *hw)
{
	return NULL;
}

static inline void fnp6x_dl_destroy(struct fnp6x_dl *dl)
{
}
#endif
#endif

#endif /* NP6XLITE_DEVLINK_H */
