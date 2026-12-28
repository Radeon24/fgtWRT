/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * IPsec block of the NP6XLite: pure tables and builders of the xfrm packet
 * offload (np6xlite-core.c, ipsec_offload). Established by observation for
 * interoperability: ESP, tunnel mode, IPv4, AES-128-CBC with HMAC-SHA1-96
 * only. The inbound (decrypt) side is offloaded; the hardware entries are
 * written through the QWA windows of the two tunnel managers and read back
 * by a read command (tunop 1), never from the DDR alone.
 *
 * The SA tables sit 8 MiB (out, 2 MiB) and 10 MiB (in, 4 MiB) above the
 * TCE base of the DDR window in force; the init refuses a layout where they
 * would overlap the PHT or the OFT of the driver.
 *
 * No access here (user-space test of the builders).
 */
#ifndef NP6XLITE_IPSEC_H
#define NP6XLITE_IPSEC_H

/* tunnel managers: in (itunmgr, direction 0) and out (otunmgr, 1) */
#define NP6X_IPS_IB			0xd000u
#define NP6X_IPS_OB			0xd080u
#define NP6X_IPS_QWA_CTRL		0x00u
#define NP6X_IPS_QWA_DATAL		0x08u
#define NP6X_IPS_QWA_DATAH		0x10u
#define NP6X_IPS_QWA_DATAX		0x18u
#define NP6X_IPS_TUNINFO		0x30u
#define NP6X_IPS_CMD			0x38u
#define NP6X_IPS_STSCTL			0x40u
#define NP6X_IPS_STSTMO			0x48u
#define NP6X_IPS_QWA_IDX		GENMASK(25, 0)
#define NP6X_IPS_QWA_WR			BIT(30)
#define NP6X_IPS_BUSY			BIT(31)		/* QWA ctrl and cmd */
#define NP6X_IPS_CMD_ID			GENMASK(15, 0)
#define NP6X_IPS_CMD_RD			BIT(28)		/* tunop 1; tunop 0 = write */
#define NP6X_IPS_IDS			0x4000u		/* indexes per direction */
#define NP6X_IPS_OB_IDS			256u		/* out: index = tid_xlt, osw_tun_xlt has 256 */
#define NP6X_IPS_SIZE_IB		0xc0u
#define NP6X_IPS_SIZE_OB		0x80u
#define NP6X_IPS_WORDS_MAX		(NP6X_IPS_SIZE_IB / 4)
/* DDR: distance from the TCE base, length (stock: 0x7C800000 2 MiB, 0x7CA00000 4 MiB) */
#define NP6X_IPS_OB_OFF			0x00800000u
#define NP6X_IPS_OB_LEN			0x00200000u
#define NP6X_IPS_IB_OFF			0x00a00000u
#define NP6X_IPS_IB_LEN			0x00400000u
/* stsctl: bits 0..count / 0x800 - 1, count = 0x4000 taken (conf+0x824 not read) */
#define NP6X_IPS_STSCTL_VAL		0x000000ffu

#define NP6X_IPS_CTRL1			0xd240u		/* subengine mask */
#define NP6X_IPS_SN			0xd250u
#define NP6X_IPS_THPT			0xd258u

/* otrunk: osw_tun_xlt (QWA 0x6a00, 256 entries of 8 bits) and its control word */
#define NP6X_IPS_XLT			0x6a00u
#define NP6X_IPS_XLT_N			256u
#define NP6X_IPS_XLT_VAL		0xfu		/* neutral action */
#define NP6X_IPS_XLT_BITS		0xffu
#define NP6X_IPS_XCTRL			0x68a0u
#define NP6X_IPS_XCTRL_VAL		0xc0004444u

static inline u32 fnp6x_ips_win(unsigned int dir)
{
	return dir ? NP6X_IPS_OB : NP6X_IPS_IB;
}

static inline unsigned int fnp6x_ips_size(unsigned int dir)
{
	return dir ? NP6X_IPS_SIZE_OB : NP6X_IPS_SIZE_IB;
}

/* tuninfo: tunbase 31:8, tunsize 4:0 in 64-bit words (stock 0x7CA00018 / 0x7C800010) */
static inline u32 fnp6x_ips_tuninfo(u32 base, unsigned int size)
{
	return (base & ~0xffu) | (size >> 3);
}

static inline u32 fnp6x_ips_base(u32 tce, unsigned int dir)
{
	return tce + (dir ? NP6X_IPS_OB_OFF : NP6X_IPS_IB_OFF);
}

/* [a, a + al) and [b, b + bl) overlap */
static inline int fnp6x_ips_over(u64 a, u64 al, u64 b, u64 bl)
{
	return a < b + bl && b < a + al;
}

/*
 * The two SA tables at their distance from <tce>: inside the window
 * [lo, end), clear of the PHT and the OFT of the driver.
 */
static inline int fnp6x_ips_bases_ok(u64 lo, u64 end, u32 tce, u32 pht, u32 pht_size,
				     u32 oft, u32 oft_size)
{
	u64 ib = (u64)tce + NP6X_IPS_IB_OFF, ob = (u64)tce + NP6X_IPS_OB_OFF;

	if (ob < lo || ib < lo || ob + NP6X_IPS_OB_LEN > end || ib + NP6X_IPS_IB_LEN > end)
		return 0;
	return !fnp6x_ips_over(ob, NP6X_IPS_OB_LEN, pht, pht_size) &&
	       !fnp6x_ips_over(ob, NP6X_IPS_OB_LEN, oft, oft_size) &&
	       !fnp6x_ips_over(ib, NP6X_IPS_IB_LEN, pht, pht_size) &&
	       !fnp6x_ips_over(ib, NP6X_IPS_IB_LEN, oft, oft_size);
}

/*
 * One write of e1: <kind> REG: new = (old & ~clr) | set (clr ~0: a store);
 * TUNINFO: tuninfo of direction <set> at the base in force; XLT: the 256
 * entries of osw_tun_xlt; XCTRL: osw_tun_xlate_ctrl, after XLT only.
 * <step>: 1 itunmgr, 2 otunmgr, 3 ihp_chk / ihp_chkx, 4 osw_tun_xlt,
 * 5 osw_tun_xlate_ctrl, 6 xhp, 7 subengine mask, 8 sn / thpt (rows 1..8, rows 4 and 5 swapped).
 */
#define NP6X_IPS_K_REG			0
#define NP6X_IPS_K_TUNINFO		1
#define NP6X_IPS_K_XLT			2
#define NP6X_IPS_K_XCTRL		3
#define NP6X_IPS_ALL			0xffffffffu

struct fnp6x_ips_op {
	u32 off, clr, set;
	unsigned char kind, step;
};

#define NP6X_IPS_ST(o, v, s)		{ o, NP6X_IPS_ALL, v, NP6X_IPS_K_REG, s }
#define NP6X_IPS_RMW(o, c, v, s)	{ o, c, v, NP6X_IPS_K_REG, s }

static const struct fnp6x_ips_op fnp6x_ips_e1_ops[] = {
	/* 1, 2: tunnel managers in, out (ststmo: its divisor is not known, not written) */
	{ NP6X_IPS_IB + NP6X_IPS_TUNINFO, NP6X_IPS_ALL, 0, NP6X_IPS_K_TUNINFO, 1 },
	NP6X_IPS_ST(NP6X_IPS_IB + NP6X_IPS_STSCTL, NP6X_IPS_STSCTL_VAL, 1),
	{ NP6X_IPS_OB + NP6X_IPS_TUNINFO, NP6X_IPS_ALL, 1, NP6X_IPS_K_TUNINFO, 2 },
	NP6X_IPS_ST(NP6X_IPS_OB + NP6X_IPS_STSCTL, NP6X_IPS_STSCTL_VAL, 2),
	/* 3: ihp_chk, then ihp_chkx: 32-bit RMW, the whole field cleared then set */
	NP6X_IPS_RMW(0xd390, 0x00000020, 0, 3),
	NP6X_IPS_RMW(0xd400, 0x01ff01ff, 0x000001ff, 3),
	NP6X_IPS_RMW(0xd408, 0x0fff0fff, 0x00000fff, 3),
	NP6X_IPS_RMW(0xd410, 0x03ff03ff, 0x000003ff, 3),
	NP6X_IPS_RMW(0xd418, 0x03ff03ff, 0x03ff003f, 3),
	NP6X_IPS_RMW(0xd420, 0x07ff07ff, 0x07ff027f, 3),
	NP6X_IPS_RMW(0xd428, 0x1cff1cff, 0x1cff1c1f, 3),
	NP6X_IPS_RMW(0xd430, 0x03ff03ff, 0x03ff01ff, 3),
	NP6X_IPS_RMW(0xd438, 0x3fff3fff, 0x3fff003f, 3),
	NP6X_IPS_ST(0xd580, 0xfffffff4, 3),			/* ihp_ctype[0] = -12 */
	NP6X_IPS_ST(0xd588, 0xffffffff, 3),
	NP6X_IPS_ST(0xd590, 0xffffffff, 3),
	NP6X_IPS_ST(0xd598, 0xffffffff, 3),
	NP6X_IPS_ST(0xd5a0, 0xffffffff, 3),
	NP6X_IPS_ST(0xd5a8, 0xffffffff, 3),
	NP6X_IPS_ST(0xd5b0, 0xffffffff, 3),
	NP6X_IPS_ST(0xd5b8, 0xffffffff, 3),
	NP6X_IPS_RMW(0xd780, 0x01ff01ff, 0x000001ff, 3),
	NP6X_IPS_RMW(0xd788, 0x0fff0fff, 0x00000fff, 3),
	NP6X_IPS_RMW(0xd790, 0x03ff03ff, 0x000001ff, 3),
	NP6X_IPS_RMW(0xd798, 0x03ff03ff, 0x03ff03bf, 3),	/* (old & 0xfc00fc00) | 0x03ff03bf */
	NP6X_IPS_RMW(0xd7a0, 0x07ff07ff, 0x07ff027f, 3),
	NP6X_IPS_RMW(0xd7a8, 0x1cff1cff, 0x00ff0007, 3),	/* (old & 0xe300e300) | 0x00ff0007 */
	NP6X_IPS_RMW(0xd7b0, 0x03ff03ff, 0x00ff0007, 3),	/* set = that of 0xd7a8 */
	NP6X_IPS_RMW(0xd7b8, 0x3fff3fff, 0x3fff003f, 3),	/* (old & 0xc000c000) | 0x3fff003f */
	/* 4, 5: the table first, then its control word */
	{ NP6X_IPS_XLT, 0, NP6X_IPS_XLT_VAL, NP6X_IPS_K_XLT, 4 },
	{ NP6X_IPS_XCTRL, NP6X_IPS_ALL, NP6X_IPS_XCTRL_VAL, NP6X_IPS_K_XCTRL, 5 },
	/* 6: xhp */
	NP6X_IPS_RMW(0xd418, 0x00000380, 0, 6),
	NP6X_IPS_RMW(0xd390, 0x00000020, 0, 6),
	NP6X_IPS_RMW(0xd710, 0x00000030, 0, 6),
	NP6X_IPS_RMW(0xd798, 0, 0x00000380, 6),
	NP6X_IPS_RMW(0xd790, 0x00000200, 0, 6),
	NP6X_IPS_RMW(0xd7a8, 0x00000020, 0, 6),
	NP6X_IPS_ST(0xd580, 0xfffffff6, 6),			/* ihp_ctype[0] = -10 */
	NP6X_IPS_ST(0xd588, 0xffffffff, 6),
	NP6X_IPS_ST(0xd590, 0xffffffff, 6),
	NP6X_IPS_ST(0xd598, 0xffffffff, 6),
	NP6X_IPS_ST(0xd5a0, 0xffffffff, 6),
	NP6X_IPS_ST(0xd5a8, 0xffffffff, 6),
	NP6X_IPS_ST(0xd5b0, 0xffffffff, 6),
	NP6X_IPS_ST(0xd5b8, 0xffffffff, 6),
	NP6X_IPS_RMW(0xd4a0, 0, 0x00080000, 6),		/* uesp_minlen bit 19 */
	/* 7: subengine mask 0xf in bits 15:8 and in bits 7:0 */
	NP6X_IPS_RMW(NP6X_IPS_CTRL1, 0x0000ffff, 0x00000f0f, 7),
	/* 8: sn, thpt: low half at zero */
	NP6X_IPS_RMW(NP6X_IPS_SN, 0x0000ffff, 0, 8),
	NP6X_IPS_RMW(NP6X_IPS_THPT, 0x0000ffff, 0, 8),
};
#define NP6X_IPS_E1_N	(sizeof(fnp6x_ips_e1_ops) / sizeof(fnp6x_ips_e1_ops[0]))

/*
 * osw_tun_xlt: 0xf (neutral action) everywhere but the four ipsec vifs
 * 249..252, 0x02, 0x12, 0x22, 0x32 (vif - 249 in the high nibble, low
 * nibble 2); written, each read back, before osw_tun_xlate_ctrl: that
 * control word posed alone cuts the host path.
 */
#define NP6X_IPS_F_STOCKXLT		BIT(2)	/* the four ipsec vifs as below */
#define NP6X_IPS_XLT_STOCK_V0		249u
#define NP6X_IPS_XLT_STOCK_N		4u
#define NP6X_IPS_XLT_STOCK_X		2u
_Static_assert(NP6X_IPS_XLT_STOCK_V0 + NP6X_IPS_XLT_STOCK_N <= 253u, "stockxlt: the vifs reserved for it only");
_Static_assert(((NP6X_IPS_XLT_STOCK_N - 1) << 4 | NP6X_IPS_XLT_STOCK_X) == 0x32u, "stockxlt: [252] = 0x32");

/* the value the IPsec init writes in osw_tun_xlt[i] (e1 flags <flags>) */
static inline u32 fnp6x_ips_xlt_want(unsigned int i, unsigned int flags)
{
	if ((flags & NP6X_IPS_F_STOCKXLT) && i >= NP6X_IPS_XLT_STOCK_V0 &&
	    i - NP6X_IPS_XLT_STOCK_V0 < NP6X_IPS_XLT_STOCK_N)
		return (i - NP6X_IPS_XLT_STOCK_V0) << 4 | NP6X_IPS_XLT_STOCK_X;
	return NP6X_IPS_XLT_VAL;
}

/*
 * (to 4, FortiOS: the index of an
 * outbound SA is its tid_xlt): with ipsec_out_xlt, osw_tun_xlt[id] of an
 * outbound SA gets the entry of its ipsec vif <vif> (low nibble 2 tunnel,
 * high nibble vif - 249, the form of the init) before the SA entry, read
 * back, and its value of before put back at the free. The ids 249..252
 * hold the entries of the four vifs posed by the init: never an SA's then.
 */
_Static_assert(NP6X_IPS_OB_IDS <= NP6X_IPS_XLT_N, "ob_xlt: an outbound id indexes osw_tun_xlt");
static inline bool fnp6x_ips_ob_vif_ok(unsigned int vif)
{
	return vif >= NP6X_IPS_XLT_STOCK_V0 && vif - NP6X_IPS_XLT_STOCK_V0 < NP6X_IPS_XLT_STOCK_N;
}

static inline u32 fnp6x_ips_ob_xlt_val(unsigned int vif)
{
	return fnp6x_ips_ob_vif_ok(vif) ? (vif - NP6X_IPS_XLT_STOCK_V0) << 4 | NP6X_IPS_XLT_STOCK_X :
					  NP6X_IPS_XLT_VAL;
}

/*
 * osw_tun_xlt
 * is looked up by the target LIF of every frame at the OSW egress, so an
 * outbound id with ipsec_out_xlt must never be a LIF that carries traffic:
 * id 1 (the host queue LIF) took the frames sent by the host. FortiOS draws
 * its tid_xlt from the pool of its vifs (np_bma first 4: 0..3 never, and
 * never a vif of its own). Here the LIFs are fixed: 0..31 the driver's
 * (loader 0, host 1, board ports), 32..63 the host sublinks of rx_nq,
 * then the plan of the board (NP6X_PLAN_*): ports from 64, VS, trunks up
 * to 246, 249..252 the ipsec vifs, 253 to 255: an SA with xlt takes an id
 * between the last VS and the first trunk of the board only (40F 201..241,
 * 80F 200..236).
 * With ipsec_out_xlt N the ids are those of an earlier image (1..255): no xlt written.
 */
#define NP6X_IPS_OB_XLT_ID0_MIN		200u	/* the first id an SA with xlt may take: 80F */
#define NP6X_IPS_OB_XLT_ID0_MAX		201u	/* the same, 40F */
static unsigned int fnp6x_ips_xlt_id0 = NP6X_IPS_OB_XLT_ID0_MAX;	/* the board's, set at probe */
#define NP6X_IPS_OB_XLT_ID0		fnp6x_ips_xlt_id0
static unsigned int fnp6x_ips_xlt_end = 237u;	/* the end (excluded) of these ids: the first trunk LIF */
_Static_assert(NP6X_IPS_OB_XLT_ID0_MIN >= 4u, "ob_xlt: ids 0..3 never (np_bma first 4 of FortiOS)");
_Static_assert(NP6X_IPS_OB_XLT_ID0_MAX < NP6X_IPS_XLT_STOCK_V0, "ob_xlt: a pool below the ipsec vifs");

/* the end (excluded) of the outbound ids an SA may take */
static inline unsigned int fnp6x_ips_ob_id_end(bool xlt)
{
	return xlt ? fnp6x_ips_xlt_end : NP6X_IPS_OB_IDS;
}

/* the first outbound id an SA may take */
static inline unsigned int fnp6x_ips_ob_id_start(bool xlt)
{
	return xlt ? NP6X_IPS_OB_XLT_ID0 : 1u;
}

/* may an outbound SA with xlt <xlt> hold id <id>? */
static inline bool fnp6x_ips_ob_id_ok(unsigned int id, bool xlt)
{
	return id >= fnp6x_ips_ob_id_start(xlt) && id < fnp6x_ips_ob_id_end(xlt);
}

/*
 * (fail-closed): may the id of an SA go back to the pool? Only when
 * its entry is back to its value of before (<sa_ret> 0, read back) and no
 * osw_tun_xlt entry is still held for it (<xlt_held>: cleared by a read-back
 * restore only); else the id stays out of use (ips_leak). <hw_fault> is
 * sticky and refuses every later add: the id is released for the counts.
 */
static inline bool fnp6x_ips_id_free_ok(int sa_ret, bool xlt_held, bool hw_fault)
{
	return hw_fault || (!sa_ret && !xlt_held);
}

/*
 * after the DELETE of a session (fnp6x_ips_post, <ret>): may it
 * still be in the engine? Posted (0) is taken as done; -ENODEV, the
 * session engine is not running (stopped, or a fault: every session gone
 * with it). Any other error left it there.
 */
static inline bool fnp6x_ips_sess_left(int ret)
{
	return ret && ret != -ENODEV;
}

/*
 * (osw_tun_xlate): what a pass does with 0x68a0 read <ctrl>, the
 * parameter at <want>, the IPsec init holding the pair (<ips>), ours
 * posed before (<own>). Never touched while the IPsec code holds it; 0
 * posed (table first) only from a control word at 0; ours only put back.
 */
enum { NP6X_OSW_KEEP, NP6X_OSW_POSE, NP6X_OSW_UNDO, NP6X_OSW_HELD, NP6X_OSW_ODD, NP6X_OSW_NR };

static inline int fnp6x_osw_act(int want, u32 ctrl, int ips, int own)
{
	if (ips)
		return NP6X_OSW_HELD;
	if (!want)
		return own ? NP6X_OSW_UNDO : NP6X_OSW_KEEP;
	if (!ctrl)
		return NP6X_OSW_POSE;
	return ctrl == NP6X_IPS_XCTRL_VAL && own ? NP6X_OSW_KEEP : NP6X_OSW_ODD;
}

static inline u32 fnp6x_ips_new(const struct fnp6x_ips_op *op, u32 old)
{
	return (old & ~op->clr) | op->set;
}


/*
 * Reads of this file: the bank 0xd000..0xd0f8 (tunnel managers with their
 * QWA windows), 0xd100..0xd1c0 (pdq), 0xd238..0xd2c0 (control, error
 * counters), 0xd380..0xd7c0 less the ihp_pkey QWA window 0xd500..0xd520,
 * 0x68a0 and the QWA window of osw_tun_xlt 0x6a00..0x6a20. Nothing else:
 * never the RNG / TRNG, PKE / KXP or CP9XLite ranges.
 */
static inline int fnp6x_ips_rd_ok(u32 off)
{
	if (off & 7)
		return 0;
	if (off == NP6X_IPS_XCTRL || (off >= NP6X_IPS_XLT && off <= NP6X_IPS_XLT + 0x20))
		return 1;
	if (off >= 0xd000 && off <= 0xd0f8)
		return 1;
	if (off >= 0xd100 && off <= 0xd1c0)
		return 1;
	if (off >= 0xd238 && off <= 0xd2c0)
		return 1;
	return off >= 0xd380 && off <= 0xd7c0 && !(off >= 0xd500 && off <= 0xd520);
}

/* the offsets an e1 write may name (fnp6x_ips_e1_ops, REG and TUNINFO) */
static inline int fnp6x_ips_e1_off(u32 off)
{
	unsigned int i;

	for (i = 0; i < NP6X_IPS_E1_N; i++)
		if ((fnp6x_ips_e1_ops[i].kind == NP6X_IPS_K_REG ||
		     fnp6x_ips_e1_ops[i].kind == NP6X_IPS_K_TUNINFO) && fnp6x_ips_e1_ops[i].off == off)
			return 1;
	return 0;
}

/* a value with a 0xF nibble, refused in the queue block 0x6000..0x68ff (pdqctl rule) */
static inline int fnp6x_ips_nibble_f(u32 val)
{
	unsigned int i;

	for (i = 0; i < 32; i += 4)
		if (((val >> i) & 0xf) == 0xf)
			return 1;
	return 0;
}


static inline u32 fnp6x_ips_swab32(u32 v)
{
	return (v >> 24) | (v >> 8 & 0xff00u) | (v << 8 & 0xff0000u) | v << 24;
}

static inline u32 fnp6x_ips_rol32(u32 v, unsigned int s)
{
	return v << s | v >> (32 - s);
}

/* SHA-1 compression of one 64-byte block into h[0..4] (FIPS 180-4, 6.1.2) */
static void fnp6x_ips_sha1_blk(u32 *h, const unsigned char *b)
{
	u32 w[16], a = h[0], c1 = h[1], c = h[2], d = h[3], e = h[4], f, k, t;
	unsigned int i;

	for (i = 0; i < 16; i++)
		w[i] = (u32)b[4 * i] << 24 | (u32)b[4 * i + 1] << 16 | (u32)b[4 * i + 2] << 8 | b[4 * i + 3];
	for (i = 0; i < 80; i++) {
		if (i >= 16)
			w[i & 15] = fnp6x_ips_rol32(w[(i + 13) & 15] ^ w[(i + 8) & 15] ^
						    w[(i + 2) & 15] ^ w[i & 15], 1);
		if (i < 20) {
			f = (c1 & c) | (~c1 & d);
			k = 0x5a827999u;
		} else if (i < 40) {
			f = c1 ^ c ^ d;
			k = 0x6ed9eba1u;
		} else if (i < 60) {
			f = (c1 & c) | (c1 & d) | (c & d);
			k = 0x8f1bbcdcu;
		} else {
			f = c1 ^ c ^ d;
			k = 0xca62c1d6u;
		}
		t = fnp6x_ips_rol32(a, 5) + f + e + k + w[i & 15];
		e = d;
		d = c;
		c = fnp6x_ips_rol32(c1, 30);
		c1 = a;
		a = t;
	}
	h[0] += a;
	h[1] += c1;
	h[2] += c;
	h[3] += d;
	h[4] += e;
}

/*
 * e4s: inbound ESP session. Byte 8..11 = SPI (network order), bytes
 * 12..15 = the key word of a flow (protocol 103:96, in_vid 115:104,
 * pid_in 125:116 = the trunk of the input port (its prt2tr entry, not the
 * LIF itself), KEY_VALID 127), byte 0x13 = 0x08 (bit 155), byte 0x14 =
 * 0x0e, act_hqid 191:185 (byte 23) = the host queue modulo the divisor
 * given (none when 0), shp_tmo (bytes 26..27, little endian, 0 unless
 * given: no shaper), bytes 58..61 = 0xffff | trunk << 16 (little endian
 * word, trunk of the output side), bytes 62..63 the VID (big endian, only
 * when given), bytes 64..65 the index of the inbound entry (little endian),
 * bytes 104..127 all ones. Addresses in network order.
 */
#define NP6X_IPS_ESP_PROTO		50u
#define NP6X_IPS_ESP_B13		0x08u
#define NP6X_IPS_ESP_B20		0x0eu
#define NP6X_IPS_ESP_SAIDX		0x40u
#define NP6X_IPS_ESP_OTRK		58u
#define NP6X_IPS_ESP_ONES		104u
#define NP6X_IPS_ESP_LEN		128u
#define NP6X_IPS_ESP_KEY		16u
#define NP6X_IPS_ESP_TRK_MAX		0x3ffu
#define NP6X_IPS_ESP_LIF_RD		255u	/* last prt2tr index read */
#define NP6X_IPS_ESP_R104_N		6u	/* bytes 104..109 of r104 */
#define NP6X_IPS_CLR_DMAC		66u	/* dmac_addr0..5 (e4o, e4i) */

struct fnp6x_ips_esp {
	u32 sip, dip, spi;	/* network order */
	u32 lif, vid, hostq, tmo, said, out_vid;
	u32 trk;		/* pid_in: prt2tr[lif], or given (pid) */
	u32 otrk;		/* bytes 58..61: given (otrk), prt2tr[vif], or trk */
	u32 hq_mod;		/* divisor of act_hqid, 0 none */
	u32 vif;		/* LIF whose prt2tr gives otrk (has_vif) */
	u32 b13, r104;		/* byte 0x13 (has_b13), bytes 104..109 (has_r104) */
	unsigned char has_pid, has_otrk, has_vif, has_hqmod, has_b13, has_r104;
	u32 b20, mtu;		/* byte 0x14 (has_b20), bytes 58..59 (has_mtu) */
	u8 dmac[6];		/* bytes 66..71 (has_dmac) */
	unsigned char has_b20, has_mtu, has_dmac;
	/*
	 * (the entries FortiOS posts):
	 * hq = act_hqid as given (has_hq; NP6X_SSE_HOSTQ is 0, so no
	 * divisor gives 2), b21 = byte 0x15 (has_b21), tun = bytes 64..65
	 * instead of said (has_tun), nsport / ndport = bytes 72..75 (network
	 * order), nsip / ndip = bytes 76..83 (network order), nptr = the
	 * null links of FortiOS (has_nptr: nptr, mc_nptr, mc_tail_ptr all
	 * ones, mc_cnt 0)
	 */
	u32 hq, b21, tun, nsport, ndport, nsip, ndip;
	unsigned char has_hq, has_b21, has_tun, has_nsport, has_ndport, has_nsip, has_ndip, has_nptr;
};

/*
 * the link fields of an entry as FortiOS holds them (
 * every entry): nptr 151:128 (bytes 16..18), mc_nptr 279:256 (bytes
 * 32..34) and mc_tail_ptr 311:288 (bytes 36..38) all ones (null), mc_cnt
 * (byte 35) 0
 */
#define NP6X_IPS_NPTR			16u
#define NP6X_IPS_MC_NPTR		32u
#define NP6X_IPS_MC_TAIL		36u
#define NP6X_IPS_PTR_LEN		3u
#define NP6X_IPS_B21			0x15u	/* act_dfclr 168, act_spat, act_dpat ... */
#define NP6X_IPS_TUN			64u	/* tun_index 527:512 */
#define NP6X_IPS_NEW_PORT		72u	/* new_sport 591:576, new_dport 607:592 */
#define NP6X_IPS_NEW_IP			76u	/* new_sip 639:608, new_dip 671:640 */

static inline void fnp6x_ips_nptr(u8 *e)
{
	memset(e + NP6X_IPS_NPTR, 0xff, NP6X_IPS_PTR_LEN);
	memset(e + NP6X_IPS_MC_NPTR, 0xff, NP6X_IPS_PTR_LEN);
	memset(e + NP6X_IPS_MC_TAIL, 0xff, NP6X_IPS_PTR_LEN);
}


/* act_hqid: the host queue modulo the divisor (0: none), 7 bits */
static inline u32 fnp6x_ips_esp_hq(u32 q, u32 mod)
{
	return (mod ? q % mod : q) & 0x7f;
}

/* act_hqid of e4s / e4o: hq as given, else the host queue modulo the divisor */
static inline u32 fnp6x_ips_esp_act_hq(const struct fnp6x_ips_esp *a)
{
	return a->has_hq ? a->hq & 0x7f : fnp6x_ips_esp_hq(a->hostq, a->hq_mod);
}

static inline void fnp6x_ips_esp_entry(u8 *e, const struct fnp6x_ips_esp *a)
{
	u32 w = NP6X_IPS_ESP_PROTO | (a->vid & 0xfff) << 8 |
		(a->trk & NP6X_IPS_ESP_TRK_MAX) << 20 | 1u << 31;
	u32 o = 0xffffu | (a->otrk & NP6X_IPS_ESP_TRK_MAX) << 16;
	unsigned int i;

	for (i = 0; i < NP6X_IPS_ESP_LEN; i++)
		e[i] = i >= NP6X_IPS_ESP_ONES ? 0xff : 0;
	memcpy(e + 0, &a->sip, 4);
	memcpy(e + 4, &a->dip, 4);
	memcpy(e + 8, &a->spi, 4);
	e[12] = w & 0xff;
	e[13] = (w >> 8) & 0xff;
	e[14] = (w >> 16) & 0xff;
	e[15] = w >> 24;
	e[0x13] = a->has_b13 ? a->b13 & 0xff : NP6X_IPS_ESP_B13;
	for (i = 0; a->has_r104 && i < NP6X_IPS_ESP_R104_N; i++)
		e[NP6X_IPS_ESP_ONES + i] = a->r104 & 0xff;
	e[20] = a->has_b20 ? a->b20 & 0xff : NP6X_IPS_ESP_B20;	/* b20 */
	e[23] = fnp6x_ips_esp_act_hq(a) << 1;	/* hq */
	e[26] = a->tmo & 0xff;
	e[27] = (a->tmo >> 8) & 0xff;
	e[NP6X_IPS_ESP_OTRK] = o & 0xff;
	e[NP6X_IPS_ESP_OTRK + 1] = (o >> 8) & 0xff;
	e[NP6X_IPS_ESP_OTRK + 2] = (o >> 16) & 0xff;
	e[NP6X_IPS_ESP_OTRK + 3] = o >> 24;
	if (a->has_mtu) {	/* mtu in bytes 58..59 instead of 0xffff */
		e[NP6X_IPS_ESP_OTRK] = a->mtu & 0xff;
		e[NP6X_IPS_ESP_OTRK + 1] = (a->mtu >> 8) & 0xff;
	}
	if (a->has_dmac)	/* dmac_addr0..5 as given (act_dmac: b13) */
		memcpy(e + NP6X_IPS_CLR_DMAC, a->dmac, 6);
	if (a->out_vid) {
		e[62] = (a->out_vid >> 8) & 0x0f;
		e[63] = a->out_vid & 0xff;
	}
	e[NP6X_IPS_ESP_SAIDX] = (a->has_tun ? a->tun : a->said) & 0xff;	/* tun */
	e[NP6X_IPS_ESP_SAIDX + 1] = ((a->has_tun ? a->tun : a->said) >> 8) & 0xff;
	if (a->has_b21)		/* byte 0x15 (FortiOS 0x01 = dfclr on the clear return) */
		e[NP6X_IPS_B21] = a->b21 & 0xff;
	if (a->has_nptr)	/* null links of FortiOS */
		fnp6x_ips_nptr(e);
	if (a->has_nsport || a->has_ndport) {	/* new_sport, new_dport (network order) */
		e[NP6X_IPS_NEW_PORT] = (a->nsport >> 8) & 0xff;
		e[NP6X_IPS_NEW_PORT + 1] = a->nsport & 0xff;
		e[NP6X_IPS_NEW_PORT + 2] = (a->ndport >> 8) & 0xff;
		e[NP6X_IPS_NEW_PORT + 3] = a->ndport & 0xff;
	}
	if (a->has_nsip)	/* new_sip (FortiOS ESP-out: the real outer source) */
		memcpy(e + NP6X_IPS_NEW_IP, &a->nsip, 4);
	if (a->has_ndip)	/* new_dip */
		memcpy(e + NP6X_IPS_NEW_IP + 4, &a->ndip, 4);
}

/* 
 * 
 * "vlif <v> [2|3] [base <b>] [xonly] [w0]" registers a test ipsec-vif
 * <v> as the stock LIF and ipsec-vif set-up do,
 * each entry read first (saved), written, read back:
 *   prt2tr[v]      = v (10 bits, QWA 0x6600)
 *   trunkcfg[v]    = 0x1ff07fc0 | (old & 0xe0000001) (QWA 0x6480, 77 bits)
 *   osw_tun_xlt[v] = ((v - base) << 4) | 2 or 3 (QWA 0x6a00, 8 bits)
 * v <= 252 (the test vif - 1 <= 0xfb of ipip_rx_from_ipti); base = the
 * first ipsec-vif ([system+2172] in the stock firmware, not known here),
 * <b> <= v, v - b <= 14: the high nibble never 0xF; default b = v (the
 * first vif of the range: high nibble 0). The low nibble is 2 or 3 only,
 * never 0xF. xonly: osw_tun_xlt[v] alone. Where the 32-bit value of
 * trunkcfg goes in the entry: by default at entry bytes 6..9 (word 1 bits
 * 31:16, word 2 bits 15:0): mtu_v4 = mtu_v6 = 0x3fe0, the form of the host
 * trunks of the stock firmware (NP6X_TRUNK_CFG_MTU_STOCK), bit 0 kept = the
 * valid bit 48; w0: in word 0 (the hash mask), as the table.5
 * writes it ({0x1ff07fc0, 0, 0}); the other bits of the entry kept.
 * "vlif_undo" puts back the three entries as read, in reverse order.
 */
#define NP6X_IPS_VLIF_MAX		252u
#define NP6X_IPS_VLIF_TRK		0x1ff07fc0u
#define NP6X_IPS_VLIF_KEEP		0xe0000001u
#define NP6X_IPS_VLIF_P2T_BITS		0x3ffu		/* prt2tr: trunk_id 9:0 */
#define NP6X_IPS_VLIF_TRK_D2		0x1fffu		/* trunkcfg: 77 bits = d0, d1, d2 12:0 */
#define NP6X_IPS_VLIF_HI_MAX		14u		/* v - base: high nibble, never 0xF */
#define NP6X_IPS_VLIF_P2T		BIT(0)		/* done: prt2tr written */
#define NP6X_IPS_VLIF_TK		BIT(1)		/* done: trunkcfg written */
#define NP6X_IPS_VLIF_XLT		BIT(2)		/* done: osw_tun_xlt written */
#define NP6X_IPS_VLIF_STA		BIT(3)		/* done: iswa_srctgtact written */
#define NP6X_IPS_VLIF_MAC		BIT(4)		/* done: iswa_mac written */

/*
 * (vlif with iswa): with
 * "iswa", vlif also writes, after osw_tun_xlt, the two iswa entries
 * the stock LIF set-up gives an ipsec-vif, srctgtact before
 * iswa_mac as the stock firmware, each from a zeroed buffer (whole entry,
 * nothing of the old one kept), each read first, written, read back
 * (datal, datah):
 *   iswa_srctgtact[v] = bytes 00 00 f0 0f 40 00 02 00, then 8 zeros (QWA 0x4000):
 *                       d0 fwd_tgtp 0xff (bits 29:20), d1 src_act 1 (bits 7:6)
 *                       and tgt_act 1 (bits 18:17) (erratum,
 * wrote d0 0xff000000)
 *   iswa_mac[v]       = byte 0 = 0x01, byte 6 = 0x07, the others 0 (QWA 0x4400)
 * vlif_undo puts them back first (reverse order). Not with xonly.
 */
#define NP6X_IPS_VLIF_SRC_ACT_SHIFT	6		/* d1 bits 7:6 */
#define NP6X_IPS_VLIF_TGT_ACT_SHIFT	17		/* d1 bits 18:17 */
#define NP6X_IPS_VLIF_STA_W0		((u32)NP6X_SWDEV_TGTP_TRUNK << NP6X_SWDEV_TGTP_SHIFT)
#define NP6X_IPS_VLIF_STA_W1		(1u << NP6X_IPS_VLIF_SRC_ACT_SHIFT | 1u << NP6X_IPS_VLIF_TGT_ACT_SHIFT)
_Static_assert(NP6X_IPS_VLIF_STA_W0 == 0x0ff00000u, "srctgtact d0: bytes 00 00 f0 0f");
_Static_assert(NP6X_IPS_VLIF_STA_W1 == 0x00020040u, "srctgtact d1: bytes 40 00 02 00");
#define NP6X_IPS_VLIF_MAC_W0		0x00000001u	/* byte 0 = 0x01 */
#define NP6X_IPS_VLIF_MAC_W1		0x00070000u	/* byte 6 = 0x07 */

/* the iswa entries of "vlif ... iswa": srctgtact <sta>, iswa_mac <mac> */
static inline void fnp6x_ips_vlif_iswa(u32 *sta, u32 *mac)
{
	sta[0] = NP6X_IPS_VLIF_STA_W0;
	sta[1] = NP6X_IPS_VLIF_STA_W1;
	sta[2] = 0;
	sta[3] = 0;
	mac[0] = NP6X_IPS_VLIF_MAC_W0;
	mac[1] = NP6X_IPS_VLIF_MAC_W1;
	mac[2] = 0;
	mac[3] = 0;
}

/* entry <k> handled by this vlif: osw_tun_xlt always, prt2tr / trunkcfg unless xonly, the iswa two with iswa */
static inline int fnp6x_ips_vlif_has(unsigned int k, int xonly, int iswa)
{
	if (k == NP6X_IPS_VLIF_XLT)
		return 1;
	if (k == NP6X_IPS_VLIF_STA || k == NP6X_IPS_VLIF_MAC)
		return iswa;
	return !xonly;
}

static inline int fnp6x_ips_vlif_ok(u32 v, u32 base, u32 x)
{
	return v <= NP6X_IPS_VLIF_MAX && base <= v && v - base <= NP6X_IPS_VLIF_HI_MAX &&
	       (x == 2 || x == 3);
}

static inline u32 fnp6x_ips_vlif_xlt(u32 v, u32 base, u32 x)
{
	return (v - base) << 4 | x;
}

/* trunkcfg[v] written from the entry read <old> (w0: in word 0, else at bytes 6..9) */
static inline void fnp6x_ips_vlif_trk(u32 *d, const u32 *old, int w0)
{
	u32 o, n;

	d[0] = old[0];
	d[1] = old[1];
	d[2] = old[2];
	d[3] = old[3];
	if (w0) {
		d[0] = NP6X_IPS_VLIF_TRK | (old[0] & NP6X_IPS_VLIF_KEEP);
		return;
	}
	o = old[1] >> 16 | old[2] << 16;
	n = NP6X_IPS_VLIF_TRK | (o & NP6X_IPS_VLIF_KEEP);
	d[1] = (old[1] & 0xffffu) | n << 16;
	d[2] = (old[2] & 0xffff0000u) | n >> 16;
}

/* a trunkcfg entry read back: its 77 stored bits */
static inline int fnp6x_ips_vlif_trk_eq(const u32 *a, const u32 *b)
{
	return a[0] == b[0] && a[1] == b[1] && !((a[2] ^ b[2]) & NP6X_IPS_VLIF_TRK_D2);
}

/*
 * The SA entry of direction <dir> (0 in, 192 bytes; 1 out, 128 bytes), in
 * the form the hardware was seen to decrypt and encrypt with:
 * little endian words, network order
 * fields copied as their bytes are in memory.
 *   w0     flags 0xffffaa9d (in) / 0xffffea9d (out) for cbc(aes) 128 with
 *          hmac(sha1); bits 0-2 the cipher and its key length, the
 *          authentication in bits 3, 4, 6 and 8 (below)
 *   w1     SPI, network order
 *   w2     sequence word: 0 in; out: the first sequence number, network
 *          order (the engine sends from it)
 *   w3     replay mask 0x7fffffff
 *   w4-11  AES key area, 32 bytes: the key (16, 24 or 32 bytes, raw)
 *          at its start, the rest 0; its length is in bits 0-2 of w0
 *   w12-16 HMAC-SHA1 inner state (key ^ 0x36), each state word big
 *          endian in memory; w17-21 the outer state (key ^ 0x5c)
 *   w22-23 in: 0x01010101 / 0x02020202; out: outer source / destination
 *   w25    in: ttl 0x3f, action 3 (the clear goes to the host) = 0x3f03;
 *          out: ttl 0xff, action 0 = 0xff00
 *   w26-31 HMAC-SHA256 only: the end of its state area (below)
 *   w32-47 (in only) replay window, 0: nothing received yet
 *
 * Authentication code <ac> (1 hmac(md5), 2 hmac(sha1), 3 hmac(sha256);
 * none for an SA without authentication or with rfc4106(gcm(aes))): the
 * low half of w0 is fnp6x_ips_stock_w0: bits 0-2 the cipher code <ec>, 7,
 * 9, 11, 13 and 15 set, bit 14 out; with authentication bit 4, bit 3 =
 * code 2, bit 6 = code 3; without, bits 6 and 8 for rfc4106 only. The
 * cipher code is the key length for AES (5: 128 bits, 6: 192 bits, 7:
 * 256 bits), whatever the authentication; a wrong length loses the
 * packets without any error counter. cbc(des) 2, cbc(des3_ede) 3. The
 * high half of w0 is 0xffff. Every form below was seen working, both
 * directions, the peer checking the ESP: 0xffffaa9d / 0xffffea9d
 * (AES-128, code 2), 0xffffaa9e (AES-192), 0xffffaa9f (AES-256),
 * 0xffffaad5 / 0xffffaad7 (code 3), 0xffffaa95 (AES-128, code 1),
 * 0xffffaa85 (AES-128 alone).
 *
 * Cipher code 0 encrypts nothing: an entry with it and an authentication
 * code sends the ESP payload in clear, with a valid ICV. No entry is
 * ever written with it (fnp6x_ips_w0_enc). Hence no counter mode
 * (rfc3686(ctr(aes))): no code of the hardware is known for it, and the
 * codes of cbc(aes) make the entry that of cbc(aes). Nor ESP without
 * encryption (ecb(cipher_null)).
 *
 * The HMAC-SHA256 states (8 + 8 words) fill a 64-byte area in two parts,
 * w12-21 (40 bytes, the sha1 area) then w26-31 (24 bytes), the fixed
 * fields w22-25 in between, one state after the other: inner w12-19,
 * outer w20-21 then w26-31, each state word big endian in memory. The
 * ICV is 16 bytes whatever the entry (no length field): hmac(sha256)
 * truncated to anything else than 128 bits is not offloaded.
 *
 * The HMAC-MD5 states (4 + 4 words, 16-byte key) take the places of the
 * sha1 ones: inner w12-15, outer w17-20 (w16 0), each state word little
 * endian in memory (the byte order of an MD5 state).
 *
 * Without authentication (cbc(aes) alone) w12-31 stay 0 and w0 has no
 * bits 6 and 8.
 *
 * rfc4106(gcm(aes)) (ICV 16 bytes, no length field in the entry): the key
 * without its salt in w4-11, the hash key H = AES(key, 0^128) (16 bytes,
 * as computed) in w12-15, the salt (the last 4 bytes of the key) in w16,
 * no state. w0 has the bits 6 and 8 of an SA without authentication and
 * the cipher code of the key length as cbc(aes) (0xffffabc5 / 0xffffebc5
 * for AES-128, 0xffffabc7 for AES-256).
 *
 * cbc(des) and cbc(des3_ede) (cipher codes 2 and 3; with hmac(sha1),
 * hmac(sha256) or hmac(md5) as above): the key (8 or 24 bytes, raw, the
 * three keys of cbc(des3_ede) in their xfrm order) at the start of
 * w4-11, the rest 0 (0xffffaa9a / 0xffffea9a for cbc(des) with
 * hmac(sha1), 0xffffaa9b / 0xffffea9b for cbc(des3_ede)).
 */
#define NP6X_IPS_W_FLAGS_IN		0xffffaa9du
#define NP6X_IPS_W_FLAGS_OUT		0xffffea9du
#define NP6X_IPS_W_REPLAY		0x7fffffffu
#define NP6X_IPS_W_ACT_IN		0x00003f03u
#define NP6X_IPS_W_ACT_OUT		0x0000ff00u
#define NP6X_IPS_W_C88_LO		0x01010101u
#define NP6X_IPS_W_C88_HI		0x02020202u
#define NP6X_IPS_EK_LEN			16u	/* the default cipher: AES-128 */
#define NP6X_IPS_EK_AREA		32u	/* w4-11 */
#define NP6X_IPS_AK_LEN			20u	/* hmac(sha1) key */
#define NP6X_IPS_AK_LEN_SHA256		32u	/* hmac(sha256) key */
#define NP6X_IPS_AK_LEN_MD5		16u	/* hmac(md5) key */
#define NP6X_IPS_ICV_BITS		96u	/* hmac(sha1), hmac(md5) */
#define NP6X_IPS_ICV_BITS_SHA256	128u
#define NP6X_IPS_ICV_BITS_GCM		128u
#define NP6X_IPS_GCM_SALT		4u	/* rfc4106: the last 4 bytes of the key */
#define NP6X_IPS_GCM_H			16u
#define NP6X_IPS_AC_MD5			1u
#define NP6X_IPS_AC_SHA1		2u
#define NP6X_IPS_AC_SHA256		3u
#define NP6X_IPS_AC_NULL		8u	/* no authentication (stock code 0) */
#define NP6X_IPS_AC_GCM			9u	/* rfc4106(gcm(aes)), no authentication code */
#define NP6X_IPS_W_HI			0xffff0000u	/* high half of w0 */
/* cipher codes, bits 0-2 of w0 */
#define NP6X_IPS_EC_MASK		0x7u	/* 0: no encryption, never written */
#define NP6X_IPS_EC_DES			2u	/* cbc(des) */
#define NP6X_IPS_EC_3DES		3u	/* cbc(des3_ede) */
#define NP6X_IPS_EC_AES128		5u	/* AES, 16-byte key */
#define NP6X_IPS_EC_AES192		6u	/* AES, 24-byte key */
#define NP6X_IPS_EC_AES256		7u	/* AES, 32-byte key */
/* cipher of an SA (fnp6x_ips_alg_sel); rfc4106 is told by its code NP6X_IPS_AC_GCM */
#define NP6X_IPS_CI_AES			0u	/* cbc(aes), rfc4106(gcm(aes)) */
#define NP6X_IPS_CI_DES			1u	/* cbc(des) */
#define NP6X_IPS_CI_3DES		2u	/* cbc(des3_ede) */
#define NP6X_IPS_EK_LEN_DES		8u
#define NP6X_IPS_EK_LEN_3DES		24u
/*
 * ipsec_algos: algorithms admitted beyond cbc(aes) 128 + hmac(sha1) 96,
 * each seen working in the forms above; bits 0-5, any combination
 */
#define NP6X_IPS_ALGOS_AES256		BIT(0)	/* AES 192 and 256 */
#define NP6X_IPS_ALGOS_SHA256		BIT(1)	/* hmac(sha256) 128 */
#define NP6X_IPS_ALGOS_MD5		BIT(2)	/* hmac(md5) 96 */
#define NP6X_IPS_ALGOS_NULL		BIT(3)	/* cbc(aes) without authentication */
#define NP6X_IPS_ALGOS_GCM		BIT(4)	/* rfc4106(gcm(aes)), ICV 128 */
#define NP6X_IPS_ALGOS_DES		BIT(5)	/* cbc(des), cbc(des3_ede) */
#define NP6X_IPS_ALGOS_ALL		GENMASK(5, 0)
/* default: the strong ones; MD5, no authentication and DES / 3DES on request */
#define NP6X_IPS_ALGOS_DEF		(NP6X_IPS_ALGOS_AES256 | NP6X_IPS_ALGOS_SHA256 | NP6X_IPS_ALGOS_GCM)
/* fnp6x_ips_alg_sel: refused, whatever ipsec_algos */
#define NP6X_IPS_SEL_NO			(-1)	/* not offloaded (unknown, or not in ipsec_algos) */
#define NP6X_IPS_SEL_CTR		(-2)	/* rfc3686(ctr(aes)): no counter mode */
#define NP6X_IPS_SEL_ICV		(-3)	/* hmac(sha256) not truncated to 128 bits */

struct fnp6x_ips_sa_args {
	u32 spi, sip, dip, seq;		/* bytes as in memory (network order) read as LE words */
	const u8 *ek, *ak;		/* ek_len bytes (rfc4106: then the salt); the key of ac */
	const u8 *gh;			/* rfc4106: H, NP6X_IPS_GCM_H bytes */
	unsigned int ek_len;		/* 8, 16, 24 or 32; 0 = NP6X_IPS_EK_LEN */
	unsigned int ac;		/* NP6X_IPS_AC_*; 0 = NP6X_IPS_AC_SHA1 */
	unsigned int ci;		/* NP6X_IPS_CI_*; 0 = cbc(aes) */
};

static inline u32 fnp6x_ips_le32(const u8 *b)
{
	return b[0] | (u32)b[1] << 8 | (u32)b[2] << 16 | (u32)b[3] << 24;
}

/* the low half of w0 for the cipher code <ec>, code <ac>, bits 6 and 8 without authentication if <x140> (rfc4106) */
static inline u32 fnp6x_ips_stock_w0(unsigned int dir, unsigned int ec, unsigned int ac, int x140)
{
	u32 v = (ec & 0x7u) | 0xa80u | 0xa000u;

	if (ac < NP6X_IPS_AC_NULL)
		v |= BIT(4);
	else if (x140)
		v |= BIT(6) | BIT(8);
	if (ac == NP6X_IPS_AC_SHA1)
		v |= BIT(3);
	if (ac == NP6X_IPS_AC_SHA256)
		v |= BIT(6);
	if (dir)
		v |= BIT(14);
	return v;
}

/* the cipher code (bits 0-2 of w0) of <a>, key of <ek> bytes */
static inline unsigned int fnp6x_ips_ec(const struct fnp6x_ips_sa_args *a, unsigned int ek)
{
	switch (a->ci) {
	case NP6X_IPS_CI_DES:
		return NP6X_IPS_EC_DES;
	case NP6X_IPS_CI_3DES:
		return NP6X_IPS_EC_3DES;
	}
	if (ek == 24)
		return NP6X_IPS_EC_AES192;
	return ek == 32 ? NP6X_IPS_EC_AES256 : NP6X_IPS_EC_AES128;
}

/* w0 of the entry for <a> */
static inline u32 fnp6x_ips_w0(unsigned int dir, const struct fnp6x_ips_sa_args *a)
{
	unsigned int ac = a->ac ? a->ac : NP6X_IPS_AC_SHA1;
	unsigned int ek = a->ek_len ? a->ek_len : NP6X_IPS_EK_LEN;

	if (ac == NP6X_IPS_AC_SHA1 && ek == NP6X_IPS_EK_LEN && a->ci == NP6X_IPS_CI_AES)
		return dir ? NP6X_IPS_W_FLAGS_OUT : NP6X_IPS_W_FLAGS_IN;
	return NP6X_IPS_W_HI | fnp6x_ips_stock_w0(dir, fnp6x_ips_ec(a, ek), ac, ac == NP6X_IPS_AC_GCM);
}

/* <w0> encrypts: a cipher code (bits 0-2) other than 0, the only form ever written */
static inline int fnp6x_ips_w0_enc(u32 w0)
{
	return (w0 & NP6X_IPS_EC_MASK) != 0;
}

static const u32 fnp6x_ips_sha256_k[64] = {
	0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
	0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
	0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
	0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
	0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
	0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
	0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
	0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static inline u32 fnp6x_ips_ror32(u32 v, unsigned int s)
{
	return v >> s | v << (32 - s);
}

/* SHA-256 compression of one 64-byte block into h[0..7] (FIPS 180-4, 6.2.2) */
static void fnp6x_ips_sha256_blk(u32 *h, const unsigned char *b)
{
	u32 w[64], s[8], t1, t2;
	unsigned int i;

	for (i = 0; i < 16; i++)
		w[i] = (u32)b[4 * i] << 24 | (u32)b[4 * i + 1] << 16 | (u32)b[4 * i + 2] << 8 | b[4 * i + 3];
	for (i = 16; i < 64; i++)
		w[i] = w[i - 16] + w[i - 7] +
		       (fnp6x_ips_ror32(w[i - 15], 7) ^ fnp6x_ips_ror32(w[i - 15], 18) ^ w[i - 15] >> 3) +
		       (fnp6x_ips_ror32(w[i - 2], 17) ^ fnp6x_ips_ror32(w[i - 2], 19) ^ w[i - 2] >> 10);
	for (i = 0; i < 8; i++)
		s[i] = h[i];
	for (i = 0; i < 64; i++) {
		t1 = s[7] + (fnp6x_ips_ror32(s[4], 6) ^ fnp6x_ips_ror32(s[4], 11) ^ fnp6x_ips_ror32(s[4], 25)) +
		     ((s[4] & s[5]) ^ (~s[4] & s[6])) + fnp6x_ips_sha256_k[i] + w[i];
		t2 = (fnp6x_ips_ror32(s[0], 2) ^ fnp6x_ips_ror32(s[0], 13) ^ fnp6x_ips_ror32(s[0], 22)) +
		     ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
		s[7] = s[6];
		s[6] = s[5];
		s[5] = s[4];
		s[4] = s[3] + t1;
		s[3] = s[2];
		s[2] = s[1];
		s[1] = s[0];
		s[0] = t1 + t2;
	}
	for (i = 0; i < 8; i++)
		h[i] += s[i];
	for (i = 0; i < 64; i++)
		((volatile u32 *)w)[i] = 0;
}

/* the HMAC-SHA1 state of <ak> for <pad> (0x36 inner, 0x5c outer), big endian words */
static inline void fnp6x_ips_hmac_state(u32 *w, const u8 *ak, unsigned char pad)
{
	unsigned char blk[64];
	u32 h[5] = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u };
	unsigned int i;

	for (i = 0; i < 64; i++)
		blk[i] = (i < NP6X_IPS_AK_LEN ? ak[i] : 0) ^ pad;
	fnp6x_ips_sha1_blk(h, blk);
	for (i = 0; i < 5; i++)
		w[i] = fnp6x_ips_swab32(h[i]);
	for (i = 0; i < 64; i++)
		((volatile unsigned char *)blk)[i] = 0;
}

/* the HMAC-SHA256 state of <ak> for <pad>, in st[0..7] (host order) */
static inline void fnp6x_ips_hmac256_state(u32 *st, const u8 *ak, unsigned char pad)
{
	static const u32 iv[8] = { 0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
				   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u };
	unsigned char blk[64];
	unsigned int i;

	for (i = 0; i < 8; i++)
		st[i] = iv[i];
	for (i = 0; i < 64; i++)
		blk[i] = (i < NP6X_IPS_AK_LEN_SHA256 ? ak[i] : 0) ^ pad;
	fnp6x_ips_sha256_blk(st, blk);
	for (i = 0; i < 64; i++)
		((volatile unsigned char *)blk)[i] = 0;
}

/* word <i> (0..7) of the inner (<s> 0) or outer state of the sha256 area: its entry word */
static inline unsigned int fnp6x_ips_s256_pos(unsigned int s, unsigned int i)
{
	unsigned int n = 8 * s + i;	/* 0..15 in the area */

	return n < 10 ? 12 + n : 26 + (n - 10);
}

/* the HMAC-SHA256 states of <ak> in the entry <w> */
static inline void fnp6x_ips_hmac256_put(u32 *w, const u8 *ak)
{
	u32 st[2][8];
	unsigned int s, i;

	fnp6x_ips_hmac256_state(st[0], ak, 0x36);
	fnp6x_ips_hmac256_state(st[1], ak, 0x5c);
	for (s = 0; s < 2; s++)
		for (i = 0; i < 8; i++)
			w[fnp6x_ips_s256_pos(s, i)] = fnp6x_ips_swab32(st[s][i]);
	for (i = 0; i < 16; i++)
		((volatile u32 *)st)[i] = 0;
}


static const u32 fnp6x_ips_md5_k[64] = {
	0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u,
	0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu, 0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u,
	0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
	0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au,
	0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u,
	0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
	0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
	0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u,
};

/* MD5 compression of one 64-byte block into h[0..3] (RFC 1321, 3.4) */
static void fnp6x_ips_md5_blk(u32 *h, const unsigned char *b)
{
	static const unsigned char r[16] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };
	u32 m[16], a = h[0], c1 = h[1], c = h[2], d = h[3], f, t;
	unsigned int i, g;

	for (i = 0; i < 16; i++)
		m[i] = fnp6x_ips_le32(b + 4 * i);
	for (i = 0; i < 64; i++) {
		if (i < 16) {
			f = (c1 & c) | (~c1 & d);
			g = i;
		} else if (i < 32) {
			f = (d & c1) | (~d & c);
			g = (5 * i + 1) & 15;
		} else if (i < 48) {
			f = c1 ^ c ^ d;
			g = (3 * i + 5) & 15;
		} else {
			f = c ^ (c1 | ~d);
			g = (7 * i) & 15;
		}
		t = d;
		d = c;
		c = c1;
		c1 += fnp6x_ips_rol32(a + f + fnp6x_ips_md5_k[i] + m[g], r[(i >> 4) * 4 + (i & 3)]);
		a = t;
	}
	h[0] += a;
	h[1] += c1;
	h[2] += c;
	h[3] += d;
	for (i = 0; i < 16; i++)
		((volatile u32 *)m)[i] = 0;
}

/* the HMAC-MD5 state of <ak> for <pad>, in st[0..3] (host order) */
static inline void fnp6x_ips_hmacmd5_state(u32 *st, const u8 *ak, unsigned char pad)
{
	unsigned char blk[64];
	unsigned int i;

	st[0] = 0x67452301u;
	st[1] = 0xefcdab89u;
	st[2] = 0x98badcfeu;
	st[3] = 0x10325476u;
	for (i = 0; i < 64; i++)
		blk[i] = (i < NP6X_IPS_AK_LEN_MD5 ? ak[i] : 0) ^ pad;
	fnp6x_ips_md5_blk(st, blk);
	for (i = 0; i < 64; i++)
		((volatile unsigned char *)blk)[i] = 0;
}

/* the HMAC-MD5 states of <ak> in the entry <w>: inner w12-15, outer w17-20 */
static inline void fnp6x_ips_hmacmd5_put(u32 *w, const u8 *ak)
{
	u32 st[2][4];
	unsigned int i;

	fnp6x_ips_hmacmd5_state(st[0], ak, 0x36);
	fnp6x_ips_hmacmd5_state(st[1], ak, 0x5c);
	for (i = 0; i < 4; i++) {
		w[12 + i] = st[0][i];
		w[17 + i] = st[1][i];
	}
	for (i = 0; i < 8; i++)
		((volatile u32 *)st)[i] = 0;
}

/* rfc4106: H (as computed) in w12-15, the salt in w16 */
static inline void fnp6x_ips_gcm_put(u32 *w, const u8 *gh, const u8 *salt)
{
	unsigned int i;

	for (i = 0; i < NP6X_IPS_GCM_H / 4; i++)
		w[12 + i] = fnp6x_ips_le32(gh + 4 * i);
	w[16] = fnp6x_ips_le32(salt);
}

/*
 * The algorithms of an SA against ipsec_algos <algos>: 0 and the key
 * length (*ek, bytes, without the rfc4106 salt), authentication code
 * (*ac) and cipher (*ci) of the entry, or NP6X_IPS_SEL_* (refused).
 * <ename>, <ekbits>: the cipher (or rfc4106 aead) and its key; <aname>
 * (NULL: none, as for an aead), <akbits>, <trunc>: the authentication,
 * its key and ICV bits (an aead: its ICV bits). Default: cbc(aes) 128
 * with hmac(sha1) 96 (20-byte key) only. rfc3686(ctr(aes)) and
 * hmac(sha256) truncated to other than 128 bits are refused first,
 * whatever <algos>: the engine has no form for them.
 */
static inline int fnp6x_ips_alg_sel(const char *ename, unsigned int ekbits, const char *aname,
				    unsigned int akbits, unsigned int trunc, unsigned int algos,
				    unsigned int *ek, unsigned int *ac, unsigned int *ci)
{
	if (!strcmp(ename, "rfc3686(ctr(aes))"))
		return NP6X_IPS_SEL_CTR;
	if (aname && !strcmp(aname, "hmac(sha256)") && trunc != NP6X_IPS_ICV_BITS_SHA256)
		return NP6X_IPS_SEL_ICV;
	*ci = NP6X_IPS_CI_AES;
	if (!strcmp(ename, "cbc(des)") && (algos & NP6X_IPS_ALGOS_DES)) {
		if (ekbits != 8 * NP6X_IPS_EK_LEN_DES)
			return NP6X_IPS_SEL_NO;
		*ci = NP6X_IPS_CI_DES;
	} else if (!strcmp(ename, "cbc(des3_ede)") && (algos & NP6X_IPS_ALGOS_DES)) {
		if (ekbits != 8 * NP6X_IPS_EK_LEN_3DES)
			return NP6X_IPS_SEL_NO;
		*ci = NP6X_IPS_CI_3DES;
	}
	if (!strcmp(ename, "rfc4106(gcm(aes))") && (algos & NP6X_IPS_ALGOS_GCM)) {
		if (aname || trunc != NP6X_IPS_ICV_BITS_GCM || ekbits < 8 * NP6X_IPS_GCM_SALT)
			return NP6X_IPS_SEL_NO;
		ekbits -= 8 * NP6X_IPS_GCM_SALT;
		*ac = NP6X_IPS_AC_GCM;
	} else if (*ci == NP6X_IPS_CI_AES && strcmp(ename, "cbc(aes)")) {
		return NP6X_IPS_SEL_NO;
	} else if (!aname || !strcmp(aname, "digest_null")) {
		if (!(algos & NP6X_IPS_ALGOS_NULL) || akbits || trunc || *ci != NP6X_IPS_CI_AES)
			return NP6X_IPS_SEL_NO;
		*ac = NP6X_IPS_AC_NULL;
	} else if (!strcmp(aname, "hmac(sha1)")) {
		if (akbits != 8 * NP6X_IPS_AK_LEN || trunc != NP6X_IPS_ICV_BITS)
			return NP6X_IPS_SEL_NO;
		*ac = NP6X_IPS_AC_SHA1;
	} else if (!strcmp(aname, "hmac(sha256)") && (algos & NP6X_IPS_ALGOS_SHA256)) {
		if (akbits != 8 * NP6X_IPS_AK_LEN_SHA256)
			return NP6X_IPS_SEL_NO;
		*ac = NP6X_IPS_AC_SHA256;
	} else if (!strcmp(aname, "hmac(md5)") && (algos & NP6X_IPS_ALGOS_MD5)) {
		if (akbits != 8 * NP6X_IPS_AK_LEN_MD5 || trunc != NP6X_IPS_ICV_BITS)
			return NP6X_IPS_SEL_NO;
		*ac = NP6X_IPS_AC_MD5;
	} else {
		return NP6X_IPS_SEL_NO;
	}
	*ek = ekbits / 8;
	if (*ci == NP6X_IPS_CI_DES || *ci == NP6X_IPS_CI_3DES)
		return 0;
	if (ekbits != 8 * NP6X_IPS_EK_LEN &&
	    (!(algos & NP6X_IPS_ALGOS_AES256) || (ekbits != 192 && ekbits != 256)))
		return NP6X_IPS_SEL_NO;
	return 0;
}

/* the cipher key of <a> (<ek> bytes, raw) in w4-11 */
static inline void fnp6x_ips_ek_put(u32 *w, const struct fnp6x_ips_sa_args *a, unsigned int ek)
{
	unsigned int i;

	for (i = 0; i < ek / 4 && i < NP6X_IPS_EK_AREA / 4; i++)
		w[4 + i] = fnp6x_ips_le32(a->ek + 4 * i);
}

static inline void fnp6x_ips_sa_entry(u32 *w, unsigned int dir, const struct fnp6x_ips_sa_args *a)
{
	unsigned int ek = a->ek_len ? a->ek_len : NP6X_IPS_EK_LEN;
	unsigned int i;

	for (i = 0; i < NP6X_IPS_WORDS_MAX; i++)
		w[i] = 0;
	w[0] = fnp6x_ips_w0(dir, a);
	w[1] = a->spi;
	w[2] = dir ? a->seq : 0;
	w[3] = NP6X_IPS_W_REPLAY;
	fnp6x_ips_ek_put(w, a, ek);
	if (a->ac == NP6X_IPS_AC_SHA256) {
		fnp6x_ips_hmac256_put(w, a->ak);
	} else if (a->ac == NP6X_IPS_AC_MD5) {
		fnp6x_ips_hmacmd5_put(w, a->ak);
	} else if (a->ac == NP6X_IPS_AC_GCM) {
		fnp6x_ips_gcm_put(w, a->gh, a->ek + ek);
	} else if (a->ac != NP6X_IPS_AC_NULL) {
		fnp6x_ips_hmac_state(&w[12], a->ak, 0x36);
		fnp6x_ips_hmac_state(&w[17], a->ak, 0x5c);
	}
	w[22] = dir ? a->sip : NP6X_IPS_W_C88_LO;
	w[23] = dir ? a->dip : NP6X_IPS_W_C88_HI;
	w[25] = dir ? NP6X_IPS_W_ACT_OUT : NP6X_IPS_W_ACT_IN;
}

/*
 * Writes the IPsec code may do (np->ips_wr armed under ips_lock): an init
 * register; the QWA command (index below the entry words) and data words
 * of a tunnel manager; its cmd (index below the ids of the direction,
 * tunop 0 or 1); the QWA window of osw_tun_xlt (index below 256);
 * osw_tun_xlate_ctrl 0xc0004444 once the 256 entries read back (<xlt_ok>),
 * or 0 (its reset value, the undo of osw_tun_xlate, e1_undo).
 * Never a value with a 0xF nibble at 0x68a0 other than that one.
 */
static inline int fnp6x_ips_wr_off(u32 off, u32 val, int xlt_ok)
{
	unsigned int dir;

	if (off & 3)
		return 0;
	if (off == NP6X_IPS_XCTRL)
		return (val == NP6X_IPS_XCTRL_VAL && xlt_ok) || !val;
	if (off == NP6X_IPS_XLT)
		return (val & ~NP6X_IPS_QWA_WR) < NP6X_IPS_XLT_N;
	if (off > NP6X_IPS_XLT && off <= NP6X_IPS_XLT + 0x20)
		return !(off & 7);
	for (dir = 0; dir < 2; dir++) {
		u32 w = fnp6x_ips_win(dir);

		if (off == w + NP6X_IPS_QWA_CTRL)
			return (val & ~NP6X_IPS_QWA_WR) < fnp6x_ips_size(dir) / 8;
		if (off == w + NP6X_IPS_QWA_DATAL || off == w + NP6X_IPS_QWA_DATAH ||
		    off == w + NP6X_IPS_QWA_DATAX)
			return 1;
		if (off == w + NP6X_IPS_CMD)
			return (val & ~NP6X_IPS_CMD_RD) < (dir ? NP6X_IPS_OB_IDS : NP6X_IPS_IDS);
	}
	return fnp6x_ips_e1_off(off);
}


/* 
 * the
 * entry of e4i, a clear session whose target is a vif (the return "ofld-R"
 * entry: the reply of a ping, sent to the outbound engine through
 * osw_tun_xlt of that vif). Fields of fnp6x_ips_esp (addresses, pid_in,
 * vid, tmo, ovid, otrk = pid_out, hqmod, b13, said = the index e2 or
 * e3 holds, admission only) and:
 *   bytes 8..11    ICMP (protocol 1): the id then the type, each little
 *                  endian (the swap of the stock builder); else sport then
 *                  dport, network order (as fnp6x_sse_entry4)
 *   byte 12        the protocol, 1 unless given
 *   byte 0x13      0x4e (smac, dmac, tgtv, ttl) unless b13
 *   byte 0x14      0x5e (tunnel branch of the builder) unless b20
 *   byte 22        0x0e for TCP
 *   byte 23        act_hqid << 1: hq, or the host queue modulo hqmod, or 2
 *                  (the qid of the reply side) when neither is given
 *   bytes 26..27   shp_tmo, 50 unless tmo
 *   bytes 58..59   mtu, 0x05f8 unless given (0xffff gives the ESP form
 *                  0xffff | pid_out << 16 of bytes 58..61)
 *   bytes 60..61   pid_out (10 bits, little endian)
 *   bytes 62..63   vtag_out (big endian) when ovid
 *   bytes 64..65   tun_index, 0 unless tun (little endian): the builder
 *                  leaves it 0 for a clear session
 *   bytes 66..71   dmac as given (dmac_addr0..5), 0 unless given
 *   bytes 72..75   new_sport, new_dport: ICMP: the id and the type of the
 *                  opposite direction (0 <-> 8), little endian; else the
 *                  ports, network order; nsport / ndport replace them
 *   bytes 76..83   new_sip, new_dip = sip, dip (no translation)
 *   bytes 104..127 all ones (bytes 104..109 = when given)
 * (the "ICMP-retour" and clear forward entries of FortiOS):
 *   net 1          the two 16-bit fields of 8..11 and 72..75 in network
 *                  order for ICMP too (byte 8 = type, 9 = code, 10..11 =
 *                  the id: the key the engine looks up,.3
 *                  erratum), each <= 0xffff, new_* = the key fields
 *   b21            byte 0x15 (FortiOS 0x01: act_dfclr)
 *   nsip, ndip     bytes 76..83 instead of sip, dip
 *   nptr 1         the null links (fnp6x_ips_nptr)
 */
#define NP6X_IPS_CLR_ICMP		1u
#define NP6X_IPS_CLR_TCP		6u
#define NP6X_IPS_CLR_B13		0x4eu
#define NP6X_IPS_CLR_B20		0x5eu
#define NP6X_IPS_CLR_TCPF		0x0eu
#define NP6X_IPS_CLR_HQ		2u
#define NP6X_IPS_CLR_TMO		50u
#define NP6X_IPS_CLR_MTU		0x05f8u
#define NP6X_IPS_CLR_OUT		60u
#define NP6X_IPS_CLR_NEW		72u

struct fnp6x_ips_clr {
	struct fnp6x_ips_esp k;	/* spi unused (0) */
	u32 proto, sport, dport, tun, hq, nsport, ndport;	/* b20, mtu, dmac: in k */
	unsigned char has_tun, has_hq, has_nsport, has_ndport;
	u32 net;	/* ICMP pair in network order (8 = type, 9 = code, 10..11 = id) */
};

/* the two 16-bit fields of e4i little endian (ICMP of the builder) */
static inline int fnp6x_ips_clr_le(const struct fnp6x_ips_clr *c)
{
	return c->proto == NP6X_IPS_CLR_ICMP && !c->net;
}

/* the ICMP type of the opposite direction: echo reply 0 <-> echo request 8 */
static inline u32 fnp6x_ips_clr_otype(u32 t)
{
	return t == 0 ? 8 : t == 8 ? 0 : t;
}

/* two 16-bit fields: little endian (ICMP) or network order */
static inline void fnp6x_ips_clr_pair(u8 *p, u32 a, u32 b, int icmp)
{
	if (icmp) {
		p[0] = a & 0xff;
		p[1] = (a >> 8) & 0xff;
		p[2] = b & 0xff;
		p[3] = (b >> 8) & 0xff;
	} else {
		p[0] = (a >> 8) & 0xff;
		p[1] = a & 0xff;
		p[2] = (b >> 8) & 0xff;
		p[3] = b & 0xff;
	}
}

/* act_hqid of e4i: hq, the host queue modulo hqmod, or 2 */
static inline u32 fnp6x_ips_clr_hq(const struct fnp6x_ips_clr *c)
{
	if (c->has_hq)
		return c->hq & 0x7f;
	return c->k.has_hqmod ? fnp6x_ips_esp_hq(c->k.hostq, c->k.hq_mod) : NP6X_IPS_CLR_HQ;
}

static inline void fnp6x_ips_clr_entry(u8 *e, const struct fnp6x_ips_clr *c)
{
	const struct fnp6x_ips_esp *a = &c->k;
	int icmp = fnp6x_ips_clr_le(c);	/* net */
	u32 w = (c->proto & 0xff) | (a->vid & 0xfff) << 8 |
		(a->trk & NP6X_IPS_ESP_TRK_MAX) << 20 | 1u << 31;
	u32 mtu = a->has_mtu ? a->mtu : NP6X_IPS_CLR_MTU;
	u32 ns = c->has_nsport ? c->nsport : c->sport;
	u32 nd = c->has_ndport ? c->ndport : icmp ? fnp6x_ips_clr_otype(c->dport) : c->dport;
	unsigned int i;

	for (i = 0; i < NP6X_IPS_ESP_LEN; i++)
		e[i] = i >= NP6X_IPS_ESP_ONES ? 0xff : 0;
	memcpy(e + 0, &a->sip, 4);
	memcpy(e + 4, &a->dip, 4);
	fnp6x_ips_clr_pair(e + 8, c->sport, c->dport, icmp);
	e[12] = w & 0xff;
	e[13] = (w >> 8) & 0xff;
	e[14] = (w >> 16) & 0xff;
	e[15] = w >> 24;
	e[0x13] = a->has_b13 ? a->b13 & 0xff : NP6X_IPS_CLR_B13;
	e[0x14] = a->has_b20 ? a->b20 & 0xff : NP6X_IPS_CLR_B20;
	if (c->proto == NP6X_IPS_CLR_TCP)
		e[22] = NP6X_IPS_CLR_TCPF;
	e[23] = fnp6x_ips_clr_hq(c) << 1;
	e[26] = a->tmo & 0xff;
	e[27] = (a->tmo >> 8) & 0xff;
	e[NP6X_IPS_ESP_OTRK] = mtu & 0xff;
	e[NP6X_IPS_ESP_OTRK + 1] = (mtu >> 8) & 0xff;
	e[NP6X_IPS_CLR_OUT] = a->otrk & 0xff;
	e[NP6X_IPS_CLR_OUT + 1] = (a->otrk >> 8) & 0x03;
	if (a->out_vid) {
		e[62] = (a->out_vid >> 8) & 0x0f;
		e[63] = a->out_vid & 0xff;
	}
	e[NP6X_IPS_ESP_SAIDX] = c->tun & 0xff;
	e[NP6X_IPS_ESP_SAIDX + 1] = (c->tun >> 8) & 0xff;
	if (a->has_dmac)
		memcpy(e + NP6X_IPS_CLR_DMAC, a->dmac, 6);
	fnp6x_ips_clr_pair(e + NP6X_IPS_CLR_NEW, ns, nd, icmp);
	memcpy(e + 76, a->has_nsip ? &a->nsip : &a->sip, 4);	/* nsip, ndip */
	memcpy(e + 80, a->has_ndip ? &a->ndip : &a->dip, 4);
	for (i = 0; a->has_r104 && i < NP6X_IPS_ESP_R104_N; i++)
		e[NP6X_IPS_ESP_ONES + i] = a->r104 & 0xff;
	if (a->has_b21)
		e[NP6X_IPS_B21] = a->b21 & 0xff;
	if (a->has_nptr)
		fnp6x_ips_nptr(e);
}

/*
 * the outbound side.
 *
 * Word 2 of the outbound entry is the sequence counter of the SA: the
 * engine sends from its value and moves it forward. The SPI is word 1,
 * apart. Form 1 (default): the next sequence number of the state
 * (oseq + 1), network order, so a new SA sends from 1 whatever its SPI. Form 0: the SPI itself (the first
 * sequence number sent is the value of the SPI); kept for testing only.
 * Little endian host (arm64), as fnp6x_ips_le32.
 */
static inline u32 fnp6x_ips_ob_w2(u32 spi_le, u32 oseq, unsigned int form)
{
	return form ? fnp6x_ips_swab32(oseq + 1) : spi_le;
}

/*
 * Form 0 starts the counter at the SPI: from an SPI above 0x7fffffff
 * fewer than 2^31 numbers are left before the 32-bit counter wraps
 * (no ESN), after which the peer drops every packet as a replay; such
 * an SA is refused under form 0. Form 1 takes any SPI (<spi> host order).
 */
static inline bool fnp6x_ips_ob_spi_ok(u32 spi, unsigned int form)
{
	return form || spi <= 0x7fffffffu;
}

/* 
 * word 2 read back by tunop 1
 * holds the next sequence number the engine sends, network order (both
 * forms of fnp6x_ips_ob_w2: form 1 swab32(oseq + 1), form 0 the SPI read
 * as little endian). The last number sent is that minus 1; the packets
 * sent since the pose, the difference with word 2 at the pose (a 32-bit
 * difference; form 1 starts at 1, form 0 keeps the SPI below 2^31: the
 * counter does not wrap).
 */
static inline u32 fnp6x_ips_ob_oseq(u32 w2)
{
	return fnp6x_ips_swab32(w2) - 1;
}

static inline u32 fnp6x_ips_ob_sent(u32 w2_pose, u32 w2_now)
{
	return fnp6x_ips_swab32(w2_now) - fnp6x_ips_swab32(w2_pose);
}

/* x->replay.oseq moves forward only (a stale or failed read never takes it back) */
static inline bool fnp6x_ips_seq_after(u32 a, u32 b)
{
	return a - b - 1 < 0x7fffffffu;	/* a - b in 1 .. 2^31 - 1 */
}

/*
 * The outbound counter is 32 bits (no ESN): an SA must stop before it
 * wraps, as xfrm_replay_overflow() does for the stack. Word 2 is read
 * every ipsec_stats_ms at most, so the thresholds leave a wide margin:
 * past NP6X_IPS_SEQ_SOFT (last number sent) a soft expiry asks the key
 * manager for a new SA; past NP6X_IPS_SEQ_HARD the SA expires and its
 * flows leave the engine (2^28 numbers left, minutes at line rate).
 */
#define NP6X_IPS_SEQ_SOFT		0xe0000000u
#define NP6X_IPS_SEQ_HARD		0xf0000000u
enum { NP6X_IPS_SEQ_OK, NP6X_IPS_SEQ_DYING, NP6X_IPS_SEQ_STOP };

static inline int fnp6x_ips_seq_act(u32 oseq)
{
	if (oseq >= NP6X_IPS_SEQ_HARD)
		return NP6X_IPS_SEQ_STOP;
	return oseq >= NP6X_IPS_SEQ_SOFT ? NP6X_IPS_SEQ_DYING : NP6X_IPS_SEQ_OK;
}

/*
 * curlft.bytes of an outbound SA: the clear bytes of the host frames
 * (<hby>, <hpk> frames) are known; a transit frame is encrypted by the
 * engine alone, no per-SA byte counter is read. Each sequence number
 * consumed beyond the host frames is taken at <bmax> bytes (the largest
 * MTU of a port): an upper bound, so a byte limit expires early, never
 * late. <sent> lags the host counts by one read at most.
 */
static inline u64 fnp6x_ips_ob_bytes(u64 hby, u64 hpk, u32 sent, u32 bmax)
{
	return hby + (sent > hpk ? (sent - hpk) * (u64)bmax : 0);
}

/*
 * Byte and packet limits of an offloaded SA. The engine holds no limit of
 * its own known to us: the counts are read back by the work, so a limit
 * is seen one read late at most. Near a limit, the read of that SA comes
 * sooner (fnp6x_ips_lft_plan); the other SAs keep ipsec_stats_ms.
 *
 * Index 0 counts packets, 1 bytes. A rate is per second, measured over
 * NP6X_IPS_LFT_RATE_MS, or sooner once NP6X_IPS_LFT_RATE_PK packets
 * (NP6X_IPS_LFT_RATE_BY bytes) were counted (0: not known: a few
 * frames over a few ms say nothing of a slow flow, many say enough of a
 * fast one). NP6X_IPS_LFT_*PS_MAX is a
 * bound on what the engine can count per second (packets, bytes, above
 * its line rate): a limit closer than ipsec_stats_ms at that rate is
 * read at least as often as it could be reached, whatever the rate seen.
 */
#define NP6X_IPS_LFT_RATE_MS		100u
#define NP6X_IPS_LFT_RATE_PK		32ull
#define NP6X_IPS_LFT_RATE_BY		49152ull
#define NP6X_IPS_LFT_PPS_MAX		4000000ull
#define NP6X_IPS_LFT_BPS_MAX		1250000000ull

/* rate per second of <d> counted over <ms>; 0 below NP6X_IPS_LFT_RATE_MS unless <d> reaches <dmin> */
static inline u64 fnp6x_ips_lft_rate(u64 d, unsigned int ms, u64 dmin)
{
	if (!ms || (ms < NP6X_IPS_LFT_RATE_MS && d < dmin))
		return 0;
	if (d > U64_MAX / 1000)
		return U64_MAX / 1000;
	return div64_u64(d * 1000, ms);
}

/* ms before <cur> reaches <lim> at <rate> per second; U64_MAX: never (no limit, reached, no rate) */
static inline u64 fnp6x_ips_lft_eta(u64 cur, u64 lim, u64 rate)
{
	u64 rem;

	if (lim == U64_MAX || cur >= lim || !rate)
		return U64_MAX;
	rem = lim - cur;
	if (rem > U64_MAX / 1000)
		return U64_MAX;
	return div64_u64(rem * 1000, rate);
}

/*
 * (pure) after a read: ms until the next read of an SA whose counts are
 * <cur> (packets, bytes), its limits <soft> and <hard> (U64_MAX: none,
 * the soft ones no longer pending once <soft_done>), at the <rate> seen.
 * Each pending limit L asks for a read before a quarter of the time it
 * takes at that rate and before it can be reached at the engine's
 * maximum, kept within [floor_ms, st_ms]; st_ms for an SA far from any
 * limit (or none: the period of every SA). *early: at the rate seen, the
 * hard limit would be passed before a next read and the removal of the
 * SA's sessions can come (within 3 floor_ms: the floor, a jiffy, the
 * work's latency and the removal): the caller expires the SA now, a
 * little before its limit, never past it.
 * floor_ms 0: off, st_ms and never early (the read of every period only).
 */
static inline unsigned int fnp6x_ips_lft_plan(const u64 cur[2], const u64 soft[2], const u64 hard[2],
					      const u64 rate[2], bool soft_done, unsigned int floor_ms,
					      unsigned int st_ms, bool *early)
{
	static const u64 lmax[2] = { NP6X_IPS_LFT_PPS_MAX, NP6X_IPS_LFT_BPS_MAX };
	u64 d = st_ms, e, m;
	unsigned int i, k;

	*early = false;
	if (!floor_ms || floor_ms >= st_ms)
		return st_ms;
	for (i = 0; i < 2; i++) {
		for (k = 0; k < 2; k++) {
			u64 lim = k ? hard[i] : soft[i];

			if (!k && soft_done)
				continue;
			if (lim == U64_MAX || cur[i] >= lim)
				continue;
			e = fnp6x_ips_lft_eta(cur[i], lim, rate[i]);
			if (k && e <= 3ull * floor_ms)
				*early = true;
			m = fnp6x_ips_lft_eta(cur[i], lim, lmax[i]);
			d = min(d, min(e / 4, m));
		}
	}
	return (unsigned int)clamp_t(u64, d, floor_ms, st_ms);
}

/*
 * the replay state an SA is added with: a new SA starts from zero;
 * a migrated or re-added one carries its counters and window, which the
 * entry cannot take (the format of the inbound window is not known, word
 * 2 of an outbound entry lags by one read): refused, never restarted.
 */
static inline bool fnp6x_ips_replay_fresh(u32 seq, u32 oseq, bool bitmap)
{
	return !seq && !oseq && !bitmap;
}

/* the inbound index travels in vtag_out of the ESP session (12 bits): kept below */
#define NP6X_IPS_IN_VT_IDS		0x1000u

#define NP6X_IPS_O_B13			0x0eu	/* e4o: smac, dmac, ttl, no snat/dnat */
#define NP6X_IPS_O_HQ			1u	/* act_hqid of e4o and e4i */
#define NP6X_IPS_O_MTU			0x059eu
#define NP6X_IPS_I_B20			0x06u
#define NP6X_IPS_I_B21			0x01u	/* act_dfclr */
#define NP6X_IPS_I_TMO			2000u

/*
 * e4o, the session that takes the looped encrypted frame out (outer
 * addresses as in words 22/23): key = outer source, outer destination,
 * the SPI (network order bytes, as in the ESP header of the looped
 * frame; never word 2, which moves), protocol 50, vtag_in = the index
 * of the outbound entry, pid_in = prt2tr[ipsec-vif]; b13 0x0e, b20 0,
 * act_hqid 1, tun_index 0, mtu 0x059e, null links, the MAC of the next
 * hop, pid_out = prt2tr[wan].
 */
static inline void fnp6x_ips_e4o_fill(struct fnp6x_ips_esp *e, u32 sip, u32 dip, u32 spi, u32 ob,
				      u32 trk_vif, u32 trk_wan, const u8 *dmac)
{
	memset(e, 0, sizeof(*e));
	e->sip = sip;
	e->dip = dip;
	e->spi = spi;
	e->vid = ob;
	e->has_pid = 1;
	e->trk = trk_vif;
	e->has_otrk = 1;
	e->otrk = trk_wan;
	e->has_b13 = 1;
	e->b13 = NP6X_IPS_O_B13;
	e->has_b20 = 1;
	e->b20 = 0;
	e->has_hq = 1;
	e->hq = NP6X_IPS_O_HQ;
	e->has_tun = 1;
	e->tun = 0;
	e->has_mtu = 1;
	e->mtu = NP6X_IPS_O_MTU;
	e->has_nptr = 1;
	e->has_dmac = 1;
	memcpy(e->dmac, dmac, 6);
}

/* the flow of a clear frame: addresses (network order), ports (ICMP: type << 8 | code, id), protocol */
struct fnp6x_ips_fk {
	u32 sip, dip;
	u16 sport, dport;
	u8 proto;
};

#define NP6X_IPS_P_ICMP			BIT(0)	/* ipsec_out_proto: the protocols offloaded */
#define NP6X_IPS_P_TCP			BIT(1)
#define NP6X_IPS_P_UDP			BIT(2)

/* the flow of an IPv4 header (<len> bytes from it): 0, or -1 (no flow: fragment, other protocol) */
static inline int fnp6x_ips_fk_of(const u8 *ip, unsigned int len, struct fnp6x_ips_fk *k)
{
	unsigned int hl;

	if (len < 20 || (ip[0] >> 4) != 4)
		return -1;
	hl = (ip[0] & 0xf) * 4;
	if (hl < 20 || len < hl + 8 || (ip[6] & 0x3f) || ip[7])
		return -1;
	k->proto = ip[9];
	memcpy(&k->sip, ip + 12, 4);
	memcpy(&k->dip, ip + 16, 4);
	k->sport = ip[hl] << 8 | ip[hl + 1];
	if (k->proto == NP6X_IPS_CLR_ICMP)
		k->dport = ip[hl + 4] << 8 | ip[hl + 5];
	else if (k->proto == NP6X_IPS_CLR_TCP || k->proto == 17)
		k->dport = ip[hl + 2] << 8 | ip[hl + 3];
	else
		return -1;
	return 0;
}

/* a flow of a protocol of <mask> (NP6X_IPS_P_*) */
static inline int fnp6x_ips_fk_proto_ok(const struct fnp6x_ips_fk *k, unsigned int mask)
{
	return (k->proto == NP6X_IPS_CLR_ICMP && (mask & NP6X_IPS_P_ICMP)) ||
	       (k->proto == NP6X_IPS_CLR_TCP && (mask & NP6X_IPS_P_TCP)) ||
	       (k->proto == 17 && (mask & NP6X_IPS_P_UDP));
}

/*
 * e4i, the clear session of an outbound flow: key
 * = the 5-tuple of the clear (ICMP: type, code, id in network order, "net
 * 1"), the protocol, pid_in as given (0 for a frame the host sends, Hs1;
 * the trunk of the input port for a forwarded one); b20 0x06, b21 0x01,
 * act_hqid 1, vtag_out = the index of the outbound entry, shp_tmo 2000,
 * mtu 0x059e, null links, dmac as given, pid_out = prt2tr[ipsec-vif]: the
 * hit sends the clear to the outbound engine through osw_tun_xlt.
 */
static inline void fnp6x_ips_e4i_fill(struct fnp6x_ips_clr *c, const struct fnp6x_ips_fk *k,
				      u32 pid_in, u32 ob, u32 trk_vif, const u8 *dmac)
{
	memset(c, 0, sizeof(*c));
	c->k.sip = k->sip;
	c->k.dip = k->dip;
	c->proto = k->proto;
	c->sport = k->sport;
	c->dport = k->dport;
	c->net = 1;
	c->k.has_pid = 1;
	c->k.trk = pid_in;
	c->k.has_otrk = 1;
	c->k.otrk = trk_vif;
	c->k.has_b20 = 1;
	c->k.b20 = NP6X_IPS_I_B20;
	c->k.has_b21 = 1;
	c->k.b21 = NP6X_IPS_I_B21;
	c->k.out_vid = ob;
	c->has_hq = 1;
	c->hq = NP6X_IPS_O_HQ;
	c->k.tmo = NP6X_IPS_I_TMO;
	c->k.has_mtu = 1;
	c->k.mtu = NP6X_IPS_O_MTU;
	c->k.has_nptr = 1;
	c->k.has_dmac = 1;
	memcpy(c->k.dmac, dmac, 6);
}

/*
 * (3): the outbound side offloaded
 * only on request (ipsec_out_offload, test), the xmit guard limited to the
 * frames it is meant for, read-only diagnostics.
 */

/* an SA or a policy of direction out is offloaded only with ipsec_out_offload set */
static inline int fnp6x_ips_out_admit(int is_out, int out_on)
{
	return !is_out || out_on;
}

/* 
 * what fnp6x_xdo_policy_add answers. The NP
 * holds no policy; a policy with a template is admitted as a no-op (in, fwd,
 * out with ipsec_out_offload), one without template (an IKE bypass of
 * strongSwan, a drop shunt) is refused: the NP has no known "allow" or
 * "block" action, and a packet policy of its own would only arm the
 * fail-closed checks (rx_pol_drop, the lf guard) for nothing. The order is the
 * order of the checks of the driver.
 */
#define NP6X_IPS_POL_OK		0
#define NP6X_IPS_POL_DIR	1	/* not in, fwd or out */
#define NP6X_IPS_POL_NOTMPL	2	/* xfrm_nr 0 */
#define NP6X_IPS_POL_OUT	3	/* out with ipsec_out_offload 0 */

static inline int fnp6x_ips_pol_why(int dir_ok, int is_out, int out_on, unsigned int nr)
{
	if (!dir_ok)
		return NP6X_IPS_POL_DIR;
	if (!nr)
		return NP6X_IPS_POL_NOTMPL;
	if (!fnp6x_ips_out_admit(is_out, out_on))
		return NP6X_IPS_POL_OUT;
	return NP6X_IPS_POL_OK;
}

#define NP6X_IPS_ESP			50u
#define NP6X_IPS_VIF_LIF		249u	/* the ipsec-vif (NP6X_IPS_VIF of the driver) */

/*
 * An IPv4 header (<len> bytes from it) already encrypted by the software:
 * ESP (every fragment carries the protocol). Its leaving in that form is
 * no leak: fnp6x_xdo_offload_ok never admits an ESP frame (no flow key),
 * so the clear of an offloaded SA is never ESP. ESP in UDP (NAT-T) is
 * not told from a clear UDP flow by its header: see fnp6x_ips_natt_of.
 */
static inline int fnp6x_ips_enc_of(const u8 *ip, unsigned int len)
{
	return len >= 20 && (ip[0] >> 4) == 4 && ip[9] == NP6X_IPS_ESP;
}

#define NP6X_IPS_UDP			17u
#define NP6X_IPS_NATT_LEN		36u	/* IPv4 20, UDP 8, SPI 4, sequence number 4 */

/*
 * ESP in UDP (RFC 3948) the way the software output of an SA leaves:
 * the 20-byte IPv4 header xfrm4 builds, no fragment, UDP, room for the
 * SPI and the sequence number (a NAT keepalive is one byte), a non-zero
 * SPI (zero is the non-ESP marker of IKE). Its shape only, never a proof:
 * a clear UDP flow can look the same. Addresses, ports and SPI as read,
 * network order. 0 when shaped so.
 */
struct fnp6x_ips_natt {
	u32 sip, dip, spi;
	u16 sport, dport;
};

static inline int fnp6x_ips_natt_of(const u8 *ip, unsigned int len, struct fnp6x_ips_natt *n)
{
	if (len < NP6X_IPS_NATT_LEN || ip[0] != 0x45 || (ip[6] & 0x3f) || ip[7] ||
	    ip[9] != NP6X_IPS_UDP || (ip[24] << 8 | ip[25]) < NP6X_IPS_NATT_LEN - 20)
		return -1;
	memcpy(&n->spi, ip + 28, 4);
	if (!n->spi)
		return -1;
	memcpy(&n->sip, ip + 12, 4);
	memcpy(&n->dip, ip + 16, 4);
	memcpy(&n->sport, ip + 20, 2);
	memcpy(&n->dport, ip + 22, 2);
	return 0;
}

/*
 * The SA the SAD holds for the SPI and destination of such a frame, as
 * fnp6x_ips_skb_natt reads it: valid, not offloaded at all (software
 * output: no xso), not an inbound SA, IPv4, ESP in UDP, and its outer
 * addresses and encapsulation ports. Same byte order as the frame.
 */
struct fnp6x_ips_natt_sa {
	u32 sip, dip;
	u16 sport, dport;
	u8 valid, sw, out, inet, udp;
};

/*
 * The proof that a marked frame is the ESP in UDP of a software SA: the
 * SAD names, for its SPI and destination, a live software SA that sends
 * ESP in UDP from that address and those ports to that destination.
 */
static inline int fnp6x_ips_natt_sw(const struct fnp6x_ips_natt *n, const struct fnp6x_ips_natt_sa *s)
{
	return s->valid && s->sw && s->out && s->inet && s->udp &&
	       s->sip == n->sip && s->dip == n->dip &&
	       s->sport == n->sport && s->dport == n->dport;
}

/*
 * A marked frame (<xf>, outbound SAs offloaded) without a flow, <natt>
 * what fnp6x_ips_skb_natt answers (-1 not shaped, 0 shaped but not
 * proven, 1 proven): passed when proven, else dropped.
 */
enum { NP6X_IPS_NOF_PASS, NP6X_IPS_NOF_NATT, NP6X_IPS_NOF_DROP };

static inline int fnp6x_ips_tx_noflow(int xf, int natt)
{
	if (!xf)
		return NP6X_IPS_NOF_PASS;
	return natt > 0 ? NP6X_IPS_NOF_NATT : NP6X_IPS_NOF_DROP;
}

enum { NP6X_IPS_TX_PASS, NP6X_IPS_TX_LOOKUP, NP6X_IPS_TX_BAD };

/*
 * The xmit guard before its flow lookup. <xf>: IPSKB_XFRM_TRANSFORMED, set
 * by xfrm_output for a software SA as well: it marks a clear frame of an
 * offloaded SA only once an outbound SA was offloaded (<on>, sticky: frames
 * may still be queued after the last one is freed); <ofn> flows
 * known; <fk> 0 when the frame has a flow (fnp6x_ips_fk_of); <enc> already
 * encrypted (fnp6x_ips_enc_of). A marked frame with a flow key is looked
 * up; without a flow, only the ESP in UDP of a software SA passes
 * (fnp6x_ips_tx_noflow).
 */
static inline int fnp6x_ips_tx_pre(int xf, unsigned int on, unsigned int ofn, int fk, int enc)
{
	xf = xf && on && !enc;
	if (!xf && !ofn)
		return NP6X_IPS_TX_PASS;
	if (fk || enc)
		return xf ? NP6X_IPS_TX_BAD : NP6X_IPS_TX_PASS;
	return NP6X_IPS_TX_LOOKUP;
}

/*
 * Diagnostics, reads only, all of them read by an earlier image (874983401ed, its
 * e4c snapshot and its e0 table) and inside fnp6x_ips_rd_ok: error
 * counters, control status, sn / thpt, events of the two tunnel managers,
 * packet / byte counters of their queues (ipdq / opdq), the check debug
 * words of the two parsers (ihp, xhp = ihp_ctrlx). Nothing else.
 */
struct fnp6x_ips_rd {
	u32 off;
	const char *name;
};

static const struct fnp6x_ips_rd fnp6x_ips_diag_rd[] = {
	{ 0xd280, "dbg_ob_qerrcnt" }, { 0xd288, "dbg_ob_saerrcnt" },
	{ 0xd290, "dbg_ob_freezcnt" }, { 0xd298, "dbg_ib_qerrcnt" },
	{ 0xd2a0, "dbg_ib_saerrcnt" }, { 0xd2a8, "dbg_ib_freezcnt" },
	{ 0xd2b0, "dbg_ib_lenerrcnt" }, { 0xd2b8, "dbg_ib_rplerrcnt" },
	{ 0xd2c0, "dbg_ib_hmacerrcnt" },
	{ 0xd248, "ctrl/status" }, { 0xd250, "ctrl/sn" }, { 0xd258, "ctrl/thpt" },
	{ 0xd068, "itunmgr/dbg_evc0" }, { 0xd070, "itunmgr/dbg_evc1" },
	{ 0xd0e8, "otunmgr/dbg_evc0" }, { 0xd0f0, "otunmgr/dbg_evc1" },
	{ 0xd100, "ipdq/wpcnt" }, { 0xd108, "ipdq/rpcnt" }, { 0xd110, "ipdq/wbcnt" },
	{ 0xd118, "ipdq/rbcnt" },
	{ 0xd180, "opdq/wpcnt" }, { 0xd188, "opdq/rpcnt" }, { 0xd190, "opdq/wbcnt" },
	{ 0xd198, "opdq/rbcnt" },
	{ 0xd3a0, "ihp_ctrl/debug_l3chk" }, { 0xd3a8, "ihp_ctrl/debug_l4chk" },
	{ 0xd720, "ihp_ctrlx/debug_l3chk" }, { 0xd728, "ihp_ctrlx/debug_l4chk" },
};
#define NP6X_IPS_DIAG_N	(sizeof(fnp6x_ips_diag_rd) / sizeof(fnp6x_ips_diag_rd[0]))

/*
 * The key log of the session engine and its search counters, inside the
 * range the production file np6xlite/sse reads (0xc400..0xc6b0): srhtot,
 * srhhit, dbg_klctrl (never written: the hardware latches the last key it
 * looked up while its trig_cnt is not 0), dbg_kldw_0..9.
 */
#define NP6X_IPS_KL_SRHTOT		0xc470u
#define NP6X_IPS_KL_SRHHIT		0xc478u
#define NP6X_IPS_KL_CTRL		0xc660u
#define NP6X_IPS_KL_DW0			0xc668u
#define NP6X_IPS_KL_DWN			10u
#define NP6X_IPS_KL_W			(3u + NP6X_IPS_KL_DWN)
#define NP6X_IPS_KL_FIRST		0xc400u
#define NP6X_IPS_KL_LAST		0xc6b0u

/* offset of word <i> of a key log sample: srhtot, srhhit, klctrl, kldw_0..9 */
static inline u32 fnp6x_ips_kl_off(unsigned int i)
{
	if (i == 0)
		return NP6X_IPS_KL_SRHTOT;
	if (i == 1)
		return NP6X_IPS_KL_SRHHIT;
	return i == 2 ? NP6X_IPS_KL_CTRL : NP6X_IPS_KL_DW0 + (i - 3) * 8;
}

/* the journal: e4i posted (E), frame of the host passed and sampled (T), dropped by the guard (D) */
#define NP6X_IPS_KL_N			64u
#define NP6X_IPS_KL_BUDGET		32u	/* T / D entries at probe, re-armed by a write */
enum { NP6X_IPS_KLD_NOFLOW = 1, NP6X_IPS_KLD_STATE, NP6X_IPS_KLD_BAD };
/* E entries: the e4i of a flow of the host (pid_in prt2tr[249]) or of a transit flow */
enum { NP6X_IPS_KLE_HOST = 1, NP6X_IPS_KLE_TR };

struct fnp6x_ips_kle {
	unsigned long t;		/* jiffies */
	u32 seq;
	char kind;
	u8 why;				/* D: NP6X_IPS_KLD_*; T: NP6X_IPS_MW_* */
	struct fnp6x_ips_fk k;
	u32 pid, ob;			/* E: pid_in used, outbound entry */
	int ret;			/* E: post */
	u32 us;				/* T: microseconds from the xmit to the sample */
	u8 key[NP6X_IPS_ESP_KEY];	/* E: the key the driver computed */
	u32 w0[2];			/* T: srhtot, srhhit at the xmit */
	u32 w[NP6X_IPS_KL_W];		/* T: the sample (fnp6x_ips_kl_off) */
};

struct fnp6x_ips_kl {
	struct fnp6x_ips_kle e[NP6X_IPS_KL_N];
	u32 head;			/* entries written */
	u32 left;			/* T / D entries still taken */
};

/* the next entry (the oldest overwritten), cleared, numbered from 1 */
static inline struct fnp6x_ips_kle *fnp6x_ips_kl_next(struct fnp6x_ips_kl *l, char kind)
{
	struct fnp6x_ips_kle *e = &l->e[l->head % NP6X_IPS_KL_N];

	memset(e, 0, sizeof(*e));
	e->seq = ++l->head;
	e->kind = kind;
	return e;
}

/* index of the first entry still held */
static inline u32 fnp6x_ips_kl_first(const struct fnp6x_ips_kl *l)
{
	return l->head > NP6X_IPS_KL_N ? l->head - NP6X_IPS_KL_N : 0;
}

/* one T / D entry more allowed: takes it from the budget */
static inline int fnp6x_ips_kl_take(struct fnp6x_ips_kl *l)
{
	if (!l->left)
		return 0;
	l->left--;
	return 1;
}

/* a write of the journal file: "<n>" (0..NP6X_IPS_KL_N) clears it and allows n T / D entries; -1 otherwise */
static inline int fnp6x_ips_kl_arm(struct fnp6x_ips_kl *l, unsigned int n)
{
	if (n > NP6X_IPS_KL_N)
		return -1;
	memset(l, 0, sizeof(*l));
	l->left = n;
	return 0;
}

/*
 * ipsec_out_txlif (the stock firmware
 * hands the clear to the engine through the ipsec-vif, its "clear out"
 * entry keyed by pid_in = prt2tr[249] entry (3)). The pid_in of
 * the e4i of a flow: prt2tr[249] (<trk_vif>) in that mode, else
 * ipsec_out_pid.
 */
static inline u32 fnp6x_ips_e4i_pid(int txlif, u32 out_pid, u32 trk_vif)
{
	return (txlif ? trk_vif : out_pid) & NP6X_IPS_ESP_TRK_MAX;
}

/*
 * Destination of a frame of an offloaded flow in the host tag: the port
 * (<port_lif>, TCI as computed) or, in txlif mode, the ipsec-vif with the
 * index of the outbound entry <ob> as TCI (below 256: 12 bits).
 */
static inline void fnp6x_ips_tx_dst(int txlif, u32 ob, unsigned int *lif, u16 *tci)
{
	if (!txlif)
		return;
	*lif = NP6X_IPS_VIF_LIF;
	*tci = ob & 0xfff;
}

/*
 * a frame of a flow goes to the ipsec-vif when its e4i is in the
 * engine (<on>), or, for a flow of ipsec_out_miss_test (<miss>, its e4i
 * never posted), while it waits (<pend>) once the e4o of its SA is posted
 * (<sess>): the test setup measures a miss with everything else in place.
 * (prevention): never without
 * the e4o of its SA (<sess>), whatever the state of the flow; only
 * <nosess> (ipsec_out_miss_nosess, DEBUG builds, test only) lets a miss
 * flow go to LIF 249 without it, to produce the true miss.3.
 */
static inline int fnp6x_ips_of_go(int on, int pend, int miss, int sess, int nosess)
{
	if (miss)
		return pend && (sess || nosess);
	return on && sess;
}

/*
 * Frames of an outbound flow whose clear session is not yet in the engine
 * (PEND, posted by the work) are held by the driver, as the neighbour
 * layer holds frames while an address resolves: at most <hold> per flow
 * (ipsec_out_hold, capped at NP6X_IPS_OF_QFLOW) and NP6X_IPS_OF_QALL in
 * all, each for NP6X_IPS_OF_QTMO at most. The work sends them to the
 * ipsec-vif, in order, once the flow is ON; it drops them (counted) when
 * they expire or the flow can no longer go. A held frame never reaches a
 * port: no clear leaves.
 */
#define NP6X_IPS_OF_QFLOW		64u
#define NP6X_IPS_OF_QALL		256u
#define NP6X_IPS_OF_QTMO_MS		2000u

enum { NP6X_IPS_TXQ_PASS, NP6X_IPS_TXQ_HOLD, NP6X_IPS_TXQ_FULL, NP6X_IPS_TXQ_DROP };

/*
 * xmit guard, a frame of a known flow of the host: <go> its flow may send
 * now (fnp6x_ips_of_go, SA not deleted, no fault, no VLAN tag), <pend> the
 * flow is PEND, <miss> an ipsec_out_miss_test flow (never held), <fit> the
 * frame could go (SA not deleted, no fault, no VLAN tag), <held> frames of
 * the flow are held or being sent by the work (a frame behind them waits
 * its turn), <qlen> held by the flow, <qn> held in all.
 */
static inline int fnp6x_ips_of_txq(int go, int pend, int miss, int fit, int held,
				   unsigned int qlen, unsigned int qn, unsigned int hold)
{
	if (miss)
		return go ? NP6X_IPS_TXQ_PASS : NP6X_IPS_TXQ_DROP;
	if (go && !held)
		return NP6X_IPS_TXQ_PASS;
	if (!(go || (pend && fit)) || !hold)
		return NP6X_IPS_TXQ_DROP;
	if (hold > NP6X_IPS_OF_QFLOW)
		hold = NP6X_IPS_OF_QFLOW;
	return qlen < hold && qn < NP6X_IPS_OF_QALL ? NP6X_IPS_TXQ_HOLD : NP6X_IPS_TXQ_FULL;
}

/* xdo_dev_offload_ok: a frame of a PEND flow goes on to the xmit guard, which holds it */
static inline int fnp6x_ips_ok_hold(int go, int pend, int miss, unsigned int hold)
{
	return go || (pend && !miss && hold);
}

/* a frame held since <t> (jiffies) is expired at <now>, <tmo> jiffies later (wraps as time_after) */
static inline int fnp6x_ips_q_old(unsigned long now, unsigned long t, unsigned long tmo)
{
	return (long)(t + tmo - now) < 0;
}

enum { NP6X_IPS_QS_SEND, NP6X_IPS_QS_WAIT, NP6X_IPS_QS_TMO, NP6X_IPS_QS_PURGE };

/*
 * the work, the oldest frame held by a flow: all dropped when the flow
 * cannot go any more (neither <go> nor <pend> with <fit>: DEL, SA deleted,
 * fault), the frame dropped when expired (<old>, also behind a full ring),
 * else sent when the flow may go (<go>, as at the guard) or kept while it
 * is PEND.
 */
static inline int fnp6x_ips_q_step(int go, int pend, int fit, int old)
{
	if (!go && (!pend || !fit))
		return NP6X_IPS_QS_PURGE;
	if (old)
		return NP6X_IPS_QS_TMO;
	return go ? NP6X_IPS_QS_SEND : NP6X_IPS_QS_WAIT;
}

/*
 * (test, true miss
 * at LIF 249: srhtot +2 srhhit +0 per frame, never +1 / +0): the T sample
 * of a frame handed to LIF 249 shows a true miss of the session engine
 * when the search counter moved (one look-up or more) and the hit counter
 * did not (srhtot +n with n >= 1, srhhit +0). A hit of the e4o is +1 / +1
 * (+n / +m with m >= 1 when other look-ups ran in the window: not a miss),
 * a frame never looked up +0 / +0 (not judged). <tot0>/<hit0> at the
 * xmit, <tot>/<hit> NP6X_IPS_KL_US later (32-bit counters: differences
 * modulo 2^32). A miss of another flow in the window while this one was
 * not looked up reads as a miss too (test): a candidate
 * only, judged by fnp6x_ips_mw_judge.
 */
static inline int fnp6x_ips_kl_miss(u32 tot0, u32 hit0, u32 tot, u32 hit)
{
	return tot != tot0 && hit == hit0;
}

/*
 * (test: under TCP and offloaded transit, samples of
 * healthy flows read +n / +0 too, the global counters moved by the misses
 * of other look-ups in the window; their flows were put DEL and their
 * frames refused while posed again). The key log latches the key of the
 * last look-up: on the true miss at LIF 249 (test A/B, 45 samples of 45)
 * its words 0 and 1 are the local and peer addresses of the SA of the
 * flow; on every +n / +0 sample of a healthy flow under load (49 of 49) a
 * clear tuple. A sample is judged on a snapshot <s> = srhtot, srhhit,
 * kldw_0, kldw_1 read twice, NP6X_IPS_MW_DLY_US apart, <stable> when both
 * readings agree: no look-up counted nor latched in between, no key torn
 * between two look-ups, and the look-ups the first reading counts have
 * latched their key by then (if one look-up updates its counters and its
 * key within NP6X_IPS_MW_DLY_US): the key is that of the last look-up the
 * counters show. +0 / +0 not judged (NONE), a hit in the window (HIT;
 * HITK when the last look-up was keyed by the SA of the flow), +n / +0
 * whose last look-up was keyed by another key
 * (OTHER: not ours, never DEL), +n / +0 keyed by the addresses of the SA
 * of the flow, <sa> and <da> as the key log holds them (MISS). Not stable:
 * UNSTABLE, never DEL (a true miss is never sent in clear: back to the
 * host by the vif, A; the next sample judges again).
 */
enum { NP6X_IPS_MW_NONE, NP6X_IPS_MW_HIT, NP6X_IPS_MW_OTHER, NP6X_IPS_MW_UNSTABLE, NP6X_IPS_MW_MISS, NP6X_IPS_MW_HITK };
#define NP6X_IPS_MW_S			4u	/* srhtot, srhhit, kldw_0, kldw_1 */
#define NP6X_IPS_MW_DLY_US		2u	/* between the two readings: longer than one look-up */

/* offset of word <i> of the snapshot of a sample: srhtot, srhhit, kldw_0, kldw_1 */
static inline u32 fnp6x_ips_mw_off(unsigned int i)
{
	return fnp6x_ips_kl_off(i < 2 ? i : i + 1);
}

static inline int fnp6x_ips_mw_judge(u32 tot0, u32 hit0, const u32 *s, int stable, u32 sa, u32 da)
{
	if (!stable)
		return NP6X_IPS_MW_UNSTABLE;
	if (!fnp6x_ips_kl_miss(tot0, hit0, s[0], s[1])) {
		if (s[0] == tot0 && s[1] == hit0)
			return NP6X_IPS_MW_NONE;
		return s[2] == sa && s[3] == da ? NP6X_IPS_MW_HITK : NP6X_IPS_MW_HIT;
	}
	return s[2] == sa && s[3] == da ? NP6X_IPS_MW_MISS : NP6X_IPS_MW_OTHER;
}

/*
 * the flow is put DEL at its <need>-th MISS with no HITK between
 * (0 counts as 1): a MISS adds one to its count <*n> (saturated), a HITK
 * clears it (a hit whose last look-up was keyed by its SA: the SA is
 * sound), HIT (maybe the hit of another flow), OTHER, NONE and UNSTABLE
 * leave it. True: put it DEL now.
 */
static inline int fnp6x_ips_mw_strike(unsigned char *n, int mw, unsigned int need)
{
	if (mw == NP6X_IPS_MW_HITK)
		*n = 0;
	if (mw != NP6X_IPS_MW_MISS)
		return 0;
	if (*n < 255)
		(*n)++;
	return *n >= (need ? need : 1);
}

/*
 * transit: the flow of the original tuple of a conntrack, as
 * fnp6x_ips_fk_of reads it from the frame (addresses as in the header;
 * ports in host order; ICMP: type << 8 | code, then the id). 0, or -1 for
 * another protocol.
 */
static inline int fnp6x_ips_fk_tuple(struct fnp6x_ips_fk *k, u8 proto, u32 sip, u32 dip, u16 sport,
				     u16 dport, u8 type, u8 code, u16 id)
{
	k->proto = proto;
	k->sip = sip;
	k->dip = dip;
	if (proto == NP6X_IPS_CLR_ICMP) {
		k->sport = type << 8 | code;
		k->dport = id;
	} else if (proto == NP6X_IPS_CLR_TCP || proto == 17) {
		k->sport = sport;
		k->dport = dport;
	} else {
		return -1;
	}
	return 0;
}

/* why a conntrack is not offloaded in transit (0: it is) */
enum { NP6X_IPS_TR_OK, NP6X_IPS_TR_SA, NP6X_IPS_TR_OFF, NP6X_IPS_TR_NAT, NP6X_IPS_TR_PROTO,
       NP6X_IPS_TR_PORT };

/*
 * <sa>: its outbound SA offloaded, known, not deleted (refused always
 * otherwise, as before); <out_on>: ipsec_out_offload; <nat>: a NAT the
 * engine would not apply; <proto_ok>: a flow of ipsec_out_proto; <port>:
 * entering by one of our ports.
 */
static inline int fnp6x_ips_tr_why(int out_on, int sa, int nat, int proto_ok, int port)
{
	if (!sa)
		return NP6X_IPS_TR_SA;
	if (!out_on)
		return NP6X_IPS_TR_OFF;
	if (nat)
		return NP6X_IPS_TR_NAT;
	if (!proto_ok)
		return NP6X_IPS_TR_PROTO;
	return port ? NP6X_IPS_TR_OK : NP6X_IPS_TR_PORT;
}

/* ipsec_out_pid: a trunk number, 0..NP6X_IPS_ESP_TRK_MAX */
static inline int fnp6x_ips_pid_ok(unsigned int v)
{
	return v <= NP6X_IPS_ESP_TRK_MAX;
}

/*
 * Host TCP traffic: a GSO skb of a flow through an
 * offloaded outbound SA (GRO of lan1, forwarded). xdo_dev_offload_ok
 * accepts it only when the port announces no hardware segmentation
 * (<hw_gso> = its features & NETIF_F_GSO_MASK, 0 on our ports): the core
 * then segments it in validate_xmit_skb (skb_gso_segment, cb with IPCB
 * and dst copied to each segment) before ndo_start_xmit, and each segment
 * meets fnp6x_ips_tx as a frame of its own (posted to LIF 249, or
 * dropped). A GSO skb that still reaches fnp6x_ips_tx with the mark of an
 * offloaded SA is dropped: never posted whole, never sent in the clear.
 */
#define NP6X_IPS_GSO_NONE	0	/* not GSO */
#define NP6X_IPS_GSO_SEG	1	/* GSO, segmented by the core before xmit */
#define NP6X_IPS_GSO_REF	2	/* GSO refused (hardware segmentation announced) */

static inline int fnp6x_ips_ok_gso(int gso, u64 hw_gso)
{
	if (!gso)
		return NP6X_IPS_GSO_NONE;
	return hw_gso ? NP6X_IPS_GSO_REF : NP6X_IPS_GSO_SEG;
}

/* true when fnp6x_ips_tx drops the frame as GSO (<xf>: mark of an offloaded SA seen) */
static inline int fnp6x_ips_tx_gso(int xf, int gso)
{
	return xf && gso;
}

/* 
 * scope of the xfrm check of lf_mode (fnp6x_lf_xfrm).
 * A socket policy (policy_count[XFRM_POLICY_MAX + dir]: charon's IKE
 * bypass, 4 sockets x in/out = 8) binds its local socket only, and
 * xfrm_lookup without a socket leaves at once when no global outbound
 * policy exists (policy_count[XFRM_POLICY_OUT] == 0, xfrm_policy.c
 * "To accelerate a bit"): a conntrack with no local end is then never
 * transformed. Up to an earlier image any socket policy refused every routed
 * conntrack "xfrm". <out>, <out_sk>: the two counts; <local>: a source of
 * the conntrack is a local address (only looked at for out 0, out_sk > 0).
 */
#define NP6X_LF_XS_NONE		0	/* no policy can take it: offered as without IPsec */
#define NP6X_LF_XS_REF		1	/* refused "xfrm": a local end beside socket policies */
#define NP6X_LF_XS_LOOK		2	/* a global outbound policy: route + xfrm_lookup (scope) */

static inline int fnp6x_lf_xfrm_scope(unsigned int out, unsigned int out_sk, int local)
{
	if (out)
		return NP6X_LF_XS_LOOK;
	if (!out_sk)
		return NP6X_LF_XS_NONE;
	return local ? NP6X_LF_XS_REF : NP6X_LF_XS_NONE;
}

/*
 * lf_xfrm_sel, a
 * routed conntrack offered in clear beside IPsec when no xfrm policy can
 * take it. Before any selector (fnp6x_lf_xs_pre): <g> global policies
 * (in + out + fwd), <sk> socket ones (in + out + fwd), <dblock> a default
 * policy other than accept, <local> a source of the conntrack is a local
 * address, <v4>, <dnat> (IPS_DST_NAT). Nothing at all: offered as without
 * IPsec. A local end beside any policy: refused (the inbound and socket
 * policies of a local end are not modelled). Socket policies alone and no
 * local end: offered (they bind local sockets only). A default
 * block, IPv6, DNAT beside a global policy: refused (not modelled).
 * Else the selectors are looked at.
 */
#define NP6X_LF_XS2_OFFER	0	/* offered in clear, nothing looked up */
#define NP6X_LF_XS2_REF		1	/* refused "xfrm" */
#define NP6X_LF_XS2_LOOK	2	/* route + xfrm_lookup (out), then the selectors */

static inline int fnp6x_lf_xs_pre(unsigned int g, unsigned int sk, int dblock, int local, int v4,
				  int dnat)
{
	if (!g && !sk && !dblock)
		return NP6X_LF_XS2_OFFER;
	if (local)
		return NP6X_LF_XS2_REF;
	if (!g && !dblock)
		return NP6X_LF_XS2_OFFER;
	if (dblock || !v4 || dnat)
		return NP6X_LF_XS2_REF;
	return NP6X_LF_XS2_LOOK;
}

/*
 * a global IPv4 policy as its selector says (__xfrm4_selector_match),
 * <cover> unless it is a pure bypass (allow, no template, no security
 * context): a block, a transform, a security context, an offloaded one.
 * The mark, interface of the selector and policy type (main, sub) are not
 * kept: such a policy is taken as matching any flow its addresses, ports
 * and protocol match, a superset of what the stack matches, never a
 * subset. Several matching policies: covered if any one covers (the winner
 * by priority and position is not computed: a bypass above a transform
 * refuses, never offers).:
 * <ifid> the policy has an if_id. The stack matches it
 * only on a lookup with that same if_id (xfrm_policy_match: pol->if_id !=
 * if_id), and a lookup gets an if_id other than 0 only from an xfrm
 * interface (xfrmi_xmit on output, xfrmi_decode_session on input). For a
 * flow none of whose routes goes through such a device it never matches
 * (fnp6x_xs_covered, <noxi>); for any other flow it is taken as above.
 * fnp6x_xs_set leaves it 0 (taken as above, never narrower).
 */
struct fnp6x_xs_ent {
	__be32 sa, da;
	__be16 sp, spm, dp, dpm;
	u8 plen_s, plen_d, proto, cover;
	u8 ifid;	/* set by fnp6x_xs_walk_one only */
	u8 dir, pkt, exact;	/* (rx_pol_drop): set by fnp6x_poldrop_keep only */
	u32 prio;
};

/* a flow as the stack looks policies up for it */
struct fnp6x_xs_flow {
	__be32 sa, da;
	__be16 sp, dp;
	u8 proto;
};

#define NP6X_XS_SET_V4		0	/* <e> filled */
#define NP6X_XS_SET_V6		1	/* an IPv6 policy: no IPv4 flow matches it, not kept */
#define NP6X_XS_SET_ODD		2	/* not modelled: every offer refused while it exists */

/*
 * <e> from a global policy: <family> of the policy (the one the
 * stack matches on), its selector, <action> (XFRM_POLICY_ALLOW 0), <nr>
 * templates, <sec> a security context. A prefix above 32 (rejected by
 * xfrm_user) or another family: odd.
 */
static inline int fnp6x_xs_set(struct fnp6x_xs_ent *e, unsigned int family, __be32 sa, __be32 da,
			       unsigned int plen_s, unsigned int plen_d, __be16 sp, __be16 spm,
			       __be16 dp, __be16 dpm, unsigned int proto, unsigned int action,
			       unsigned int nr, int sec)
{
	if (family == AF_INET6)
		return NP6X_XS_SET_V6;
	if (family != AF_INET || plen_s > 32 || plen_d > 32 || proto > 255)
		return NP6X_XS_SET_ODD;
	e->sa = sa;
	e->da = da;
	e->plen_s = plen_s;
	e->plen_d = plen_d;
	e->sp = sp;
	e->spm = spm;
	e->dp = dp;
	e->dpm = dpm;
	e->proto = proto;
	e->cover = !(action == 0 && !nr && !sec);
	e->ifid = 0;
	return NP6X_XS_SET_V4;
}

/* addr4_match: the first <plen> bits equal (0: any) */
static inline int fnp6x_xs_a4(__be32 a, __be32 s, unsigned int plen)
{
	if (!plen || plen > 32)
		return 1;
	return !((a ^ s) & htonl(~0U << (32 - plen)));
}

/*
 * __xfrm4_selector_match without the interface (any): ports looked at for
 * TCP and UDP only (the protocols lf_mode takes; another one: any port)
 */
static inline int fnp6x_xs_match(const struct fnp6x_xs_ent *e, const struct fnp6x_xs_flow *f)
{
	int ports = f->proto == IPPROTO_TCP || f->proto == IPPROTO_UDP;

	return fnp6x_xs_a4(f->da, e->da, e->plen_d) && fnp6x_xs_a4(f->sa, e->sa, e->plen_s) &&
	       (!ports || (!((f->dp ^ e->dp) & e->dpm) && !((f->sp ^ e->sp) & e->spm))) &&
	       (!e->proto || e->proto == f->proto);
}

/*
 * true when a covering policy of e[0..n) matches a direction of the
 * conntrack, <t>[d] = its tuple of direction d (addresses and ports as on
 * the wire before NAT). Each direction looked at in the four forms of its
 * source and destination taken before or after NAT (the inverse of the
 * other tuple): the stack checks policies before SNAT (forward), after
 * (output, nf_xfrm_me_harder) and on decoded sessions (nf_nat_decode_session).
 * Directions in, out and fwd alike (a policy of any of them that matches
 * refuses). <noxi> no route of the conntrack goes through a device
 * that can give a lookup an if_id (fnp6x_lf_ct_noxi): every lookup of the
 * stack for it has if_id 0, a policy with an if_id (<ifid>) is passed by.
 */
static inline int fnp6x_xs_covered(const struct fnp6x_xs_ent *e, unsigned int n,
				   const struct fnp6x_xs_flow *t, int noxi)
{
	struct fnp6x_xs_flow f;
	unsigned int d, k, i;

	for (d = 0; d < 2; d++) {
		const struct fnp6x_xs_flow *a = &t[d], *b = &t[!d];

		for (k = 0; k < 4; k++) {
			f.sa = k & 1 ? b->da : a->sa;
			f.sp = k & 1 ? b->dp : a->sp;
			f.da = k & 2 ? b->sa : a->da;
			f.dp = k & 2 ? b->sp : a->dp;
			f.proto = a->proto;
			for (i = 0; i < n; i++)
				if (e[i].cover && !(noxi && e[i].ifid) && fnp6x_xs_match(&e[i], &f))
					return 1;
		}
	}
	return 0;
}


/*
 * (xs_fast) the selector of a policy just added, updated or deleted, as
 * the stack matches it (xfrm_selector_match), IPv4 (word 0) or IPv6.
 * Before that event a flow had the verdict of the policies then; the
 * event changes it only for a flow one of whose lookups this selector
 * matches (any other lookup finds the same policy as before): those are
 * taken back at once, before the full walk that checks every flow again.
 */
struct fnp6x_xq_sel {
	__be32 sa[4], da[4];
	__be16 sp, spm, dp, dpm;
	u8 plen_s, plen_d, proto, family;
};

/* a direction of a flow: its tuple, addresses as above */
struct fnp6x_xq_flow {
	__be32 sa[4], da[4];
	__be16 sp, dp;
};

#define NP6X_XQ_MAX		64	/* selectors queued for the next fast pass */

/*
 * <s> from a policy of <family> whose selector has family <sfamily>,
 * addresses <sa>, <da> (4 words, IPv4 in word 0), prefixes, ports, <proto>
 * and <ifindex>. False when not modelled (another family, a prefix past
 * the family, an interface): the full walk only.
 */
static inline bool fnp6x_xq_set(struct fnp6x_xq_sel *s, unsigned int family, unsigned int sfamily,
				const __be32 *sa, const __be32 *da, unsigned int plen_s,
				unsigned int plen_d, __be16 sp, __be16 spm, __be16 dp, __be16 dpm,
				unsigned int proto, int ifindex)
{
	unsigned int max = family == AF_INET ? 32 : family == AF_INET6 ? 128 : 0, i;

	if (!max || (sfamily != family && sfamily != AF_UNSPEC) || plen_s > max ||
	    plen_d > max || proto > 255 || ifindex)
		return false;
	for (i = 0; i < 4; i++) {
		s->sa[i] = family == AF_INET6 || !i ? sa[i] : 0;
		s->da[i] = family == AF_INET6 || !i ? da[i] : 0;
	}
	s->plen_s = plen_s;
	s->plen_d = plen_d;
	s->sp = sp;
	s->spm = spm;
	s->dp = dp;
	s->dpm = dpm;
	s->proto = proto;
	s->family = family;
	return true;
}

/* addr_match: the first <plen> bits of <a> and <s> equal (0: any) */
static inline int fnp6x_xq_pfx(const __be32 *a, const __be32 *s, unsigned int plen)
{
	unsigned int i;

	for (i = 0; plen >= 32; i++, plen -= 32)
		if (a[i] != s[i])
			return 0;
	return !plen || !((a[i] ^ s[i]) & htonl(~0U << (32 - plen)));
}

/*
 * <m>: <s> with its source and destination swapped, ports with them. It
 * matches the flows <s> matches: fnp6x_xq_hit tries both directions of a
 * flow, and the form (k) of one direction with source and destination
 * swapped is a form of the other direction (k with its two bits swapped
 * and inverted)
 */
static inline void fnp6x_xq_mirror(struct fnp6x_xq_sel *m, const struct fnp6x_xq_sel *s)
{
	*m = *s;
	memcpy(m->sa, s->da, sizeof(m->sa));
	memcpy(m->da, s->sa, sizeof(m->da));
	m->plen_s = s->plen_d;
	m->plen_d = s->plen_s;
	m->sp = s->dp;
	m->spm = s->dpm;
	m->dp = s->sp;
	m->dpm = s->spm;
}

/* true when <s> or its mirror is one of the <n> selectors of <q> (queued, not walked yet) */
static inline bool fnp6x_xq_dup(const struct fnp6x_xq_sel *q, unsigned int n,
				const struct fnp6x_xq_sel *s)
{
	struct fnp6x_xq_sel m;
	unsigned int i;

	fnp6x_xq_mirror(&m, s);
	for (i = 0; i < n; i++)
		if (!memcmp(&q[i], s, sizeof(*s)) || !memcmp(&q[i], &m, sizeof(m)))
			return true;
	return false;
}

/*
 * true when <s> matches a lookup of the flow of tuples <t>[2] (family
 * already equal), protocol <proto>: each direction in the four forms of
 * fnp6x_xs_covered (source and destination before or after NAT), ports
 * looked at for TCP and UDP only (another protocol: any port), the
 * interface never (fnp6x_xq_set). A superset of the stack's lookups.
 */
static inline int fnp6x_xq_hit(const struct fnp6x_xq_sel *s, const struct fnp6x_xq_flow *t,
			       unsigned int proto)
{
	int ports = proto == IPPROTO_TCP || proto == IPPROTO_UDP;
	unsigned int d, k;

	if (s->proto && s->proto != proto)
		return 0;
	for (d = 0; d < 2; d++) {
		const struct fnp6x_xq_flow *a = &t[d], *b = &t[!d];

		for (k = 0; k < 4; k++) {
			const __be32 *sa = k & 1 ? b->da : a->sa, *da = k & 2 ? b->sa : a->da;
			__be16 sp = k & 1 ? b->dp : a->sp, dp = k & 2 ? b->sp : a->dp;

			if (fnp6x_xq_pfx(da, s->da, s->plen_d) && fnp6x_xq_pfx(sa, s->sa, s->plen_s) &&
			    (!ports || (!((dp ^ s->dp) & s->dpm) && !((sp ^ s->sp) & s->spm))))
				return 1;
		}
	}
	return 0;
}

/* 
 * a device a route of a conntrack goes through, as the
 * if_id of a lookup can come from it: <eth> its type is ARPHRD_ETHER,
 * <loop> IFF_LOOPBACK, <xfrmi> an xfrm interface (rtnl kind "xfrm"). True
 * only for an Ethernet device that is not an xfrm interface (the ports,
 * their bridge, bond or VLAN): the stack looks policies up for it with
 * if_id 0. Anything else (xfrm interface, tunnel, raw IP, loopback):
 * false, doubt.
 */
static inline int fnp6x_lf_dev_noxi(int eth, int loop, int xfrmi)
{
	return eth && !loop && !xfrmi;
}

/* 
 * a routed conntrack fnp6x_lf_xs_pre refuses for its
 * family or DNAT (the selectors are IPv4 only, before or after NAT),
 * offered all the same when no policy of the stack can match any lookup
 * made for it: no local end, no default block, the cache valid (built on
 * the live counts and events), none of its global policies, of any family
 * and direction, without an if_id (<nz> 0), and no route of the conntrack
 * through a device that gives an if_id (<noxi>). Then every lookup has
 * if_id 0 and every policy another one (xfrm_policy_match).
 */
static inline int fnp6x_lf_xs_bound(int local, int dblock, int valid, unsigned int nz, int noxi)
{
	return !local && !dblock && valid && !nz && noxi;
}

/*
 * The verdict of the xfrm check of a flow table offer (fnp6x_ft_xfrm):
 * <x0>, <x1> a direction of the flow sent through xfrm, <ct> the flow has a
 * conntrack, <ref> the xfrm check of the lf path refuses it (or gives a
 * transit through an offloaded SA). Only a flow no transform can take is
 * offloaded in clear.
 */
#define NP6X_FT_XF_OK		0
#define NP6X_FT_XF_DST		1	/* a direction sent through xfrm */
#define NP6X_FT_XF_POL		2	/* refused by the policy check, or no conntrack */

static inline int fnp6x_ft_xfrm_verdict(int x0, int x1, int ct, int ref)
{
	if (x0 || x1)
		return NP6X_FT_XF_DST;
	if (!ct || ref)
		return NP6X_FT_XF_POL;
	return NP6X_FT_XF_OK;
}

/*
 * one policy routing rule of the family of
 * a conntrack, as fnp6x_lf_rules judges it. <pref>, <table>, <act>
 * (FR_ACT_*), <sel>: a selector the lookups of fnp6x_lf_hop do not carry
 * (input or output interface, mark, tunnel id, uid range, IP protocol,
 * ports, l3mdev, inversion), <v6>: IPv6.
 *   CANON: a rule the stack makes (local at 0, main at 32766, default at
 *          32767 for IPv4 only), lookup, no such selector: those lookups
 *          already go through it.
 *   NOP:   FR_ACT_NOP, sends nothing anywhere.
 *   TBL:   a lookup in <table> (not 0): inert for a conntrack when the
 *          table holds no route to either of its ends, as a rule whose
 *          table has none falls through to the next rule whatever its
 *          selectors (fib4_rule_action, fib6_rule_action: -EAGAIN). The
 *          rule "from all lookup 220" of charon with an empty table 220.
 *   DOUBT: anything else (goto, blackhole, unreachable, prohibit, table 0).
 */
#define NP6X_LF_RL_CANON	0
#define NP6X_LF_RL_NOP		1
#define NP6X_LF_RL_TBL		2
#define NP6X_LF_RL_DOUBT	3

static inline int fnp6x_lf_rule_kind(u32 pref, u32 table, int act, int sel, int v6)
{
	if (act == FR_ACT_NOP)
		return NP6X_LF_RL_NOP;
	if (act != FR_ACT_TO_TBL || !table)
		return NP6X_LF_RL_DOUBT;
	if (!sel && ((pref == 0 && table == RT_TABLE_LOCAL) || (pref == 32766 && table == RT_TABLE_MAIN) ||
		     (!v6 && pref == 32767 && table == RT_TABLE_DEFAULT)))
		return NP6X_LF_RL_CANON;
	return NP6X_LF_RL_TBL;
}

/* the rules of a family for a conntrack (fnp6x_lf_rules) */
#define NP6X_LF_RS_NONE		0	/* never added (fib_has_custom_rules false) */
#define NP6X_LF_RS_INERT	1	/* each one CANON, NOP or TBL with no route to an end */
#define NP6X_LF_RS_DOUBT	2

/* ---- (rx_pol_drop) begin ---- */
/* 
 * a clear frame, with
 * no secpath, of a flow an inbound or forward policy "offload packet"
 * covers is dropped by the driver. The stack takes such a frame as one the
 * device has dealt with: __xfrm_policy_check skips the templates of a
 * packet policy when the skb has no secpath (net/xfrm/xfrm_policy.c, the
 * xdo.type test before xfrm_policy_ok); the device is meant to have kept
 * the clear out (mlx5 programs the policy in its RX steering). Ours keeps
 * nothing out: the inbound engine marks what it decrypted (fnp6x_ips_rx,
 * a secpath with the SA, checked in full by the stack), the rest comes in
 * clear. The policies in and fwd
 * of init_net are kept in a table (selector, direction, packet or not,
 * priority); a frame matches as the stack's lookup would (the winner, the
 * lowest priority, a packet policy: dropped), or wider, never narrower.
 */

/* fnp6x_poldrop_keep: what a global policy gives the table */
#define NP6X_POLDROP_K_SKIP		0	/* out, socket; IPv6 or odd not offloaded; not exactly modelled and not offloaded */
#define NP6X_POLDROP_K_KEEP		1	/* <e> filled (an IPv4 policy in or fwd) */
#define NP6X_POLDROP_K_PKT6		2	/* an IPv6 packet policy in or fwd: IPv6 dropped, fail-closed */
#define NP6X_POLDROP_K_ODD		3	/* an odd packet policy in or fwd: every clear frame dropped */

/*
 * <e> filled by fnp6x_xs_set (<set> its result) from a policy of
 * direction <dir> (XFRM_POLICY_IN 0, FWD 2; socket ones 3..5), <pkt>
 * xdo.type is XFRM_DEV_OFFLOAD_PACKET, <prio> its priority, its mark,
 * if_id, selector interface, type (main 0), <sec> a security context.
 * <exact>: the stack matches it on any frame its selector matches (mark
 * 0/0, no if_id, no interface, main, no context); only an exact policy
 * that is not offloaded may win over a packet one (fnp6x_poldrop_dir).
 */
static inline int fnp6x_poldrop_keep(struct fnp6x_xs_ent *e, int set, unsigned int dir, int pkt,
				u32 prio, u32 mark_v, u32 mark_m, u32 if_id, int ifindex,
				unsigned int type, int sec)
{
	if (dir != 0 && dir != 2)
		return NP6X_POLDROP_K_SKIP;
	if (set == NP6X_XS_SET_V6)
		return pkt ? NP6X_POLDROP_K_PKT6 : NP6X_POLDROP_K_SKIP;
	if (set != NP6X_XS_SET_V4)
		return pkt ? NP6X_POLDROP_K_ODD : NP6X_POLDROP_K_SKIP;
	e->dir = dir;
	e->pkt = !!pkt;
	e->prio = prio;
	e->exact = !mark_v && !mark_m && !if_id && !ifindex && !type && !sec;
	if (!pkt && !e->exact)
		return NP6X_POLDROP_K_SKIP;
	return NP6X_POLDROP_K_KEEP;
}

/* 
 * what the filter takes as a
 * packet policy: <pkt> (xdo.type PACKET) with <nr> templates; one without
 * template (an IKE bypass, a shunt) is not: the stack checks it as any
 * other (__xfrm_policy_check skips the templates of a packet policy, it
 * has none), so it is kept as one not offloaded (an exact one may win
 * over a packet one, the form "allow" of mlx5, rx_add_policy: ALLOW ->
 * FWD_DEST), never arming the fail-closed (IPv6, odd). <on> 0 (pol_drop_tmpl
 * N): every packet policy, as before.
 */
static inline int fnp6x_poldrop_pkt(int pkt, unsigned int nr, int on)
{
	return pkt && (nr || !on);
}

/* a received frame as the stack's flow of it (fnp6x_poldrop_parse) */
struct fnp6x_poldrop_fr {
	struct fnp6x_xs_flow f;	/* addresses (IPv4), ports as the selector reads them, protocol */
	u8 fam;			/* 0 not IP (or no IP header: the stack drops it), 4, 6 */
	u8 ports;		/* f.sp, f.dp known (TCP, UDP, UDP-Lite, SCTP; ICMP type, code) */
	u8 nofirst;		/* an IPv4 fragment other than the first (reassembled before the check) */
};

/*
 * the frame at <d> (<len> bytes, the Ethernet header first, the port
 * tag already out): up to two VLAN tags (0x8100, 0x88a8, 0x9100), PPPoE
 * session (PPP 0x0021, 0x0057), IPv4 or IPv6. The selector's ports as the
 * stack's flow (flow dissector, xfrm_flowi_sport/dport): source and
 * destination ports of TCP, UDP, UDP-Lite, SCTP; ICMP type and code; any
 * other protocol, a later fragment or a short L4 header: unknown (a
 * selector with ports then matches, fnp6x_poldrop_match). IPv6: the next header
 * of the fixed header only. A header the frame does not hold: not IP (the
 * stack drops it before any policy).
 */
static inline unsigned int fnp6x_poldrop_parse(const u8 *d, unsigned int len, struct fnp6x_poldrop_fr *r)
{
	unsigned int o = 12, et, ip, hl, rem, t;

	memset(r, 0, sizeof(*r));
	if (len < 14)
		return 0;
	et = d[12] << 8 | d[13];
	for (t = 0; t < 2 && (et == 0x8100 || et == 0x88a8 || et == 0x9100); t++) {
		o += 4;
		if (len < o + 2)
			return 0;
		et = d[o] << 8 | d[o + 1];
	}
	ip = o + 2;
	if (et == 0x8864) {		/* PPPoE session: 6 bytes, then the PPP protocol */
		if (len < ip + 8)
			return 0;
		t = d[ip + 6] << 8 | d[ip + 7];
		et = t == 0x0021 ? 0x0800 : t == 0x0057 ? 0x86dd : 0;
		ip += 8;
	}
	if (et == 0x86dd) {
		if (len < ip + 40 || (d[ip] >> 4) != 6)
			return 0;
		r->fam = 6;
		r->f.proto = d[ip + 6];
		rem = len - ip - 40;
		if (r->f.proto == 17 && rem >= 4) {
			memcpy(&r->f.sp, d + ip + 40, 2);
			memcpy(&r->f.dp, d + ip + 42, 2);
			r->ports = 1;
		}
		return 6;
	}
	if (et != 0x0800 || len < ip + 20 || (d[ip] >> 4) != 4)
		return 0;
	hl = (d[ip] & 0xf) * 4;
	if (hl < 20 || len < ip + hl)
		return 0;
	r->fam = 4;
	r->f.proto = d[ip + 9];
	memcpy(&r->f.sa, d + ip + 12, 4);
	memcpy(&r->f.da, d + ip + 16, 4);
	if ((d[ip + 6] & 0x1f) || d[ip + 7]) {
		r->nofirst = 1;
		return 4;
	}
	rem = len - ip - hl;
	switch (r->f.proto) {
	case 6:		/* TCP */
	case 17:	/* UDP */
	case 132:	/* SCTP */
	case 136:	/* UDP-Lite */
		if (rem >= 4) {
			memcpy(&r->f.sp, d + ip + hl, 2);
			memcpy(&r->f.dp, d + ip + hl + 2, 2);
			r->ports = 1;
		}
		break;
	case 1:		/* ICMP: htons(type), htons(code) */
		if (rem >= 2) {
			r->f.sp = htons(d[ip + hl]);
			r->f.dp = htons(d[ip + hl + 1]);
			r->ports = 1;
		}
		break;
	}
	return 4;
}

#define NP6X_POLDROP_M_NO		0
#define NP6X_POLDROP_M_YES		1	/* the stack's selector match */
#define NP6X_POLDROP_M_MAYBE		2	/* ports unknown, the selector has some: taken as a match by a packet policy only */

/* __xfrm4_selector_match, interface aside (the policy is then not exact) */
static inline int fnp6x_poldrop_match(const struct fnp6x_xs_ent *e, const struct fnp6x_poldrop_fr *r)
{
	const struct fnp6x_xs_flow *f = &r->f;

	if (!fnp6x_xs_a4(f->da, e->da, e->plen_d) || !fnp6x_xs_a4(f->sa, e->sa, e->plen_s))
		return NP6X_POLDROP_M_NO;
	if (e->proto && e->proto != f->proto)
		return NP6X_POLDROP_M_NO;
	if (!e->spm && !e->dpm)
		return NP6X_POLDROP_M_YES;
	if (!r->ports)
		return NP6X_POLDROP_M_MAYBE;
	return !((f->dp ^ e->dp) & e->dpm) && !((f->sp ^ e->sp) & e->spm) ? NP6X_POLDROP_M_YES :
									    NP6X_POLDROP_M_NO;
}

#define NP6X_POLDROP_D_NONE		0	/* no packet policy of <dir> matches */
#define NP6X_POLDROP_D_DROP		1	/* a packet policy wins (or ties) */
#define NP6X_POLDROP_D_OVR		2	/* an exact policy not offloaded wins over every matching packet one */

/*
 * the lookup of direction <dir> on e[0..n): the lowest priority wins
 * (the stack, same priority: the older; here a tie goes to the packet
 * policy). <ovr> 0 (a stale table): no policy wins over a packet one.
 */
static inline int fnp6x_poldrop_dir(const struct fnp6x_xs_ent *e, unsigned int n,
			       const struct fnp6x_poldrop_fr *r, unsigned int dir, int ovr)
{
	u32 bp = 0, bo = 0;
	int hp = 0, ho = 0, m;
	unsigned int i;

	for (i = 0; i < n; i++) {
		if (e[i].dir != dir)
			continue;
		m = fnp6x_poldrop_match(&e[i], r);
		if (m == NP6X_POLDROP_M_NO)
			continue;
		if (e[i].pkt) {
			if (!hp || e[i].prio < bp)
				bp = e[i].prio;
			hp = 1;
		} else if (ovr && e[i].exact && m == NP6X_POLDROP_M_YES) {
			if (!ho || e[i].prio < bo)
				bo = e[i].prio;
			ho = 1;
		}
	}
	if (!hp)
		return NP6X_POLDROP_D_NONE;
	return ho && bo < bp ? NP6X_POLDROP_D_OVR : NP6X_POLDROP_D_DROP;
}

/* the state of a family for fnp6x_poldrop_decide */
#define NP6X_POLDROP_S_NONE		0	/* no packet policy (as last seen, none pending): every frame passes */
#define NP6X_POLDROP_S_TAB		1	/* the table, live */
#define NP6X_POLDROP_S_STALE		2	/* the table, stale: its packet policies only (none wins over them) */
#define NP6X_POLDROP_S_ALL		3	/* fail-closed: a packet policy pending or not modelled, no table */

/* verdicts */
#define NP6X_POLDROP_PASS		0
#define NP6X_POLDROP_PASS_EX		1	/* passed: not checked by the stack's inbound policy (local IPsec, IKE) */
#define NP6X_POLDROP_PASS_OVR	2	/* passed: a policy not offloaded wins */
#define NP6X_POLDROP_DROP		3	/* dropped: a packet policy covers it */
#define NP6X_POLDROP_DROP_ALL	4	/* dropped: fail-closed (IPv4) */
#define NP6X_POLDROP_DROP6		5	/* dropped: fail-closed (IPv6) */
#define NP6X_POLDROP_ASK		6	/* call again with <local> known */

/*
 * the inbound policy is not looked up for ESP, AH, IPComp to a local
 * address (no_policy of their handlers); IKE (UDP 500, 4500) to a local
 * address is let through by the bypass policies charon puts on its sockets
 * (and NAT-T ESP goes to the encap socket first)
 */
static inline int fnp6x_poldrop_exempt(const struct fnp6x_poldrop_fr *r)
{
	const struct fnp6x_xs_flow *f = &r->f;

	if (f->proto == 50 || f->proto == 51 || f->proto == 108)
		return 1;
	return f->proto == 17 && r->ports && (f->dp == htons(500) || f->dp == htons(4500));
}

/*
 * the verdict on frame <r>, <s4>/<s6> the state of IPv4/IPv6
 * (NP6X_POLDROP_S_*), e[0..n) the table, <local> of the IPv4 destination: -1
 * not known yet (NP6X_POLDROP_ASK asks for it), 0 forwarded, 1 local (local or
 * broadcast address), 2 both possible (multicast). A local frame is looked
 * up as inbound, a forwarded one as forward. IPv6 has no table: fail-closed
 * as soon as a packet policy of IPv6 exists or is pending, IPsec and IKE
 * aside (their destination not looked).
 */
static inline int fnp6x_poldrop_decide(const struct fnp6x_xs_ent *e, unsigned int n, unsigned int s4,
				  unsigned int s6, const struct fnp6x_poldrop_fr *r, int local)
{
	int vi, vf, di, df;

	if (r->fam == 6) {
		if (s6 == NP6X_POLDROP_S_NONE)
			return NP6X_POLDROP_PASS;
		return fnp6x_poldrop_exempt(r) ? NP6X_POLDROP_PASS_EX : NP6X_POLDROP_DROP6;
	}
	if (r->fam != 4 || s4 == NP6X_POLDROP_S_NONE)
		return NP6X_POLDROP_PASS;
	if (s4 != NP6X_POLDROP_S_TAB && s4 != NP6X_POLDROP_S_STALE) {
		if (!fnp6x_poldrop_exempt(r))
			return NP6X_POLDROP_DROP_ALL;
		if (local < 0)
			return NP6X_POLDROP_ASK;
		return local == 1 ? NP6X_POLDROP_PASS_EX : NP6X_POLDROP_DROP_ALL;
	}
	vi = fnp6x_poldrop_exempt(r) ? NP6X_POLDROP_D_NONE : fnp6x_poldrop_dir(e, n, r, 0, s4 == NP6X_POLDROP_S_TAB);
	vf = fnp6x_poldrop_dir(e, n, r, 2, s4 == NP6X_POLDROP_S_TAB);
	di = vi == NP6X_POLDROP_D_DROP;
	df = vf == NP6X_POLDROP_D_DROP;
	if (di != df) {
		if (local < 0)
			return NP6X_POLDROP_ASK;
		if (local == 2 || (local == 1 ? di : df))
			return NP6X_POLDROP_DROP;
		/* the direction looked up passes it */
		vi = local == 1 ? vi : vf;
		vf = vi;
		di = df = 0;
	}
	if (di)
		return NP6X_POLDROP_DROP;
	if (vi == NP6X_POLDROP_D_OVR || vf == NP6X_POLDROP_D_OVR)
		return NP6X_POLDROP_PASS_OVR;
	if (fnp6x_poldrop_exempt(r) && vf == NP6X_POLDROP_D_NONE && fnp6x_poldrop_dir(e, n, r, 0, 0) != NP6X_POLDROP_D_NONE)
		return NP6X_POLDROP_PASS_EX;
	return NP6X_POLDROP_PASS;
}
/*
 * the states of IPv4 (<s4>) and IPv6 (<s6>) from the table: <have>
 * one built, its counts (fnp6x_poldrop_keep), <fresh> its key the live one,
 * <pend4>/<pend6> a packet policy notified since it was built. An odd
 * packet policy: both fail-closed; more IPv4 policies than kept (<big>)
 * beside an IPv4 packet one: IPv4 fail-closed.
 */
static inline void fnp6x_poldrop_state(int have, unsigned int npkt4, unsigned int npkt6, unsigned int odd,
				  unsigned int big, int fresh, int pend4, int pend6, unsigned int *s4,
				  unsigned int *s6)
{
	if (!have) {
		*s4 = NP6X_POLDROP_S_ALL;
		*s6 = NP6X_POLDROP_S_ALL;
		return;
	}
	*s6 = npkt6 || odd || pend6 ? NP6X_POLDROP_S_ALL : NP6X_POLDROP_S_NONE;
	if (odd || pend4)
		*s4 = NP6X_POLDROP_S_ALL;
	else if (!npkt4)
		*s4 = NP6X_POLDROP_S_NONE;
	else if (big)
		*s4 = NP6X_POLDROP_S_ALL;
	else
		*s4 = fresh ? NP6X_POLDROP_S_TAB : NP6X_POLDROP_S_STALE;
}

/* the receive path looks while a table holds a packet policy (or an odd one) */
static inline int fnp6x_poldrop_hot_of(unsigned int npkt4, unsigned int npkt6, unsigned int odd)
{
	return npkt4 || npkt6 || odd;
}
/* ---- (rx_pol_drop) end ---- */

/*
 * Decrypted-frame mark (rx_dec_mark):
 * a frame the inbound engine decrypted may come back by
 * the way of its port (the LIF of the port, not the ipsec-vif) with no
 * secpath; the clear-frame filter (rx_pol_drop) then drops it. The receive
 * write-back words (NP6Lite layout) tell it apart: word 0 bit 30 (ESP
 * decrypted, set by the inbound engine) with source link (word 0 bits
 * 15:12) 0, the inbound engine, where a frame of a port reads 0xF; word 1
 * bits 15:0 then hold the index of its inbound SA. Word 1 of a frame of a
 * port copies bytes of the wire there: never a criterion alone, only the
 * key of a live offloaded inbound SA. The action (9:8) must read 3, the
 * only one decrypted frames have shown; any other: dropped, never given a
 * secpath. Not looked at: bit 28, the checksum bits. A mask of 0 never
 * matches; a value with bits out of its mask never matches.
 */
#define NP6X_DECMARK_WB0_MASK	0x4000f000u	/* ESP decrypted (30), source link (15:12) */
#define NP6X_DECMARK_WB0_VAL	0x40000000u	/* decrypted, source link 0 (the inbound engine) */
#define NP6X_DECMARK_ACT		GENMASK(9, 8)	/* action of word 0 (3: exception to the host) */

static inline int fnp6x_decmark_wb0(u32 w0, u32 m0, u32 v0)
{
	return m0 && (w0 & m0) == v0;
}

/* the action of a marked frame: 3 only (fail-closed) */
static inline int fnp6x_decmark_act_ok(u32 w0)
{
	return FIELD_GET(NP6X_DECMARK_ACT, w0) == 3;
}

/*
 * room for the SA of a decrypted frame in its secpath, and no offload
 * state in it: xfrm_offload() must stay NULL so that the stack runs the
 * whole inbound policy check (fnp6x_ips_rx_sp).
 */
static inline int fnp6x_ips_sp_room(unsigned int len, unsigned int olen, unsigned int max)
{
	return len < max && !olen;
}

/* the inbound SA index of a marked frame (word 1 bits 15:0); 0 = none (index 0 never handed out) */
static inline unsigned int fnp6x_decmark_sap(u32 w1, unsigned int nids)
{
	unsigned int sap = w1 & 0xffff;

	return sap < nids ? sap : 0;
}
/* ---- (rx_dec_mark) end ---- */

#endif /* NP6XLITE_IPSEC_H */
