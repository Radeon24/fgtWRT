/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Link diagnostics of a board with a 10G link to an external switch
 * (CONFIG_FORTINET_NP6XLITE_XDIAG, off by default): debugfs np6xlite/xdiag
 * reads lists of registers and table entries of the blocks on the path
 * between the MAC ports of the link and their SERDES, and writes them,
 * volatile, under a dead man. Pure functions and tables only (user-space
 * test): no access here.
 *
 * Blocks (offsets in the NP window, first and past-the-end offset):
 *   iswa   0x04000-0x04900  ingress switch actions and its tables
 *   osw    0x06000-0x06a28  egress switch, otrunk and its tables, the
 *                           physical trunk words 0x6900-0x69f8
 *   mac    0x13000-0x13980  MAC ports 0-18: port queue, rx/tx control,
 *                           frame lengths, rx tag, qctlx, debug words
 *   pdqh   0x14700-0x14740  port queue of the host receive path
 *   usxs   0x16000-0x16800  USXGMII lane blocks 0-15
 *   xaui   0x16800-0x16c40  QSGMII PCS, SERDES lanes 0-3, SERDES top
 *   pdq    0x16f80-0x17000  port queue of the internal link (xgmii)
 *   npq    0x19000-0x1b000  host queue engines (read only)
 *   pmap   0x01000-0x01028  ingress port map table (command, data)
 *   pmnp   0x01200-0x01228  its chain table (command, data)
 *   egr    0x01480-0x014a8  egress tag table (command, data)
 *   pmsk   0x01548-0x0154c  port mask word of the ingress path
 * Nothing else is read or written; the system window (clocks, PLL, DDR
 * controller) is not reachable from here at all.
 *
 * Refused whatever the block (reads and writes): the TRNG words
 * 0x1f980-0x1f9ff and 0x1e010; misaligned offsets.
 * Refused for writes: npq; the clock and PLL words of the SERDES (lane
 * cmn_ctrl +0x40 and clk_en +0x58, top clkgln0-3 0x16c00-0x16c18); and a
 * value with a 0xF nibble in a queue word (osw 0x6000-0x68ff, the port
 * queue words +0x20..+0x38 and qctlx +0x60 of a MAC port, the port queue
 * words of pdq and pdqh): such a value in a queue field blocks the queue
 * until the next reset. A table read command (index only, bits 31:26
 * clear) at the base of a table of iswa or osw is not a write of a queue
 * field: admitted with any index.
 *
 * Table entries of the ingress and egress attachment of a port (port map
 * and its chain, port action, LIF config, trunk config, trunk members,
 * port to trunk, port to link, egress tag) are read and written by entry
 * (fnp6x_xdiag_tbls), the index checked against the size of the table:
 * index n - 1 admitted, n refused. Their data words take any value.
 */
#ifndef NP6XLITE_XDIAG_H
#define NP6XLITE_XDIAG_H

struct fnp6x_xdiag_blk {
	const char *name;
	u32 lo, hi;	/* first offset, past the end */
	u8 wr;		/* writable */
};

static const struct fnp6x_xdiag_blk fnp6x_xdiag_blks[] = {
	{ "iswa", 0x04000, 0x04900, 1 },
	{ "osw", 0x06000, 0x06a28, 1 },
	{ "mac", 0x13000, 0x13980, 1 },
	{ "pdqh", 0x14700, 0x14740, 1 },
	{ "usxs", 0x16000, 0x16800, 1 },
	{ "xaui", 0x16800, 0x16c40, 1 },
	{ "pdq", 0x16f80, 0x17000, 1 },
	{ "npq", 0x19000, 0x1b000, 0 },
	{ "pmap", 0x01000, 0x01028, 1 },
	{ "pmnp", 0x01200, 0x01228, 1 },
	{ "egr", 0x01480, 0x014a8, 1 },
	{ "pmsk", 0x01548, 0x0154c, 1 },
};

/* tables read and written by entry ("tbl", "twr"): base, entries */
struct fnp6x_xdiag_tbl {
	const char *name;
	u32 base, n;
};

static const struct fnp6x_xdiag_tbl fnp6x_xdiag_tbls[] = {
	{ "port_map", 0x1000, 0x180 },
	{ "pm_nptr", 0x1200, 0x60 },
	{ "egr_tag", 0x1480, 256 },
	{ "port_action", 0x4000, 256 },
	{ "trunk_cfg", 0x6480, 256 },
	{ "lif_cfg", 0x6500, 256 },
	{ "trunk_members", 0x6580, 256 },
	{ "port_trunk", 0x6600, 256 },
	{ "prt2lnk", 0x6680, 64 },
};

#define NP6X_XDIAG_NTBL		(sizeof(fnp6x_xdiag_tbls) / sizeof(fnp6x_xdiag_tbls[0]))

#define NP6X_XDIAG_NBLK		(sizeof(fnp6x_xdiag_blks) / sizeof(fnp6x_xdiag_blks[0]))
#define NP6X_XDIAG_TRNG_LO	0x1f980
#define NP6X_XDIAG_TRNG_HI	0x1fa00
#define NP6X_XDIAG_CP_CTRL	0x1e010
#define NP6X_XDIAG_SDS_LO	0x16a00
#define NP6X_XDIAG_SDS_HI	0x16c00
#define NP6X_XDIAG_CLKGLN_LO	0x16c00
#define NP6X_XDIAG_CLKGLN_HI	0x16c20
#define NP6X_XDIAG_TBL_IDX	GENMASK(25, 0)
#define NP6X_XDIAG_MAX_N	1024	/* words of one rd command */
#define NP6X_XDIAG_TBL_N	64	/* entries of one tbl command */
#define NP6X_XDIAG_BUDGET	256	/* writes of one armed window */
#define NP6X_XDIAG_ARM_MAX	600	/* seconds */

/* index of the block of <off>, or -1 */
static inline int fnp6x_xdiag_blk(u32 off)
{
	unsigned int i;

	for (i = 0; i < NP6X_XDIAG_NBLK; i++)
		if (off >= fnp6x_xdiag_blks[i].lo && off < fnp6x_xdiag_blks[i].hi)
			return i;
	return -1;
}

static inline int fnp6x_xdiag_hard(u32 off)
{
	return (off >= NP6X_XDIAG_TRNG_LO && off < NP6X_XDIAG_TRNG_HI) ||
	       off == NP6X_XDIAG_CP_CTRL;
}

static inline int fnp6x_xdiag_rd_ok(u32 off)
{
	return !(off & 3) && !fnp6x_xdiag_hard(off) && fnp6x_xdiag_blk(off) >= 0;
}

/* clock and PLL words of the SERDES lanes and top */
static inline int fnp6x_xdiag_pll(u32 off)
{
	if (off >= NP6X_XDIAG_SDS_LO && off < NP6X_XDIAG_SDS_HI) {
		u32 r = (off - NP6X_XDIAG_SDS_LO) & 0x7f;

		return r == 0x40 || r == 0x58;
	}
	return off >= NP6X_XDIAG_CLKGLN_LO && off < NP6X_XDIAG_CLKGLN_HI;
}

/* queue words: a 0xF nibble there is refused */
static inline int fnp6x_xdiag_queue(u32 off)
{
	if (off >= 0x6000 && off < 0x6900)
		return 1;
	if (off >= 0x13000 && off < 0x13980) {
		u32 r = (off - 0x13000) & 0x7f;

		return (r >= 0x20 && r < 0x40) || r == 0x60;
	}
	return (off >= 0x14720 && off < 0x14740) || (off >= 0x16fa0 && off < 0x16fc0) ||
	       off == 0x16fc8;
}

static inline int fnp6x_xdiag_nibble_f(u32 val)
{
	unsigned int i;

	for (i = 0; i < 32; i += 4)
		if (((val >> i) & 0xf) == 0xf)
			return 1;
	return 0;
}

static inline int fnp6x_xdiag_wr_ok(u32 off, u32 val)
{
	int b;

	if (!fnp6x_xdiag_rd_ok(off))
		return 0;
	b = fnp6x_xdiag_blk(off);
	if (!fnp6x_xdiag_blks[b].wr || fnp6x_xdiag_pll(off))
		return 0;
	return !(fnp6x_xdiag_queue(off) && fnp6x_xdiag_nibble_f(val));
}

/*
 * Read command of a table at <base> (command word, data words at +8,
 * +0x10, +0x18, +0x20): a table of fnp6x_xdiag_tbls with an index below
 * its size, or the five words in iswa or osw, base on 8, an index of 26
 * bits (no write, no busy bit).
 */
/* index in fnp6x_xdiag_tbls of the table at <base>, or -1 */
static inline int fnp6x_xdiag_tbl(u32 base)
{
	unsigned int i;

	for (i = 0; i < NP6X_XDIAG_NTBL; i++)
		if (fnp6x_xdiag_tbls[i].base == base)
			return i;
	return -1;
}

static inline int fnp6x_xdiag_tbl_ok(u32 base, u32 idx)
{
	int b = fnp6x_xdiag_blk(base), e = fnp6x_xdiag_blk(base + 0x20);
	int t = fnp6x_xdiag_tbl(base);

	if (t >= 0)
		return idx < fnp6x_xdiag_tbls[t].n;
	if ((base & 7) || b < 0 || b != e || idx & ~NP6X_XDIAG_TBL_IDX)
		return 0;
	return b <= 1;	/* blocks 0 and 1: iswa, osw */
}

/* entry write ("twr"): a table of fnp6x_xdiag_tbls, index below its size */
static inline int fnp6x_xdiag_twr_ok(u32 base, u32 idx)
{
	int t = fnp6x_xdiag_tbl(base);

	return t >= 0 && idx < fnp6x_xdiag_tbls[t].n;
}

/*
 * Words between the port queue of a MAC port of the link and its SERDES
 * that the register bank names (status and counters), read by "diag" on
 * a board with the link: per USXGMII lane, port, common and
 * auto-negotiation status; per SERDES lane, eth_sts; per QSGMII PCS, its
 * error counter.
 */
#define NP6X_XDIAG_USXS(l)	(0x16000u + 0x80u * (l))
#define NP6X_XDIAG_USXS_NL	8	/* lanes of groups 0 and 1 */
#define NP6X_XDIAG_QGPCS_ERR(b)	(0x16808u + 0x80u * (b))

#endif /* NP6XLITE_XDIAG_H */
