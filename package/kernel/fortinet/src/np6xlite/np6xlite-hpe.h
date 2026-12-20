/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * np6xlite-hpe.h — host protection engine (HPE) of the NP6XLite: its
 * initialisation, shaper on/off and thresholds, as the stock firmware does
 * them
 *
 *
 * - at probe: hqmap_0..3 = 0,
 *     the flush (shp_ctrl bits 0-2 and ref_ctrl bit 0 cleared, the other
 * bits kept: our bit 11 of shp_ctrl,; tsusg/tscfg/qscrd/qscfg
 *     zeroed; 9 x 0xfedcba98 at 0x18308), the 13 types (12 written, type
 *     12 = pri-type-max kept in the driver only) at FortiOS's defaults,
 *     each followed by pkt_cred and trtmov, then hqmap_0 (fnp6x_hpe_hqmap0:
 *     0x100f on the 40F, 0x100ff on the 80F). The
 *     shaper stays OFF (shp_ctrl bits 0/2, ref_ctrl bit 0 untouched):
 *     fail-open, as FortiOS at boot;
 * - shaper on and off, in the stock order; the global
 *     "HPE on" state is a driver flag (io->on), set last on and cleared
 * last off: no NP register holds it (
 *);
 * - the threshold of one type: the
 *     entries of its slots, then pkt_cred and trtmov.
 *
 * Host queues of the HPE (io->nring, the hpe_ring of the stock firmware):
 * one per CPU of the board, 4 on the 40F, 8 on the 80F (struct
 * fnp6x_board); hqmap_0, the queue words switched by shaper on/off and the
 * divisor of a threshold follow it.
 *
 * Unit of a threshold: the stock firmware applies the value to each host
 * queue of the HPE (the same entry in the row of every queue), so the
 * frames that reach the host may total nring times the value. The
 * driver's default is the aggregate meaning (the value is the total over
 * the queues: each queue gets value / nring); per_ring gives the stock
 * meaning back (fnp6x_hpe_entry_n).
 *
 * Entry of hpe_tscfg (QWA 0x18080, 58 bits),: adaptive
 * encoding (exponent a bits above a mantissa b bits with an implicit 1,
 * rounded down); fields 27..37 = enc(max(3 rate, 255)) (min), 38..48 =
 * enc(that + 3 pri-type-max) for the TCP/UDP types 0-4, = min otherwise.
 * Index = (ring base << 4) | slot; the ring base FortiOS uses is not known
 * here (hole T11 of the hwinit file), so the entry of a slot is written in
 * the 32 rows of the table (the shaper reads only the rows of its queues).
 *
 * All volatile (lost at the NP reset). Pure helpers
 * (no kernel object): an off-target test runs them against a simulated NP.
 */
#ifndef NP6XLITE_HPE_H
#define NP6XLITE_HPE_H

/* QWA tables of the HPE block (command word, data at +8, +0x10, +0x18, +0x20) */
#define NP6X_HPE_TSUSG		0x18000u	/* usage, 512 entries */
#define NP6X_HPE_TSCFG		0x18080u	/* thresholds, 512 entries of 58 bits */
#define NP6X_HPE_QSCRD		0x18100u	/* queue credits, 32 */
#define NP6X_HPE_QSCFG		0x18180u	/* queue config, 32 */
#define NP6X_HPE_TSUSG_N	512u
#define NP6X_HPE_TSCFG_N	512u
#define NP6X_HPE_QSCRD_N	32u
#define NP6X_HPE_QSCFG_N	32u
#define NP6X_HPE_DCE0		0x18400u	/* HPE DCE, 32 entries (cleared at init with hpe_dce_clear) */
#define NP6X_HPE_DCE_TS		0x18480u	/* HPE DCE_TS, 512 entries, index (queue << 4) | slot */
#define NP6X_HPE_DCE0_N		32u
#define NP6X_HPE_DCE_TS_N	512u
#define NP6X_HPE_TSCFG_HI	0x03ffffffu	/* bits 32..57 of an entry */

#define NP6X_HPE_SHP_CTRL	0x18200u
#define NP6X_HPE_TS_ENA		0x1u		/* shp_ctrl bit 0 */
#define NP6X_HPE_SHP_ON		0x5u		/* ts_ena | hpe_cred_wb_dis (bit 2) */
#define NP6X_HPE_SHP_FLUSH	0x7u		/* bits 0-2, cleared by the flush */
#define NP6X_HPE_PKT_CRED	0x18208u
#define NP6X_HPE_PKT_CRED_VAL	0x00004e20u	/* 20 000 */
#define NP6X_HPE_REF_CTRL	0x18280u
#define NP6X_HPE_REF_ON		0x1u		/* tsref_ena */
#define NP6X_HPE_TRTMOV		0x18288u
#define NP6X_HPE_TRTMOV_VAL	0x0400afc8u	/* tsref_inv 45 000, tsref_gap 4 */
#define NP6X_HPE_HQMAP0		0x18298u	/* hqmap_0..3, stride 8 */
#define NP6X_HPE_HQMAP_N	4u
#define NP6X_HPE_MAGIC0		0x18308u	/* 9 words, stride 8 */
#define NP6X_HPE_MAGIC_N	9u
#define NP6X_HPE_MAGIC_OFF	0xfedcba98u	/* flush, shaper off; words 0-2 of shaper on */
#define NP6X_HPE_MAGIC_B	0xfedcb210u	/* words 3-5 of shaper on */
#define NP6X_HPE_MAGIC_C	0x76543210u	/* words 6-8 of shaper on */
#define NP6X_HPE_QCTL0		0x18500u	/* per host queue, stride 8 */
#define NP6X_HPE_Q_KEEP		0xdfffffe7u	/* bits 3, 4, 29 replaced */
#define NP6X_HPE_Q_ON		0x20000010u	/* shaper on: 4 and 29 set, 3 clear */
#define NP6X_HPE_Q_OFF		0x20000018u	/* shaper off: 3, 4 and 29 set */

/* host queues of the HPE: at most 8 (one per CPU), io->nring per board */
#define NP6X_HPE_RING_MAX	8u
#define NP6X_HPE_RING_40F	4u		/* 4 CPUs: hqmap_0 0x100f */
#define NP6X_HPE_RING_80F	8u		/* 8 CPUs: hqmap_0 0x100ff */
/* candidate credit drop word: read raw with the hpe_cred_rd test switch only, never written */
#define NP6X_HPE_CRED		0x8104u

/*
 * hqmap_0 for <nring> host queues: bit q for each queue q of the HPE, and
 * bit nring + 8, as the stock firmware programs it: 0x100f for 4 queues
 * (40F), 0x100ff for 8 (80F). hqmap_1..3 (queues 32 and up) stay 0.
 */
static inline u32 fnp6x_hpe_hqmap0(unsigned int nring)
{
	return (1u << (nring + 8)) | ((1u << nring) - 1u);
}

/* a host queue count the helpers accept: 1..NP6X_HPE_RING_MAX */
static inline int fnp6x_hpe_nring_ok(unsigned int nring)
{
	return nring >= 1 && nring <= NP6X_HPE_RING_MAX;
}
/*
 * Host face buffer controls (hpe_bctrl): hrx ppdq bctrl 0x14720/0x14728
 * and npqrx/npqtx bctrl 0x19020/0x19028, bits 0..11 at 0xc0 as the stock
 * firmware sets them (0x80 found here); the other bits kept.
 */
#define NP6X_HPE_BCTRL_N	4u
#define NP6X_HPE_BCTRL_MASK	0x00000fffu
#define NP6X_HPE_BCTRL_VAL	0x000000c0u
static const u32 fnp6x_hpe_bctrl_off[NP6X_HPE_BCTRL_N] = { 0x14720u, 0x14728u, 0x19020u, 0x19028u };
#define NP6X_HPE_ROWS		(NP6X_HPE_TSCFG_N / 16u)

#define NP6X_HPE_NTYPES		12u
#define NP6X_HPE_PRI_TYPE_MAX	200000u		/* hpe_type_max (pri-type-max, type 12) */
#define NP6X_HPE_RATE_MIN	1000u		/* range of the stock firmware */
#define NP6X_HPE_RATE_MAX	1000000000u

/* adaptive encoding: exponent a bits, mantissa b bits; 0 on overflow */
static inline u64 fnp6x_hpe_enc(u64 v, unsigned int a, unsigned int b)
{
	unsigned int s;

	if (v >> ((1u << a) + b - 1))
		return 0;
	if (!(v >> (b + 1)))
		return v;
	for (s = b + 1; v >> (s + 1); s++)
		;
	return ((u64)(s - b) << b) + (v >> (s - b));
}

/* the value an encoded field stands for */
static inline u64 fnp6x_hpe_dec(u64 e, unsigned int a, unsigned int b)
{
	u64 exp = (e >> b) & ((1ull << a) - 1);

	if (!exp)
		return e;
	return ((e & ((1ull << b) - 1)) + (1ull << b)) << (exp - 1);
}

/* TCP/UDP types (tcpsyn.. udp): the max field carries 3 pri-type-max more */
static inline int fnp6x_hpe_tcp(unsigned int type)
{
	return type <= 4;
}

#define NP6X_HPE_T_ARP		10u		/* hpe_arp */
#define NP6X_HPE_T_L2O		11u		/* hpe_l2_others */

/*
 * threshold at boot: 600 000 pps types 0-4, arp and l2_others (as the
 * stock firmware's diagnose shows them),
 * 200 000 types 5-9 (and 12, pri-type-max, kept in the driver only)
 */
static inline u32 fnp6x_hpe_rate_def(unsigned int type)
{
	return fnp6x_hpe_tcp(type) || type == NP6X_HPE_T_ARP || type == NP6X_HPE_T_L2O ?
	       600000u : 200000u;
}

/* CFG-max - CFG-min: pri-type-max for the TCP/UDP types, 0 for the others */
static inline u32 fnp6x_hpe_burst(unsigned int type)
{
	return fnp6x_hpe_tcp(type) ? NP6X_HPE_PRI_TYPE_MAX : 0;
}

/*
 * the 64-bit entry of hpe_tscfg of <type> (0..11) for <rate> pps shared by
 * <nring> host queues (1: <rate> on each queue, the stock meaning): min
 * field = enc(max(3 rate / nring, 255)), 3 rate / nring rounded down, then
 * the encoding rounds down (by less than 1/64): the total never exceeds
 * <rate>. The max field keeps 3 pri-type-max above the min for the TCP/UDP
 * types (a per queue burst, unchanged). DRAM defaults for the other fields.
 */
static inline u64 fnp6x_hpe_entry_n(unsigned int type, u32 rate, unsigned int nring)
{
	u64 x = 3ull * rate / (nring ? nring : 1);
	u64 base = fnp6x_hpe_tcp(type) ? 3ull * NP6X_HPE_PRI_TYPE_MAX : 0;

	if (x < 255)
		x = 255;
	return (fnp6x_hpe_enc(0ull << 8, 5, 4) & 0x1ff) |		/* [+1668] = 0 */
	       (fnp6x_hpe_enc(0x7270ull << 8, 5, 4) & 0x1ff) << 9 |	/* [+1672] */
	       (fnp6x_hpe_enc(0x7270ull << 8, 5, 4) & 0x1ff) << 18 |	/* [+1676] */
	       (fnp6x_hpe_enc(x, 5, 6) & 0x7ff) << 27 |			/* min */
	       (fnp6x_hpe_enc(x + base, 5, 6) & 0x7ff) << 38 |		/* max */
	       (fnp6x_hpe_enc(40ull << 8, 5, 4) & 0x1ff) << 49;		/* [+1652] = 40 */
}

/* the entry of the stock firmware: <rate> on each host queue */
static inline u64 fnp6x_hpe_entry(unsigned int type, u32 rate)
{
	return fnp6x_hpe_entry_n(type, rate, 1);
}

/* NPU-min / NPU-max of diagnose... hpe: decoded field / 3 */
static inline u32 fnp6x_hpe_npu_min(u64 e)
{
	return fnp6x_hpe_dec((e >> 27) & 0x7ff, 5, 6) / 3;
}

static inline u32 fnp6x_hpe_npu_max(u64 e)
{
	return fnp6x_hpe_dec((e >> 38) & 0x7ff, 5, 6) / 3;
}

/* slots of <type> in a row: 4, 5 and 6 have two; 14 none; -1 outside 0..11 */
static inline int fnp6x_hpe_slots(unsigned int type, unsigned int *lo, unsigned int *hi)
{
	/* lo | hi << 4, types 0..11 */
	static const u8 s[NP6X_HPE_NTYPES] = {
		0x00, 0x11, 0x22, 0x33, 0x54, 0x76, 0x98, 0xaa, 0xbb, 0xcc, 0xdd, 0xff,
	};

	if (type >= NP6X_HPE_NTYPES)
		return -1;
	*lo = s[type] & 0xf;
	*hi = s[type] >> 4;
	return 0;
}

/*
 * Values read at probe, before the first write: the guard keeps every bit
 * but the HPE ones as found (queue words: as read before each write,
 * fnp6x_hpe_ref_q).
 */
struct fnp6x_hpe_ref {
	u32 shp, ref;
	unsigned int nring;		/* host queues of the HPE (io->nring) */
	u32 q[NP6X_HPE_RING_MAX];
	u32 bctrl[NP6X_HPE_BCTRL_N];	/* read at probe, with hpe_bctrl only */
	int bctrl_ok;
};

/* index of a host face buffer control, -1 otherwise */
static inline int fnp6x_hpe_bctrl_idx(u32 off)
{
	unsigned int i;

	for (i = 0; i < NP6X_HPE_BCTRL_N; i++)
		if (off == fnp6x_hpe_bctrl_off[i])
			return i;
	return -1;
}

/* the value of a buffer control at 0xc0 (bits 0..11), from its value at probe */
static inline u32 fnp6x_hpe_bctrl_val(u32 probe)
{
	return (probe & ~NP6X_HPE_BCTRL_MASK) | NP6X_HPE_BCTRL_VAL;
}

/* QWA tables: command word (index below the size, read or write), data words */
static inline int fnp6x_hpe_tbl_wr_allowed(u32 off, u32 val)
{
	static const struct { u32 tbl, n; } t[] = {
		{ NP6X_HPE_TSUSG, NP6X_HPE_TSUSG_N }, { NP6X_HPE_TSCFG, NP6X_HPE_TSCFG_N },
		{ NP6X_HPE_QSCRD, NP6X_HPE_QSCRD_N }, { NP6X_HPE_QSCFG, NP6X_HPE_QSCFG_N },
		{ NP6X_HPE_DCE0, NP6X_HPE_DCE0_N }, { NP6X_HPE_DCE_TS, NP6X_HPE_DCE_TS_N },
	};
	unsigned int i, k;

	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		if (off == t[i].tbl)
			return !(val & 0x80000000u) && (val & ~0x40000000u) < t[i].n;
		if (off < t[i].tbl + 8 || off > t[i].tbl + 0x20 || (off - t[i].tbl) & 7)
			continue;
		k = (off - t[i].tbl - 8) / 8;
		if (t[i].tbl == NP6X_HPE_TSCFG)	/* the entry: low word, 26 bits high */
			return k == 0 || (k == 1 && !(val & ~NP6X_HPE_TSCFG_HI)) || !val;
		return !val;			/* the other tables: zeroed only */
	}
	return 0;
}

/*
 * Write guard of the HPE block (beside fnp6x_wr_allowed, which it never
 * widens), armed by the core's HPE writer only: shp_ctrl bits 0/2 (bit 1
 * cleared, the others as at probe: bit 11), ref_ctrl bit 0, pkt_cred and
 * trtmov at FortiOS's value, hqmap 0 (hqmap_0: fnp6x_hpe_hqmap0 of the
 * board too), the 9 words at 0x18308 at their values, the queue words of
 * the r->nring rings in their two forms, the four QWA tables and the two DCE tables (zeroed only), the
 * host face buffer controls at 0xc0 from their value at probe (read with
 * hpe_bctrl only). Nothing else (no global enable register, the HPE on
 * state is the driver's flag io->on).
 */
static inline int fnp6x_hpe_wr_allowed(u32 off, u32 val, int armed, const struct fnp6x_hpe_ref *r)
{
	unsigned int i;

	if (!armed || !r || !fnp6x_hpe_nring_ok(r->nring))
		return 0;
	switch (off) {
	case NP6X_HPE_SHP_CTRL:
		return (val & ~NP6X_HPE_SHP_ON) == (r->shp & ~NP6X_HPE_SHP_FLUSH);
	case NP6X_HPE_REF_CTRL:
		return (val & ~NP6X_HPE_REF_ON) == (r->ref & ~NP6X_HPE_REF_ON);
	case NP6X_HPE_PKT_CRED:
		return val == NP6X_HPE_PKT_CRED_VAL;
	case NP6X_HPE_TRTMOV:
		return val == NP6X_HPE_TRTMOV_VAL;
	}
	if (off >= NP6X_HPE_HQMAP0 && off < NP6X_HPE_HQMAP0 + 8 * NP6X_HPE_HQMAP_N &&
	    !((off - NP6X_HPE_HQMAP0) & 7))
		return !val || (off == NP6X_HPE_HQMAP0 && val == fnp6x_hpe_hqmap0(r->nring));
	if (off >= NP6X_HPE_MAGIC0 && off < NP6X_HPE_MAGIC0 + 8 * NP6X_HPE_MAGIC_N &&
	    !((off - NP6X_HPE_MAGIC0) & 7)) {
		i = (off - NP6X_HPE_MAGIC0) / 8;
		return val == NP6X_HPE_MAGIC_OFF || (i >= 3 && i < 6 && val == NP6X_HPE_MAGIC_B) ||
		       (i >= 6 && val == NP6X_HPE_MAGIC_C);
	}
	if (off >= NP6X_HPE_QCTL0 && off < NP6X_HPE_QCTL0 + 8 * r->nring &&
	    !((off - NP6X_HPE_QCTL0) & 7)) {
		i = (off - NP6X_HPE_QCTL0) / 8;
		return val == ((r->q[i] & NP6X_HPE_Q_KEEP) | NP6X_HPE_Q_ON) ||
		       val == ((r->q[i] & NP6X_HPE_Q_KEEP) | NP6X_HPE_Q_OFF);
	}
	if (fnp6x_hpe_bctrl_idx(off) >= 0)
		return r->bctrl_ok && val == fnp6x_hpe_bctrl_val(r->bctrl[fnp6x_hpe_bctrl_idx(off)]);
	return fnp6x_hpe_tbl_wr_allowed(off, val);
}

/* ring of a host queue word (0x18500 + 8 i, i < nring), -1 otherwise */
static inline int fnp6x_hpe_qidx(u32 off, unsigned int nring)
{
	if (nring > NP6X_HPE_RING_MAX || off < NP6X_HPE_QCTL0 || off >= NP6X_HPE_QCTL0 + 8 * nring ||
	    ((off - NP6X_HPE_QCTL0) & 7))
		return -1;
	return (int)((off - NP6X_HPE_QCTL0) / 8);
}

/*
 * The queue words of rings 1-3 change
 * after the probe (the host queues are set up later), so the reference of
 * a queue word is its value read just before the write (<cur>): the guard
 * then admits that value with bits 3, 4 and 29 in one of their two forms,
 * nothing else. The other references stay those of the probe.
 */
static inline void fnp6x_hpe_ref_q(struct fnp6x_hpe_ref *r, u32 off, u32 cur)
{
	int i;

	if (!r)
		return;
	i = fnp6x_hpe_qidx(off, r->nring);
	if (i >= 0)
		r->q[i] = cur;
}

/* HPE shaper on: shp_ctrl ts_ena and the driver's HPE on flag, both */
static inline int fnp6x_hpe_on(u32 shp_ctrl, int sw_on)
{
	return (shp_ctrl & NP6X_HPE_TS_ENA) && sw_on;
}

/* any HPE enable bit set in the NP (a shaper half on is turned off by fnp6x_hpe_ts_disable) */
static inline int fnp6x_hpe_any(u32 shp_ctrl, u32 ref_ctrl)
{
	return (shp_ctrl & NP6X_HPE_SHP_ON) || (ref_ctrl & NP6X_HPE_REF_ON);
}

/* a threshold as written: the value asked, the divisor used, the entry */
struct fnp6x_hpe_prog {
	u32 rate[NP6X_HPE_NTYPES];
	u8 nring[NP6X_HPE_NTYPES];
	u64 entry[NP6X_HPE_NTYPES];
};

/*
 * The core's side: reads, the armed write (0 or -EPERM: refused by the
 * guard), one QWA entry written (and, <rb>, read back on its 58 bits:
 * -EIO when it differs).
 */
struct fnp6x_hpe_io {
	void *ctx;
	u32 (*rd)(void *ctx, u32 off);
	int (*wr)(void *ctx, u32 off, u32 val);
	int (*tbl)(void *ctx, u32 tbl, u32 idx, u32 lo, u32 hi, int rb);
	/* hqmap and the 9 words at 0x18308 read back strictly (hpe_rb_strict) */
	int rb_strict;
	/* the two DCE tables cleared by the initialisation (hpe_dce_clear) */
	int clear_dce;
	/* told of a strict read back that differs (optional) */
	void (*rb_bad)(void *ctx, u32 off, u32 wrote, u32 read);
	/*
	 * HPE on, the driver's state (optional): set by ts_enable
	 * once every step passed, cleared by ts_disable. The stock firmware
	 * keeps it in its own memory, never in the NP:
	 * no register is written or read for it.
	 */
	int *on;
	/*
	 * called before the shaper is turned on (optional): the test
	 * switches of the core applied then; an error leaves it off
	 */
	int (*pre_on)(void *ctx);
	/*
	 * meaning of a threshold (optional, asked at each threshold set):
	 * non 0 = on each host queue (stock), 0 or NULL = total over the
	 * io->nring queues
	 */
	int (*per_ring)(void *ctx);
	/* what fnp6x_hpe_rate_set last wrote, per type (optional) */
	struct fnp6x_hpe_prog *prog;
	/* host queues of the HPE on this board (1..NP6X_HPE_RING_MAX) */
	unsigned int nring;
};

/* the divisor of a threshold set now: 1 (per queue) or io->nring (total) */
static inline unsigned int fnp6x_hpe_nring(const struct fnp6x_hpe_io *io)
{
	return io->per_ring && io->per_ring(io->ctx) ? 1 : io->nring;
}

/*
 * total of the frames a threshold lets through to the host, in pps: the
 * min field decoded / 3 on each of the <nring> queues (the same entry in
 * each row), whatever the meaning it was written with
 */
static inline u32 fnp6x_hpe_total(u64 e, unsigned int nring)
{
	return fnp6x_hpe_npu_min(e) * nring;
}

/*
 * one register: written, then (strict) read back on all its bits; the
 * words FortiOS never reads are not read:
 * a read back that differs is told to io->rb_bad (the core logs it), the
 * comparison stays strict: neither the reverse engineering notes nor the
 * stock read backs (shp_ctrl 0 -> 5,
 * ref_ctrl 0 -> 1) show a read-only or self-clearing bit.
 */
static inline int fnp6x_hpe_w(const struct fnp6x_hpe_io *io, u32 off, u32 val, int strict)
{
	int ret = io->wr(io->ctx, off, val);
	u32 r;

	if (ret || !strict)
		return ret;
	r = io->rd(io->ctx, off);
	if (r == val)
		return 0;
	if (io->rb_bad)
		io->rb_bad(io->ctx, off, val, r);
	return -EIO;
}

/*
 * hqmap_0..3 read back against the values of the initialisation
 * (fnp6x_hpe_hqmap0, then 0), at the end of the initialisation and at ts_enable, with
 * rb_strict only: a difference is told to io->rb_bad, -EIO.
 */
static inline int fnp6x_hpe_hqmap_check(const struct fnp6x_hpe_io *io)
{
	unsigned int i;
	int ret = 0;

	if (!io->rb_strict)
		return 0;
	for (i = 0; i < NP6X_HPE_HQMAP_N; i++) {
		u32 o = NP6X_HPE_HQMAP0 + 8 * i, want = i ? 0 : fnp6x_hpe_hqmap0(io->nring);
		u32 r = io->rd(io->ctx, o);

		if (r == want)
			continue;
		if (io->rb_bad)
			io->rb_bad(io->ctx, o, want, r);
		ret = -EIO;
	}
	return ret;
}

/* the 9 words at 0x18308: <on> = the values of shaper on, else 9 x 0xfedcba98 */
static inline int fnp6x_hpe_magics(const struct fnp6x_hpe_io *io, int on)
{
	unsigned int i;
	int ret;

	for (i = 0; i < NP6X_HPE_MAGIC_N; i++) {
		u32 v = !on || i < 3 ? NP6X_HPE_MAGIC_OFF : i < 6 ? NP6X_HPE_MAGIC_B : NP6X_HPE_MAGIC_C;

		ret = fnp6x_hpe_w(io, NP6X_HPE_MAGIC0 + 8 * i, v, io->rb_strict);
		if (ret)
			return ret;
	}
	return 0;
}

/*
 * Threshold of <type>: its entry in its slots of every
 * row, each read back, then pkt_cred and trtmov. -ERANGE outside FortiOS's
 * filter (1000..10^9, on the value asked) or for a type without entry (12:
 * pri-type-max). The entry is the share of one host queue
 * (fnp6x_hpe_nring); io->prog keeps what was written, once all passed.
 */
static inline int fnp6x_hpe_rate_set(const struct fnp6x_hpe_io *io, unsigned int type, u32 rate)
{
	unsigned int lo, hi, row, s, n;
	u64 e;
	int ret;

	if (rate < NP6X_HPE_RATE_MIN || rate > NP6X_HPE_RATE_MAX || fnp6x_hpe_slots(type, &lo, &hi))
		return -ERANGE;
	n = fnp6x_hpe_nring(io);
	e = fnp6x_hpe_entry_n(type, rate, n);
	for (row = 0; row < NP6X_HPE_ROWS; row++)
		for (s = lo; s <= hi; s++) {
			ret = io->tbl(io->ctx, NP6X_HPE_TSCFG, row << 4 | s, (u32)e, (u32)(e >> 32), 1);
			if (ret)
				return ret;
		}
	ret = fnp6x_hpe_w(io, NP6X_HPE_PKT_CRED, NP6X_HPE_PKT_CRED_VAL, 1);
	if (!ret)
		ret = fnp6x_hpe_w(io, NP6X_HPE_TRTMOV, NP6X_HPE_TRTMOV_VAL, 1);
	if (!ret && io->prog) {
		io->prog->rate[type] = rate;
		io->prog->nring[type] = n;
		io->prog->entry[type] = e;
	}
	return ret;
}

/*
 * Drop counters of the HPE, read only (no write enables them: the stock
 * firmware writes none, it reads them while the shaper is on). Two entries
 * of the counter tables, each cleared by the hardware when read, hence a
 * single reader that keeps the sums:
 *   - DCE0 entry 96 (DROP_TPE_HPE): drops of the policer engine;
 *   - DCE2 entry 150: the HPE drop count the stock firmware shows (the
 *     drops that DCE0 entry 96 did not count, as seen with a TCP SYN
 *     flood).
 * The two are told apart and summed; <last> keeps each value read.
 */
struct fnp6x_hpe_cnt {
	u64 tpe, dce2;			/* sums */
	u64 tpe_last, dce2_last;	/* the last value read of each */
	u64 reads, busy;		/* reads made, entries skipped (command still busy) */
};

/* one entry read (<d>: data words 0 and 1) added to its sum */
static inline void fnp6x_hpe_cnt_add(u64 *sum, u64 *last, const u32 *d)
{
	*last = d[0] | (u64)d[1] << 32;
	*sum += *last;
}

/* the HPE drops: both sums */
static inline u64 fnp6x_hpe_cnt_total(const struct fnp6x_hpe_cnt *c)
{
	return c->tpe + c->dce2;
}

/*
 * HPE initialisation, the shaper left off. <rate>:
 * the 12 thresholds (FortiOS's defaults when NULL).
 */
static inline int fnp6x_hpe_init_seq(const struct fnp6x_hpe_io *io, const u32 *rate)
{
	static const struct { u32 tbl, n; } t[] = {
		{ NP6X_HPE_TSUSG, NP6X_HPE_TSUSG_N }, { NP6X_HPE_TSCFG, NP6X_HPE_TSCFG_N },
		{ NP6X_HPE_QSCRD, NP6X_HPE_QSCRD_N }, { NP6X_HPE_QSCFG, NP6X_HPE_QSCFG_N },
		{ NP6X_HPE_DCE0, NP6X_HPE_DCE0_N }, { NP6X_HPE_DCE_TS, NP6X_HPE_DCE_TS_N },
	};
	unsigned int nt = io->clear_dce ? 6 : 4;	/* the DCE tables with hpe_dce_clear only */
	unsigned int i, idx, type;
	int ret;

	if (!fnp6x_hpe_nring_ok(io->nring))
		return -EINVAL;
	for (i = 0; i < NP6X_HPE_HQMAP_N; i++) {
		ret = fnp6x_hpe_w(io, NP6X_HPE_HQMAP0 + 8 * i, 0, io->rb_strict);
		if (ret)
			return ret;
	}
	/* hpe_flush: enable bits cleared, the others kept (shp_ctrl bit 11) */
	ret = fnp6x_hpe_w(io, NP6X_HPE_SHP_CTRL,
			  io->rd(io->ctx, NP6X_HPE_SHP_CTRL) & ~NP6X_HPE_SHP_FLUSH, 1);
	if (!ret)
		ret = fnp6x_hpe_w(io, NP6X_HPE_REF_CTRL,
				  io->rd(io->ctx, NP6X_HPE_REF_CTRL) & ~NP6X_HPE_REF_ON, 1);
	for (i = 0; !ret && i < nt; i++)
		for (idx = 0; !ret && idx < t[i].n; idx++)
			ret = io->tbl(io->ctx, t[i].tbl, idx, 0, 0, 0);
	if (!ret)
		ret = fnp6x_hpe_magics(io, 0);
	/* type 12 -> 0 as FortiOS; 12 (pri-type-max) has no entry */
	for (type = NP6X_HPE_NTYPES; !ret && type-- > 0;)
		ret = fnp6x_hpe_rate_set(io, type, rate ? rate[type] : fnp6x_hpe_rate_def(type));
	if (!ret)
		ret = fnp6x_hpe_w(io, NP6X_HPE_HQMAP0, fnp6x_hpe_hqmap0(io->nring), io->rb_strict);
	return ret ? ret : fnp6x_hpe_hqmap_check(io);
}

/* shaper on, in the stock order; the HPE on flag last */
static inline int fnp6x_hpe_ts_enable(const struct fnp6x_hpe_io *io)
{
	unsigned int i;
	int ret;

	if (!fnp6x_hpe_nring_ok(io->nring))
		return -EINVAL;
	ret = fnp6x_hpe_w(io, NP6X_HPE_SHP_CTRL,
			  io->rd(io->ctx, NP6X_HPE_SHP_CTRL) | NP6X_HPE_SHP_ON, 1);
	if (!ret)
		ret = fnp6x_hpe_w(io, NP6X_HPE_REF_CTRL,
				  io->rd(io->ctx, NP6X_HPE_REF_CTRL) | NP6X_HPE_REF_ON, 1);
	if (!ret)
		ret = fnp6x_hpe_magics(io, 1);
	if (!ret)
		ret = fnp6x_hpe_hqmap_check(io);
	for (i = 0; !ret && i < io->nring; i++) {
		u32 o = NP6X_HPE_QCTL0 + 8 * i;

		ret = fnp6x_hpe_w(io, o, (io->rd(io->ctx, o) & NP6X_HPE_Q_KEEP) | NP6X_HPE_Q_ON, 0);
	}
	if (!ret && io->on)
		*io->on = 1;
	return ret;
}

/* shaper off: back to fail-open, every step tried, the HPE on flag cleared first */
static inline int fnp6x_hpe_ts_disable(const struct fnp6x_hpe_io *io)
{
	unsigned int i;
	int ret, err = 0;

	if (io->on)
		*io->on = 0;
	ret = fnp6x_hpe_w(io, NP6X_HPE_SHP_CTRL,
			  io->rd(io->ctx, NP6X_HPE_SHP_CTRL) & ~NP6X_HPE_SHP_ON, 1);
	err = err ? err : ret;
	ret = fnp6x_hpe_w(io, NP6X_HPE_REF_CTRL,
			  io->rd(io->ctx, NP6X_HPE_REF_CTRL) & ~NP6X_HPE_REF_ON, 1);
	err = err ? err : ret;
	ret = fnp6x_hpe_magics(io, 0);
	err = err ? err : ret;
	for (i = 0; i < io->nring && i < NP6X_HPE_RING_MAX; i++) {
		u32 o = NP6X_HPE_QCTL0 + 8 * i;

		ret = fnp6x_hpe_w(io, o, (io->rd(io->ctx, o) & NP6X_HPE_Q_KEEP) | NP6X_HPE_Q_OFF, 0);
		err = err ? err : ret;
	}
	return err;
}

#endif /* NP6XLITE_HPE_H */
