/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Debug build "debug NP" of the FortiGate 40F (levels):
 * a generic volatile writer limited to the register window of the
 * NP6XLite, and named steps replaying the blocks of the stock hardware init
 * (the vendor NP init) that the driver never runs, with
 * the values and read-modify-writes of the
 *
 * Pure functions and tables only (user-space test): no access here.
 *
 * Classes of an offset of the window, for a write:
 *  - outside the window, misaligned, the AXI hole, the p2a bridge and the
 *    GPIO / pin mux of the PHY reset (not NP blocks): refused, hard;
 *  - black (proven risk only): the EHP block (its pdqctl blocks
 *    the output queue for good with 0xF in a queue field), and
 *    any value with a 0xF nibble in a queue register (iswq, iswqa, osw,
 *    host queues and their DMA parameters): refused, hard, whatever the
 *    level;
 *  - gated: the registers of
 *    the stock IHP init (itp xid 0x1400, ihp 0x7010..0x7238, step b) only once
 *    ihp_pkey of the IHP has been filled and read back in this load (step
 *    c3 or c3all); itp pmdef 0x1420 only once srctgtact[254] (at the value
 *    of port_action[0]) and iswa_mac[254] have been written and read back
 *    in this load (step g);
 *  - grey: everything else, closed by default; a level opens only the
 *    offsets it names. Level STOCK names: itp xid 0x1400 and pmdef 0x1420,
 *    ihp 0x7010..0x7238 (less the QWA window of ihp_pkey 0x7180..0x71a0:
 *    table entries go through the steps only), cwi 0xa290/0xa310/0xa328,
 *    ivs 0x4750 and the tout/timer pair 0x46a0/0x46a8, otrunk ptr2lnk
 *    0x6900..0x69f8, msc 0x1f010/0x1f090/0x1f288/0x1f2c0 and
 *    0x1fc00..0x1fca8, iplqtx devrid 0x1b880..0x1b8b8; and, by QWA through
 *    the steps only, the ihp_pkey table of the IHP
 *    (0x7180). Level PKEY is STOCK plus the six other ihp_pkey tables
 *    (IPTI 0x8280, IPTO 0x9280, CWI 0xa400, CWO 0xb400, XHP 0xd500, HTX
 *    0x14180). Level ZERO
 * is PKEY plus: itp vlanid 0x1410 and forti_id 0x1418, iswa
 *    isw_dsp_qctl 0x4600 and isw_sse_thr 0x4608/0x4610 (registers); by QWA
 *    through the steps only, srctgtact[254] at the value of port_action[0]
 *    (not the stock one), iswa_mac[254], and the zeroing of the tables of
 *    the stock table init that the boot loader's stage D leaves with SRAM
 *    residue (step z, list and exclusions at fnp6x_dbg_ztbls). The 8
 *    engines 0xdc000 + i * 0x1000 (DMA address of a buffer), the tpe, bsrch
 *    and linear defaults, and itp port_map stay closed. Level XPX
 * is PLIF plus xgmii/xpx_vlan 0x16fc0 <- 0x0000a888, through step
 *    v only (never "wr"). Level HOSTFWD is XPX plus, by QWA through step r
 *    only, srctgtact[65] (port LIF of lan1) word 0 0x0ff00000 -> 0x00100000
 *    (fwd_tgtp 255 -> 1, the host LIF, as LIF 0), word 1 read and written
 *    back unchanged; and the read-only survey npdbg_miss: srctgtact[65],
 *    prt2tr[65] and trunkcfg[255] (the one read whose QWA command word,
 *    index 0xff, carries a 0xF nibble in the queue block: allowed for this
 *    table, this index and a read only; no write of the queue block opens).
 *    Level VS
 * is HOSTFWD plus, under hard values only:
 *    step i also writes iswa/ivs_mac_ctrl 0x4618 <- 1 (stock IVS init);
 *    step s1 the VS context srctgtact[73] (vsid 72 + 1, mb_num 3, mb_base
 *    0); step s2 the member list ivs_mb[0..2] (LIF 65, 66, 67); step s3
 *    srctgtact[65..67] at the switched value (src_act 3, fwd_tgtp 0x48,
 *    lrn / rfh / fwd), each only from the entry steps z / l / r left; and
 *    the read-only survey npdbg_vs. No host face (trunkcfg[255] write,
 *    otrunk of the VS): outside the level. Also: step sc1 srctgtact[72] (VS
 *    face, routed), step sc2 the hidden LIF 74 at the head of the VS
 *    (srctgtact[74], iswa_mac[74], ivs_mb[0..3], srctgtact[73] mb_num 4).
 *    Level CRC is VS plus, through one
 *    step each, from the loader's value only, once per load: etp/crcctrl
 *    0x1548 <- 0x0003c7fc (step c5, after e) and sse/qisw0 qctrl 0xC038 <-
 *    0xE7E7C7E3 (step d4, before s and any SSE session; qctrlx 0xC040 only
 *    read now, written, read back 0). Level TAG is CRC plus, by QWA
 *    through step tg only (after e, before c5), etp_tag_ctrl[64..74]
 *    written 0 where a bit is set. Level OSW
 * is TAG plus, through step osw only, once per load, before s
 *    and any SSE session, each register only from the value the boot
 *    loader leaves: the OSW egress path of FortiOS (osw dsp_qctl 0x67e8,
 *    osw_ehp_thr 0x67f0/0x67f8, osw pba_ctl 0x6270). Level IVR
 * is OSW plus, through step ivr only, once per load, before s1:
 *    the IVS domain reset of the stock IVS init (0x4750, 0x4618, 0x6780,
 *    0x46a0, 0x46a8 at their FortiOS values) and the flush of the 4112
 *    entries of the MAC table of the IVS by its command interface (cmd 4,
 *    dati 0). "wr" opens none of them. Values and formats
 *    of the table steps: below
 */
#ifndef NP6XLITE_DBG_H
#define NP6XLITE_DBG_H

#define NP6X_DBG_LVL_STOCK	894	/* stock NP init blocks, IHP ihp_pkey, srctgtact[254] */
#define NP6X_DBG_LVL_PKEY	897	/* STOCK plus the six other ihp_pkey tables */
#define NP6X_DBG_LVL_ZERO	898	/* PKEY plus LIF 254, zeroing, itp tags, isw thresholds */
#define NP6X_DBG_LVL_PLIF	899	/* ZERO plus the port LIFs 64..68 and their port_map keys */
#define NP6X_DBG_LVL_XPX	900	/* PLIF plus xgmii/xpx_vlan 0x16fc0, through step v only */
#define NP6X_DBG_LVL_HOSTFWD	901	/* XPX plus srctgtact[64..68] fwd_tgtp 1 (step r), npdbg_miss reads */
#define NP6X_DBG_LVL_VS	902	/* HOSTFWD plus the VS of lan1..lan3: steps i (0x4618), s1, s2, s3; g2; e */
#define NP6X_DBG_LVL_CRC	903	/* VS plus etp crcctrl (step c5) and sse qisw0 qctrl (step d4), */
#define NP6X_DBG_LVL_TAG	904	/* CRC plus etp_tag_ctrl[64..74] cleared (step tg) */
#define NP6X_DBG_LVL_OSW	906	/* TAG plus the OSW egress path of FortiOS (step osw) */
#define NP6X_DBG_LVL_IVR	908	/* OSW plus the IVS domain reset and MAC table flush (step ivr) */
#define NP6X_DBG_LVL_ANY	909	/* single level: any volatile write in the NP window (wr, seq) */
#define NP6X_DBG_ARM_MAX_S	120	/* dead man: longest armed window */
#define NP6X_DBG_BUDGET		64	/* register writes accepted per armed window */
#define NP6X_DBG_TBL_BUDGET	2048	/* table entry writes accepted per armed window */
#define NP6X_DBG_Z_BUDGET	4608	/* entry writes of step z per armed window (4519 at most) */

/* state of this load the gated writes need */
#define NP6X_DBG_ST_SRCTGT	BIT(0)	/* srctgtact[254] written (step g) and read back */
#define NP6X_DBG_ST_PKEY	BIT(1)	/* ihp_pkey of the IHP filled and read back */
#define NP6X_DBG_ST_PKEY6	BIT(2)	/* the six other ihp_pkey tables too */
#define NP6X_DBG_ST_ISWAMAC	BIT(3)	/* iswa_mac[254] written (step g) and read back */
#define NP6X_DBG_ST_ZERO	BIT(4)	/* step z done and read back (once per load) */
#define NP6X_DBG_ST_G		(NP6X_DBG_ST_SRCTGT | NP6X_DBG_ST_ISWAMAC)
#define NP6X_DBG_ST_PLIF	BIT(5)	/* port LIFs 64..68 written and read back (step l or l1) */
#define NP6X_DBG_ST_PMAP	BIT(6)	/* port_map keys of the port LIFs written, read back (step m) */
#define NP6X_DBG_ST_R		BIT(7)	/* srctgtact[64..68] fwd_tgtp 1 written and read back (step r) */
#define NP6X_DBG_ST_V		BIT(8)	/* step v played and read back */
#define NP6X_DBG_ST_I		BIT(9)	/* step i (with ivs_mac_ctrl) played */
#define NP6X_DBG_ST_S1		BIT(10)	/* VS context srctgtact[73] written and read back (step s1) */
#define NP6X_DBG_ST_S2		BIT(11)	/* VS members ivs_mb[0..2] written and read back (step s2) */
#define NP6X_DBG_ST_S3		BIT(12)	/* srctgtact[65..67] switched, read back (step s3) */
#define NP6X_DBG_ST_G2		BIT(13)	/* srctgtact[65] tgt_act 1 -> 2 written and read back (step g2) */
#define NP6X_DBG_ST_E		BIT(14)	/* etp core_tagx/core_tagy written and read back (step e) */
#define NP6X_DBG_ST_TG		BIT(15)	/* etp_tag_ctrl[64..74] read, cleared if set, read back (step tg) */
#define NP6X_DBG_ST_C5		BIT(16)	/* etp crcctrl written and read back (step c5) */
#define NP6X_DBG_ST_D4		BIT(17)	/* sse qisw0 qctrl written and read back (step d4) */
#define NP6X_DBG_ST_S		BIT(18)	/* step s played (isw_sse_thr, isw_dsp_qctl) */
#define NP6X_DBG_ST_SSE		BIT(19)	/* an SSE session inserted in this load (sse_cmd ins) */
#define NP6X_DBG_ST_SC1		BIT(20)	/* srctgtact[72] of the VS face written and read back (step sc1) */
#define NP6X_DBG_ST_SC2		BIT(21)	/* hidden LIF 74 at the head of the VS, mb_num 4 (step sc2) */
#define NP6X_DBG_ST_OSW		BIT(22)	/* osw dsp_qctl, ehp_thr, pba_ctl written and read back (step osw) */
#define NP6X_DBG_ST_IVR		BIT(23)	/* IVS domain reset and MAC table flushed (step ivr) */

/* rank of a level (each one contains the lower ones), 0 = unknown */
static inline unsigned int fnp6x_dbg_env_rank(unsigned int env)
{
	return env == NP6X_DBG_LVL_STOCK ? 1 : env == NP6X_DBG_LVL_PKEY ? 2 :
	       env == NP6X_DBG_LVL_ZERO ? 3 : env == NP6X_DBG_LVL_PLIF ? 4 :
	       env == NP6X_DBG_LVL_XPX ? 5 : env == NP6X_DBG_LVL_HOSTFWD ? 6 :
	       env == NP6X_DBG_LVL_VS ? 7 : env == NP6X_DBG_LVL_CRC ? 8 :
	       env == NP6X_DBG_LVL_TAG ? 9 : env == NP6X_DBG_LVL_OSW ? 10 :
	       env == NP6X_DBG_LVL_IVR ? 11 : env == NP6X_DBG_LVL_ANY ? 12 : 0;
}

static inline int fnp6x_dbg_env_known(unsigned int env)
{
	return fnp6x_dbg_env_rank(env) != 0;
}

#define NP6X_DBG_LOG_N		128	/* register writes kept for debugfs npdbg_log */

/* not NP blocks inside the window: p2a bridge (with the AXI hole), GPIO, pin mux */
#define NP6X_DBG_P2A_LO		0x1f100
#define NP6X_DBG_P2A_HI		0x1f280
#define NP6X_DBG_GPIO_LO	0x1f500
#define NP6X_DBG_GPIO_HI	0x1f700
/* EHP block (dump 0x7380..0x7590) */
#define NP6X_DBG_EHP_LO		0x7300
#define NP6X_DBG_EHP_HI		0x7600

static inline int fnp6x_dbg_excluded(const struct fnp6x_layout *l, u32 off)
{
	if (off & 3 || off >= l->win_size)
		return 1;
	if (off >= l->hole_lo && off < l->hole_hi)
		return 1;
	if (off >= NP6X_DBG_P2A_LO && off < NP6X_DBG_P2A_HI)
		return 1;
	return off >= NP6X_DBG_GPIO_LO && off < NP6X_DBG_GPIO_HI;
}

static inline int fnp6x_dbg_nibble_f(u32 val)
{
	unsigned int i;

	for (i = 0; i < 32; i += 4)
		if (((val >> i) & 0xf) == 0xf)
			return 1;
	return 0;
}

/* queue registers: iswq, iswqa, osw (with its thresholds), host queues and their DMA parameters */
static inline int fnp6x_dbg_queue_reg(const struct fnp6x_layout *l, u32 off)
{
	u32 q_end = l->htxq0 + l->nr_queues * l->q_step;

	if (off >= 0x2000 && off < 0x3200)
		return 1;
	if (off >= 0x6000 && off < 0x6900)
		return 1;
	if (off >= l->hrxq0 && off < q_end)
		return 1;
	return off >= l->hrxq_dma0 - 0x68 &&
	       off < l->htxq_dma0 - 0x68 + l->nr_queues * l->qdma_step;
}

/*
 * itp pmdef 0x1420 with a non-zero pm_def (bits 9:0): definitive blacklist
 * pm_def 254 cut every ingress frame with or without
 * srctgtact[254] / iswa_mac[254]; pm_def stays 0.
 */
#define NP6X_DBG_PMDEF		0x1420
#define NP6X_DBG_PMDEF_DEF	GENMASK(9, 0)

static inline int fnp6x_dbg_black(const struct fnp6x_layout *l, u32 off, u32 val)
{
	if (off >= NP6X_DBG_EHP_LO && off < NP6X_DBG_EHP_HI)
		return 1;
	if (off == NP6X_DBG_PMDEF && (val & NP6X_DBG_PMDEF_DEF))
		return 1;
	return fnp6x_dbg_queue_reg(l, off) && fnp6x_dbg_nibble_f(val);
}

struct fnp6x_dbg_zone {
	u32 lo, hi;		/* first and last offset, 8-byte stride */
};

/* the grey zones opens (decision text, offsets relative to 0xF5000000) */
static const struct fnp6x_dbg_zone fnp6x_dbg_env894[] = {
	{ 0x1400, 0x1400 },	/* itp xid (stock IHP init) */
	{ 0x1420, 0x1420 },	/* itp pmdef (stock default actions) */
	{ 0x46a0, 0x46a0 },	/* ivs_mac_tout (stock IVS init, "tout" register) */
	{ 0x46a8, 0x46a8 },	/* ivs_mac_timer (stock IVS init, timer register) */
	{ 0x4750, 0x4750 },	/* ivs_mac_l3_l4_fltr_ctrl (stock IVS init) */
	{ 0x6900, 0x69f8 },	/* otrunk ptr2lnk_mask_0..15, ptr2lnk_ctrl_0..15 */
	{ 0x7010, 0x7238 },	/* ihp (stock IHP init) */
	{ 0xa290, 0xa290 },	/* cwi ihp_ctrl ctrl (stock CWI init) */
	{ 0xa310, 0xa310 },	/* cwi ihp_chk l4aps_ctrl */
	{ 0xa328, 0xa328 },	/* cwi ihp_chk tcpchk_ctrl */
	{ 0x1b880, 0x1b8b8 },	/* iplqtx devrid_0..7 (engine counters) */
	{ 0x1f010, 0x1f010 },	/* msc rsplit_ipl_top preg0 */
	{ 0x1f090, 0x1f090 },	/* msc wsplit_ipl_top preg0 */
	{ 0x1f288, 0x1f288 },	/* msc rarb2_ipl_top pri_en */
	{ 0x1f2c0, 0x1f2c0 },	/* msc rarb2_ipl_top ostm1_03 */
	{ 0x1fc00, 0x1fca8 },	/* msc dmux_minmax_0..7, idmap0 p0..p2 config */
};

/* the registers adds */
static const struct fnp6x_dbg_zone fnp6x_dbg_env898[] = {
	{ 0x1410, 0x1418 },	/* itp vlanid, forti_id (step t) */
	{ 0x4600, 0x4610 },	/* iswa isw_dsp_qctl, isw_sse_thr_0_1, isw_sse_thr_2_3 (step s) */
};

/* the register adds: itp port_map phtsize (step h) */
#define NP6X_DBG_PHTSIZE	0x1238
#define NP6X_DBG_PHTSIZE_VAL	0x007f0040	/* 0x7f end of chain, 0x40 rows of the head table */
static const struct fnp6x_dbg_zone fnp6x_dbg_env899[] = {
	{ NP6X_DBG_PHTSIZE, NP6X_DBG_PHTSIZE },
};

static inline int fnp6x_dbg_in_zones(const struct fnp6x_dbg_zone *z, unsigned int n, u32 off)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		if (off >= z[i].lo && off <= z[i].hi && !((off - z[i].lo) & 7))
			return 1;
	return 0;
}

/* QWA window (ctrl, datal, datah, datax, datay) of the ihp_pkey table of the IHP */
#define NP6X_DBG_PKEY_IHP	0x7180

static inline int fnp6x_dbg_in_env(u32 off, unsigned int env)
{
	if (!fnp6x_dbg_env_known(env))
		return 0;
	if (off >= NP6X_DBG_PKEY_IHP && off <= NP6X_DBG_PKEY_IHP + 0x20)
		return 0;
	if (fnp6x_dbg_in_zones(fnp6x_dbg_env894, sizeof(fnp6x_dbg_env894) /
			       sizeof(fnp6x_dbg_env894[0]), off))
		return 1;
	if (fnp6x_dbg_env_rank(env) >= 4 &&
	    fnp6x_dbg_in_zones(fnp6x_dbg_env899, sizeof(fnp6x_dbg_env899) /
			       sizeof(fnp6x_dbg_env899[0]), off))
		return 1;
	return fnp6x_dbg_env_rank(env) >= 3 &&
	       fnp6x_dbg_in_zones(fnp6x_dbg_env898, sizeof(fnp6x_dbg_env898) /
				  sizeof(fnp6x_dbg_env898[0]), off);
}

/*
 * State bits a register write needs: b and itp xid after c3;
 * itp pmdef only after step g in this load (srctgtact[254] at the value of
 * port_action[0] and iswa_mac[254], both read back; ZERO: pmdef
 * without them sinks every frame).
 */
static inline unsigned int fnp6x_dbg_need(u32 off)
{
	if (off == 0x1400 || (off >= 0x7010 && off <= 0x7238))
		return NP6X_DBG_ST_PKEY;
	if (off == NP6X_DBG_PMDEF)
		return NP6X_DBG_ST_G;
	return 0;
}

/*
 * Step x (level PLIF): itp xid at the stock value of
 * the stock tag init, without c3. The
 * gate of 0x1400 is lifted for this step, this register and this value
 * only: "wr" (generic writer) and b keep it.
 */
#define NP6X_DBG_XID		0x1400
#define NP6X_DBG_XID_STOCK	0x0001a888

static inline int fnp6x_dbg_step_is_x(const char *step)
{
	return step && step[0] == 'x' && !step[1];
}

/* state bits a write of <val> at <off> by step <step> (NULL: wr) needs */
static inline unsigned int fnp6x_dbg_need_step(const char *step, u32 off, u32 val)
{
	if (fnp6x_dbg_step_is_x(step) && off == NP6X_DBG_XID && val == NP6X_DBG_XID_STOCK)
		return 0;
	return fnp6x_dbg_need(off);
}

/*
 * Step v (level XPX): the TPID of
 * the fabric tag the XPX ports insert (xgmii/xpx_vlan cfg_vlan_tpid), at the
 * stock value of the tag init. The offset is in no zone: only step
 * v, this value and level XPX open it; "wr" (generic writer) never.
 */
#define NP6X_DBG_XPXV		0x16fc0
#define NP6X_DBG_XPXV_STOCK	0x0000a888

static inline int fnp6x_dbg_step_is_v(const char *step)
{
	return step && step[0] == 'v' && !step[1];
}

/*
 * Step i: also
 * iswa/ivs_mac_ctrl 0x4618 <- 1, the enable bit the stock IVS init sets
 * (read 0 before the lookup state, 1 under it; FortiOS reads 1). The offset
 * is in no zone: step i, this value and level VS only; "wr" never.
 */
#define NP6X_DBG_IVSCTL		0x4618
#define NP6X_DBG_IVSCTL_STOCK	0x00000001

static inline int fnp6x_dbg_step_is_i(const char *step)
{
	return step && step[0] == 'i' && !step[1];
}

/*
 * Step e (etp core tags 0x1508/0x1510 <- 0x0000a888):
 * the TPIDs the etp
 * recognises on its way out to the wire ports, etp/core_tagx 0x1508
 * and etp/core_tagy 0x1510 (the fabric tag the XPX inserts at
 * 0x88a8 once step v is played), at the stock value the tag init
 * writes. The boot loader leaves 0x83
 * and 0x82 there: the Y 0x88a8 then stays on
 * the wire. Two offsets in no zone: only step e, this value and level
 * VS open them; "wr" never. The module plays e after v, once per load,
 * and only from the loader's pair (fnp6x_dbg_e_entry), else nothing is
 * written. etp tag_ctrl 0x1480 and 0x1540..0x1568 stay closed to e and
 * to "wr" (crcctrl 0x1548 through step c5 only, etp_tag_ctrl[64..74]
 * through step tg only).
 */
#define NP6X_DBG_ETPX		0x1508		/* etp/core_tagx */
#define NP6X_DBG_ETPY		0x1510		/* etp/core_tagy */
#define NP6X_DBG_ETP_STOCK	0x0000a888
#define NP6X_DBG_ETPX_LDR	0x00000083	/* left by the boot loader (R0) */
#define NP6X_DBG_ETPY_LDR	0x00000082

static inline int fnp6x_dbg_step_is_e(const char *step)
{
	return step && step[0] == 'e' && !step[1];
}

/* 1 when the etp tags <x> (0x1508) and <y> (0x1510) read before step e are the loader's */
static inline int fnp6x_dbg_e_entry(u32 x, u32 y)
{
	return x == NP6X_DBG_ETPX_LDR && y == NP6X_DBG_ETPY_LDR;
}

/*
 * Step c5 (C5):
 * etp/crcctrl 0x1548, the one etp register of 0x1540..0x1568
 * that differs from FortiOS (0x0003c7fc) under our images: the
 * boot loader leaves 0xffffffff there (mask word of its stage D). Only
 * from 0xffffffff (fnp6x_dbg_c5_entry), else nothing written; after e,
 * once per load. In no zone: only step c5, this value and level CRC
 * open it; "wr" never. 0x1540 (tce_ctrl, already 0x0000083c, C4) stays
 * closed, as 0x1560/0x1568.
 */
#define NP6X_DBG_CRC		0x1548		/* etp/crcctrl */
#define NP6X_DBG_CRC_STOCK	0x0003c7fc
#define NP6X_DBG_CRC_LDR	0xffffffff	/* left by the boot loader */

static inline int fnp6x_dbg_step_is_c5(const char *step)
{
	return step && step[0] == 'c' && step[1] == '5' && !step[2];
}

static inline int fnp6x_dbg_c5_entry(u32 crc)
{
	return crc == NP6X_DBG_CRC_LDR;
}

/*
 * Step d4 (D4): the limits
 * of the eight sub-queues of the SSE input, sse/qisw0 qctrl 0xC038, at
 * the value the stock queue limit set-up writes first, 0xE7E7C7E3.
 * Only from the loader's pair 0xeceae8e7 / 0x00000000 (fnp6x_dbg_d4_entry),
 * else nothing written; once per load, before step s and before any SSE
 * session of this load (the lif 65 session of P2). Queue fields are
 * nibbles: a value with a 0xF nibble is refused (pdqctl blacklist). In no
 * zone: only step d4, this value and level CRC open it; "wr" never.
 * qctrlx 0xC040 (0xE7E7E7E7 written,
 * read back 0 on three boots) is no longer written by anything: step d4
 * reads it before and after (npdbg_regs line "npdbg").
 */
#define NP6X_DBG_QCTL		0xc038		/* sse/qisw0/qctrl */
#define NP6X_DBG_QCTLX		0xc040		/* sse/qisw0/qctrlx: read only */
#define NP6X_DBG_QCTL_STOCK	0xe7e7c7e3
#define NP6X_DBG_QCTL_LDR	0xeceae8e7	/* left by the boot loader */
#define NP6X_DBG_QCTLX_LDR	0x00000000

static inline int fnp6x_dbg_step_is_d4(const char *step)
{
	return step && step[0] == 'd' && step[1] == '4' && !step[2];
}

static inline int fnp6x_dbg_d4_entry(u32 q, u32 qx)
{
	return q == NP6X_DBG_QCTL_LDR && qx == NP6X_DBG_QCTLX_LDR;
}

/*
 * Step osw (C1, C2,
 * C4; values read outside the freeze): the egress path
 * of the OSW that the rewriting ("full") session takes, at the values
 * FortiOS runs with (stock host queue set-up):
 * osw dsp_qctl 0x67e8 0xffffffff -> 0xfffffffe (ehp_en 0), osw_ehp_thr_0_1
 * 0x67f0 and _2_3 0x67f8 0x000f000f -> 0xffffffff, osw pba_ctl 0x6270
 * 0x00501040 -> 0x004c1026, in this order. Each one only from the value
 * the boot loader leaves (fnp6x_dbg_osw_entry, all four read before the
 * first write), else nothing written; once per load, before step s and
 * before any SSE session. The OSW block is a queue block (0x6000..0x68ff):
 * its "0xF nibble" rule is lifted for these four (offset, value) pairs and
 * this step only (fnp6x_dbg_osw_lift); they are threshold and enable
 * words of the OSW, not pdqctl queue fields, and outside the EHP block
 * (0x7300..0x75ff). In no zone: only step osw, these values and level
 * OSW open them; "wr" never. The other OSW thresholds (cwpo/cwpi 0x6860..
 * 0x6878, C3) stay closed.
 */
#define NP6X_DBG_OSW_DSPQ	0x67e8		/* osw dsp_qctl */
#define NP6X_DBG_OSW_EHP01	0x67f0		/* osw_ehp_thr_0_1 */
#define NP6X_DBG_OSW_EHP23	0x67f8		/* osw_ehp_thr_2_3 */
#define NP6X_DBG_OSW_PBA	0x6270		/* osw pba_ctl */
#define NP6X_DBG_OSW_N		4

struct fnp6x_dbg_osw_reg {
	u32 off, ldr, stock;
};

/* write order of step osw: offset, loader's value (only entry), FortiOS value */
static const struct fnp6x_dbg_osw_reg fnp6x_dbg_osw_regs[NP6X_DBG_OSW_N] = {
	{ NP6X_DBG_OSW_DSPQ, 0xffffffff, 0xfffffffe },
	{ NP6X_DBG_OSW_EHP01, 0x000f000f, 0xffffffff },
	{ NP6X_DBG_OSW_EHP23, 0x000f000f, 0xffffffff },
	{ NP6X_DBG_OSW_PBA, 0x00501040, 0x004c1026 },
};

static inline int fnp6x_dbg_step_is_osw(const char *step)
{
	return step && step[0] == 'o' && step[1] == 's' && step[2] == 'w' && !step[3];
}

/* index of <off> in fnp6x_dbg_osw_regs, -1 when it is not one of the four */
static inline int fnp6x_dbg_osw_idx(u32 off)
{
	unsigned int i;

	for (i = 0; i < NP6X_DBG_OSW_N; i++)
		if (fnp6x_dbg_osw_regs[i].off == off)
			return i;
	return -1;
}

/* 1 when the four values <b> read before step osw (write order) are the loader's */
static inline int fnp6x_dbg_osw_entry(const u32 *b)
{
	unsigned int i;

	for (i = 0; i < NP6X_DBG_OSW_N; i++)
		if (b[i] != fnp6x_dbg_osw_regs[i].ldr)
			return 0;
	return 1;
}

/* 1 when step <step> writes <val> at <off> as step osw does, under <env> */
static inline int fnp6x_dbg_osw_pair(const char *step, u32 off, u32 val, unsigned int env)
{
	int i = fnp6x_dbg_osw_idx(off);

	return i >= 0 && fnp6x_dbg_step_is_osw(step) && val == fnp6x_dbg_osw_regs[i].stock &&
	       fnp6x_dbg_env_rank(env) >= fnp6x_dbg_env_rank(NP6X_DBG_LVL_OSW);
}

/*
 * Step ivr:
 * the reset of the IVS domain that
 * the stock IVS init does, in its order, at the values of
 * the stock init: ivs_mac_l3_l4_fltr_ctrl 0x4750 <- 0, ivs_mac_ctrl 0x4618
 * <- 1, osw_ivs_mac_ctrl 0x6780 <- 0x10001, ivs_mac_tout 0x46a0 <- 0xa
 * (whole word; cur_timer [16:29] is a hardware counter, left out of the
 * read-back check), ivs_mac_timer 0x46a8 <- 0x2ee000; then the flush of
 * the stock MAC table flush: dati0 0x46e0, dati1 0x46e8 <- 0
 * once, then mgm_cmd 0x46c0 <- start | addr << 3 | cmd 4 for addr 0..0xfff,
 * then 0x1000..0x100f (4112), done (bit 17) awaited on mgm_cmd (bounded),
 * the last word written back without start. FortiOS sets 0x4618 and 0x6780
 * by read-modify-write (|= 1): the step writes these values only when
 * the value read has no bit outside them (fnp6x_dbg_ivr_entry). Once per
 * load, before s1 (and s2, s3, sc1, sc2). The key registers 0x46c8..0x46d8,
 * dato 0x46f0/0x46f8 and mgm_sta 0x47e0 are never written; insert (cmd 1,
 * 2), delete (3) and lookup (0) are never started (C3 not granted). In no
 * zone for "wr": none of these offsets is open to the generic writer.
 */
#define NP6X_DBG_IVR_N		5
#define NP6X_DBG_IVR_CMD	0x46c0		/* ivs_mac_mgm_cmd */
#define NP6X_DBG_IVR_KEY0	0x46c8		/* ivs_mac_key0 (never written) */
#define NP6X_DBG_IVR_DATI0	0x46e0		/* ivs_mac_dati0 */
#define NP6X_DBG_IVR_DATI1	0x46e8		/* ivs_mac_dati1 */
#define NP6X_DBG_IVR_DATO1	0x46f8		/* ivs_mac_dato1 (never written) */
#define NP6X_DBG_IVR_STA	0x47e0		/* ivs_mac_mgm_sta (read only) */
#define NP6X_DBG_IVR_CLR	0x4		/* cmd 4: dati written to the address */
#define NP6X_DBG_IVR_START	BIT(16)
#define NP6X_DBG_IVR_DONE	BIT(17)
#define NP6X_DBG_IVR_ASHIFT	3
#define NP6X_DBG_IVR_AMASK	0x1fff
#define NP6X_DBG_IVR_FLUSH_N	0x1010		/* 0..0xfff, then 0x1000..0x100f */
#define NP6X_DBG_IVR_POLLS	1000		/* reads of done per command */
#define NP6X_DBG_IVR_TOUT	0x46a0
#define NP6X_DBG_IVR_TIMER_CNT	0x3fff0000	/* cur_timer of ivs_mac_tout, a counter */
#define NP6X_DBG_IVR_WRITES	(NP6X_DBG_IVR_N + 3)	/* budget: 5 registers, dati0/1, last word */

struct fnp6x_dbg_ivr_reg {
	u32 off, val;
	u8 rmw;		/* FortiOS sets bit 0 by RMW: only from a value inside val */
};

/* write order of step ivr (stock IVS init), the values of the stock init */
static const struct fnp6x_dbg_ivr_reg fnp6x_dbg_ivr_regs[NP6X_DBG_IVR_N] = {
	{ 0x4750, 0x00000000, 0 },
	{ 0x4618, 0x00000001, 1 },
	{ 0x6780, 0x00010001, 1 },
	{ 0x46a0, 0x0000000a, 0 },
	{ 0x46a8, 0x002ee000, 0 },
};

static inline int fnp6x_dbg_step_is_ivr(const char *step)
{
	return step && step[0] == 'i' && step[1] == 'v' && step[2] == 'r' && !step[3];
}

/* index of <off> in fnp6x_dbg_ivr_regs, -1 when it is not one of the five */
static inline int fnp6x_dbg_ivr_idx(u32 off)
{
	unsigned int i;

	for (i = 0; i < NP6X_DBG_IVR_N; i++)
		if (fnp6x_dbg_ivr_regs[i].off == off)
			return i;
	return -1;
}

/* the command interface of the IVS: mgm_cmd, keys, dati, dato, mgm_sta */
static inline int fnp6x_dbg_ivr_mgm(u32 off)
{
	return (off >= NP6X_DBG_IVR_CMD && off <= NP6X_DBG_IVR_DATO1) || off == NP6X_DBG_IVR_STA;
}

/* the flush word of address <addr>, 0 out of range */
static inline u32 fnp6x_dbg_ivr_word(u32 addr)
{
	if (addr >= NP6X_DBG_IVR_FLUSH_N)
		return 0;
	return NP6X_DBG_IVR_START | addr << NP6X_DBG_IVR_ASHIFT | NP6X_DBG_IVR_CLR;
}

/* a mgm_cmd word step ivr may write: a flush word, or one without start (cmd 4, in range) */
static inline int fnp6x_dbg_ivr_cmd_ok(u32 val)
{
	u32 a = (val >> NP6X_DBG_IVR_ASHIFT) & NP6X_DBG_IVR_AMASK;

	if (val & NP6X_DBG_IVR_START)
		return val == fnp6x_dbg_ivr_word(a);
	return a < NP6X_DBG_IVR_FLUSH_N && val == (a << NP6X_DBG_IVR_ASHIFT | NP6X_DBG_IVR_CLR);
}

/* 1 when the five values <b> read before step ivr (write order) let it write */
static inline int fnp6x_dbg_ivr_entry(const u32 *b)
{
	unsigned int i;

	for (i = 0; i < NP6X_DBG_IVR_N; i++)
		if (fnp6x_dbg_ivr_regs[i].rmw && (b[i] & ~fnp6x_dbg_ivr_regs[i].val))
			return 0;
	return 1;
}

/* the older steps that write 0x4750, 0x4618, 0x46a0, 0x46a8 (stock IVS init): d, d2, i */
static inline int fnp6x_dbg_ivr_legacy(const char *step)
{
	return step && ((step[0] == 'd' && (!step[1] || (step[1] == '2' && !step[2]))) ||
			(step[0] == 'i' && !step[1]));
}

/* 1 when step <step> writes <val> at <off> as step ivr does, under <env> */
static inline int fnp6x_dbg_ivr_pair(const char *step, u32 off, u32 val, unsigned int env)
{
	int i = fnp6x_dbg_ivr_idx(off);

	if (!fnp6x_dbg_step_is_ivr(step) ||
	    fnp6x_dbg_env_rank(env) < fnp6x_dbg_env_rank(NP6X_DBG_LVL_IVR))
		return 0;
	if (i >= 0)
		return val == fnp6x_dbg_ivr_regs[i].val;
	if (off == NP6X_DBG_IVR_DATI0 || off == NP6X_DBG_IVR_DATI1)
		return val == 0;
	if (off == NP6X_DBG_IVR_CMD)
		return fnp6x_dbg_ivr_cmd_ok(val);
	return 0;
}

/*
 * Level ANY: the generic writers (NULL,
 * "wr" of npdbg_cmd, "seq" of the sequence interpreter) write any value at
 * any offset of the NP window that fnp6x_dbg_excluded admits (aligned,
 * inside the window, not the AXI hole, the p2a bridge, the GPIO / pin mux):
 * no blacklist (EHP, 0xF nibbles of the queue registers, pmdef, 0xC040
 * included), no gate on the state of the load, no condition on the value
 * read before. The named steps keep their own rules (ANY ranks above IVR).
 */
static inline int fnp6x_dbg_step_generic(const char *step)
{
	return !step || !strcmp(step, "wr") || !strcmp(step, "seq");
}

static inline int fnp6x_dbg_env909_open(const struct fnp6x_layout *l, const char *step, u32 off,
					unsigned int env)
{
	return env == NP6X_DBG_LVL_ANY && fnp6x_dbg_step_generic(step) &&
	       !fnp6x_dbg_excluded(l, off);
}

/* <off> open under <env> to a write of <val> by step <step> (NULL: wr) */
static inline int fnp6x_dbg_in_env_step(const char *step, u32 off, u32 val, unsigned int env)
{
	/*
	 * the offsets of step ivr are open to it at its values; never
	 * to wr; the command interface and 0x6780 to no other step; 0x4750,
	 * 0x4618, 0x46a0, 0x46a8 to steps d, d2, i only, by the rules below
	 */
	if (fnp6x_dbg_ivr_idx(off) >= 0 || fnp6x_dbg_ivr_mgm(off)) {
		if (fnp6x_dbg_step_is_ivr(step))
			return fnp6x_dbg_ivr_pair(step, off, val, env);
		if (!fnp6x_dbg_ivr_legacy(step) || fnp6x_dbg_ivr_mgm(off) ||
		    off == fnp6x_dbg_ivr_regs[2].off)
			return 0;
	}
	if (fnp6x_dbg_osw_idx(off) >= 0)
		return fnp6x_dbg_osw_pair(step, off, val, env);	/* step osw only */
	if (off == NP6X_DBG_CRC)
		return fnp6x_dbg_step_is_c5(step) && val == NP6X_DBG_CRC_STOCK &&
		       fnp6x_dbg_env_rank(env) >= fnp6x_dbg_env_rank(NP6X_DBG_LVL_CRC);
	if (off == NP6X_DBG_QCTLX)
		return 0;	/* read only, no step, no level */
	if (off == NP6X_DBG_QCTL)
		return fnp6x_dbg_step_is_d4(step) && !fnp6x_dbg_nibble_f(val) &&
		       val == NP6X_DBG_QCTL_STOCK &&
		       fnp6x_dbg_env_rank(env) >= fnp6x_dbg_env_rank(NP6X_DBG_LVL_CRC);
	if (off == NP6X_DBG_ETPX || off == NP6X_DBG_ETPY)
		return fnp6x_dbg_step_is_e(step) && val == NP6X_DBG_ETP_STOCK &&
		       fnp6x_dbg_env_rank(env) >= fnp6x_dbg_env_rank(NP6X_DBG_LVL_VS);
	if (off == NP6X_DBG_XPXV)
		return fnp6x_dbg_step_is_v(step) && val == NP6X_DBG_XPXV_STOCK &&
		       fnp6x_dbg_env_rank(env) >= fnp6x_dbg_env_rank(NP6X_DBG_LVL_XPX);
	if (off == NP6X_DBG_IVSCTL)
		return fnp6x_dbg_step_is_i(step) && val == NP6X_DBG_IVSCTL_STOCK &&
		       fnp6x_dbg_env_rank(env) >= fnp6x_dbg_env_rank(NP6X_DBG_LVL_VS);
	return fnp6x_dbg_in_env(off, env);
}

/*
 * A register write of <val> at <off> by the debug writer under level
 * <env> (0: none), with the state <st> (NP6X_DBG_ST_*) of this load.
 */
static inline int fnp6x_dbg_wr_allowed_step(const struct fnp6x_layout *l, const char *step,
					    u32 off, u32 val, unsigned int env, unsigned int st)
{
	unsigned int need = fnp6x_dbg_need_step(step, off, val);

	if (env == NP6X_DBG_LVL_ANY && fnp6x_dbg_step_generic(step))
		return fnp6x_dbg_env909_open(l, step, off, env);
	/*
	 * the queue-register 0xF rule of the OSW block is lifted for the
	 * four (offset, value) pairs of step osw only (fnp6x_dbg_osw_pair); the
	 * EHP block and pmdef rules of fnp6x_dbg_black never are
	 */
	if (fnp6x_dbg_excluded(l, off) ||
	    (fnp6x_dbg_black(l, off, val) && !fnp6x_dbg_osw_pair(step, off, val, env)))
		return 0;
	if ((need & st) != need)
		return 0;
	return fnp6x_dbg_in_env_step(step, off, val, env);
}

/* the same for the generic writer "wr" (every gate kept) */
static inline int fnp6x_dbg_wr_allowed(const struct fnp6x_layout *l, u32 off, u32 val,
				       unsigned int env, unsigned int st)
{
	return fnp6x_dbg_wr_allowed_step(l, NULL, off, val, env, st);
}

/*
 * Tables written by QWA through the steps:
 * ctrl offset, entries the level opens, width in bits (stock table descriptors),
 * lowest level opening it.
 */
struct fnp6x_dbg_tbl {
	u32 ctrl;
	u16 lo, hi;
	u8 width;
	unsigned int env;
	const char *name;
	u8 mac;			/* entries may hold a MAC address: never printed */
};

enum { NP6X_DBG_T_SRCTGT, NP6X_DBG_T_PKEY0, NP6X_DBG_T_ISWAMAC = 8 };	/* index in fnp6x_dbg_tbls */
#define NP6X_DBG_SRCTGT_IDX	254	/* LIF 254: pm_def of the stock firmware */
#define NP6X_DBG_NR_PKEY	7

static const struct fnp6x_dbg_tbl fnp6x_dbg_tbls[] = {
	{ 0x04000, 254, 254, 60, NP6X_DBG_LVL_ZERO, "iswa/srctgtact" },	/*, indirect (step g) */
	/* the seven ihp_pkey tables, in descriptor order */
	{ 0x07180, 0, 0xff, 44, NP6X_DBG_LVL_STOCK, "ihp/ihp_pkey" },
	{ 0x08280, 0, 0xff, 44, NP6X_DBG_LVL_PKEY, "ipti/ihp_pkey" },
	{ 0x09280, 0, 0xff, 44, NP6X_DBG_LVL_PKEY, "ipto/ihp_pkey" },
	{ 0x0a400, 0, 0xff, 44, NP6X_DBG_LVL_PKEY, "cwi/ihp_pkey" },
	{ 0x0b400, 0, 0xff, 44, NP6X_DBG_LVL_PKEY, "cwo/ihp_pkey" },
	{ 0x0d500, 0, 0xff, 44, NP6X_DBG_LVL_PKEY, "xhp/ihp_pkey" },
	{ 0x14180, 0, 0xff, 44, NP6X_DBG_LVL_PKEY, "htx/ihp_pkey" },
	{ 0x04400, 254, 254, 51, NP6X_DBG_LVL_ZERO, "iswa/mac", 1 },	/* (step g) */
};

/* entry <idx> of table <t> open under level <env> */
static inline int fnp6x_dbg_tbl_open(const struct fnp6x_dbg_tbl *t, u32 idx, unsigned int env)
{
	if (!fnp6x_dbg_env_known(env) || idx < t->lo || idx > t->hi)
		return 0;
	return fnp6x_dbg_env_rank(env) >= fnp6x_dbg_env_rank(t->env);
}

/*
 * Step z: the
 * tables the stock table init zeroes at every stock start
 * and that nothing of ours writes, in the order of the stock table
 * descriptors (ctrl, size and width taken from them). Every entry written 0
 * (4 words), read back, then the whole set read again; the entries step z
 * keeps (fnp6x_dbg_z_keep) are read before and after and must not move.
 *
 * Left out of the zeroing, on purpose (table by table, check):
 *  - srctgtact[0] (port_action of LIF 0, stage D and lif0_init: the wan
 *    and the host path of every frame under pm_def 0), never touched;
 *    srctgtact[1] (host LIF, lif_cfg[1] set by the driver) and the LIFs
 *    of the board ports (2..5: a, lan3, lan2, lan1, fnp6x_lif_tables):
 *    kept, read before and after; srctgtact[254]: step g writes it;
 *  - ISWP_MCAM 0x5780 (184 bits) and ISWP_PCAM 0x5800 (133 bits): wider
 *    than 128 bits, the stock code writes them by
 *    a wider stock writer (more data words), not established: the
 *    4-word QWA of this writer would leave them half written;
 *  - OSW_TUNIF 0x6180 and the otrunk tables 0x6480..0x6700 (TRUNKCFG,
 *    PORTCFG, TR2PRT, PRT2TR, PRT2LNK, OSW_LPBK_XLT_SLIF): inside the
 *    queue block 0x6000..0x68ff of the hard blacklist (a 0xF nibble in
 *    the command word, i.e. index 0x0f, 0x1f..., is refused), and
 *    TRUNKCFG[0..1], PORTCFG (lif_cfg) [0..5], PRT2TR (port_trunk) [0..5]
 *    hold the stage D and driver entries every frame depends on;
 *  - the tables stage D writes (itp port_map, tce, ihp/htx pkey, spvact,
 *    iswa 0x4280, iswp 0x5200/0x5400, etp tag_ctrl) and iswa_mac (driver
 *    and step g): not in level ZERO's zeroing list.
 */
struct fnp6x_dbg_ztbl {
	u32 ctrl;
	u16 lo, hi;
	u8 width;
	const char *name;
	u8 mac;
};

static const struct fnp6x_dbg_ztbl fnp6x_dbg_ztbls[] = {
	{ 0x04000, 1, 0x0ff, 60, "iswa/srctgtact" },		/*, less fnp6x_dbg_z_keep */
	{ 0x04300, 0, 0x01f, 39, "iswa/etheract0" },
	{ 0x04580, 0, 0x007, 32, "iswa/tunif" },
	{ 0x05000, 0, 0x03f,  3, "iswp/proto" },
	{ 0x05080, 0, 0x0ff,  3, "iswp/tos" },
	{ 0x05100, 0, 0x03f,  3, "iswp/vlanether" },
	{ 0x05180, 0, 0x3ff,  3, "iswp/prioall" },
	{ 0x05480, 0, 0x3ff, 32, "iswp/ivs_mb" },
	{ 0x05500, 0, 0x3ff, 41, "iswp/ent", 1 },		/* (ivs_mac ent_0) */
	{ 0x05900, 0, 0x0ff,  1, "iswp/slif_tce_act" },
	{ 0x05980, 0, 0x0ff,  2, "iswp/tlif_tce_act" },
	{ 0x06a00, 0, 0x0ff,  8, "otrunk/osw_tun_xlate" },
};
#define NP6X_DBG_NR_Z	(sizeof(fnp6x_dbg_ztbls) / sizeof(fnp6x_dbg_ztbls[0]))
#define NP6X_DBG_Z_LIFS	32	/* LIFs of the driver (NP6X_MAX_LIF): the mask below */

/*
 * Entry <idx> of zero table <t> kept by step z: srctgtact[0] always (hard,
 * whatever <lifmask>), srctgtact[254] (step g), and srctgtact[lif] of
 * every LIF below 32 whose bit <lifmask> (the driver's LIFs) carries.
 */
static inline int fnp6x_dbg_z_keep(const struct fnp6x_dbg_ztbl *t, u32 idx, u32 lifmask)
{
	if (t->ctrl != 0x04000)
		return 0;
	if (idx == 0 || idx == NP6X_DBG_SRCTGT_IDX)
		return 1;
	return idx < NP6X_DBG_Z_LIFS && (lifmask >> idx & 1);
}

/* entry writes of step z, upper bound (no entry kept) */
static inline unsigned int fnp6x_dbg_z_entries(void)
{
	unsigned int i, n = 0;

	for (i = 0; i < NP6X_DBG_NR_Z; i++)
		n += fnp6x_dbg_ztbls[i].hi - fnp6x_dbg_ztbls[i].lo + 1;
	return n;
}

/* the window of zero table <t> open for step z: level ZERO, never index 0 of srctgtact */
static inline int fnp6x_dbg_z_open(const struct fnp6x_dbg_ztbl *t, u32 idx, unsigned int env)
{
	if (fnp6x_dbg_env_rank(env) < 3 || idx < t->lo || idx > t->hi)
		return 0;
	return !(t->ctrl == 0x04000 && idx == 0);
}

/* an entry read back equals the one written, on the <width> stored bits */
static inline int fnp6x_dbg_tbl_same(unsigned int width, const u32 *w, const u32 *r)
{
	unsigned int i, b;
	u32 m;

	for (i = 0; i < 4; i++) {
		b = i * 32;
		m = width >= b + 32 ? 0xffffffff : width > b ? (u32)GENMASK(width - b - 1, 0) : 0;
		if ((w[i] ^ r[i]) & m)
			return 0;
	}
	return 1;
}

/*
 * srctgtact[254] of step g: the
 * value port_action[0] holds under the lookup state (srcact 0 2): fwd_tgtp 1
 * (bits 29:20 of word 0), src_act 1 (word 1 bits 7:6), tgt_act 2 (word 1
 * bits 18:17); not the stock entry (fwd_tgtp 2, the rest 0: the stock
 * the stock default action set-up writes fwd_tgtp, not an "act").
 * iswa_mac[254] (stock default LIF set-up): address
 * 0, promiscuous, bmproc and mac_vld (bits 48..50).
 */
#define NP6X_DBG_G_SRCTGT_D0	0x00100000
#define NP6X_DBG_G_SRCTGT_D1	0x00040040
#define NP6X_DBG_G_ISWAMAC_D0	0x00000000
#define NP6X_DBG_G_ISWAMAC_D1	0x00070000

/*
 * Port LIFs (stock survey): one LIF per board port, as the
 * stock firmware classifies them. oid 64 wan, 65 lan1, 66 lan2, 67 lan3,
 * 68 a; key of port_map tagy = (MAC port + 1) << 4, tagx 0, entv 1; for
 * each oid: srctgtact routed (fwd_tgtp 0xff, src_act 1, tgt_act 1, no
 * lrn/rfh/fwd), iswa_mac = MAC of the port (byte 0 at bits 7:0) with
 * promiscuous, bmproc and mac_vld, otrunk portcfg = the same MAC with
 * sublink_id = MAC port << 2 | 1 (bits 54:48), link_id 0, otrunk prt2tr
 * trunk_id = oid (the action stage of the ISWA goes through prt2tr), and
 * otrunk trunkcfg[oid] as the stock survey shows it (no member, MTU 1500
 * v4 and v6). Not written: etp tag_ctrl[oid] (stock: 0; outside,
 * read only by the survey file npdbg_plif) and the tce tables (step z
 * zeroes the slif / tlif tce tables at these indexes). MAC values are
 * never printed.
 */
#define NP6X_DBG_NR_PLIF	5
#define NP6X_DBG_PLIF0		64	/* oid of the first port LIF (wan) */

struct fnp6x_dbg_plif {
	u8 oid, mac_port;
	const char *name;
};

/* same order as the driver's board ports (fnp6x_ports_40f): checked by the module */
static const struct fnp6x_dbg_plif fnp6x_dbg_plifs[NP6X_DBG_NR_PLIF] = {
	{ 64, 10, "wan" }, { 65, 5, "lan1" }, { 66, 4, "lan2" }, { 67, 3, "lan3" }, { 68, 2, "a" },
};

/* srctgtact[oid] of step l (stock routed port LIF) and of step l1 (port_action[0] under the lookup state) */
#define NP6X_DBG_L_SRCTGT_D0	0x0ff00000
#define NP6X_DBG_L_SRCTGT_D1	0x00020040
#define NP6X_DBG_L1_SRCTGT_D0	NP6X_DBG_G_SRCTGT_D0
#define NP6X_DBG_L1_SRCTGT_D1	NP6X_DBG_G_SRCTGT_D1
#define NP6X_DBG_PLIF_MACFL	0x00070000	/* iswa_mac word 1: promiscuous, bmproc, mac_vld */

/* the QWA tables of the port LIFs (ctrl), and port_map with its next-pointer table */
#define NP6X_DBG_T_SRCTGT_C	0x04000
#define NP6X_DBG_T_ISWAMAC_C	0x04400
#define NP6X_DBG_T_PORTCFG_C	0x06500
#define NP6X_DBG_T_PRT2TR_C	0x06600
#define NP6X_DBG_T_TRUNKCFG_C	0x06480
#define NP6X_DBG_T_EGRTAG_C	0x01480	/* etp tag_ctrl: read only (outside); 0 at 64..74 by step tg only (TAG) */
#define NP6X_DBG_PLIF_TBLS	5	/* srctgtact, iswa_mac, portcfg, prt2tr, trunkcfg */
#define NP6X_DBG_PLIF_MTU	1500
#define NP6X_DBG_T_PMAP_C	0x01000
#define NP6X_DBG_T_NPTR_C	0x01200
#define NP6X_DBG_PMAP_W		35	/* tagx 11:0, tagy 23:12, lif 33:24, entv 34 */
#define NP6X_DBG_NPTR_W		7
#define NP6X_DBG_NPTR_END	0x7f
#define NP6X_DBG_PMAP_BANKS	4
#define NP6X_DBG_PMAP_HEADS	64	/* buckets of the head table (crc & 0x3f) */

/* index of a port LIF (0..4) for a LIF number, -1 otherwise */
static inline int fnp6x_dbg_plif_index(unsigned int lif)
{
	return lif >= NP6X_DBG_PLIF0 && lif < NP6X_DBG_PLIF0 + NP6X_DBG_NR_PLIF ?
	       (int)(lif - NP6X_DBG_PLIF0) : -1;
}

/*
 * Entry <idx> of the table at <ctrl> open to the port LIF steps under <env>:
 * the four tables at oid 64..68 only, level PLIF. The otrunk tables
 * (0x6500, 0x6600) sit inside the queue block 0x6000..0x68ff of the hard
 * blacklist: this opening is limited, hard, to these indexes and these two
 * tables; their command words (index | write) carry no 0xF
 * nibble, the data words (a MAC address) may.
 */
static inline int fnp6x_dbg_plif_open(u32 ctrl, u32 idx, unsigned int env)
{
	if (fnp6x_dbg_env_rank(env) < 4 || fnp6x_dbg_plif_index(idx) < 0)
		return 0;
	return ctrl == NP6X_DBG_T_SRCTGT_C || ctrl == NP6X_DBG_T_ISWAMAC_C ||
	       ctrl == NP6X_DBG_T_PORTCFG_C || ctrl == NP6X_DBG_T_PRT2TR_C ||
	       ctrl == NP6X_DBG_T_TRUNKCFG_C;
}

/*
 * Step r (level HOSTFWD, B1): a
 * frame of lan1 classified to its port LIF 65 that misses the SSE follows
 * the L2 action of LIF 65 (act_debug0 pkt_act 0), fwd_tgtp 255 of step l,
 * and is lost (trunk 255 has no host member here). Step r turns fwd_tgtp
 * of srctgtact[oid] to 1, the host LIF (as LIF 0, whose misses reach the
 * host): word 0 0x0ff00000 -> 0x00100000 only, word 1 (src_act, tgt_act)
 * read and written back unchanged. oid 65 alone;
 * (srctgtact of oid 64..68;
 * after step v the wan, LIF 64, was lost while lan1 held): the five port
 * LIFs 64..68. All five read first; nothing written unless each holds the
 * state step l left (word 0 0x0ff00000, word 1 0x00020040 on the stored
 * bits); then each written and read back. Indexes and value hard.
 */
#define NP6X_DBG_R_OID		65		/* oid of lan1 (surveys npdbg_miss: prt2tr) */
#define NP6X_DBG_R_OID0		64		/* first oid of step r (wan) */
#define NP6X_DBG_R_N		5		/* oid 64..68 (wan, lan1..lan3, a) */
#define NP6X_DBG_R_D0		0x00100000	/* fwd_tgtp 1 (bits 29:20) */
#define NP6X_DBG_R_W		60		/* stored width of srctgtact */

/* <idx> one of the oids of step r (64..68) */
static inline int fnp6x_dbg_r_idx(u32 idx)
{
	return idx >= NP6X_DBG_R_OID0 && idx < NP6X_DBG_R_OID0 + NP6X_DBG_R_N;
}

/* srctgtact[<idx>] open to a write of word 0 <d0> by step r under <env> */
static inline int fnp6x_dbg_r_open(u32 ctrl, u32 idx, u32 d0, unsigned int env)
{
	return fnp6x_dbg_env_rank(env) >= fnp6x_dbg_env_rank(NP6X_DBG_LVL_HOSTFWD) &&
	       ctrl == NP6X_DBG_T_SRCTGT_C && fnp6x_dbg_r_idx(idx) && d0 == NP6X_DBG_R_D0;
}

/*
 * The entry step r writes, from the entry <r> read at srctgtact[65]: 1 and
 * <w> filled when <r> is the stock routed entry of step l, 0 otherwise.
 */
static inline int fnp6x_dbg_r_entry(const u32 *r, u32 *w)
{
	const u32 l[4] = { NP6X_DBG_L_SRCTGT_D0, NP6X_DBG_L_SRCTGT_D1, 0, 0 };

	if (!fnp6x_dbg_tbl_same(NP6X_DBG_R_W, l, r))
		return 0;
	w[0] = NP6X_DBG_R_D0;
	w[1] = r[1];
	w[2] = r[2];
	w[3] = r[3];
	return 1;
}

/*
 * Step g2 (srctgtact of oid 65;
 * C2): a hit of the
 * session of LIF 65 without out (pid_out 0, trunk 0 invalid) froze the
 * input of lan1 while tgt_act of the source LIF was 1 (the hit follows the
 * target of the session). Step g2 turns tgt_act (word 1 bits 18:17) of
 * srctgtact[65] from 1 to 2, so that a hit falls back to the L2 action of
 * the LIF (fwd_tgtp 1 of step r, the host), as the misses do:
 * word 1 0x00020040 -> 0x00040040 (src_act 1 kept: NP6X_ACT_SRC_LOOKUP_W1
 * of np6xlite-hw.h), words 0, 2, 3 written back as read. Only from the
 * entry step r left (0x00100000 0x00020040 on the stored bits), else
 * refused, nothing written. Once per load, after r, level VS or above.
 * One entry, one index, one value: hard.
 */
#define NP6X_DBG_G2_OID		65		/* lan1 */
#define NP6X_DBG_G2_D1		0x00040040	/* src_act 1, tgt_act 2 */

/* srctgtact[<idx>] open to a write of word 1 <d1> by step g2 under <env> */
static inline int fnp6x_dbg_g2_open(u32 ctrl, u32 idx, u32 d1, unsigned int env)
{
	return fnp6x_dbg_env_rank(env) >= fnp6x_dbg_env_rank(NP6X_DBG_LVL_VS) &&
	       ctrl == NP6X_DBG_T_SRCTGT_C && idx == NP6X_DBG_G2_OID && d1 == NP6X_DBG_G2_D1;
}

/*
 * The entry step g2 writes, from the entry <r> read at srctgtact[65]: 1 and
 * <w> filled when <r> is the entry step r left, 0 otherwise.
 */
static inline int fnp6x_dbg_g2_entry(const u32 *r, u32 *w)
{
	const u32 rr[4] = { NP6X_DBG_R_D0, NP6X_DBG_L_SRCTGT_D1, 0, 0 };

	if (!fnp6x_dbg_tbl_same(NP6X_DBG_R_W, rr, r))
		return 0;
	w[0] = r[0];
	w[1] = NP6X_DBG_G2_D1;
	w[2] = r[2];
	w[3] = r[3];
	return 1;
}

/*
 * Step tg: etp_tag_ctrl (etp
 * tag_ctrl, QWA ctrl 0x1480, datal 0x1488, datah 0x1490, datax 0x1498,
 * datay 0x14a0; 256 entries of 33 bits, stock table descriptors), the per-LIF
 * control of the tags the etp inserts on its way out. FortiOS keeps the
 * whole table at 0 ("Set 0" in the three states); our frames
 * leave the wire ports with 22 bytes inserted (X, Y, forti tag).
 * Same QWA protocol as every table of the writer (fnp6x_dbg_qwa: data
 * words, then ctrl <- rw | idx, busy bit 31 polled); the driver already
 * writes this table at the board LIFs (fnp6x_lif_tables) and the boot
 * table init writes entry 0 (fnp6x_tbld). Entries 64..74 (port LIFs
 * 64..68, VS 72..73, hidden LIF 74) read and printed; only if one of them
 * has a bit set on the stored width, each non-zero one of them written 0
 * (four data words 0) and read back; nothing else, no other index. After
 * e, before c5, once per load, level TAG.
 */
#define NP6X_DBG_TG_OID0	64		/* first oid of step tg (wan) */
#define NP6X_DBG_TG_N		11		/* oid 64..74 */
#define NP6X_DBG_TG_W		33		/* stored width of etp_tag_ctrl */

static inline int fnp6x_dbg_tg_idx(u32 idx)
{
	return idx >= NP6X_DBG_TG_OID0 && idx < NP6X_DBG_TG_OID0 + NP6X_DBG_TG_N;
}

/* 1 when the entry <r> read from etp_tag_ctrl has a bit set on its stored width */
static inline int fnp6x_dbg_tg_set(const u32 *r)
{
	const u32 z[4] = { 0 };

	return !fnp6x_dbg_tbl_same(NP6X_DBG_TG_W, z, r);
}

/* etp_tag_ctrl[<idx>] open to the write of <w> by step tg under <env>: 0 at 64..74 only */
static inline int fnp6x_dbg_tg_open(u32 ctrl, u32 idx, const u32 *w, unsigned int env)
{
	return fnp6x_dbg_env_rank(env) >= fnp6x_dbg_env_rank(NP6X_DBG_LVL_TAG) &&
	       ctrl == NP6X_DBG_T_EGRTAG_C && fnp6x_dbg_tg_idx(idx) &&
	       !(w[0] | w[1] | w[2] | w[3]);
}

/*
 * Read-only survey npdbg_miss (level HOSTFWD): the QWA reads it may issue.
 * srctgtact[64..68] (the five entries of step r) and prt2tr[65]
 * (command words 0x40..0x44: no 0xF nibble), and
 * trunkcfg[255] of the host trunk, whose read command word 0x000000ff
 * carries 0xF nibbles inside the queue block 0x6000..0x68ff: this read,
 * at this table and this index, is the only one opened; every
 * write there stays refused.
 */
#define NP6X_DBG_MISS_TRUNK	255
static inline int fnp6x_dbg_miss_rd_open(u32 ctrl, u32 idx, unsigned int env)
{
	if (fnp6x_dbg_env_rank(env) < fnp6x_dbg_env_rank(NP6X_DBG_LVL_HOSTFWD))
		return 0;
	if (ctrl == NP6X_DBG_T_SRCTGT_C)
		return fnp6x_dbg_r_idx(idx);
	if (ctrl == NP6X_DBG_T_PRT2TR_C)
		return idx == NP6X_DBG_R_OID;
	return ctrl == NP6X_DBG_T_TRUNKCFG_C && idx == NP6X_DBG_MISS_TRUNK;
}

/*
 * Steps s1, s2, s3 (level VS):
 * the VS lan of FortiOS (oid 72, vsid 0x48) without its host face, members
 * lan1..lan3 only (LIF 65, 66, 67). Words as the QWA data words: w[0] =
 * datal (bits 31:0), w[1] = datah. Every entry has one index and one value,
 * hard; each step writes only from the entry the previous steps left.
 *  - s1: srctgtact[73] (vsid + 1, as the stock VS set-up) = fwd_tgtp 0xff,
 *    tunnel_id mb_num 3 (bits 9:0), mb_base 0 (bits 19:10), tunnel_mask;
 *    datah 0x000e003f (mb_num 4 there with LIF 74);
 *    only from 0 (step z zeroes it);
 *  - s2: ivs_mb[k] = { slif 9:0 = 65 + k, svid 21:10 = 0, nptr 31:22 =
 *    k + 1 } (as the stock member add; last nptr = mb_num, as FortiOS);
 *    only from 0 (step z);
 *  - s3: srctgtact[65..67] = fwd_tgtp 0x48 (vsid), src_act 3, tgt_act 1,
 *    lrn / rfh / fwd (of the members); only from the routed
 *    entry of step l, or, once step r is played, from the entry of step r
 *    (r covers 64..68, so 65, 66 and 67 alike).
 */
#define NP6X_DBG_T_IVSMB_C	0x05480
#define NP6X_DBG_VS_CTX		73	/* srctgtact index of the VS context: vsid 0x48 + 1 */
#define NP6X_DBG_VS_CTX_D0	0xcff00003
#define NP6X_DBG_VS_CTX_D1	0x000e003f
#define NP6X_DBG_VS_NMB		3	/* members: LIF 65, 66, 67 (lan1..lan3) */
#define NP6X_DBG_VS_MB0		65
#define NP6X_DBG_VS_MB_W	32	/* stored width of ivs_mb */
#define NP6X_DBG_VS_PORT_D0	0x04800000
#define NP6X_DBG_VS_PORT_D1	0x003a00c0

/* ivs_mb[k] of step s2 */
static inline u32 fnp6x_dbg_vs_mb(unsigned int k)
{
	return (u32)(k + 1) << 22 | (NP6X_DBG_VS_MB0 + k);
}

/* entry <w> (two data words) at <idx> of <ctrl> open to step <step> (1..3 = s1..s3) under <env> */
static inline int fnp6x_dbg_sw_open(int step, u32 ctrl, u32 idx, const u32 *w, unsigned int env)
{
	if (fnp6x_dbg_env_rank(env) < fnp6x_dbg_env_rank(NP6X_DBG_LVL_VS))
		return 0;
	if (step == 1)
		return ctrl == NP6X_DBG_T_SRCTGT_C && idx == NP6X_DBG_VS_CTX &&
		       w[0] == NP6X_DBG_VS_CTX_D0 && w[1] == NP6X_DBG_VS_CTX_D1 && !w[2] && !w[3];
	if (step == 2)
		return ctrl == NP6X_DBG_T_IVSMB_C && idx < NP6X_DBG_VS_NMB &&
		       w[0] == fnp6x_dbg_vs_mb(idx) && !w[1] && !w[2] && !w[3];
	if (step == 3)
		return ctrl == NP6X_DBG_T_SRCTGT_C && idx >= NP6X_DBG_VS_MB0 &&
		       idx < NP6X_DBG_VS_MB0 + NP6X_DBG_VS_NMB &&
		       w[0] == NP6X_DBG_VS_PORT_D0 && w[1] == NP6X_DBG_VS_PORT_D1 && !w[2] && !w[3];
	return 0;
}

/*
 * The entry <r> read at srctgtact[<idx>] before step s3: 1 when it is the
 * one steps l / r left (65..67: the entry of r if <r_played>, else of l;
 * r writes 64..68), compared on the stored width; 0 otherwise.
 */
static inline int fnp6x_dbg_s3_from(u32 idx, const u32 *r, int r_played)
{
	const u32 l[4] = { NP6X_DBG_L_SRCTGT_D0, NP6X_DBG_L_SRCTGT_D1, 0, 0 };
	const u32 rr[4] = { NP6X_DBG_R_D0, NP6X_DBG_L_SRCTGT_D1, 0, 0 };

	if (idx < NP6X_DBG_VS_MB0 || idx >= NP6X_DBG_VS_MB0 + NP6X_DBG_VS_NMB)
		return 0;
	if (r_played)
		return fnp6x_dbg_tbl_same(NP6X_DBG_R_W, rr, r);
	return fnp6x_dbg_tbl_same(NP6X_DBG_R_W, l, r);
}

/*
 * read-only survey npdbg_vs (level VS): srctgtact[65..67], [73], ivs_mb[0..3];
 * also srctgtact[72] (VS face, step sc1) and [74] (hidden LIF, step sc2);
 * iswa_mac[74] (a MAC address) is never read by the survey
 */
static inline int fnp6x_dbg_vs_rd_open(u32 ctrl, u32 idx, unsigned int env)
{
	if (fnp6x_dbg_env_rank(env) < fnp6x_dbg_env_rank(NP6X_DBG_LVL_VS))
		return 0;
	if (ctrl == NP6X_DBG_T_SRCTGT_C)
		return idx == NP6X_DBG_VS_CTX || idx == NP6X_DBG_VS_CTX - 1 || idx == NP6X_DBG_VS_CTX + 1 ||
		       (idx >= NP6X_DBG_VS_MB0 && idx < NP6X_DBG_VS_MB0 + NP6X_DBG_VS_NMB);
	return ctrl == NP6X_DBG_T_IVSMB_C && idx <= NP6X_DBG_VS_NMB;
}

/* the tables of a port LIF in write order: ctrl, stored width, may hold a MAC */
static const struct { u32 ctrl; u8 width, mac; const char *name; }
fnp6x_dbg_plif_tbl[NP6X_DBG_PLIF_TBLS] = {
	{ NP6X_DBG_T_SRCTGT_C, 60, 0, "iswa/srctgtact" },
	{ NP6X_DBG_T_PORTCFG_C, 57, 1, "otrunk/portcfg" },
	{ NP6X_DBG_T_PRT2TR_C, 10, 0, "otrunk/prt2tr" },
	{ NP6X_DBG_T_TRUNKCFG_C, 77, 0, "otrunk/trunkcfg" },
	{ NP6X_DBG_T_ISWAMAC_C, 51, 1, "iswa/mac" },
};

/* the 48-bit address of a port in an entry: byte 0 at bits 7:0 (stock survey) */
static inline void fnp6x_dbg_mac_words(const u8 *mac, u32 *d0, u32 *d1lo)
{
	*d0 = mac[0] | mac[1] << 8 | mac[2] << 16 | (u32)mac[3] << 24;
	*d1lo = mac[4] | mac[5] << 8;
}

/*
 * The entries of port LIF <i>, in the order of fnp6x_dbg_plif_tbl (4 words
 * each): srctgtact (<l1> = variant), portcfg, prt2tr, trunkcfg (mtu_v4
 * bits 62:49, mtu_v6 bits 76:63, no member), iswa_mac.
 */
static inline void fnp6x_dbg_plif_entries(unsigned int i, const u8 *mac, int l1,
					  u32 e[NP6X_DBG_PLIF_TBLS][4])
{
	const struct fnp6x_dbg_plif *p = &fnp6x_dbg_plifs[i];
	unsigned int k;
	u32 m0, m1;

	for (k = 0; k < NP6X_DBG_PLIF_TBLS; k++)
		e[k][0] = e[k][1] = e[k][2] = e[k][3] = 0;
	fnp6x_dbg_mac_words(mac, &m0, &m1);
	e[0][0] = l1 ? NP6X_DBG_L1_SRCTGT_D0 : NP6X_DBG_L_SRCTGT_D0;
	e[0][1] = l1 ? NP6X_DBG_L1_SRCTGT_D1 : NP6X_DBG_L_SRCTGT_D1;
	e[1][0] = m0;
	e[1][1] = m1 | (u32)(p->mac_port << 2 | 1) << 16;
	e[2][0] = p->oid;
	e[3][1] = (u32)NP6X_DBG_PLIF_MTU << 17;		/* bits 62:49 */
	e[3][1] |= (u32)(NP6X_DBG_PLIF_MTU & 1) << 31;	/* bit 63, low bit of mtu_v6 */
	e[3][2] = NP6X_DBG_PLIF_MTU >> 1;		/* bits 76:64 */
	e[4][0] = m0;
	e[4][1] = m1 | NP6X_DBG_PLIF_MACFL;
}

/*
 * Steps sc1, sc2 (level VS (switched); C1, C2; FortiOS under the VS): the unicast frames lan2 -> lan1 vanish
 * before the IVS (pkt_act 2, act_out_act 0 toward fwd_tgtp 0x48 = LIF 72,
 * whose srctgtact entry step z left at 0). Named sc1 / sc2 because c2 and
 * c3 are older steps of this table (stock c2 deferred, c3 = ihp_pkey).
 *  - sc1: srctgtact[72] (the VS face, LIF of vsid 0x48) <- the routed
 *    entry FortiOS holds there, fwd_tgtp 0xff, src_act 1, tgt_act 1:
 *    datal 0x0ff00000, datah 0x00020040; only from 0 (step z); after s3.
 *  - sc2: the hidden face LIF 74 at the head of the member list, as
 *    FortiOS: srctgtact[74] <- the member entry of s3 (04800000 003a00c0),
 *    only from 0; iswa_mac[74] <- MAC of the VS (read from the lan1 board
 *    port at run time, never a constant) + promiscuous / bmproc / mac_vld,
 *    from whatever is there (step z does not zero iswa_mac); ivs_mb[3] <-
 *    LIF 67 nptr 4 (from 0), ivs_mb[2], [1] <- LIF 66 nptr 3, LIF 65 nptr 2,
 *    ivs_mb[0] <- LIF 74 nptr 1 (from the s2 entries); then srctgtact[73]
 *    mb_num 3 -> 4 (cff00003 -> cff00004, datah 000e003f kept); after sc1.
 * Seven entries, these indexes and values only; "wr" never opens them.
 * The static FDB entry of the VS MAC (C3) is not played: the stock
 * the stock MAC entry insert goes through the IVS command
 * interface (0x46c0 mgm_cmd, 0x46c8..0x46e8 data, 0x47e0 status; the NP
 * hashes the bucket), not through the QWA of iswp/ent: outside this step.
 */
#define NP6X_DBG_VS_FACE	72	/* srctgtact index of the VS face (vsid 0x48) */
#define NP6X_DBG_VS_HID		74	/* hidden face LIF of the VS (head member at FortiOS) */
#define NP6X_DBG_VS_CTX4_D0	0xcff00004	/* srctgtact[73] with mb_num 4 */
#define NP6X_DBG_VS_NMB4	4	/* members after sc2: LIF 74, 65, 66, 67 */
#define NP6X_DBG_SC2_N		7	/* entries of step sc2 */
#define NP6X_DBG_IMAC_W		51	/* stored width of iswa_mac */
#define NP6X_DBG_ENG_DEBUG5	0x47b0	/* ivs eng_debug5 (cs_* states), read only: reads L1 */
#define NP6X_DBG_PM_P0DEBUG	0x1240	/* itp/port_map/nptr/p0debug, read only: reads L1 */

/* ivs_mb[k] after step sc2: { 74 nptr 1, 65 nptr 2, 66 nptr 3, 67 nptr 4 } */
static inline u32 fnp6x_dbg_vs_mb4(unsigned int k)
{
	return (u32)(k + 1) << 22 | (k ? NP6X_DBG_VS_MB0 + k - 1 : NP6X_DBG_VS_HID);
}

/* the entry of step sc1 */
static inline void fnp6x_dbg_sc1_entry(u32 *w)
{
	w[0] = NP6X_DBG_L_SRCTGT_D0;
	w[1] = NP6X_DBG_L_SRCTGT_D1;
	w[2] = w[3] = 0;
}

/* entry <k> (0..6, write order) of step sc2: table, index, value; <mac> = 6 bytes */
static inline void fnp6x_dbg_sc2_entry(unsigned int k, const u8 *mac, u32 *ctrl, u32 *idx, u32 *w)
{
	u32 m0, m1;

	w[0] = w[1] = w[2] = w[3] = 0;
	*ctrl = NP6X_DBG_T_SRCTGT_C;
	switch (k) {
	case 0:
		*idx = NP6X_DBG_VS_HID;
		w[0] = NP6X_DBG_VS_PORT_D0;
		w[1] = NP6X_DBG_VS_PORT_D1;
		return;
	case 1:
		fnp6x_dbg_mac_words(mac, &m0, &m1);
		*ctrl = NP6X_DBG_T_ISWAMAC_C;
		*idx = NP6X_DBG_VS_HID;
		w[0] = m0;
		w[1] = m1 | NP6X_DBG_PLIF_MACFL;
		return;
	case 2: case 3: case 4: case 5:		/* ivs_mb[3], [2], [1], [0] */
		*ctrl = NP6X_DBG_T_IVSMB_C;
		*idx = 5 - k;
		w[0] = fnp6x_dbg_vs_mb4(5 - k);
		return;
	default:
		*idx = NP6X_DBG_VS_CTX;
		w[0] = NP6X_DBG_VS_CTX4_D0;
		w[1] = NP6X_DBG_VS_CTX_D1;
		return;
	}
}

/* a unicast MAC, not zero: the only addresses iswa_mac[74] may take (words as written) */
static inline int fnp6x_dbg_sc_mac_ok(const u32 *w)
{
	return (w[0] | (w[1] & 0xffff)) && !(w[0] & 1) &&
	       (w[1] & 0xffff0000) == NP6X_DBG_PLIF_MACFL && !w[2] && !w[3];
}

/* entry <w> at <idx> of <ctrl> open to step <step> (1 = sc1, 2 = sc2) under <env> */
static inline int fnp6x_dbg_sc_open(int step, u32 ctrl, u32 idx, const u32 *w, unsigned int env)
{
	u32 e[4];

	if (fnp6x_dbg_env_rank(env) < fnp6x_dbg_env_rank(NP6X_DBG_LVL_VS))
		return 0;
	if (step == 1) {
		fnp6x_dbg_sc1_entry(e);
		return ctrl == NP6X_DBG_T_SRCTGT_C && idx == NP6X_DBG_VS_FACE &&
		       w[0] == e[0] && w[1] == e[1] && !w[2] && !w[3];
	}
	if (step != 2)
		return 0;
	if (ctrl == NP6X_DBG_T_ISWAMAC_C)
		return idx == NP6X_DBG_VS_HID && fnp6x_dbg_sc_mac_ok(w);
	if (ctrl == NP6X_DBG_T_IVSMB_C)
		return idx < NP6X_DBG_VS_NMB4 && w[0] == fnp6x_dbg_vs_mb4(idx) && !w[1] && !w[2] && !w[3];
	if (ctrl != NP6X_DBG_T_SRCTGT_C || w[2] || w[3])
		return 0;
	if (idx == NP6X_DBG_VS_HID)
		return w[0] == NP6X_DBG_VS_PORT_D0 && w[1] == NP6X_DBG_VS_PORT_D1;
	return idx == NP6X_DBG_VS_CTX && w[0] == NP6X_DBG_VS_CTX4_D0 && w[1] == NP6X_DBG_VS_CTX_D1;
}

/*
 * The entry <r> read at <idx> of <ctrl> before step <step> holds what the
 * previous steps left: sc1 srctgtact[72] 0; sc2 srctgtact[74] 0, ivs_mb[0..2]
 * the entries of s2, ivs_mb[3] 0, srctgtact[73] the entry of s1; iswa_mac[74]
 * any (not zeroed by z). On the stored width.
 */
static inline int fnp6x_dbg_sc_from(int step, u32 ctrl, u32 idx, const u32 *r)
{
	const u32 z[4] = { 0 };
	u32 e[4] = { 0 };

	if (step == 1)
		return ctrl == NP6X_DBG_T_SRCTGT_C && idx == NP6X_DBG_VS_FACE &&
		       fnp6x_dbg_tbl_same(NP6X_DBG_R_W, z, r);
	if (step != 2)
		return 0;
	if (ctrl == NP6X_DBG_T_ISWAMAC_C)
		return idx == NP6X_DBG_VS_HID;
	if (ctrl == NP6X_DBG_T_IVSMB_C) {
		if (idx >= NP6X_DBG_VS_NMB4)
			return 0;
		e[0] = idx < NP6X_DBG_VS_NMB ? fnp6x_dbg_vs_mb(idx) : 0;
		return fnp6x_dbg_tbl_same(NP6X_DBG_VS_MB_W, e, r);
	}
	if (ctrl != NP6X_DBG_T_SRCTGT_C)
		return 0;
	if (idx == NP6X_DBG_VS_HID)
		return fnp6x_dbg_tbl_same(NP6X_DBG_R_W, z, r);
	if (idx != NP6X_DBG_VS_CTX)
		return 0;
	e[0] = NP6X_DBG_VS_CTX_D0;
	e[1] = NP6X_DBG_VS_CTX_D1;
	return fnp6x_dbg_tbl_same(NP6X_DBG_R_W, e, r);
}

/* stored width of a table of the sc steps */
static inline unsigned int fnp6x_dbg_sc_width(u32 ctrl)
{
	return ctrl == NP6X_DBG_T_IVSMB_C ? NP6X_DBG_VS_MB_W :
	       ctrl == NP6X_DBG_T_ISWAMAC_C ? NP6X_DBG_IMAC_W : NP6X_DBG_R_W;
}

/* port_map key of port LIF <i>: tagy = (MAC port + 1) << 4, tagx 0 */
static inline u32 fnp6x_dbg_pm_tagy(unsigned int i)
{
	return (fnp6x_dbg_plifs[i].mac_port + 1) << 4;
}

/* CRC-16 CCITT (0x1021, init 0xffff, no reflection) of the 24-bit key, high byte first */
static inline u32 fnp6x_dbg_pm_crc(u32 key)
{
	u32 c = 0xffff;
	int i, b;

	for (i = 2; i >= 0; i--) {
		c ^= ((key >> (8 * i)) & 0xff) << 8;
		for (b = 0; b < 8; b++)
			c = c & 0x8000 ? ((c << 1) ^ 0x1021) & 0xffff : (c << 1) & 0xffff;
	}
	return c;
}

/* bucket (head row) of the key tagy << 12 | tagx */
static inline u32 fnp6x_dbg_pm_bucket(u32 tagy, u32 tagx)
{
	return fnp6x_dbg_pm_crc((tagy & 0xfff) << 12 | (tagx & 0xfff)) & (NP6X_DBG_PMAP_HEADS - 1);
}

/* QWA index of bank <b> of head row <bucket> */
static inline u32 fnp6x_dbg_pm_idx(u32 bucket, u32 b)
{
	return bucket * NP6X_DBG_PMAP_BANKS + b;
}

/* port_map entry {tagx, tagy, lif, entv 1}: d0 = bits 31:0, d1 = bits 34:32 */
static inline void fnp6x_dbg_pm_entry(u32 tagy, u32 tagx, u32 lif, u32 *d)
{
	d[0] = (tagx & 0xfff) | (tagy & 0xfff) << 12 | (lif & 0xff) << 24;
	d[1] = ((lif >> 8) & 3) | 1 << 2;
}

static inline int fnp6x_dbg_pm_valid(const u32 *d)
{
	return !!(d[1] & BIT(2));
}

static inline int fnp6x_dbg_pm_samekey(const u32 *d, u32 tagy, u32 tagx)
{
	return (d[0] & GENMASK(23, 0)) == ((tagx & 0xfff) | (tagy & 0xfff) << 12);
}

/*
 * port_map rows open to step m under <env> (PLIF): the banks of the head
 * rows of the five port keys only; never an overflow row (index >= 256:
 * the five buckets differ, no chain through nptr is written).
 */
static inline int fnp6x_dbg_pm_open(u32 idx, unsigned int env)
{
	unsigned int i;

	if (fnp6x_dbg_env_rank(env) < 4)
		return 0;
	for (i = 0; i < NP6X_DBG_NR_PLIF; i++)
		if (idx / NP6X_DBG_PMAP_BANKS == fnp6x_dbg_pm_bucket(fnp6x_dbg_pm_tagy(i), 0) &&
		    idx < NP6X_DBG_PMAP_HEADS * NP6X_DBG_PMAP_BANKS)
			return 1;
	return 0;
}

/*
 * Bank of head row <bucket> where the key goes, from the four entries read
 * <r> (r[b][0..1]): the bank already holding this key, else the first
 * free one; -1 when the four are taken by other keys (refused: no chain).
 */
static inline int fnp6x_dbg_pm_bank(u32 r[NP6X_DBG_PMAP_BANKS][2], u32 tagy, u32 tagx)
{
	int b;

	for (b = 0; b < NP6X_DBG_PMAP_BANKS; b++)
		if (fnp6x_dbg_pm_valid(r[b]) && fnp6x_dbg_pm_samekey(r[b], tagy, tagx))
			return b;
	for (b = 0; b < NP6X_DBG_PMAP_BANKS; b++)
		if (!fnp6x_dbg_pm_valid(r[b]))
			return b;
	return -1;
}

/*
 * the stock default pkey set-up: phases P1..P7, each one
 * over the selected tables in descriptor order. P1: entries 0..255 <- 0.
 * P2..P5: plain entries (d0, d1), d2 = d3 = 0. P6, P7: read-modify-write
 * d1 |= <or> of the entry read.
 */
struct fnp6x_dbg_pkey {
	u8 phase, idx;
	u32 d0, d1;
};

static const struct fnp6x_dbg_pkey fnp6x_dbg_pkey_def[] = {
	{ 2, 0x01, 0x40000002, 0x20 }, { 2, 0x06, 0x40000002, 0xa0 }, { 2, 0x11, 0x40000002, 0x40 },
	{ 2, 0x32, 0x40000002, 0x40 }, { 2, 0x84, 0x40000002, 0x60 }, { 2, 0x88, 0x40000002, 0x40 },
	{ 2, 0x3a, 0x40000002, 0x20 }, { 2, 0x02, 0x40000002, 0x20 }, { 2, 0x59, 0x40000002, 0x20 },
	{ 2, 0x67, 0x40000002, 0x20 }, { 2, 0x73, 0x40000002, 0x60 }, { 2, 0x61, 0x40000002, 0x80 },
	{ 3, 0x33, 0x7ffffffe, 0x40 }, { 3, 0x04, 0x7ffffffe, 0xa0 }, { 3, 0x29, 0x7ffffffe, 0xa0 },
	{ 3, 0x2f, 0x7ffffffe, 0x20 },
	{ 4, 0x00, 0x00000003, 0x00 }, { 4, 0x3c, 0x00000003, 0x00 },
	{ 5, 0x2b, 0x00000001, 0x00 }, { 5, 0x2c, 0x00000001, 0x00 },
};

static const struct fnp6x_dbg_pkey fnp6x_dbg_pkey_rmw[] = {	/* d1 holds the bits or-ed */
	{ 6, 0x08, 0, 0x400 }, { 6, 0x00, 0, 0x400 },
	{ 7, 0x80, 0, 0x800 }, { 7, 0x81, 0, 0x800 },
};

#define NP6X_DBG_PKEY_N		0x100
#define NP6X_DBG_PKEY_PHASES	7

/* entry writes of the pkey sequence on one table: P1 + P2..P5 + P6/P7 */
#define NP6X_DBG_PKEY_WRITES	(NP6X_DBG_PKEY_N + \
				 sizeof(fnp6x_dbg_pkey_def) / sizeof(fnp6x_dbg_pkey_def[0]) + \
				 sizeof(fnp6x_dbg_pkey_rmw) / sizeof(fnp6x_dbg_pkey_rmw[0]))

/* final state of entry <idx> after P1..P7, computed from the phases */
static inline void fnp6x_dbg_pkey_final(u32 idx, u32 *d0, u32 *d1)
{
	unsigned int i;

	*d0 = *d1 = 0;
	for (i = 0; i < sizeof(fnp6x_dbg_pkey_def) / sizeof(fnp6x_dbg_pkey_def[0]); i++)
		if (fnp6x_dbg_pkey_def[i].idx == idx) {
			*d0 = fnp6x_dbg_pkey_def[i].d0;
			*d1 = fnp6x_dbg_pkey_def[i].d1;
		}
	for (i = 0; i < sizeof(fnp6x_dbg_pkey_rmw) / sizeof(fnp6x_dbg_pkey_rmw[0]); i++)
		if (fnp6x_dbg_pkey_rmw[i].idx == idx)
			*d1 |= fnp6x_dbg_pkey_rmw[i].d1;
}

/* reads of the debug writer: the window less the hole, the p2a bridge and the GPIO */
static inline int fnp6x_dbg_rd_allowed(const struct fnp6x_layout *l, u32 off)
{
	return !fnp6x_dbg_excluded(l, off);
}

/*
 * One operation of a step: <n> registers from <off>, step <stride>; each
 * written (read & <and>) | <or>, <and> 0 for a plain write; the bits of
 * <ign> are left out of the read-back check (a field the hardware counts).
 */
struct fnp6x_dbg_op {
	u32 off, and, or;
	u8 n, stride;
	u32 ign;
};

static inline u32 fnp6x_dbg_op_val(const struct fnp6x_dbg_op *o, u32 before)
{
	return (before & o->and) | o->or;
}

enum {
	NP6X_DBG_OK,		/* complete: played */
	NP6X_DBG_PART,		/* played, the firmware block has more (said in <why>) */
	NP6X_DBG_TODO,		/* missing: format or offsets not established, refused */
	NP6X_DBG_DEFER,		/* deferred: not doable cleanly here, refused */
};

/* table part of a step, played before its register ops */
enum {
	NP6X_DBG_TP_NONE,
	NP6X_DBG_TP_G,		/* srctgtact[254] then iswa_mac[254] (ZERO), sets NP6X_DBG_ST_G */
	NP6X_DBG_TP_PKEY,	/* ihp_pkey of the IHP, then sets NP6X_DBG_ST_PKEY */
	NP6X_DBG_TP_PKEY7,	/* the seven ihp_pkey tables (level PKEY), sets both PKEY bits */
	NP6X_DBG_TP_ZERO,	/* step z (ZERO): fnp6x_dbg_ztbls, sets NP6X_DBG_ST_ZERO */
	NP6X_DBG_TP_PLIF,	/* step l (PLIF): port LIFs 64..68, stock srctgtact; sets ST_PLIF */
	NP6X_DBG_TP_PLIF1,	/* step l1 (PLIF): the same, srctgtact = port_action[0] (lookup state) */
	NP6X_DBG_TP_PMAP,	/* step m (PLIF): port_map keys of the port LIFs; sets ST_PMAP */
	NP6X_DBG_TP_R,		/* step r (HOSTFWD): srctgtact[64..68] fwd_tgtp 1, after l; sets ST_R */
	NP6X_DBG_TP_S1,		/* step s1 (VS): VS context srctgtact[73]; sets ST_S1 */
	NP6X_DBG_TP_S2,		/* step s2 (VS): VS members ivs_mb[0..2]; sets ST_S2 */
	NP6X_DBG_TP_S3,		/* step s3 (VS): srctgtact[65..67] switched; sets ST_S3 */
	NP6X_DBG_TP_G2,		/* step g2 (VS): srctgtact[65] tgt_act 1 -> 2, after r; sets ST_G2 */
	NP6X_DBG_TP_TG,		/* step tg (TAG): etp_tag_ctrl[64..74] cleared if set, after e; sets ST_TG */
	NP6X_DBG_TP_SC1,	/* step sc1: srctgtact[72] of the VS face, after s3; sets ST_SC1 */
	NP6X_DBG_TP_SC2,	/* step sc2: hidden LIF 74 head of the VS, after sc1; sets ST_SC2 */
};

struct fnp6x_dbg_step {
	const char *name;
	const char *what;	/* stock init stage the step replays */
	const struct fnp6x_dbg_op *ops;
	unsigned int nops;
	int status;
	const char *why;
	int tpart;		/* NP6X_DBG_TP_* */
};

/* number of pkey tables a pkey table part writes (first index in fnp6x_dbg_tbls in *first) */
static inline unsigned int fnp6x_dbg_tpart_tbls(int tpart, unsigned int *first)
{
	*first = NP6X_DBG_T_PKEY0;
	return tpart == NP6X_DBG_TP_PKEY ? 1 : tpart == NP6X_DBG_TP_PKEY7 ? NP6X_DBG_NR_PKEY : 0;
}

/* entry writes of a table part (step z: upper bound, from the z budget) */
static inline unsigned int fnp6x_dbg_tpart_writes(int tpart)
{
	unsigned int first, n = fnp6x_dbg_tpart_tbls(tpart, &first);

	if (tpart == NP6X_DBG_TP_G)
		return 2;
	if (tpart == NP6X_DBG_TP_PLIF || tpart == NP6X_DBG_TP_PLIF1)
		return NP6X_DBG_PLIF_TBLS * NP6X_DBG_NR_PLIF;
	if (tpart == NP6X_DBG_TP_PMAP)
		return NP6X_DBG_NR_PLIF;
	if (tpart == NP6X_DBG_TP_R)
		return NP6X_DBG_R_N;
	if (tpart == NP6X_DBG_TP_S1 || tpart == NP6X_DBG_TP_G2 || tpart == NP6X_DBG_TP_SC1)
		return 1;
	if (tpart == NP6X_DBG_TP_SC2)
		return NP6X_DBG_SC2_N;
	if (tpart == NP6X_DBG_TP_TG)
		return NP6X_DBG_TG_N;
	if (tpart == NP6X_DBG_TP_S2 || tpart == NP6X_DBG_TP_S3)
		return NP6X_DBG_VS_NMB;
	if (tpart == NP6X_DBG_TP_ZERO)
		return fnp6x_dbg_z_entries();
	return n * NP6X_DBG_PKEY_WRITES;
}

/* state bits (NP6X_DBG_ST_*) a step sets once its table part is played and read back */
static inline unsigned int fnp6x_dbg_step_sets(const struct fnp6x_dbg_step *s)
{
	return s->tpart == NP6X_DBG_TP_G ? NP6X_DBG_ST_G :
	       s->tpart == NP6X_DBG_TP_PKEY ? NP6X_DBG_ST_PKEY :
	       s->tpart == NP6X_DBG_TP_PKEY7 ? NP6X_DBG_ST_PKEY | NP6X_DBG_ST_PKEY6 :
	       s->tpart == NP6X_DBG_TP_ZERO ? NP6X_DBG_ST_ZERO :
	       s->tpart == NP6X_DBG_TP_PLIF || s->tpart == NP6X_DBG_TP_PLIF1 ? NP6X_DBG_ST_PLIF :
	       s->tpart == NP6X_DBG_TP_PMAP ? NP6X_DBG_ST_PMAP :
	       s->tpart == NP6X_DBG_TP_R ? NP6X_DBG_ST_R :
	       s->tpart == NP6X_DBG_TP_S1 ? NP6X_DBG_ST_S1 :
	       s->tpart == NP6X_DBG_TP_S2 ? NP6X_DBG_ST_S2 :
	       s->tpart == NP6X_DBG_TP_S3 ? NP6X_DBG_ST_S3 :
	       s->tpart == NP6X_DBG_TP_G2 ? NP6X_DBG_ST_G2 :
	       s->tpart == NP6X_DBG_TP_TG ? NP6X_DBG_ST_TG :
	       s->tpart == NP6X_DBG_TP_SC1 ? NP6X_DBG_ST_SC1 :
	       s->tpart == NP6X_DBG_TP_SC2 ? NP6X_DBG_ST_SC2 : 0;
}

/* (f) inline loop at the end of the stock NP init, after the IVS init */
static const struct fnp6x_dbg_op fnp6x_dbg_f[] = {
	{ 0x6900, 0, 0xc0007000, 16, 8 },
	{ 0x6980, 0, 0x00000000, 16, 8 },
};

/*
 * (b) the stock IHP init, in the order of the reference table (not the
 * firmware's: 0x7090 after 0x70a8, 0x7100/0x7120 after the ihp_ctype
 * there); gated: only after c3 or c3all in this load.
 */
static const struct fnp6x_dbg_op fnp6x_dbg_b[] = {
	{ 0x1400, 0, 0x00008700, 1, 0 },
	{ 0x7010, 0xffffffcc, 0, 1, 0 },
	{ 0x7080, 0, 0x0000fffd, 1, 0 },
	{ 0x7088, 0xf000f000, 0x00000fff, 1, 0 },
	{ 0x7090, 0xfc00fc00, 0x000001e6, 1, 0 },
	{ 0x7098, 0, 0xffff003f, 1, 0 },
	{ 0x70a0, 0xf800f800, 0x07c7027f, 1, 0 },
	{ 0x70a8, 0xe300e300, 0x00ff1c07, 1, 0 },
	{ 0x70b0, 0, 0xffdf00e7, 1, 0 },
	{ 0x70b8, 0xc000c000, 0x3ff7001f, 1, 0 },
	{ 0x7100, 0, 0x00019411, 1, 0 },
	{ 0x7120, 0xffffff80, 0x00000008, 1, 0 },
	{ 0x7200, 0, 0xffffb230, 1, 0 },
	{ 0x7208, 0, 0xffffffff, 7, 8 },
};

/* (b') stock CWI IHP init (from the CWO init) */
static const struct fnp6x_dbg_op fnp6x_dbg_b2[] = {
	{ 0xa290, ~(u32)BIT(5), 0, 1, 0 },
	{ 0xa310, ~(u32)BIT(9), 0, 1, 0 },
	{ 0xa328, 0xf3ffff1f, 0, 1, 0 },
};

/* (h) itp port_map phtsize, the stock value (level PLIF): before step m */
static const struct fnp6x_dbg_op fnp6x_dbg_h[] = {
	{ NP6X_DBG_PHTSIZE, 0, NP6X_DBG_PHTSIZE_VAL, 1, 0 },
};

/* (t) itp vlanid, forti_id: the stock values in steady state */
static const struct fnp6x_dbg_op fnp6x_dbg_t[] = {
	{ 0x1410, 0, 0x00010081, 1, 0 },
	{ 0x1418, 0, 0x00010085, 1, 0 },
};

/* (x) itp xid, the stock value of the tag init, without c3 (level PLIF) */
static const struct fnp6x_dbg_op fnp6x_dbg_x[] = {
	{ NP6X_DBG_XID, 0, NP6X_DBG_XID_STOCK, 1, 0 },
};

/* (v) xgmii/xpx_vlan cfg_vlan_tpid, the stock value of the tag init (level XPX) */
static const struct fnp6x_dbg_op fnp6x_dbg_v[] = {
	{ NP6X_DBG_XPXV, 0, NP6X_DBG_XPXV_STOCK, 1, 0 },
};

/* (e) etp core_tagx, core_tagy, the stock values of the tag init (level VS) */
static const struct fnp6x_dbg_op fnp6x_dbg_e[] = {
	{ NP6X_DBG_ETPX, 0, NP6X_DBG_ETP_STOCK, 1, 0 },
	{ NP6X_DBG_ETPY, 0, NP6X_DBG_ETP_STOCK, 1, 0 },
};

/* (c5) etp crcctrl, the FortiOS value (level CRC) */
static const struct fnp6x_dbg_op fnp6x_dbg_c5[] = {
	{ NP6X_DBG_CRC, 0, NP6X_DBG_CRC_STOCK, 1, 0 },
};

/* (d4) sse qisw0 qctrl alone, the first value of the queue limit set-up (level CRC) */
static const struct fnp6x_dbg_op fnp6x_dbg_d4[] = {
	{ NP6X_DBG_QCTL, 0, NP6X_DBG_QCTL_STOCK, 1, 0 },
};

/* (osw) OSW egress path of FortiOS, in the order of fnp6x_dbg_osw_regs (level OSW) */
static const struct fnp6x_dbg_op fnp6x_dbg_osw[] = {
	{ NP6X_DBG_OSW_DSPQ, 0, 0xfffffffe, 1, 0 },
	{ NP6X_DBG_OSW_EHP01, 0, 0xffffffff, 1, 0 },
	{ NP6X_DBG_OSW_EHP23, 0, 0xffffffff, 1, 0 },
	{ NP6X_DBG_OSW_PBA, 0, 0x004c1026, 1, 0 },
};

/* (ivr) IVS domain reset of the stock IVS init, order of fnp6x_dbg_ivr_regs (level IVR) */
static const struct fnp6x_dbg_op fnp6x_dbg_ivr[] = {
	{ 0x4750, 0, 0x00000000, 1, 0 },
	{ 0x4618, 0, 0x00000001, 1, 0 },
	{ 0x6780, 0, 0x00010001, 1, 0 },
	{ 0x46a0, 0, 0x0000000a, 1, 0, NP6X_DBG_IVR_TIMER_CNT },
	{ 0x46a8, 0, 0x002ee000, 1, 0 },
};

/* (s) isw_sse_thr_0_1, isw_sse_thr_2_3, then isw_dsp_qctl (dump) */
static const struct fnp6x_dbg_op fnp6x_dbg_s[] = {
	{ 0x4608, 0, 0x18001600, 1, 0 },
	{ 0x4610, 0, 0x1c001a00, 1, 0 },
	{ 0x4600, 0, 0x00000000, 1, 0 },
};

/* (i) IVS init as d then d2 in one step: 0x4750, tout, timer */
static const struct fnp6x_dbg_op fnp6x_dbg_i[] = {
	{ 0x4750, 0, 0x00000000, 1, 0 },
	{ 0x46a0, 0, 0x0000000a, 1, 0, 0x3fff0000 },
	{ 0x46a8, 0, 0x002ee000, 1, 0 },
};

/*
 * (i) : IVS init in the stock order, 0x4750,
 * ivs_mac_ctrl en (plain write of 1: read 0 or 1 here, FortiOS 1; the
 * osw_ivs_mac_ctrl 0x6780 RMW of the stock code is in the queue block,
 * left out), then tout, timer.
 */
static const struct fnp6x_dbg_op fnp6x_dbg_i902[] = {
	{ 0x4750, 0, 0x00000000, 1, 0 },
	{ 0x4618, 0, 0x00000001, 1, 0 },
	{ 0x46a0, 0, 0x0000000a, 1, 0, 0x3fff0000 },
	{ 0x46a8, 0, 0x002ee000, 1, 0 },
};

/*
 * (d2) IVS init, after the 0x4618 / 0x6780 read-modify-writes:
 * ivs_mac_tout.threshold, ivs_mac_timer.interval;
 * bits 29:16 of ivs_mac_tout are cur_timer, a hardware counter, left
 * out of the read-back check.
 */
static const struct fnp6x_dbg_op fnp6x_dbg_d2[] = {
	{ 0x46a0, 0, 0x0000000a, 1, 0, 0x3fff0000 },
	{ 0x46a8, 0, 0x002ee000, 1, 0 },
};

/* (d) IVS init: 0x4750 <- 0 */
static const struct fnp6x_dbg_op fnp6x_dbg_d[] = {
	{ 0x4750, 0, 0x00000000, 1, 0 },
};

/* (e1) inline writes of the stock NP init after the TPE init */
static const struct fnp6x_dbg_op fnp6x_dbg_e1[] = {
	{ 0x1fc80, 0, 0x001f0000, 1, 0 },
	{ 0x1fc88, 0, 0xfffe0003, 1, 0 },
	{ 0x1fc90, 0, 0x002f0020, 1, 0 },
	{ 0x1fc98, 0, 0x00000001, 1, 0 },
	{ 0x1fca0, 0, 0x00ff0030, 1, 0 },
	{ 0x1fca8, 0, 0xfffe0003, 1, 0 },
};

/* (e2a) engine set-up, its first writes (before the 8 engines) */
static const struct fnp6x_dbg_op fnp6x_dbg_e2a[] = {
	{ 0x1fc00, 0, 0x007f80ef, 1, 0 },
	{ 0x1fc20, 0, 0x80ef007f, 1, 0 },
	{ 0x1fc30, 0, 0xf0fff0ff, 1, 0 },
};

#define NP6X_DBG_OPS(a)	a, sizeof(a) / sizeof(a[0])

static const struct fnp6x_dbg_step fnp6x_dbg_steps[] = {
	{ "f", "stock NP init writes", NP6X_DBG_OPS(fnp6x_dbg_f), NP6X_DBG_OK, "" },
	{ "z", "residual table zeroing", NULL, 0, NP6X_DBG_OK,
	  "zero of the residual tables, the driver's LIFs kept (level ZERO)", NP6X_DBG_TP_ZERO },
	{ "g", "default source action of LIF 254", NULL, 0,
	  NP6X_DBG_OK, "srctgtact[254] = port_action[0], iswa_mac[254] (level ZERO)",
	  NP6X_DBG_TP_G },
	{ "p", "default source action of LIF 254", NULL, 0, NP6X_DBG_DEFER,
	  "blacklisted: pm_def 254 cut the ingress even after g" },
	{ "l", "port LIF set-up", NULL, 0, NP6X_DBG_OK,
	  "port LIFs 64..68: srctgtact routed, iswa_mac, otrunk portcfg, prt2tr (level PLIF)",
	  NP6X_DBG_TP_PLIF },
	{ "l1", "port LIF set-up", NULL, 0, NP6X_DBG_OK,
	  "as l, srctgtact = port_action[0] under the lookup state (level PLIF)", NP6X_DBG_TP_PLIF1 },
	{ "h", "itp port_map phtsize (dump)", NP6X_DBG_OPS(fnp6x_dbg_h), NP6X_DBG_OK,
	  "level PLIF" },
	{ "m", "port_map key insert", NULL, 0, NP6X_DBG_OK,
	  "port_map keys of the port LIFs, after l or l1 (level PLIF)", NP6X_DBG_TP_PMAP },
	{ "t", "itp vlanid, forti_id (dump)", NP6X_DBG_OPS(fnp6x_dbg_t), NP6X_DBG_OK,
	  "level ZERO" },
	{ "x", "tag init (itp xid)", NP6X_DBG_OPS(fnp6x_dbg_x), NP6X_DBG_OK,
	  "itp xid 0x0001a888 without c3 (level PLIF)" },
	{ "v", "tag init (xgmii/xpx_vlan)", NP6X_DBG_OPS(fnp6x_dbg_v), NP6X_DBG_OK,
	  "xpx_vlan 0x0000a888, this step only (level XPX)" },
	{ "r", "SSE miss of port LIFs 64..68 to the host", NULL, 0,
	  NP6X_DBG_OK, "srctgtact[64..68] fwd_tgtp 255 -> 1, after l (level HOSTFWD)",
	  NP6X_DBG_TP_R },
	{ "g2", "SSE hit of port LIF 65 to its L2 action", NULL, 0,
	  NP6X_DBG_OK, "srctgtact[65] tgt_act 1 -> 2, after r (level VS)",
	  NP6X_DBG_TP_G2 },
	{ "e", "tag init (etp core_tagx, core_tagy)", NP6X_DBG_OPS(fnp6x_dbg_e),
	  NP6X_DBG_OK, "core_tagx, core_tagy 0x83/0x82 -> 0x0000a888, after v (level VS)" },
	{ "tg", "etp tag table (etp_tag_ctrl)", NULL, 0, NP6X_DBG_OK,
	  "etp_tag_ctrl[64..74] read, the set ones cleared, after e, before c5 (level TAG)",
	  NP6X_DBG_TP_TG },
	{ "c5", "etp crcctrl (stock value 0x0003c7fc)", NP6X_DBG_OPS(fnp6x_dbg_c5), NP6X_DBG_OK,
	  "crcctrl 0xffffffff -> 0x0003c7fc, after e (level CRC)" },
	{ "d4", "queue limits (sse qisw0 qctrl)", NP6X_DBG_OPS(fnp6x_dbg_d4),
	  NP6X_DBG_OK, "qctrl 0xeceae8e7 -> 0xe7e7c7e3, qctrlx 0xc040 read only, before s and any SSE session (level CRC)" },
	{ "osw", "egress queue init (osw dsp_qctl, osw_ehp_thr, pba_ctl)",
	  NP6X_DBG_OPS(fnp6x_dbg_osw), NP6X_DBG_OK,
	  "dsp_qctl ffffffff -> fffffffe, ehp_thr_0_1/_2_3 000f000f -> ffffffff, pba_ctl 00501040 -> 004c1026, from the loader's values, before s and any SSE session (level OSW)" },
	{ "ivr", "IVS reset and MAC table flush",
	  NP6X_DBG_OPS(fnp6x_dbg_ivr), NP6X_DBG_OK,
	  "4750 <- 0, 4618 <- 1, 6780 <- 10001, 46a0 <- a, 46a8 <- 2ee000, then the 4112 entries of the IVS MAC table flushed (cmd 4), once, before s1 (level IVR)" },
	{ "s", "iswa isw_sse_thr, isw_dsp_qctl (dump)", NP6X_DBG_OPS(fnp6x_dbg_s), NP6X_DBG_OK,
	  "level ZERO" },
	{ "i", "IVS init", NP6X_DBG_OPS(fnp6x_dbg_i), NP6X_DBG_OK,
	  "d then d2; under level VS also ivs_mac_ctrl 0x4618 <- 1 (4 writes)" },
	{ "s1", "VS context set-up", NULL, 0, NP6X_DBG_OK,
	  "VS context srctgtact[73] mb_num 3, from 0, after z, v, i (level VS)",
	  NP6X_DBG_TP_S1 },
	{ "s2", "VS member add", NULL, 0, NP6X_DBG_OK,
	  "ivs_mb[0..2] = LIF 65, 66, 67, from 0, after s1 (level VS)",
	  NP6X_DBG_TP_S2 },
	{ "s3", "VS port learn, forward and refresh enable", NULL, 0, NP6X_DBG_OK,
	  "srctgtact[65..67] switched, from the entries of l / r, after s2, m (level VS)",
	  NP6X_DBG_TP_S3 },
	{ "sc1", "VS context set-up (LIF of the VS)", NULL, 0, NP6X_DBG_OK,
	  "srctgtact[72] 0 -> 0ff00000 00020040 (routed VS face), after s3 (level VS)",
	  NP6X_DBG_TP_SC1 },
	{ "sc2", "VS member add (hidden LIF 74)", NULL, 0, NP6X_DBG_OK,
	  "srctgtact[74], iswa_mac[74], ivs_mb[0..3] head 74, srctgtact[73] mb_num 4, after sc1 (level VS)",
	  NP6X_DBG_TP_SC2 },
	{ "c2", "default source action of LIF 254", NULL, 0, NP6X_DBG_DEFER,
	  "replaced by g then p: the stock srctgtact[254] sinks every frame" },
	{ "c3", "default pkey tables", NULL, 0, NP6X_DBG_OK,
	  "ihp_pkey of the IHP only, P1..P7", NP6X_DBG_TP_PKEY },
	{ "c3all", "default pkey tables", NULL, 0, NP6X_DBG_OK,
	  "the seven ihp_pkey tables, P1..P7 (level PKEY)", NP6X_DBG_TP_PKEY7 },
	{ "b", "IHP init", NP6X_DBG_OPS(fnp6x_dbg_b), NP6X_DBG_OK,
	  "only after c3 or c3all" },
	{ "b2", "CWI init", NP6X_DBG_OPS(fnp6x_dbg_b2), NP6X_DBG_OK, "" },
	{ "c4", "tpe tables, bsrch CAM", NULL, 0, NP6X_DBG_TODO,
	  "tpe, bsrch and linear defaults: entries not established" },
	{ "d", "IVS init", NP6X_DBG_OPS(fnp6x_dbg_d), NP6X_DBG_PART,
	  "0x4750 only; mac_ctrl/osw/flush are the ivs, ivsosw, ivsflush commands; tout/timer in d2" },
	{ "d2", "IVS init", NP6X_DBG_OPS(fnp6x_dbg_d2), NP6X_DBG_OK, "" },
	{ "e1", "NP init writes after the TPE", NP6X_DBG_OPS(fnp6x_dbg_e1), NP6X_DBG_OK, "" },
	{ "e2a", "engine set-up (head)", NP6X_DBG_OPS(fnp6x_dbg_e2a), NP6X_DBG_OK, "" },
	{ "e3", "engine set-up (8 engines)", NULL, 0, NP6X_DBG_DEFER,
	  "engines 0xdc000+i*0x1000: DMA address of a 128 byte buffer, deferred" },
	{ "e2b", "engine set-up (tail)", NULL, 0, NP6X_DBG_DEFER,
	  "excluded: needs e3 and a further stock call before its last write" },
};

static inline const struct fnp6x_dbg_step *fnp6x_dbg_step_find(const char *name)
{
	unsigned int i;
	const char *a, *b;

	for (i = 0; i < sizeof(fnp6x_dbg_steps) / sizeof(fnp6x_dbg_steps[0]); i++) {
		for (a = name, b = fnp6x_dbg_steps[i].name; *a && *a == *b; a++, b++)
			;
		if (!*a && !*b)
			return &fnp6x_dbg_steps[i];
	}
	return NULL;
}

/* step i under level VS: the stock order with ivs_mac_ctrl (not listed in the step table) */
static const struct fnp6x_dbg_step fnp6x_dbg_step_i902 = {
	"i", "IVS init", NP6X_DBG_OPS(fnp6x_dbg_i902), NP6X_DBG_OK,
	"d then d2 with ivs_mac_ctrl 0x4618 <- 1 (level VS)", NP6X_DBG_TP_NONE
};

/* the step <name> plays under <env>: i takes its VS form there */
static inline const struct fnp6x_dbg_step *fnp6x_dbg_step_find_env(const char *name, unsigned int env)
{
	if (fnp6x_dbg_step_is_i(name) &&
	    fnp6x_dbg_env_rank(env) >= fnp6x_dbg_env_rank(NP6X_DBG_LVL_VS))
		return &fnp6x_dbg_step_i902;
	return fnp6x_dbg_step_find(name);
}

/* number of register writes of a step */
static inline unsigned int fnp6x_dbg_step_writes(const struct fnp6x_dbg_step *s)
{
	unsigned int i, n = 0;

	for (i = 0; i < s->nops; i++)
		n += s->ops[i].n;
	return n;
}

static const char *const fnp6x_dbg_status_name[] = { "complete", "partial", "missing", "deferred" };

#include "np6xlite-dbg-regs.h"
#include "np6xlite-dbg-seq.h"

#endif /* NP6XLITE_DBG_H */
