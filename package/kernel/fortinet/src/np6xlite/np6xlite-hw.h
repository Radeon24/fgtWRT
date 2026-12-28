/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Fortinet NP6XLite network processor (FortiSOC4): register layout and the
 * pure helpers of the host interface driver, kept free of kernel objects so
 * that they build in a user-space test as well (np6xlite-core.c includes it
 * after the kernel headers, the test after a small stub).
 *
 * The NP6XLite keeps the inner layout of the NP6Lite blocks (host queue
 * registers, indirect table access, MDIO command, indirect PCS access) in
 * a 1 MiB window, with other block bases: they are held by a per-model
 * layout table. Established by observation for interoperability.
 */
#ifndef NP6XLITE_HW_H
#define NP6XLITE_HW_H

/* ------------------------------------------------- per-model block bases */

struct fnp6x_layout {
	const char *name;
	u32 win_size;		/* register window */
	u32 strap;
	u32 tce_ctrl, tce_base;
	u32 osw_qena0;		/* host queues the egress switch may use (NP6X_OSW_QENA_HOST; NP6X_OSW_QENA_ALL by the SSE guard) */
	u32 mac0, mac_step;	/* MAC of port 0, pitch */
	unsigned int nr_macs;
	u32 pcs0, pcs_step;	/* QSGMII PCS command of block 0, pitch */
	unsigned int nr_pcs;
	u32 serdes0, serdes_step;	/* SERDES lane 0, pitch */
	u32 serdes_top;
	u32 int_pq;		/* port queue block of the internal 10G link (read only) */
	u32 hrxq_dma0, htxq_dma0, qdma_step;	/* queue DMA parameters (ppr) */
	u32 hrxq0, htxq0, q_step;		/* host queues */
	unsigned int nr_queues;
	u32 mdio_cfg, mdio_cmd, mdio_cmd1;	/* mmi_0 and mmi_1 command registers */
	u32 gpio_lo, gpio_hi;	/* GPIO banks: in +0, out set +8, dir set +0x10, out clear +0x48 */
	u32 pin_mux;
	u32 tbl_egr_tag, tbl_port_action, tbl_trunk_cfg, tbl_lif_cfg,
	    tbl_trunk_members, tbl_port_trunk;
	u32 tbl_htx_tcc;	/* host TX: link -> egress port mask (htx/tcc) */
	u32 q_idle_timer_init;
	/* forbidden range of the window: never read nor written */
	u32 hole_lo, hole_hi;
};

static const struct fnp6x_layout fnp6x_layout_fsoc4 = {
	.name = "NP6XLite (FortiSOC4)",
	.win_size = 0x100000,
	.strap = 0x0388,
	.tce_ctrl = 0xe398, .tce_base = 0xe3a8,
	.osw_qena0 = 0x6208,
	.mac0 = 0x13000, .mac_step = 0x80, .nr_macs = 18,
	.pcs0 = 0x16800, .pcs_step = 0x80, .nr_pcs = 4,
	.serdes0 = 0x16a00, .serdes_step = 0x80,
	.serdes_top = 0x16c00,
	.int_pq = 0x16f80,
	.hrxq_dma0 = 0x19068, .htxq_dma0 = 0x1a068, .qdma_step = 0x80,
	.hrxq0 = 0x80000, .htxq0 = 0xa0000, .q_step = 0x1000, .nr_queues = 32,
	.mdio_cfg = 0x1f3b0, .mdio_cmd = 0x1f3b8, .mdio_cmd1 = 0x1f438,
	.gpio_lo = 0x1f500, .gpio_hi = 0x1f580,
	.pin_mux = 0x1f620,
	.tbl_egr_tag = 0x1480, .tbl_port_action = 0x4000,
	.tbl_trunk_cfg = 0x6480, .tbl_lif_cfg = 0x6500,
	.tbl_trunk_members = 0x6580, .tbl_port_trunk = 0x6600,
	.tbl_htx_tcc = 0x14480,
	.q_idle_timer_init = 0x070003e8,
	/* AXI bridge of the miscellaneous block */
	.hole_lo = 0x1f100, .hole_hi = 0x1f200,
};

/*
 * Port block (MAC port N at mac0 + mac_step * N): egress port queue
 * counters (+0x00..+0x38, read only), then the MAC registers.
 */
#define NP6X_PQ_IN_FRAMES		0x00	/* frames queued toward the port */
#define NP6X_PQ_OUT_FRAMES		0x08	/* frames sent out of the queue */
#define NP6X_PQ_IN_BUFS			0x10
#define NP6X_PQ_OUT_BUFS		0x18
#define NP6X_PQ_BUF_CTRL		0x20
#define NP6X_PQ_PTRS			0x30
#define NP6X_PQ_LIMITS			0x38
#define NP6X_PQ_QCTLX			0x60	/* xpx_qctlx: htx_pbamax 9:0, qx_limit 18:12 */
#define  NP6X_PQ_QX_LIMIT		GENMASK(18, 12)
#define NP6X_PQ_DBG0			0x68	/* three debug state words, +0x68..+0x78 */

/* MAC registers of a port */
#define NP6X_MAC_RX_CTRL		0x40
#define  NP6X_MAC_RX_CTRL_GIGA		BIT(0)
#define  NP6X_MAC_RX_CTRL_EN		BIT(1)
#define NP6X_MAC_TX_CTRL		0x48
#define  NP6X_MAC_TX_SLOT		GENMASK(9, 0)
#define  NP6X_MAC_TX_IFSB		GENMASK(17, 14)
#define  NP6X_MAC_TX_SPEED		GENMASK(19, 18)
#define  NP6X_MAC_TX_CTRL_EN		BIT(20)
#define  NP6X_MAC_TX_FLOW_CTRL		BIT(21)
#define  NP6X_MAC_TX_HALF		BIT(22)
#define  NP6X_MAC_TX_SGMII		BIT(23)
#define  NP6X_MAC_TX_NO_CRC		BIT(31)
#define  NP6X_MAC_TX_CFG		GENMASK(23, 0)	/* fields this driver sets */
#define NP6X_MAC_RX_MAX_LEN		0x50
/*
 * (D-3 and 6 (4)): what the boot loader
 * of the 80F writes to the MAC of the port it opens, every
 * port written so at open instead of keeping what a disk boot leaves (reset
 * values): mac_bios bit 0, transmit control bits 13:10 = 6 (the fields of
 * fnp6x_mac_tx_ctrl being already those of the boot loader); bit 1, receive
 * frame lengths 0x07d0003c (2000 at most, 60 at least: MTU 1500 and its
 * tags fit); bit 2, receive control written 0x3 exactly (gigabit, enable)
 * instead of fnp6x_mac_rx_ctrl (bits 0x78fffff0 kept as found). Board
 * default: bits 0 and 1 on the 80F, none on the 40F (unchanged).
 */
#define NP6X_MAC_TX_B13_10		GENMASK(13, 10)
#define NP6X_MAC_TX_B13_10_BIOS		6u
#define NP6X_MAC_RX_MAX_LEN_BIOS	0x07d0003cu
#define NP6X_MAC_RX_CTRL_BIOS		0x3u
#define NP6X_MAC_BIOS_TX		BIT(0)
#define NP6X_MAC_BIOS_RXLEN		BIT(1)
#define NP6X_MAC_BIOS_RX		BIT(2)
#define NP6X_MAC_BIOS_ALL		GENMASK(2, 0)
#define NP6X_MAC_BIOS_80F		(NP6X_MAC_BIOS_TX | NP6X_MAC_BIOS_RXLEN)
#define NP6X_MAC_RX_TAG			0x58
#define  NP6X_MAC_RX_PORT_TAG		GENMASK(11, 0)
/*
 * TPID of the port tag the MAC puts on a frame toward the host ((port + 1)
 * << 4, rx_tag bits 11:0). Not the TPID of the internal
 * tag of the fabric (0x88a8, NP6X_ITP_YID_FABRIC): two distinct tags on the
 * 40F
 */
#define NP6X_PORT_TAG_TPID		0x8200
/*
 * The same port tag (same TCI (port + 1) << 4) with the TPID 0x88a8, once
 * the TPID the XPX ports put on their fabric tag is set to 0x88a8 (xgmii/xpx_vlan
 * of the debug step v, the 0x8200 tag stopped there).
 * Recognised as well, counted apart (np_rx_by_tag_ad); no hardware write.
 */
#define NP6X_PORT_TAG_TPID_AD		0x88a8

/* host TX credit controller of the HTX block (fnp6x_tcc_ctrl_on below) */
#define NP6X_HTX_TCC_CTRL		0x146c0
#define NP6X_TCC_CTRL_FIELD		GENMASK(14, 0)
#define NP6X_TCC_CTRL_EN		BIT(13)

/*
 * QSGMII PCS block B (pcs0 + pcs_step * B): indirect command at +0 (lane
 * << 5 | register in 6:0, write 8, start/busy 9, data 31:16), decode and
 * disparity error counters at +8 (read only), status of lane n at
 * +0x10 + 8 * n (read only: link bit 1, autonegotiation done bit 2, 1000
 * bit 5). Block 0 lanes 0..3 = MAC ports 2..5; block 2 lane 0 = MAC 10.
 */
#define NP6X_PCS_ADDR			GENMASK(6, 0)
#define NP6X_PCS_WRITE			BIT(8)
#define NP6X_PCS_START			BIT(9)
#define NP6X_PCS_DATA			GENMASK(31, 16)
#define NP6X_PCS_ERRCNT			0x08
#define NP6X_PCS_STATUS0		0x10
#define  NP6X_PCS_ST_LINK		BIT(1)
#define  NP6X_PCS_ST_AN			BIT(2)
#define  NP6X_PCS_ST_1000		BIT(5)
#define NP6X_PCS_LAN_BLK		0	/* lan ports 2..5 */
#define NP6X_PCS_MAX			4	/* blocks with a log state (nr_pcs) */

/*
 * error counter word of a PCS block (+8): two 16-bit counters, each one
 * sticking at 0xffff once full; no way to clear them is known and none is
 * tried. The word is logged only when it moved since the previous read of
 * the same block: a rise of a counter not yet full is a warning, a full
 * counter is told once, a fall (cleared) and the first read are debug.
 */
#define NP6X_PCS_ERR_FULL		0xffffu

struct fnp6x_pcs_err {
	u32 last;		/* word of the previous read */
	bool valid;		/* last holds a read of this block */
	bool full_said;		/* a full counter already told */
};

enum { NP6X_PCS_ERR_SAME, NP6X_PCS_ERR_FIRST, NP6X_PCS_ERR_FULL_NEW, NP6X_PCS_ERR_RISE,
	NP6X_PCS_ERR_FALL };

static inline bool fnp6x_pcs_err_full(u32 v)
{
	return (v & 0xffff) == NP6X_PCS_ERR_FULL || (v >> 16) == NP6X_PCS_ERR_FULL;
}

/*
 * what to log for the word <v> just read, given the state <s> of its block
 * (updated): SAME nothing, FIRST the first read (debug), FULL_NEW a full
 * counter not told yet (once), RISE a counter went up (a rise into the
 * full value included), FALL a counter went down and none up (debug)
 */
static inline unsigned int fnp6x_pcs_err_eval(struct fnp6x_pcs_err *s, u32 v)
{
	bool rise = false, fall = false, full = fnp6x_pcs_err_full(v);
	unsigned int h, r;

	for (h = 0; h < 32; h += 16) {
		u32 a = (s->last >> h) & 0xffff, b = (v >> h) & 0xffff;

		if (b > a)
			rise = true;
		else if (b < a)
			fall = true;
	}
	if (!s->valid)
		r = NP6X_PCS_ERR_FIRST;
	else if (rise)
		r = NP6X_PCS_ERR_RISE;
	else if (fall)
		r = NP6X_PCS_ERR_FALL;
	else
		r = NP6X_PCS_ERR_SAME;
	if (!full)
		s->full_said = false;
	else if (r == NP6X_PCS_ERR_RISE)
		s->full_said = true;	/* the warning names the full value */
	else if (!s->full_said) {
		s->full_said = true;
		r = NP6X_PCS_ERR_FULL_NEW;
	}
	s->last = v;
	s->valid = true;
	return r;
}
/*
 * NP register 0x448 (0xf5000448), written 0xffffffff after the steps
 * of each QSGMII lane by the stock firmware and the boot loader (seen on
 * the 80F and the 40F); role not identified (write once per lane, not
 * verified: may be write-1-to-clear)
 */
#define NP6X_PCS_448			0x448
#define NP6X_PCS_448_VAL		0xffffffff

/*
 * the one write of 0x448, 0xffffffff, on a board whose stock
 * firmware writes it after each QSGMII lane (<board>: 40F, FWF-40F-3G4G and
 * 80F, the boards of this driver) and only while the QSGMII lane path arms
 * it (<armed>); every other value stays refused
 */
static inline int fnp6x_pcs448_wr_allowed(u32 off, u32 val, int board, int armed)
{
	return board && armed && off == NP6X_PCS_448 && val == NP6X_PCS_448_VAL;
}

/* SERDES lane registers */
#define NP6X_SDS_ETH_CTRL		0x00
#define NP6X_SDS_ETH_STS		0x08
#define NP6X_SDS_PWR_CTRL		0x10
#define NP6X_SDS_PWR_STS		0x18
#define NP6X_SDS_CMN_CTRL		0x40
#define  NP6X_SDS_CMN_CTRL_READY	BIT(0)	/* lane 0: set once the SERDES is up */
#define NP6X_SDS_CMN_STS		0x48
#define NP6X_SDS_CLK_EN			0x58

/* host queue registers (same as the NP6Lite) */
#define NP6X_Q_RING_BASE		0x000
#define NP6X_Q_RING_BASE_HI		0x008
#define NP6X_Q_WB_BASE			0x010
#define NP6X_Q_WB_BASE_HI		0x018
#define NP6X_Q_RING_SIZE		0x038
#define NP6X_Q_RING_HEAD		0x040
#define NP6X_Q_RING_FETCH		0x048
#define NP6X_Q_RING_DONE		0x050
#define NP6X_Q_CTRL			0x0b8
#define  NP6X_Q_CTRL_EN			BIT(0)
#define  NP6X_Q_CTRL_WB			BIT(1)
#define  NP6X_Q_CTRL_RESET		BIT(2)
#define NP6X_Q_IRQ_IDLE_TIMER		0x130
#define NP6X_Q_REGS_END			0x218	/* last register + 8 */

/* MDIO command */
#define NP6X_MDIO_DATA			GENMASK(15, 0)
#define NP6X_MDIO_REG			GENMASK(20, 16)
#define NP6X_MDIO_PHY			GENMASK(25, 21)
#define NP6X_MDIO_OP			GENMASK(27, 26)	/* 1 = write, 2 = read */
#define NP6X_MDIO_C22			GENMASK(29, 28)	/* 1 = clause 22 */
#define NP6X_MDIO_BUSY			BIT(31)
#define NP6X_MDIO_OP_WRITE		1
#define NP6X_MDIO_OP_READ		2

/* indirect table access: command (index 29:0, write 30, busy 31), data +8..+0x20 */
#define NP6X_TBL_CMD_WRITE		BIT(30)
#define NP6X_TBL_CMD_BUSY		BIT(31)
#define NP6X_TBL_LEN			0x28

/*
 * (rx_irq_route):
 * the table src2vec of the host interrupt sources, indirect access at
 * 0x200 (command 0x200: key 25:0, write 30, busy 31; data +0x08 +0x10
 * +0x18 +0x20), entry {vector, 0, 0, 0}, vector 7 bits. The stock driver
 * writes, for each host queue q of the nq of the board (one per CPU: 40F
 * 4, 80F 8): keys 2q and 2q + 0x40 -> vector q (hwirq 80 + q, SPI 48 + q),
 * keys 2q + 1 and 2q + 0x41 -> vector nq, the error line after the last
 * queue (40F hwirq 84, SPI 52; 80F hwirq 88, SPI 56). Entry i of the
 * 4 nq: q = i / 4, then the four keys in that order. The guard admits,
 * while the driver arms it with nq (np->s2v_nq, probe only, 0 closed), a
 * read or write command on these keys, a vector 0..nq in the first data
 * word, 0 in the three others; nothing else.
 */
#define NP6X_SRC2VEC			0x0200
#define NP6X_SRC2VEC_NQ			8	/* most queues of a board */
#define NP6X_SRC2VEC_N			(4 * NP6X_SRC2VEC_NQ)
#define NP6X_SRC2VEC_HI			0x40
#define NP6X_SRC2VEC_VEC		GENMASK(6, 0)

static inline u32 fnp6x_src2vec_key(unsigned int i)
{
	unsigned int q = i / 4, k = i % 4;

	return 2 * q + (k & 1 ? NP6X_SRC2VEC_HI : 0) + (k >> 1);
}

static inline u32 fnp6x_src2vec_vec(unsigned int i, unsigned int nq)
{
	return (i % 4) >> 1 ? nq : i / 4;
}

static inline int fnp6x_src2vec_key_ok(u32 key, unsigned int nq)
{
	return (key & ~(u32)NP6X_SRC2VEC_HI) < 2 * nq;
}

static inline int fnp6x_src2vec_wr_allowed(u32 off, u32 val, unsigned int nq)
{
	if (!nq || nq > NP6X_SRC2VEC_NQ)
		return 0;
	if (off == NP6X_SRC2VEC)
		return fnp6x_src2vec_key_ok(val & ~NP6X_TBL_CMD_WRITE, nq);
	if (off == NP6X_SRC2VEC + 0x08)
		return val <= nq;
	if (off == NP6X_SRC2VEC + 0x10 || off == NP6X_SRC2VEC + 0x18 || off == NP6X_SRC2VEC + 0x20)
		return val == 0;
	return 0;
}

/*
 * (rx_irq_route, rx_intc): the moderation words
 * (intc) of a host receive queue, offsets from its registers (npvrx[q]),
 * with the values the stock driver leaves: pnum 16 frames, ptmr, atmr,
 * xtmr (already written by the ring set-up, q_idle_timer_init: read, not
 * written again), itr, and the ints_pq pair. Threshold bits 9:0,
 * prescaler_sel bits 26:24.
 */
#define NP6X_INTC_N			7
struct fnp6x_intc_word {
	u16 off;
	u32 val;
	u8 wr;
};

static const struct fnp6x_intc_word fnp6x_intc[NP6X_INTC_N] = {
	{ 0x118, 0x00000010, 1 },	/* pnum */
	{ 0x120, 0x02000002, 1 },	/* ptmr */
	{ 0x128, 0x02000008, 1 },	/* atmr */
	{ 0x130, 0x070003e8, 0 },	/* xtmr (NP6X_Q_IRQ_IDLE_TIMER) */
	{ 0x138, 0x02000002, 1 },	/* itr */
	{ 0x140, 0x00000010, 1 },	/* pnum_pq */
	{ 0x148, 0x02000002, 1 },	/* ptmr_pq */
};
/*
 * (rx_intc,
 * rx_intc_*): the four moderation words of a host receive queue the
 * rx_intc_* parameters may set, in this order: pnum, ptmr, atmr, xtmr
 * (+0x118 .. +0x130 of the queue registers), and nothing else of the
 * queue (itr and the ints_pq pair never). A value is admitted with its
 * threshold (bits 9:0) not 0 and no bit outside the threshold and the
 * prescaler_sel (bits 26:24); <back>: the word read before, put back.
 */
#define NP6X_INTC_TUNE_N		4
#define NP6X_INTC_TUNE_BITS		(GENMASK(26, 24) | GENMASK(9, 0))
static const u16 fnp6x_intc_tune_off[NP6X_INTC_TUNE_N] = { 0x118, 0x120, 0x128, 0x130 };

static inline int fnp6x_intc_tune_ok(u32 off, u32 val, int back)
{
	if (off < 0x118 || off > 0x130 || (off & 7))
		return 0;
	if (back)	/* the word read before the first write, put back as it was */
		return 1;
	return !(val & ~(u32)NP6X_INTC_TUNE_BITS) && (val & GENMASK(9, 0));
}

/*
 * (rx_cap): a poll that took its whole
 * budget while the interrupt of its queue has not come for <lim> jiffies
 * ends instead of polling again (the queue waits on xtmr alone, as the
 * stock driver after 100 jiffies).
 */
#define NP6X_IRQ_CAP_J			100
static inline int fnp6x_irq_cap_due(unsigned int on, int irq_on, unsigned long now,
				    unsigned long last, unsigned long lim)
{
	return on && irq_on && (long)(now - last) >= (long)lim;
}

#define NP6X_LIF_CFG_PORT		GENMASK(22, 16)	/* word 1: MAC port << 2 | 1 */
/* word 1 of the host queue LIF (LIF 1) as the boot loader leaves it under [R] */
#define NP6X_LIF_HOST_CFG_W1		0x00800000

/* GPIO bank offsets */
#define NP6X_GPIO_IN			0x00
#define NP6X_GPIO_OUT_SET		0x08
#define NP6X_GPIO_DIR_SET		0x10
#define NP6X_GPIO_OUT_CLR		0x48
#define NP6X_PHY_RESET_GPIO		7	/* low bank, board variant 2 */
#define NP6X_PHY_RESET_H25		25	/* high bank (every variant, after GPIO 7 on 2) */
#define NP6X_PHY_EN_GPIO		6	/* low bank, set high last (every variant) */

/*
 * debugfs np6xlite/gpio: both GPIO
 * banks of the NP read at each read of the file, never written. Low bank
 * (0xF501F500): input +0x00 (reset button, line 4, active low: 0 =
 * pressed), output latch +0x08 (STATUS green line 0, orange line 1, active
 * high), direction +0x10; high bank (gpio_regh, +0x80) the same.
 */
#define NP6X_GPIO_BUTTON		4	/* low bank, input, active low */
#define NP6X_GPIO_STATUS_MASK		0x3	/* low bank, outputs 0 (green) and 1 (orange) */

static inline int fnp6x_gpio_button_pressed(u32 in)
{
	return !(in & BIT(NP6X_GPIO_BUTTON));
}

static inline u32 fnp6x_gpio_status(u32 out)
{
	return out & NP6X_GPIO_STATUS_MASK;
}

/* registers the gpio file reads: bank offset (0 low, 1 high) and register */
static const struct fnp6x_gpio_view_reg {
	u8 hi;
	u8 reg;
	const char *name;
} fnp6x_gpio_view[] = {
	{ 0, NP6X_GPIO_IN, "lo in" }, { 0, NP6X_GPIO_OUT_SET, "lo out" }, { 0, NP6X_GPIO_DIR_SET, "lo dir" },
	{ 1, NP6X_GPIO_IN, "hi in" }, { 1, NP6X_GPIO_OUT_SET, "hi out" }, { 1, NP6X_GPIO_DIR_SET, "hi dir" },
};

/* GPIO writes opened by the PHY reset paths (gpio_ok of fnp6x_wr_allowed) */
#define NP6X_GPIO_OK_G7			BIT(0)	/* phy_reset: line 7 low bank, pulse */
#define NP6X_GPIO_OK_H25		BIT(1)	/* phy_reset_h25: line 25 high bank, pulse */
#define NP6X_GPIO_OK_G6			BIT(2)	/* phy_reset_g6: line 6 low bank, dir out, out 1 */
#define NP6X_GPIO_OK_80F		BIT(3)	/* 80F: lines 13-15 low (pulse), 6-7 high (dir out, out 0) */
#define NP6X_GPIO_OK_100F		BIT(4)	/* 100F: lines 15, 7, 11 low (pulse), 25, 24, 14 high (dir out, out 1) */

/*
 * PHY reset of the 80F (vendor firmware board set-up):
 * pin mux 0x3c0000, sysc 0x330 = 0x070003f0, lines 13, 14 and 15 of the low
 * bank out and low 100 ms then high 40 ms (the three together), PHY
 * interrupt lines 9, 12, 16, 5 and 6 of the low bank as inputs (not done:
 * read only), lines 6 and 7 of the high bank out and low, then sysc 0x300
 * = 0xc and 0x340 = 0xffffcfff.
 */
#define NP6X_80F_RESET_LO		(BIT(13) | BIT(14) | BIT(15))
#define NP6X_80F_HI_LOW			(BIT(6) | BIT(7))
#define NP6X_80F_SYSC_30		0x070003f0
#define NP6X_80F_SYSC_00		0x0000000c

/*
 * PHY reset of the 100F (board set-up of FortiOS for the 100F): lines
 * 15, 7 and 11 of the low bank dir out, low, a delay, high, a delay (the
 * three together, the two BCM50220 of dmz and mgmt), then lines 25, 24 and
 * 14 of the high bank dir out and high (never driven low by the stock
 * set-up). Neither the pin mux nor the system controller is written: their
 * stock values on this board are not known.
 */
#define NP6X_100F_RESET_LO		(BIT(15) | BIT(7) | BIT(11))
#define NP6X_100F_HI_HIGH		(BIT(25) | BIT(24) | BIT(14))

/* board ports (fnp6x_board), the most of a board (80F) */
#define NP6X_NR_BOARD_PORTS_MAX		10
#define NP6X_PHY_BOARD			(-2)	/* phy_addr: the board's address */

/* <val> is a single bit, one of <mask> (GPIO set/clear registers: one line per write) */
static inline int fnp6x_one_bit_of(u32 val, u32 mask)
{
	return val && !(val & (val - 1)) && (val & mask) == val;
}

/*
 * Lines of the low bank driven by the GPIO driver (gpio-leds: STATUS 0-1,
 * HA 2-3, orange wan speed LED 6; fortinet,output-lines of the device
 * tree): they may move while this driver checks one of its own writes, so
 * the read-back check of a low bank write leaves them out (apart from the
 * line written).
 */
#define NP6X_GPIO_LO_SHARED		0x0000004f

/* read back of a GPIO write: every bit as expected, shared lines of the low bank aside */
static inline int fnp6x_gpio_rb_ok(int lo, unsigned int line, u32 out_rb, u32 out_exp,
				   u32 dir_rb, u32 dir_exp)
{
	u32 skip = lo ? NP6X_GPIO_LO_SHARED & ~(u32)BIT(line) : 0;

	return !((out_rb ^ out_exp) & ~skip) && !((dir_rb ^ dir_exp) & ~skip);
}

/* descriptors and host tag (as on the NP6Lite; port field 15:8) */
#define NP6X_RXD_LEN			GENMASK(29, 16)	/* rx desc word 1, wb word 1 */
#define NP6X_TXD1_PORT			GENMASK(15, 8)
#define NP6X_TXD1_FRAME_LEN		GENMASK(31, 16)
#define NP6X_TXD2_SEG_LEN		GENMASK(15, 0)
#define NP6X_TXD2_EOP			BIT(16)
#define NP6X_TXD2_HOST_INIT		(FIELD_PREP(GENMASK(19, 18), 2) | GENMASK(31, 28))
/* two more control fields the stock firmware sets on every host frame (txd_stock) */
#define NP6X_TXD2_STOCK			(BIT(22) | FIELD_PREP(GENMASK(26, 24), 1))
/* the same fields by name: spo_qwait (bit 86), prio (90:88), prio_renew (bit 91) */
#define NP6X_TXD2_QWAIT			BIT(22)
#define NP6X_TXD2_PRIO			GENMASK(26, 24)
#define NP6X_TXD2_PRIO_RENEW		BIT(27)
#define NP6X_TXD2_PRIO_MAX		7u
#define NP6X_WB_DONE			BIT(31)
#define NP6X_WB_EOP			BIT(30)
#define NP6X_WB_MSG			BIT(0)
#define NP6X_HTAG_LEN			10

/*
 * ((4) .1): length of a host
 * receive buffer (module parameter rx_buf), one buffer per frame: 2048 by
 * default (the length of an earlier image), up to 16000 (the length field of the
 * receive descriptor, bits 29:16, holds 16383), a multiple of 8. The
 * largest MTU of a port keeps NP6X_RX_SPARE bytes of the buffer for the
 * host tag (10), the Ethernet header (14), an 802.1Q tag left in line (4)
 * and 64 spare bytes (a second tag), as on the NP6Lite: 2048 - 92 = 1956.
 * Without jumbo (rx_max_len of the MAC never raised) the MTU stays at most
 * 1956 whatever the buffer (a frame of 1978 bytes on the wire, under the
 * 2000 of the boot loader); with jumbo, at most NP6X_JUMBO_FRAME_MAX - 22
 * (9194: a frame of 9216 bytes with one tag and the FCS, the 36 receive
 * buffer cells of 256 bytes of an opened port, rx_tag 21:12, Hj1).
 */
#define NP6X_RX_BUF_DEF			2048u
#define NP6X_RX_BUF_MAX			16000u
#define NP6X_RX_SPARE			(NP6X_HTAG_LEN + 14 + 4 + 64)
#define NP6X_MTU_NOJUMBO		(NP6X_RX_BUF_DEF - NP6X_RX_SPARE)	/* 1956 */
#define NP6X_FRAME_OVERHEAD		22u	/* Ethernet header, one 802.1Q tag, FCS */
#define NP6X_JUMBO_FRAME_MAX		9216u
#define NP6X_MTU_JUMBO_MAX		(NP6X_JUMBO_FRAME_MAX - NP6X_FRAME_OVERHEAD)	/* 9194 */

static inline int fnp6x_rx_buf_ok(unsigned int v)
{
	return v >= NP6X_RX_BUF_DEF && v <= NP6X_RX_BUF_MAX && !(v & 7);
}

/* largest MTU of a port for a receive buffer of <rx_buf> bytes (fnp6x_rx_buf_ok) */
static inline unsigned int fnp6x_max_mtu(unsigned int rx_buf, int jumbo)
{
	unsigned int m = rx_buf - NP6X_RX_SPARE, cap = jumbo ? NP6X_MTU_JUMBO_MAX : NP6X_MTU_NOJUMBO;

	return m < cap ? m : cap;
}

/*
 * receive frame
 * lengths of the MAC of a port (rx_max_len +0x50: maximum 31:16, minimum
 * 15:0) with jumbo. <orig> is the value read at the first open (after the
 * write of the boot loader's value, mac_bios bit 1); for an MTU whose frame
 * (mtu + 22) it already admits, <orig> itself (so the register goes back to
 * it at 1500), else its minimum kept and the maximum opened to the jumbo
 * ceiling NP6X_JUMBO_FRAME_MAX (the 36 receive cells of a port), not to
 * mtu + 22 exactly: the stock firmware leaves every MAC at a maximum of
 * 10240 whatever the MTU (on the 40F and the 80F alike), and the wan1
 * MAC of the 80F, at a maximum of mtu + 22, dropped frames 8 bytes under
 * it (internal1 at the same value did not). A frame whose mtu + 22 is above
 * the ceiling keeps mtu + 22, which the guard refuses (fnp6x_rxlen_val_ok).
 */
#define NP6X_MAC_RXLEN_MAX		GENMASK(31, 16)
#define NP6X_MAC_RXLEN_MIN		GENMASK(15, 0)
#define NP6X_RXLEN_MAX_LO		1518u	/* the least maximum written: MTU 1500, no tag */
#define NP6X_RXLEN_MIN_HI		64u	/* the greatest minimum admitted (FortiOS 0x40, loader 0x3c) */

static inline u32 fnp6x_rxlen_for_mtu(u32 orig, unsigned int mtu)
{
	u32 need = mtu + NP6X_FRAME_OVERHEAD;

	if (need <= FIELD_GET(NP6X_MAC_RXLEN_MAX, orig))
		return orig;
	if (need <= NP6X_JUMBO_FRAME_MAX)
		need = NP6X_JUMBO_FRAME_MAX;
	return (orig & NP6X_MAC_RXLEN_MIN) | FIELD_PREP(NP6X_MAC_RXLEN_MAX, need);
}

/* a value the jumbo path may write to rx_max_len: maximum 1518..9216, minimum at most 64 */
static inline int fnp6x_rxlen_val_ok(u32 val)
{
	u32 mx = FIELD_GET(NP6X_MAC_RXLEN_MAX, val), mn = val & NP6X_MAC_RXLEN_MIN;

	return mx >= NP6X_RXLEN_MAX_LO && mx <= NP6X_JUMBO_FRAME_MAX && mn <= NP6X_RXLEN_MIN_HI;
}

/*
 * Guard of the jumbo path: rx_max_len of a MAC port, a value of
 * fnp6x_rxlen_val_ok, only while <armed> (np->rxlen_w, set around each
 * write of fnp6x_rxlen_set, jumbo=1 only). The base guard keeps admitting
 * the boot loader's value alone (mac_bios).
 */
static inline int fnp6x_rxlen_wr_allowed(const struct fnp6x_layout *l, u32 off, u32 val, int armed)
{
	if (!armed || off & 3 || off < l->mac0 || off >= l->mac0 + l->nr_macs * l->mac_step)
		return 0;
	return (off - l->mac0) % l->mac_step == NP6X_MAC_RX_MAX_LEN && fnp6x_rxlen_val_ok(val);
}

#define NP6X_LIF_LOADER			0	/* the boot loader's port LIF */
#define NP6X_LIF_HOST			1	/* the boot loader's host queue LIF */
#define NP6X_LIF_PMDEF			254u	/* itp pmdef: a frame not found in port_map, any port */
#define NP6X_MAX_LIF			32

/*
 * LIF of board port idx: the boot loader's port LIF for the first port
 * (and for it only), never the host queue LIF, below NP6X_MAX_LIF. A port
 * on NP6X_LIF_HOST gets no LIF tables and its frames go back to the host.
 */
static inline bool fnp6x_board_lif_ok(unsigned int idx, unsigned int lif)
{
	if (lif == NP6X_LIF_HOST || lif >= NP6X_MAX_LIF)
		return false;
	return (lif == NP6X_LIF_LOADER) == (idx == 0);
}

/* ------------------------------------------------------ pure helpers */

/*
 * pin_mux (0x1f620): the value the stock firmware writes before the PHY
 * reset, read as is under [R], and the MDC bit that
 * selects an MDIO bus around each access (the vendor driver sets it before
 * and clears it after, as on the 60E). The MDC bit is not known
 * yet: candidates 0, 8 and 10 only.
 * On the 40F the stock firmware toggles no MDC bit at all; releasing a bit
 * also drives GPIO <pin> of the low bank out and high, which this driver
 * does not do (bits 8 and 10 do not stick).
 */
#define NP6X_PIN_MUX_VAL		0x003c0000

static inline int fnp6x_mdc_pin_valid(int pin)
{
	return pin == -1 || pin == 0 || pin == 8 || pin == 10;
}

static inline int fnp6x_pin_mux_val_ok(u32 val)
{
	return val == NP6X_PIN_MUX_VAL || val == (NP6X_PIN_MUX_VAL | BIT(0)) ||
	       val == (NP6X_PIN_MUX_VAL | BIT(8)) || val == (NP6X_PIN_MUX_VAL | BIT(10));
}

/* pin_mux with the MDC bit of <pin> set (on) or cleared: read-modify-write of that bit only */
static inline u32 fnp6x_mdc_mux(u32 old, int pin, int on)
{
	return on ? old | BIT(pin) : old & ~BIT(pin);
}

/*
 * System controller (0xfc000300 window, direct CPU access, never the p2a
 * bridge): the three writes of the PHY reset sequence, exact values of the
 * stock firmware, nothing else (0x400 is not used).
 */
static inline int fnp6x_sys_wr_allowed(u32 reg, u32 val)
{
	return (reg == 0x00 && val == 0x00001004) || (reg == 0x30 && val == 0x07014120) ||
	       (reg == 0x40 && val == 0xffffcfff) ||
	       (reg == 0x00 && val == NP6X_80F_SYSC_00) || (reg == 0x30 && val == NP6X_80F_SYSC_30);
}

/*
 * Read-back rule of the system controller: 0x330 reads back what is written
 * (strict check); 0x300 and 0x340 are views (on the test setup 0x340 reads back
 * the value of 0x300, before and after its write): read and logged
 * before and after, always written, never compared.
 */
static inline int fnp6x_sys_rb_strict(u32 reg)
{
	return reg == 0x30;
}

/*
 * bits of the system controller that the boot loader of the FortiWiFi
 * 40F-3G4G (the same as the 80F's) leaves at 1 and that the
 * PHY reset sequence never clears (0x330 0x07014130
 * reads back 0x07014130 after the stock write of 0x07014120, 0x300 and its
 * view 0x340 read 0x31; on the 40F 0x07014120 and 0x30). Their role is not
 * known (clock or power domain of the radio or PCIe possible): 0x330 bit 4
 * (also set in the stock value of the 80F, 0x070003f0) and bit 28 (PCIe
 * domain, set by pcie-fsoc4 with stage=1), 0x300 bit 0 (0x31 on the 80F too).
 * The stock firmware of the FortiWiFi writes the same three values as on
 * the 40F, without reading them back.
 */
#define NP6X_FWF_SYSC_KEEP_330		(BIT(4) | BIT(28))
#define NP6X_FWF_SYSC_KEEP_300		BIT(0)

/*
 * Value written for the stock value <val> at <reg>: 0x330 keeps its <keep330>
 * bits already at 1 (<cur>, its value before the write); the clear view 0x340
 * spares the <keep300> bits already at 1 in 0x300 (<v300>); 0x300 (a "set"
 * view) as given. keep330 = keep300 = 0 (40F, 80F): the stock value.
 */
static inline u32 fnp6x_sys_wval(u32 reg, u32 val, u32 cur, u32 v300, u32 keep330,
				 u32 keep300)
{
	if (reg == 0x30)
		return val | (cur & keep330);
	if (reg == 0x40)
		return val & ~(v300 & keep300);
	return val;
}

/* guard of a written value: a stock value (fnp6x_sys_wr_allowed), changed only in kept bits */
static inline int fnp6x_sys_wval_ok(u32 reg, u32 val, u32 w, u32 keep330, u32 keep300)
{
	if (!fnp6x_sys_wr_allowed(reg, val))
		return 0;
	if (reg == 0x30)
		return !(val & ~w) && !(w & ~val & ~keep330);
	if (reg == 0x40)
		return !(w & ~val) && !(val & ~w & ~keep300);
	return w == val;
}

/*
 * Verified write (read before, write, read back): no write
 * when the register already holds the expected value under <mask> and
 * <skip_same> is set; the read-back must match the expected value under
 * <mask>, else the caller stops (-EIO).
 */
static inline int fnp6x_chk_skip(u32 before, u32 expect, u32 mask, int skip_same)
{
	return skip_same && !((before ^ expect) & mask);
}

static inline int fnp6x_chk_ok(u32 rb, u32 expect, u32 mask)
{
	return !((rb ^ expect) & mask);
}

/*
 * GPIO lines of the PHY reset (7 and 6 of the low bank, 25 of the high
 * bank). The stock firmware writes the bare line bit, with no read, at
 * +0x10 (direction out), +0x08 (out 1) and +0x48 (out 0) of the bank
 * (low bank at 0x1f500, high bank at 0x1f580; +0x50 clears a direction
 * bit).
 * The driver writes BIT(line) only; out and dir expected after a write at
 * <reg>, other bits unchanged.
 */
static inline void fnp6x_gpio_expect(u32 reg, unsigned int line, u32 out, u32 dir,
				     u32 *out_exp, u32 *dir_exp)
{
	u32 b = BIT(line);

	*out_exp = reg == NP6X_GPIO_OUT_SET ? out | b : reg == NP6X_GPIO_OUT_CLR ? out & ~b : out;
	*dir_exp = reg == NP6X_GPIO_DIR_SET ? dir | b : dir;
}

/*
 * Host path of the egress switch (osw). A boot from the eMMC leaves it at
 * zero; the boot loader only sets it up when it loads an image over the
 * network ([R]), the values read then are below. Queue enable: the host receive queues the
 * switch may deliver to, (1 << number of receive queues) - 1, here queue 0
 * (the NP6Lite driver writes it the same way after starting its rings).
 * The other four: buffer reservoir control (thresholds 0x26 / 0x4c), host
 * receive path thresholds (0xf per queue) and the dispatch control (host
 * receive path on, egress header path off). Written only with osw_host_init.
 */
#define NP6X_OSW_QENA_HOST		BIT(0)
/*
 * The 16 queues of the egress switch, the stock value of the 40F (queue 0
 * of the host kept): written only by the "qena 1" command of the SSE steps
 * (sse_fabric), never at probe.
 */
#define NP6X_OSW_QENA_ALL		0x0000ffff

struct fnp6x_osw_reg {
	u32 off;
	u32 val;
	const char *name;
};

static const struct fnp6x_osw_reg fnp6x_osw_host_regs[] = {
	{ 0x6270, 0x004c1026, "osw pba_ctl" },
	{ 0x6800, 0x000f000f, "osw hrx_thr0" },
	{ 0x6808, 0x000f000f, "osw hrx_thr1" },
	{ 0x67e8, 0xfffffffe, "osw dsp_qctl" },
};

/*
 * Host queue descriptor engines (pdq_init): control word of the receive
 * and the transmit engine (npqrx/npqtx ctl_0 = queue DMA parameters of
 * queue 0) and their enable bit (dev, +0x10). The boot loader sets them
 * for its TFTP network only (ctl_0 before its rings;
 * dev |= 1 after them),
 * never after a boot from the eMMC. Nothing else of the range is written.
 */
#define NP6X_PDQ_DEV			0x10
#define NP6X_PDQ_DEV_EN			BIT(0)
#define NP6X_PDQ_RX_CTL0		0x01010001
#define NP6X_PDQ_TX_CTL0		0x00010001

static inline int fnp6x_pdq_wr_allowed(const struct fnp6x_layout *l, u32 off, u32 val)
{
	if (off == l->hrxq_dma0)
		return val == NP6X_PDQ_RX_CTL0;
	if (off == l->htxq_dma0)
		return val == NP6X_PDQ_TX_CTL0;
	if (off == l->hrxq_dma0 + NP6X_PDQ_DEV || off == l->htxq_dma0 + NP6X_PDQ_DEV)
		return !!(val & NP6X_PDQ_DEV_EN);
	return 0;
}

/*
 * SERDES top: lane reset of the four lanes (rstln0..3 at +0x20 + 8 * n).
 * The boot loader sets all four to 0xf for its network;
 * the short set-up writes rstln0 only, serdes_full the four.
 */
#define NP6X_SDS_RSTLN			0x20
#define NP6X_SDS_RSTLN_ON		0xf

/*
 * XAUI words of a board with a link to an external switch (sw_mac), read
 * only: the SERDES lanes 0-3 (eth_ctrl, eth_sts, pwr_ctrl, pwr_sts), the
 * common words 0x16a40-0x16a58, the SERDES top and its lane resets, the
 * USXGMII area 0x16000-0x167ff (words 0x30, 0x60, 0x68 of each 0x80
 * step), the MAC block of the link, the transmit control and receive tag
 * of MAC ports 0-17, the PCS interrupt mask, the egress tag control, the
 * physical trunk words 0x6900 + 8 * n (n = 0..31: ptr2lnk mask words
 * 0x6900-0x6978, ctrl words 0x6980-0x69f8), then the words 0x40, 0x50,
 * 0x38, 0x20, 0x28 (rx_ctrl, rx_max_len, que_ctrl, bctrl, bctrlx) of MAC
 * ports 2-9 and the host queue credit thresholds 0x16ff0/0x16ff8.
 */
/* eth_sts of the SERDES of group <g> (index 1 and 5 of the snapshot) */
#define NP6X_XAUI_ETH_STS(g)	(0x16a08u + 0x80u * (g))
#define NP6X_XAUI_LT_STS(g)	(0x16a28u + 0x80u * (g))	/* link training status, read only */
#define NP6X_XAUI_SDS		16
#define NP6X_XAUI_CMN		(NP6X_XAUI_SDS + 4)
#define NP6X_XAUI_TOP		(NP6X_XAUI_CMN + 5)
#define NP6X_XAUI_USX		(NP6X_XAUI_TOP + 48)
#define NP6X_XAUI_MAC		(NP6X_XAUI_USX + 32)
#define NP6X_XAUI_MACS		(NP6X_XAUI_MAC + 36)
#define NP6X_XAUI_MISC		(NP6X_XAUI_MACS + 2)
#define NP6X_XAUI_XPX		(NP6X_XAUI_MISC + 32)
#define NP6X_XAUI_XGW		(NP6X_XAUI_XPX + 40)
#define NP6X_XAUI_NR		(NP6X_XAUI_XGW + 2)

static inline u32 fnp6x_xaui_off(unsigned int i, unsigned int mac)
{
	static const u8 sds[] = { 0x00, 0x08, 0x10, 0x18 }, usx[] = { 0x30, 0x60, 0x68 },
			xpx[] = { 0x40, 0x50, 0x38, 0x20, 0x28 };

	if (i < NP6X_XAUI_SDS)
		return 0x16a00 + 0x80 * (i / 4) + sds[i % 4];
	if (i < NP6X_XAUI_CMN)
		return 0x16a40 + 8 * (i - NP6X_XAUI_SDS);
	if (i < NP6X_XAUI_TOP)
		return i == NP6X_XAUI_CMN ? 0x16c00 : 0x16c20 + 8 * (i - NP6X_XAUI_CMN - 1);
	if (i < NP6X_XAUI_USX)
		return 0x16000 + 0x80 * ((i - NP6X_XAUI_TOP) / 3) + usx[(i - NP6X_XAUI_TOP) % 3];
	if (i < NP6X_XAUI_MAC)
		return 0x13000 + 0x80 * mac + 4 * (i - NP6X_XAUI_USX);
	if (i < NP6X_XAUI_MACS)
		return 0x13000 + 0x80 * ((i - NP6X_XAUI_MAC) / 2) + ((i - NP6X_XAUI_MAC) % 2 ? 0x58 : 0x48);
	if (i < NP6X_XAUI_MISC)
		return i == NP6X_XAUI_MACS ? 0x448 : 0x1548;
	if (i < NP6X_XAUI_XPX)
		return 0x6900 + 8 * (i - NP6X_XAUI_MISC);
	if (i < NP6X_XAUI_XGW)
		return 0x13000 + 0x80 * (2 + (i - NP6X_XAUI_XPX) / 5) + xpx[(i - NP6X_XAUI_XPX) % 5];
	return i == NP6X_XAUI_XGW ? 0x16ff0 : 0x16ff8;
}

/*
 * 10G groups of the link to an external switch (xaui_init). The lane-mode
 * word of the system controller (sysc 0x400) as the boot loader leaves it
 * on such a board has bits 26-29 set: SERDES groups 0 and 1 in mode 4
 * (USXGMII, one 10G lane each, the two lanes of the link), groups 2 and 3
 * in mode 2. What the stock firmware writes for a group in a mode above 2:
 *  - the transmit control of the four MAC ports of the group (2 + 4 * group
 *    .. 5 + 4 * group) set to NP6X_MAC_TX_XG (slot 0x40, speed 3, bits 25
 *    and 26; transmit enable not set there);
 *  - USXGMII words of the group at NP6X_USX_BASE: 1 to the first word of
 *    each of its four lane blocks (0x80 apart), the FEC word at +0x30
 *    with bits 1:0 set in mode 4;
 *  - the group word of the SERDES (0x16a50 + 0x80 * group) set to 3 and
 *    the soft reset word of the group (0x16c20 + 8 * group) set to 0xf.
 * Its indirect USXGMII register operations (NP6X_USX_CMD, NP6X_USX_DATA)
 * are played by xaui_init bit 3 (fnp6x_usx_op_at).
 */
#define NP6X_SYSC_LANE_MODE		0x400	/* in the system window (np->sys + 0x100) */
#define NP6X_SYSC_XG_BITS		GENMASK(29, 26)
#define NP6X_MAC_TX_XG			0x060c0040u
#define NP6X_XG_GROUPS			2u
#define NP6X_XG_LANES			4u
#define NP6X_XG_MAC0			2u	/* first MAC port of group 0 */
#define NP6X_USX_BASE(g)		(0x16000u + 0x200u * (g))
#define NP6X_USX_LANE(g, k)		(NP6X_USX_BASE(g) + 0x80u * (k))
#define NP6X_USX_LANE_VAL		1u
#define NP6X_USX_LANE_VAL2		0x00010001u	/* xaui_init bit 9 */
#define NP6X_USX_FEC(g)			(NP6X_USX_BASE(g) + 0x30u)
#define NP6X_USX_FEC_M4			GENMASK(1, 0)
#define NP6X_SDS_GRP(g)			(0x16a50u + 0x80u * (g))
#define NP6X_SDS_GRP_VAL		3u
#define NP6X_SDS_PSC(g)			(0x16c20u + 8u * (g))
#define NP6X_SDS_PSC_VAL		0xfu
/*
 * lane status of the 10G link (read only): port and common status of
 * USXGMII lane l (0-7, lane k of group g = 4g + k, the lane of MAC port
 * 2 + l). Locked: block lock and link, no high BER, FEC locked; the stock
 * firmware reads 0x00280000 and 0x28 on a working link.
 */
#define NP6X_USX_PORT_STS(l)		(0x16008u + 0x80u * (l))
#define NP6X_USX_COM_STS(l)		(0x16038u + 0x80u * (l))
#define NP6X_USX_STS_LINK		BIT(19)
#define NP6X_USX_STS_HI_BER		BIT(20)
#define NP6X_USX_STS_BLOCK_LOCK		BIT(21)
#define NP6X_USX_COM_FEC_LOCK		BIT(5)

static inline bool fnp6x_usx_locked(u32 port_sts, u32 com_sts)
{
	return (port_sts & (NP6X_USX_STS_BLOCK_LOCK | NP6X_USX_STS_LINK | NP6X_USX_STS_HI_BER)) ==
	       (NP6X_USX_STS_BLOCK_LOCK | NP6X_USX_STS_LINK) && (com_sts & NP6X_USX_COM_FEC_LOCK);
}

/*
 * Lock check of the 10G link (fnp6x_xlink_step), one sample per link
 * poll. CHECK: after a set-up of the lanes, locked when NP6X_XL_GOOD_N
 * samples in a row are; not locked within the window (2 s, at least
 * NP6X_XL_GOOD_N + 2 polls): a relaunch while the budget lasts, then
 * FAILED. UP: NP6X_XL_BAD_N samples in a row not locked make it DOWN.
 * DOWN and FAILED go UP after NP6X_XL_GOOD_N locked samples in a row and
 * are never relaunched by the poll: a link that locked once, or a link
 * that the relaunches did not bring up, is left alone (ethtool -r, the
 * switch driver ask for a relaunch, within the budget).
 */
enum { NP6X_XL_OFF, NP6X_XL_CHECK, NP6X_XL_UP, NP6X_XL_DOWN, NP6X_XL_FAILED };
enum { NP6X_XLA_NONE, NP6X_XLA_UP, NP6X_XLA_DOWN, NP6X_XLA_RELAUNCH, NP6X_XLA_GIVE_UP };
#define NP6X_XL_GOOD_N		5u
#define NP6X_XL_BAD_N		3u
#define NP6X_XL_CHECK_MS	2000u
#define NP6X_XL_REFILL_MS	60000u	/* relaunches allowed again this long after the last one */

struct fnp6x_xlink {
	u8 state;		/* NP6X_XL_* */
	unsigned int tries;	/* relaunches since the last open */
	u16 run;		/* samples in a row: locked (CHECK, DOWN, FAILED), not locked (UP) */
	bool pending;		/* lane set-up deferred to the open of the 10G port */
	unsigned long t0;	/* jiffies of the last set-up */
	unsigned long t_up;	/* jiffies of the last UP */
	u32 relaunches, drops, gave_up, asked, refused, manual;	/* since probe */
	u32 cycles, cycle_bad;	/* SERDES cycles since probe, those not back as before */
	u32 cycle_ms;		/* duration of the last SERDES cycle */
	u32 sts[2], com[2];	/* last lane words (two lanes) */
	u8 lane[2];		/* the lanes read */
};

/*
 * one sample: <ms> since the set-up, <poll_ms> the poll period, <budget>
 * the relaunches allowed; returns the action, the state and run updated
 * (the caller does the relaunch and bumps tries)
 */
static inline unsigned int fnp6x_xlink_step(struct fnp6x_xlink *x, bool locked, unsigned int ms,
					    unsigned int poll_ms, unsigned int budget)
{
	unsigned int win = NP6X_XL_CHECK_MS;

	if ((NP6X_XL_GOOD_N + 2) * poll_ms > win)
		win = (NP6X_XL_GOOD_N + 2) * poll_ms;
	switch (x->state) {
	case NP6X_XL_CHECK:
		if (locked) {
			if (++x->run < NP6X_XL_GOOD_N)
				return NP6X_XLA_NONE;
			x->state = NP6X_XL_UP;
			x->run = 0;
			return NP6X_XLA_UP;
		}
		x->run = 0;
		if (ms < win)
			return NP6X_XLA_NONE;
		if (x->tries < budget)
			return NP6X_XLA_RELAUNCH;
		x->state = NP6X_XL_FAILED;
		return NP6X_XLA_GIVE_UP;
	case NP6X_XL_UP:
		if (locked) {
			x->run = 0;
			return NP6X_XLA_NONE;
		}
		if (++x->run < NP6X_XL_BAD_N)
			return NP6X_XLA_NONE;
		x->state = NP6X_XL_DOWN;
		x->run = 0;
		return NP6X_XLA_DOWN;
	case NP6X_XL_DOWN:
	case NP6X_XL_FAILED:
		if (!locked) {
			x->run = 0;
			return NP6X_XLA_NONE;
		}
		if (++x->run < NP6X_XL_GOOD_N)
			return NP6X_XLA_NONE;
		x->state = NP6X_XL_UP;
		x->run = 0;
		return NP6X_XLA_UP;
	default:
		return NP6X_XLA_NONE;
	}
}

/* SERDES words told before and after a cycle: cmn_ctrl, cmn_sts, clk_en, eth_sts and pwr_sts of the four lanes */
struct fnp6x_sds_snap {
	u32 cmn, sts, clk, eth[4], pwr[4];
};

/*
 * after a SERDES cycle: the signal and power status of every lane back as
 * before it (bits 2:0 of eth_sts, bit 0 of pwr_sts), and the common
 * block up (cmn_ctrl bits 1:0, cmn_sts bits 1:0); <lanes>: the lanes
 * found off (bit = lane), 0 when all are back
 */
static inline unsigned int fnp6x_sds_back(const struct fnp6x_sds_snap *a,
					  const struct fnp6x_sds_snap *b)
{
	unsigned int ln, off = 0;

	for (ln = 0; ln < 4; ln++)
		if ((b->eth[ln] & 7) != (a->eth[ln] & 7) || (b->pwr[ln] & 1) != (a->pwr[ln] & 1))
			off |= 1u << ln;
	if ((b->cmn & 3) != 3 || (b->sts & 3) != 3)
		off |= 1u << 4;
	return off;
}
/* xaui_init bits */
#define NP6X_XAUI_INIT_MAC		BIT(0)	/* MAC transmit control and the uplink interface */
#define NP6X_XAUI_INIT_USX		BIT(1)	/* lane words, group word, soft reset */
#define NP6X_XAUI_INIT_FEC		BIT(2)	/* FEC word */
#define NP6X_XAUI_INIT_IND		BIT(3)	/* indirect USXGMII register operations */
#define NP6X_XAUI_INIT_CMD_GO		BIT(4)	/* their command word: bit 31 set, bit 30 = op */
#define NP6X_XAUI_INIT_CMD_64		BIT(5)	/* their command word: one 64-bit store */
#define NP6X_XAUI_INIT_XPX		BIT(6)	/* MAC words of xaui_macs: rx_ctrl, tx_ctrl, rx_max_len */
#define NP6X_XAUI_INIT_PDQ		BIT(7)	/* que_ctrl of xaui_macs */
#define NP6X_XAUI_INIT_PDQ_RMW		BIT(8)	/* bctrl and bctrlx of xaui_macs, bits 11:0 = 0x100 */
#define NP6X_XAUI_INIT_LANE2		BIT(9)	/* lane words NP6X_USX_LANE_VAL2 instead of 1 */
#define NP6X_XAUI_INIT_RXTAG		BIT(10)	/* rx_tag of xaui_macs, bits 0x40024000 cleared */
#define NP6X_XAUI_INIT_TRUNK		BIT(11)	/* physical trunk prefill 0x6900-0x69f8 */
#define NP6X_XAUI_INIT_TRUNK0		BIT(12)	/* physical trunk 0 = MAC ports 2 and 6 (ctrl word 0) */
#define NP6X_XAUI_INIT_RXTAG_ST		BIT(13)	/* rx_tag of xaui_macs = NP6X_XPX_RXTAG_ST */
#define NP6X_XAUI_INIT_PRT2LNK		BIT(14)	/* trunk 0 in the stock order: otrunk_prt2lnk, rx_tag, mask, ctrl */
#define NP6X_XAUI_INIT_LIF_TRUNK	BIT(15)	/* output of the LIF of a 10G port: port sw_mac (the trunk) */
#define NP6X_XAUI_INIT_CRC		BIT(16)	/* 0x1548 = NP6X_XG_CRC_ST after stage D */
#define NP6X_XAUI_INIT_OPEN_RX		BIT(17)	/* open of a 10G port: receive control only */
#define NP6X_XAUI_INIT_ALL		GENMASK(17, 0)

/*
 * MAC words the stock firmware writes on its MAC ports 0-17 at probe
 * (xaui_init bits 6-8 and 10), on the MAC ports of xaui_macs only (within
 * the 10G groups, ports 2-9), offsets from the MAC block of the port
 * (mac0 + mac_step * port). Its queue set-up: rx_tag (0x58) with bits
 * 0x40024000 cleared, que_ctrl (0x38) 0x2b292723, bits 11:0 of bctrl
 * (0x20) and bctrlx (0x28) = 0x100, the other bits as found; written here
 * first, before any receive control of ours and before the groups (a
 * que_ctrl written with traffic on froze the SoC). Then its MAC set-up:
 * receive control (bits 0x78fffff0 kept, 3 set), transmit control (bits
 * 30:24 kept, the rest 0x0038d840; the 10G value of bit 0 is written
 * after it), receive frame lengths 0x28000040. Each written word read
 * back and told; a read back other than the value is counted, not an
 * error.
 */
#define NP6X_XPX_RX_KEEP		0x78fffff0u
#define NP6X_XPX_RX_SET			0x3u
#define NP6X_XPX_TX_KEEP		0x7f000000u
#define NP6X_XPX_TX_SET			0x0038d840u
#define NP6X_XPX_RXLEN			0x28000040u
#define NP6X_XPX_BCTRL			0x20u
#define NP6X_XPX_BCTRLX			0x28u
#define NP6X_XPX_BCTRL_MASK		0xfffu
#define NP6X_XPX_BCTRL_VAL		0x100u
#define NP6X_XPX_QUE_CTRL		0x38u
#define NP6X_XPX_QUE_CTRL_VAL		0x2b292723u
#define NP6X_XPX_RXTAG			0x58u
#define NP6X_XPX_RXTAG_CLR		0x40024000u
/* rx_tag of the stock firmware on the MAC ports of the link (buffer limits) */
#define NP6X_XPX_RXTAG_ST		0x40090000u
/*
 * port tag (bits 11:0) of rx_tag on the MAC ports of the link (xaui_init
 * bits 13 and 14, parameter xaui_tag): the LIF their frames are delivered
 * to. A tag of 0 delivers them to LIF 0, the port LIF of the boot loader,
 * not to the uplink interface; default: the tag of MAC port 2, the port
 * of the uplink interface ((2 + 1) << 4, fnp6x_rx_tag()).
 */
#define NP6X_XAUI_TAG_DEF		0x030u

/* the port tags admitted on the MAC ports of the link: 0 or the default */
static inline int fnp6x_xaui_tag_ok(u32 tag)
{
	return tag == 0 || tag == NP6X_XAUI_TAG_DEF;
}
#define NP6X_XAUI_MACS_DEF		0x44u	/* MAC ports 2 and 6 */
#define NP6X_XG_MAC_MASK		0x3fcu	/* MAC ports of the 10G groups (2-9) */
#define NP6X_XPX_OFF(port, r)		(0x13000u + 0x80u * (port) + (r))

static inline u32 fnp6x_xpx_rx(u32 old)
{
	return (old & NP6X_XPX_RX_KEEP) | NP6X_XPX_RX_SET;
}

static inline u32 fnp6x_xpx_tx(u32 old)
{
	return (old & NP6X_XPX_TX_KEEP) | NP6X_XPX_TX_SET;
}

static inline u32 fnp6x_xpx_bctrl(u32 old)
{
	return (old & ~NP6X_XPX_BCTRL_MASK) | NP6X_XPX_BCTRL_VAL;
}

static inline u32 fnp6x_xpx_rxtag(u32 old)
{
	return old & ~NP6X_XPX_RXTAG_CLR;
}

/*
 * physical trunk prefill of the stock firmware (xaui_init bit 11), the
 * last act of its hardware init: the 16 ptr2lnk mask words 0x6900 + 8 * i
 * to 0xc0007000 and the 16 ctrl words 0x6980 + 8 * i to 0
 */
#define NP6X_TRUNK_MASK0		0x6900u
#define NP6X_TRUNK_CTRL0		0x6980u
#define NP6X_TRUNK_N			16
#define NP6X_TRUNK_MASK_VAL		0xc0007000u
/*
 * ctrl word 0 of the stock firmware once its trunk is up (xaui_init
 * bit 12, after the prefill): enabled (bit 31), two links (bits 11:8),
 * base 0, the links of entries 0 and 1 of otrunk_prt2lnk (MAC ports 2
 * and 6 there; that table written by bit 14 only)
 */
#define NP6X_TRUNK_CTRL0_VAL		0x80000200u
#define NP6X_TRUNK_CTRL0_EN		BIT(31)
#define NP6X_TRUNK_CTRL0_NUM		0x00000200u	/* first write of bit 14: two links, base 0 */
#define NP6X_TRUNK0_MACS		0x44u		/* MAC ports of trunk 0: 2 and 6 */

/*
 * otrunk_prt2lnk (xaui_init bit 14): the links of the physical trunks, 64
 * entries of 128 bits, command word at the base (index, bit 30 write, bit
 * 31 busy), data words at +8, +0x10, +0x18, +0x20. An entry the stock
 * firmware writes holds a MAC port in bits 4:0 and bit 5 set (word 0), the
 * other words 0; trunk 0 = entries 0 and 1 (MAC ports 2 and 6, in
 * ascending order), read back as written.
 */
#define NP6X_PRT2LNK			0x6680u
#define NP6X_PRT2LNK_N			64u
#define NP6X_PRT2LNK_VLD		BIT(5)
#define NP6X_PRT2LNK_PORT		GENMASK(4, 0)

static inline u32 fnp6x_prt2lnk_ent(unsigned int port)
{
	return NP6X_PRT2LNK_VLD | (port & NP6X_PRT2LNK_PORT);
}

/*
 * Guard of otrunk_prt2lnk, that table only: <rd> (a board with sw_mac)
 * admits the read command of an entry below NP6X_PRT2LNK_N; <wr> (while
 * bit 14 of xaui_init runs) also its write command, word 0 an entry of
 * fnp6x_prt2lnk_ent, the three other data words 0.
 */
static inline int fnp6x_prt2lnk_wr_allowed(u32 off, u32 val, int rd, int wr)
{
	if (off == NP6X_PRT2LNK)
		return ((rd || wr) && val < NP6X_PRT2LNK_N) ||
		       (wr && (val & NP6X_TBL_CMD_WRITE) &&
			(val & ~NP6X_TBL_CMD_WRITE) < NP6X_PRT2LNK_N);
	if (!wr)
		return 0;
	if (off == NP6X_PRT2LNK + 8)
		return (val & ~NP6X_PRT2LNK_PORT) == NP6X_PRT2LNK_VLD;
	return (off == NP6X_PRT2LNK + 0x10 || off == NP6X_PRT2LNK + 0x18 ||
		off == NP6X_PRT2LNK + 0x20) && !val;
}

/*
 * 0x1548 (xaui_init bit 16): stage D leaves all its bits set; the stock
 * firmware of the board with sw_mac sets bits 10 and 14 only (its two MAC
 * ports on a lane of their own, dmz and mgmt), after its trunk and LIFs.
 */
#define NP6X_XG_CRC			0x1548u
#define NP6X_XG_CRC_ST			0x4400u

static inline int fnp6x_trunk_fill_val(u32 off, u32 *val)
{
	if (off & 7 || off < NP6X_TRUNK_MASK0 || off >= NP6X_TRUNK_CTRL0 + 8 * NP6X_TRUNK_N)
		return 0;
	*val = off < NP6X_TRUNK_CTRL0 ? NP6X_TRUNK_MASK_VAL : 0;
	return 1;
}

/*
 * Indirect USXGMII registers of a group, as the stock firmware plays them
 * for a group in a mode above 2: data word at +0x68 first, then the
 * command word at +0x60 (register number in bits 15:0), then a wait for
 * bit 31 of the command word to read clear; for an even op the data word
 * is read back and compared, (read & 0xffff) == data, a mismatch only told.
 * Per group: op 1 register 2 data 0 (no read back), the four lane words,
 * op 0 registers 0, 1, 2 data 0, then op 0 registers 0x10-0x17 with the
 * values of fnp6x_usx_op_at.
 * The command word itself, chosen by xaui_init (one format per load):
 *  - neither bit 4 nor bit 5: the 32-bit word is the register number;
 *  - bit 4: the register number with bit 31 set and bit 30 = op;
 *  - bit 5: one 64-bit store, low word the register number, high word
 *    0xff80 (op 0) or 0xffc0 (op 1).
 */
#define NP6X_USX_CMD(g)			(NP6X_USX_BASE(g) + 0x60u)
#define NP6X_USX_CMD_HI(g)		(NP6X_USX_BASE(g) + 0x64u)
#define NP6X_USX_DATA(g)		(NP6X_USX_BASE(g) + 0x68u)
#define NP6X_USX_CMD_BUSY		BIT(31)
#define NP6X_USX_CMD_OP1		BIT(30)
#define NP6X_USX_POLLS			10000u	/* x 10 us: 100 ms per operation */
#define NP6X_USX_PRE			1u	/* operations before the lane words */
#define NP6X_USX_OPS			12u	/* operations per group */

enum { NP6X_USX_FMT_REG, NP6X_USX_FMT_GO, NP6X_USX_FMT_64, NP6X_USX_FMT_BAD };

struct fnp6x_usx_op {
	u8 op;
	u8 reg;
	u16 data;
};

/* operation <i> of a group (0 .. NP6X_USX_OPS - 1), in the stock order */
static inline struct fnp6x_usx_op fnp6x_usx_op_at(unsigned int i)
{
	static const struct fnp6x_usx_op ops[NP6X_USX_OPS] = {
		{ 1, 0x02, 0 },
		{ 0, 0x00, 0 }, { 0, 0x01, 0 }, { 0, 0x02, 0 },
		{ 0, 0x10, 0x68c1 }, { 0, 0x11, 0x0021 }, { 0, 0x12, 0xc4f0 }, { 0, 0x13, 0x00e6 },
		{ 0, 0x14, 0x65c5 }, { 0, 0x15, 0x009b }, { 0, 0x16, 0x79a2 }, { 0, 0x17, 0x003d },
	};

	return ops[i < NP6X_USX_OPS ? i : 0];
}

/* format of the command word from xaui_init (bits 4, 5) */
static inline unsigned int fnp6x_usx_fmt(unsigned int xi)
{
	switch (xi & (NP6X_XAUI_INIT_CMD_GO | NP6X_XAUI_INIT_CMD_64)) {
	case 0:
		return NP6X_USX_FMT_REG;
	case NP6X_XAUI_INIT_CMD_GO:
		return NP6X_USX_FMT_GO;
	case NP6X_XAUI_INIT_CMD_64:
		return NP6X_USX_FMT_64;
	default:
		return NP6X_USX_FMT_BAD;
	}
}

/* the 32-bit command word (low word of the 64-bit store) */
static inline u32 fnp6x_usx_cmd(unsigned int fmt, unsigned int op, unsigned int reg)
{
	u32 cmd = reg & 0xffff;

	if (fmt == NP6X_USX_FMT_GO)
		cmd |= NP6X_USX_CMD_BUSY | ((op & 1) ? NP6X_USX_CMD_OP1 : 0);
	return cmd;
}

/* high word of the 64-bit store */
static inline u32 fnp6x_usx_cmd_hi(unsigned int op)
{
	return 0xff80u | ((op & 1) ? 0x40u : 0);
}

/* read back of the data word after an even op */
static inline bool fnp6x_usx_rb_ok(u32 rb, u32 data)
{
	return (rb & 0xffff) == data;
}

/* the indirect words xaui_init may write: data, command (any format), high word */
static inline int fnp6x_usx_ind_allowed(unsigned int g, u32 off, u32 val)
{
	unsigned int i, f;

	for (i = 0; i < NP6X_USX_OPS; i++) {
		struct fnp6x_usx_op o = fnp6x_usx_op_at(i);

		if (off == NP6X_USX_DATA(g) && val == o.data)
			return 1;
		for (f = NP6X_USX_FMT_REG; f < NP6X_USX_FMT_BAD; f++)
			if (off == NP6X_USX_CMD(g) && val == fnp6x_usx_cmd(f, o.op, o.reg))
				return 1;
		if (off == NP6X_USX_CMD_HI(g) && val == fnp6x_usx_cmd_hi(o.op))
			return 1;
	}
	return 0;
}

/* MAC port <port> in one of the 10G groups */
static inline bool fnp6x_xg_mac(unsigned int port)
{
	return port >= NP6X_XG_MAC0 && port < NP6X_XG_MAC0 + NP6X_XG_GROUPS * NP6X_XG_LANES;
}

/*
 * Words of a 10G port written at open (fnp6x_mac_setup_locked): all four
 * (receive control, transmit control, rx_tag, receive frame lengths), or,
 * with xaui_init bit 17 on a board with sw_mac, the receive control only:
 * the others stay as xaui_init left them, as the stock firmware's open
 * does (its receive enable writes the receive control alone).
 */
#define NP6X_OPEN_RX			BIT(0)
#define NP6X_OPEN_TX			BIT(1)
#define NP6X_OPEN_TAG			BIT(2)
#define NP6X_OPEN_RXLEN			BIT(3)
#define NP6X_OPEN_ALL			GENMASK(3, 0)

static inline unsigned int fnp6x_open_words(int sw_mac, unsigned int xi, unsigned int port)
{
	return sw_mac && (xi & NP6X_XAUI_INIT_OPEN_RX) && fnp6x_xg_mac(port) ? NP6X_OPEN_RX :
									      NP6X_OPEN_ALL;
}

/*
 * Output port of the LIF of a port (sublink of otrunk_portcfg): its MAC
 * port, or, with xaui_init bit 15, for a port on the 10G link (<xport>) of
 * a board with sw_mac, the port sw_mac: the physical trunk of the link, as
 * the stock firmware sets the LIFs of the switch ports.
 */
static inline unsigned int fnp6x_lif_out_port(unsigned int sw_mac, unsigned int xi, int xport,
					      unsigned int port)
{
	return sw_mac && xport && (xi & NP6X_XAUI_INIT_LIF_TRUNK) ? sw_mac : port;
}

/*
 * Words read before and after the open of a 10G port (debugfs "xaui"):
 * receive control, transmit control, receive frame lengths, rx_tag and
 * qctlx of MAC ports 2 and 6, then 0x1548, trunk mask 0 and ctrl 0; then
 * three table words (fnp6x_xopen_snap): otrunk_prt2lnk entries 0 and 1
 * (word 0) and word 1 of the output entry of the LIF.
 */
#define NP6X_XOPEN_REGS			13
#define NP6X_XOPEN_N			(NP6X_XOPEN_REGS + 3)

static inline u32 fnp6x_xopen_off(unsigned int i)
{
	static const u8 r[] = { 0x40, 0x48, 0x50, 0x58, 0x60 };

	if (i < 10)
		return NP6X_XPX_OFF(i < 5 ? 2 : 6, r[i % 5]);
	return i == 10 ? NP6X_XG_CRC : i == 11 ? NP6X_TRUNK_MASK0 : NP6X_TRUNK_CTRL0;
}

/* FEC word of a group in mode 4: bits 1:0 set, the others as found */
static inline u32 fnp6x_usx_fec(u32 old)
{
	return old | NP6X_USX_FEC_M4;
}

/* the guard of xaui_init, open while it runs: its words and values only */
static inline int fnp6x_xaui_wr_allowed(u32 off, u32 val, u32 old, int open)
{
	unsigned int g, k;
	u32 w;

	if (!open)
		return 0;
	for (g = 0; g < NP6X_XG_GROUPS; g++) {
		for (k = 0; k < NP6X_XG_LANES; k++)
			if (off == NP6X_USX_LANE(g, k))
				return val == NP6X_USX_LANE_VAL || val == NP6X_USX_LANE_VAL2;
		if (off == NP6X_USX_FEC(g))
			return val == fnp6x_usx_fec(old);
		if (off == NP6X_SDS_GRP(g))
			return val == NP6X_SDS_GRP_VAL;
		if (off == NP6X_SDS_PSC(g))
			return val == NP6X_SDS_PSC_VAL;
		if (off == NP6X_USX_CMD(g) || off == NP6X_USX_CMD_HI(g) || off == NP6X_USX_DATA(g))
			return fnp6x_usx_ind_allowed(g, off, val);
	}
	if (off == NP6X_TRUNK_CTRL0 && (val == NP6X_TRUNK_CTRL0_VAL || val == NP6X_TRUNK_CTRL0_NUM))
		return 1;
	if (fnp6x_trunk_fill_val(off, &w))
		return val == w;
	if (off == NP6X_XG_CRC)
		return val == NP6X_XG_CRC_ST;
	/* the MAC words of bits 6-8, 10, 13 and 14, MAC ports of the 10G groups only */
	for (k = NP6X_XG_MAC0; fnp6x_xg_mac(k); k++) {
		if (off == NP6X_XPX_OFF(k, NP6X_MAC_RX_CTRL))
			return val == fnp6x_xpx_rx(old);
		if (off == NP6X_XPX_OFF(k, NP6X_MAC_TX_CTRL))
			return val == fnp6x_xpx_tx(old);
		if (off == NP6X_XPX_OFF(k, NP6X_MAC_RX_MAX_LEN))
			return val == NP6X_XPX_RXLEN;
		if (off == NP6X_XPX_OFF(k, NP6X_XPX_QUE_CTRL))
			return val == NP6X_XPX_QUE_CTRL_VAL;
		if (off == NP6X_XPX_OFF(k, NP6X_XPX_BCTRL) || off == NP6X_XPX_OFF(k, NP6X_XPX_BCTRLX))
			return val == fnp6x_xpx_bctrl(old);
		if (off == NP6X_XPX_OFF(k, NP6X_XPX_RXTAG))
			return val == fnp6x_xpx_rxtag(old) ||
			       ((fnp6x_xaui_tag_ok(val & NP6X_MAC_RX_PORT_TAG)) &&
				((val & ~NP6X_MAC_RX_PORT_TAG) == NP6X_XPX_RXTAG_ST ||
				 (val & ~NP6X_MAC_RX_PORT_TAG) == (old & ~NP6X_MAC_RX_PORT_TAG)));
	}
	return 0;
}

/*
 * PMA of the SERDES (serdes_full): written by direct CPU
 * stores, outside the NP window and never through the p2a bridge, at
 * NP6X_PMA_PHYS (common block 0xfc100000, lanes 0xfc110000 + 0x800 * lane,
 * Ethernet lane control 0xfc130000). The boot loader writes it at every
 * boot, from its board set-up, before
 * the SERDES is powered: the common block, then the lane set-up of
 * lanes 0 and 2 (mode 0 and 1: lane mask 5, SGMII byte 4).
 * Values for its environment knobs unset (setref156, skiprxterm, set152,
 * set184: none in the SPI flash environment) and its debug word at 0.
 * Every value is 16 bits wide.
 */
#define NP6X_PMA_PHYS			0xfc100000
#define NP6X_PMA_SIZE			0x3d000
#define NP6X_PMA_LANE(ln, reg)		(0xfc110000 + 0x800 * (ln) + 4 * (reg))
#define NP6X_PMA_CAL_STS(ln)		(0xfc13c020 + 0x400 * (ln))	/* read only */
#define NP6X_PMA_CAL_K			0x04410d9aull	/* boot loader calibration constant */
#define NP6X_PMA_LANE_A			0	/* lane mode 0 (boot loader) */
#define NP6X_PMA_LANE_B			2	/* lane mode 1: SGMII, the wan */

struct fnp6x_pma_wr {
	u32 addr;		/* physical */
	u16 val;
};

/* common PMA block, in the boot loader's order (setref156 != 1) */
static const struct fnp6x_pma_wr fnp6x_pma_cmn[] = {
	{ 0xfc130038, 0x0000 },
	{ 0xfc13003c, 0x000f },		/* ~(0x04 >> 4) & 0xf */
	{ 0xfc13c000, 0x8010 },		/* skiprxterm unset */
	{ 0xfc13c400, 0x8010 },
	{ 0xfc13c800, 0x8010 },
	{ 0xfc13cc00, 0x8010 },
	{ 0xfc100260, 0x2101 },		/* set152 unset, 0x2100 | 1 */
	{ 0xfc1002e0, 0x2201 },		/* set184 unset, 0x2200 | 1 */
	{ 0xfc10010c, 0x0032 },
	{ 0xfc100138, 0x1011 },
	{ 0xfc10030c, 0x0032 },
	{ 0xfc100338, 0x1011 },
	{ 0xfc100334, 0x012f },
	{ 0xfc100320, 0x013f },
	{ 0xfc100128, 0x046e },
	{ 0xfc100328, 0x046e },
};

/*
 * Lane set-up of the boot loader (lane mode bit 1 clear,
 * third argument 1), in its order: register index and value; register
 * 0x3c differs between mode 0 (0x8046) and mode 1 (0x8052), 0xffff marks
 * it. Then the two calibration registers 0x37 and 0x38 (fnp6x_pma_cal).
 */
#define NP6X_PMA_REG_MODE		0x3c
#define NP6X_PMA_MODE0_3C		0x8046
#define NP6X_PMA_MODE1_3C		0x8052
#define NP6X_PMA_REG_CAL0		0x37
#define NP6X_PMA_REG_CAL1		0x38

static const struct { u16 reg, val; } fnp6x_pma_lane[] = {
	{ 0x021, 0x000f }, { 0x01e, 0x0101 }, { 0x01f, 0x0101 }, { 0x020, 0x001b },
	{ 0x022, 0x0009 }, { 0x023, 0x2400 }, { 0x002, 0xf253 }, { 0x000, 0xff00 },
	{ 0x001, 0x0000 }, { 0x003, 0x0000 }, { 0x004, 0x001b }, { 0x013, 0x0e06 },
	{ 0x017, 0x0ffe }, { 0x018, 0x0002 },
	{ 0x024, 0x066b }, { 0x025, 0x6b6b },
	{ 0x03c, 0xffff },					/* mode word, see above */
	{ 0x043, 0x0782 }, { 0x04b, 0x5000 }, { 0x04e, 0x0000 }, { 0x04f, 0x2490 },
	{ 0x046, 0x8600 }, { 0x05d, 0x0000 }, { 0x068, 0x0000 }, { 0x0ae, 0x000f },
	{ 0x0b4, 0x0a0a }, { 0x0bb, 0x0100 }, { 0x0bc, 0x0100 },
	{ 0x0bd, 0x5000 }, { 0x0c4, 0x5003 }, { 0x0cc, 0x5003 }, { 0x0fb, 0x2008 },
	{ 0x12b, 0x4410 },
};

/* value of lane set-up step <i> for lane mode <mode> (0 or 1) */
static inline u16 fnp6x_pma_lane_val(unsigned int i, unsigned int mode)
{
	if (fnp6x_pma_lane[i].reg == NP6X_PMA_REG_MODE)
		return mode ? NP6X_PMA_MODE1_3C : NP6X_PMA_MODE0_3C;
	return fnp6x_pma_lane[i].val;
}

/*
 * Calibration words of a lane, as the boot loader (called with table index
 * 1 and shift 2): from bits 13:8 of the lane calibration status (read only)
 * to the values of lane registers 0x37 (<cal0>) and 0x38 (<cal1>). Same
 * integer arithmetic as the boot loader (64-bit, then 32-bit steps).
 */
static inline void fnp6x_pma_cal(u32 sts, u32 *cal0, u32 *cal1)
{
	u64 x5 = (sts >> 8) & 0x3f, x4 = x5, x6;
	u32 w2, w3, w7;

	w7 = x4 > 9 ? (u32)((x4 - 9) / 3) * 6 : 0;
	x6 = (x4 * NP6X_PMA_CAL_K + 500000000ull) / 1000000000ull;
	w2 = ((u32)(6 * x6) + 7) >> 3;
	x4 -= w2;
	w3 = (((u32)x5 - (u32)x6) * 6 + 7) >> 3;
	x4 -= w3;
	w3 = ((u32)(x4 & 1) - (u32)x4) + ((u32)-4 - (w2 << 1)) + w7;
	*cal0 = (w3 & 0xff) | 0x8080;
	*cal1 = ((w2 & 0x3f) << 9) | 0x8080 | (u32)(x4 & 0xff);
}

/* lane mode (0 or 1) of a PMA lane set up by the boot loader, -1 for another lane */
static inline int fnp6x_pma_lane_mode(unsigned int ln)
{
	return ln == NP6X_PMA_LANE_A ? 0 : ln == NP6X_PMA_LANE_B ? 1 : -1;
}

/*
 * Guard of the PMA writes: the closed list above, at its values; the two
 * calibration registers of lanes 0 and 2 with any value of the calibration
 * format (16 bits, bits 15 and 7 set). Nothing else.
 */
static inline int fnp6x_pma_wr_allowed(u32 addr, u32 val)
{
	unsigned int i, ln;

	if (val > 0xffff)
		return 0;
	for (i = 0; i < sizeof(fnp6x_pma_cmn) / sizeof(fnp6x_pma_cmn[0]); i++)
		if (addr == fnp6x_pma_cmn[i].addr)
			return val == fnp6x_pma_cmn[i].val;
	for (ln = 0; ln < 4; ln++) {
		int mode = fnp6x_pma_lane_mode(ln);

		if (mode < 0)
			continue;
		for (i = 0; i < sizeof(fnp6x_pma_lane) / sizeof(fnp6x_pma_lane[0]); i++)
			if (addr == NP6X_PMA_LANE(ln, fnp6x_pma_lane[i].reg))
				return val == fnp6x_pma_lane_val(i, mode);
		if (addr == NP6X_PMA_LANE(ln, NP6X_PMA_REG_CAL0) ||
		    addr == NP6X_PMA_LANE(ln, NP6X_PMA_REG_CAL1))
			return (val & 0x8080) == 0x8080;
	}
	return 0;
}

/*
 * Stages of serdes_full (then the test run: the boot
 * loader writes the PMA at every boot from its board set-up, so mode 2 leaves it
 * as found): stage C = PMA (written in mode 1, only read and compared in
 * mode 2), stage A = pwr_sts wait, stage B = rstln1..3. 0: short sequence;
 * any other value is refused at probe (returns 0 stages and -1 below).
 */
#define NP6X_SF_PMA_WRITE		(1u << 0)	/* stage C written */
#define NP6X_SF_PMA_READ		(1u << 1)	/* stage C read, differences counted */
#define NP6X_SF_PWR_WAIT		(1u << 2)	/* stage A */
#define NP6X_SF_RSTLN			(1u << 3)	/* stage B */
#define NP6X_SF_MAX			2

static inline unsigned int fnp6x_serdes_full_stages(unsigned int mode)
{
	switch (mode) {
	case 1:
		return NP6X_SF_PMA_WRITE | NP6X_SF_PWR_WAIT | NP6X_SF_RSTLN;
	case 2:
		return NP6X_SF_PMA_READ | NP6X_SF_PWR_WAIT | NP6X_SF_RSTLN;
	default:
		return 0;
	}
}

/*
 * Order of the SERDES bring-up (fnp6x_serdes_setup). 0: the boot loader's
 * (cmn_ctrl 0 -> 1 -> 3, power request of the four lanes, then clk_en).
 * CLK: clk_en opened before cmn_ctrl bit 1, the common block leaving its
 * reset with the clocks running, as the stock firmware does; the order of
 * a board with sw_mac, whose waits in a SERDES cycle are bounded to
 * NP6X_SDS_WAIT_US each.
 */
#define NP6X_SDS_ORD_CLK		BIT(1)
#define NP6X_SDS_WAIT_US		1000000

/* PMA word read in mode 2: differs from the value of the list (16 bits) */
static inline int fnp6x_pma_differs(u32 now, u32 val)
{
	return (now & 0xffff) != (val & 0xffff);
}

/* PMA reads: the mapped block, aligned */
static inline int fnp6x_pma_rd_allowed(u32 addr)
{
	return !(addr & 3) && addr >= NP6X_PMA_PHYS && addr < NP6X_PMA_PHYS + NP6X_PMA_SIZE;
}

/* LIF 0 points at the wan MAC port (as the boot loader leaves it under [R]) */
static inline int fnp6x_lif0_is_wan(u32 w1, unsigned int wan_port)
{
	return FIELD_GET(NP6X_LIF_CFG_PORT, w1) == (wan_port << 2 | 1);
}

/*
 * Stage D of the boot loader's network set-up (tbl_init
 * (2)): right after rstln0..3
 * and before its host queues; run only on its TFTP path, so a boot from the
 * eMMC leaves these tables with whatever the SRAM holds (
 * lif_cfg[0] dbb55eaa 019fab45). Its table helper writes two
 * data words at +8 and +0x10, zero at +0x18, then the command (index |
 * BIT(30)), polls bit 31, reads the entry back (index alone) and compares
 * the two words. The steps below are its calls in order: <count> entries
 * from <first>, each written with <w0>, <w1> (the stack buffer the loader
 * passes; only its two first words reach the helper). The last table step
 * only reads (index command, two words), then the mask
 * word 0x1548 is written. Values: D. Names: the
 * driver's for the tables of fnp6x_layout_fsoc4, then the RE's.
 */
#define NP6X_TBLD_RD			BIT(0)	/* step reads only */

struct fnp6x_tbld_step {
	u32 tbl;
	u16 first, count;
	u32 w0, w1;
	u32 flags;
	const char *name;
};

static const struct fnp6x_tbld_step fnp6x_tbld[] = {
	{ 0x01000, 0, 0x180, 0x00000000, 0x00000000, 0, "itp 0x1000" },
	{ 0x01200, 0, 0x060, 0x0000007f, 0x00000000, 0, "itp 0x1200" },
	{ 0x0e080, 0, 0x600, 0x00000000, 0x00000000, 0, "tce 0xe080" },
	{ 0x0e280, 0, 0x180, 0x000001ff, 0x00000000, 0, "tce 0xe280" },
	{ 0x07180, 0, 0x100, 0xc0000000, 0x00000000, 0, "ihp 0x7180" },
	{ 0x14180, 0, 0x100, 0x40000000, 0x00000000, 0, "htx 0x14180" },
	{ 0x04080, 0, 0x001, 0x00000000, 0x00010000, 0, "iswa spvact" },
	{ 0x04000, 0, 0x001, 0x00100000, 0x00040080, 0, "port_action (iswa srctgtact)" },
	{ 0x04080, 0, 0x600, 0x00000000, 0x00000000, 0, "iswa spvact" },
	{ 0x04280, 0, 0x180, 0x000001ff, 0x00000000, 0, "iswa 0x4280" },
	{ 0x05200, 0, 0x180, 0x00000000, 0x00000000, 0, "iswp 0x5200" },
	{ 0x05400, 0, 0x060, 0x0000007f, 0x00000000, 0, "iswp 0x5400" },
	{ 0x06600, 0, 0x001, 0x00000000, 0x00000000, 0, "port_trunk (otrunk prt2tr)" },
	{ 0x06600, 1, 0x001, 0x00000001, 0x00000000, 0, "port_trunk (otrunk prt2tr)" },
	{ 0x06480, 0, 0x002, 0x00000000, 0x7fc00000, 0, "trunk_cfg (otrunk trunkcfg)" },
	{ 0x06500, 0, 0x001, 0x00000000, 0x00010000, 0, "lif_cfg (otrunk portcfg)" },
	{ 0x06500, 1, 0x001, 0x00000000, 0x00800000, 0, "lif_cfg (otrunk portcfg)" },
	{ 0x01480, 0, 0x001, 0x00000000, 0x00000000, 0, "egr_tag (etp tag_ctrl)" },
	{ 0x0e700, 0, 0x240, 0, 0, NP6X_TBLD_RD, "tce 0xe700" },
};

/* one entry of a step: the two words read back must be the two written */
static inline int fnp6x_tbld_rb_ok(const struct fnp6x_tbld_step *s, const u32 *r)
{
	return r[0] == s->w0 && r[1] == s->w1;
}

/* every table base of fnp6x_tbld is a multiple of 0x80: +0 is the command */
static inline int fnp6x_tbld_is_cmd(u32 off)
{
	return !(off & 0x18);
}

/* tbl_init: the mask word, written last */
#define NP6X_TBLD_MASK			0x1548
#define NP6X_TBLD_MASK_VAL		0xffffffff

/*
 * Guard of stage D, open only while tbl_init runs (<tbld_ok> of
 * fnp6x_wr_allowed): the mask word with its one value; for each table of
 * fnp6x_tbld, the command word (+0) with an index below the end of its
 * steps (first + count), bit 30 (write) on a written table only, bit 31
 * and the bits above the index at zero; the three data words (+8, +0x10,
 * +0x18) of a written table, any value.
 */
static inline int fnp6x_tbld_wr_allowed(u32 off, u32 val)
{
	unsigned int i, end = 0;
	int hit = 0, wr = 0;

	if (off == NP6X_TBLD_MASK)
		return val == NP6X_TBLD_MASK_VAL;
	for (i = 0; i < sizeof(fnp6x_tbld) / sizeof(fnp6x_tbld[0]); i++) {
		const struct fnp6x_tbld_step *s = &fnp6x_tbld[i];

		if (off < s->tbl || off > s->tbl + 0x18 || (off - s->tbl) & 7)
			continue;
		hit = 1;
		if (!(s->flags & NP6X_TBLD_RD))
			wr = 1;
		if (s->first + s->count > end)
			end = s->first + s->count;
	}
	if (!hit)
		return 0;
	if (!fnp6x_tbld_is_cmd(off))
		return wr;
	return (wr ? val & ~NP6X_TBL_CMD_WRITE : val) < end;
}

/* one register access of a table entry (fnp6x_tbld_ops) */
#define NP6X_TBLD_OP_WR			0	/* data write */
#define NP6X_TBLD_OP_CMD		1	/* command write, then wait on bit 31 */
#define NP6X_TBLD_OP_RD			2	/* read of a data word */
#define NP6X_TBLD_OPS_MAX		12
#define NP6X_TBLD_RDS_MAX		6

struct fnp6x_tbld_op {
	u32 off, val;
	unsigned int kind;
};

static inline unsigned int fnp6x_tbld_op_add(struct fnp6x_tbld_op *op, unsigned int n,
					     unsigned int kind, u32 off, u32 val)
{
	op[n].kind = kind;
	op[n].off = off;
	op[n].val = val;
	return n + 1;
}

/*
 * The accesses of entry <idx> of step <s>, in bus order (the boot loader's
 * table helper, plus a read before the write for the change count).
 * Read step: command (index), the words at +8, +0x10, +0x18. Written step:
 * command (index) and the three words (before), the data words <w0>, <w1>
 * and zero, command (index | BIT(30)), command (index) and the three words
 * (after). Returns the number of accesses (NP6X_TBLD_OPS_MAX at most); the
 * reads fill the read buffer of the caller in order (NP6X_TBLD_RDS_MAX).
 */
static inline unsigned int fnp6x_tbld_ops(const struct fnp6x_tbld_step *s, u32 idx,
					  struct fnp6x_tbld_op *op)
{
	unsigned int n = 0, i;

	idx &= GENMASK(29, 0);
	n = fnp6x_tbld_op_add(op, n, NP6X_TBLD_OP_CMD, s->tbl, idx);
	for (i = 1; i <= 3; i++)
		n = fnp6x_tbld_op_add(op, n, NP6X_TBLD_OP_RD, s->tbl + 8 * i, 0);
	if (s->flags & NP6X_TBLD_RD)
		return n;
	n = fnp6x_tbld_op_add(op, n, NP6X_TBLD_OP_WR, s->tbl + 0x08, s->w0);
	n = fnp6x_tbld_op_add(op, n, NP6X_TBLD_OP_WR, s->tbl + 0x10, s->w1);
	n = fnp6x_tbld_op_add(op, n, NP6X_TBLD_OP_WR, s->tbl + 0x18, 0);
	n = fnp6x_tbld_op_add(op, n, NP6X_TBLD_OP_CMD, s->tbl, idx | NP6X_TBL_CMD_WRITE);
	n = fnp6x_tbld_op_add(op, n, NP6X_TBLD_OP_CMD, s->tbl, idx);
	for (i = 1; i <= 3; i++)
		n = fnp6x_tbld_op_add(op, n, NP6X_TBLD_OP_RD, s->tbl + 8 * i, 0);
	return n;
}

/*
 * hrx hst_cfg 0x14880:
 * enable bit 0 and threshold 8:1 (FortiOS 1). The guard admits a value of
 * these two fields only (the enable written by hif_hst_cfg, or the value
 * read before put back).
 */
#define NP6X_HRX_HST_CFG		0x14880
#define NP6X_HRX_HST_EN			BIT(0)
#define NP6X_HRX_HST_THR		GENMASK(8, 1)
static inline int fnp6x_hst_cfg_val_ok(u32 val)
{
	return !(val & ~(NP6X_HRX_HST_EN | NP6X_HRX_HST_THR));
}

/* 
 * drop counters of the host
 * interface in the counter table DCE_DCE0_CNT, read through its command
 * word NP6X_DCE0_CNT (index in the low bits, command 0 = read in bits
 * 29:26, busy bit 31; data at +0x8 low word, +0x10 high word). Index
 * 0x80 + n is VHIF_RX<n>_DROP (NP to host queue n), index n is
 * VHIF_TX<n>_DROP. The hardware clears an entry when it is read. The
 * guard admits a read command of an index below 0x100 only. Receive
 * entries: one per host receive queue of the board (4 on the 40F, 8 on
 * the 80F, the largest board: NP6X_RXNQ_MAX); transmit entries 0..3.
 */
#define NP6X_DCE0_CNT			0xe480
#define NP6X_HIFDROP_RX			0x80
#define NP6X_HIFDROP_RXN		8
#define NP6X_HIFDROP_TXN		4
#define NP6X_HIFDROP_N			(NP6X_HIFDROP_RXN + NP6X_HIFDROP_TXN)

/*
 * DCE_DCE2_CNT, the third counter table (same command word form as
 * DCE0, the entry cleared by the hardware when read): its entry 150 is
 * the drop count of the HPE shown by the stock firmware. The guard admits
 * the read command of that one index only (debugfs hpe, devlink policer
 * counter, a single reader in the core).
 */
#define NP6X_DCE2_CNT			0xe580
#define NP6X_DCE2_HPE			150

/* index of entry <i> of a scan: RX 0..7, then TX 0..3 */
static inline u32 fnp6x_hifdrop_idx(unsigned int i)
{
	return i < NP6X_HIFDROP_RXN ? NP6X_HIFDROP_RX + i : i - NP6X_HIFDROP_RXN;
}

/* the twelve indexes read by debugfs hifdrop, nothing else */
static inline int fnp6x_hifdrop_idx_ok(u32 idx)
{
	return idx < NP6X_HIFDROP_TXN ||
	       (idx >= NP6X_HIFDROP_RX && idx < NP6X_HIFDROP_RX + NP6X_HIFDROP_RXN);
}

/* 
 * geometry of the iswa_spvact hashed table,
 * iswa/spvact/nptr/phtsize, same form as itp/port_map/nptr/phtsize
 * (0x007f0040): index mask 31:16, rows of the head table 15:0. The boot
 * loader and hwinit leave it at its reset value 0x01ff0100 (mask 0x1ff, 256
 * buckets) while the driver places each entry at bucket h & 0x1f
 * (NP6X_VL_SPV_BKTS, index = bucket * 4 + bank): the hardware then looked a
 * key up at h & 0x1ff, so only the keys with bits 8:5 of h at zero were
 * found. The stock value (FortiOS: pht_max_row 32, pht_idx_mask 0x3f) is
 * set at probe, after hwinit or stage D and before any spvact entry
 * (NP6X_SPVACT), then read back; the guard admits that one value only.
 */
#define NP6X_SPV_PHTSIZE		0x42b8
#define NP6X_SPV_PHTSIZE_VAL		0x003f0020u
#define NP6X_SPV_PHTSIZE_RESET		0x01ff0100u	/* reset value, read before (report only) */

/*
 * Writes of the driver are limited to the blocks it drives. Returns 1 when
 * a write of <val> at <off> is allowed, 0 otherwise. <pin_mux_ok> and
 * <gpio_ok> come from module parameters (off by default); <tbld_ok> opens
 * the tables of stage D and the mask word, set only while tbl_init runs.
 */
static inline int fnp6x_wr_allowed(const struct fnp6x_layout *l, u32 off, u32 val,
				   int pin_mux_ok, int gpio_ok, int tbld_ok)
{
	u32 q_end = l->htxq0 + l->nr_queues * l->q_step;

	if (off & 3 || off >= l->win_size)
		return 0;
	if (off >= l->hole_lo && off < l->hole_hi)
		return 0;
	if (off >= l->hrxq0 && off < q_end)	/* host queues */
		return ((off - l->hrxq0) % l->q_step) < NP6X_Q_REGS_END;
	if (off >= l->hrxq_dma0 - 0x68 && off < l->htxq_dma0 - 0x68 + l->nr_queues * l->qdma_step)
		return fnp6x_pdq_wr_allowed(l, off, val);	/* else read only (pdq_init) */
	if (off >= l->mac0 && off < l->mac0 + l->nr_macs * l->mac_step) {
		u32 r = (off - l->mac0) % l->mac_step;

		/* receive frame lengths, the value of the boot loader only (mac_bios) */
		if (r == NP6X_MAC_RX_MAX_LEN)
			return val == NP6X_MAC_RX_MAX_LEN_BIOS;
		return r == NP6X_MAC_RX_CTRL || r == NP6X_MAC_TX_CTRL ||
		       r == NP6X_MAC_RX_TAG || r == NP6X_PQ_QCTLX;
	}
	if (off == l->tce_base || off == l->mdio_cmd || off == l->mdio_cmd1 ||
	    off == NP6X_HTX_TCC_CTRL)
		return 1;
	/* host queues of the egress switch: host receive queue 0 only (the 16 queues: SSE guard) */
	if (off == l->osw_qena0)
		return val == NP6X_OSW_QENA_HOST || val == NP6X_OSW_QENA_ALL; /* QENA_ALL admis au probe */
	if (off == NP6X_HRX_HST_CFG)	/* hif_hst_cfg */
		return fnp6x_hst_cfg_val_ok(val);
	if (off == NP6X_DCE0_CNT)	/* read command of debugfs hifdrop */
		return val < 0x100;
	if (off == NP6X_DCE2_CNT)	/* read command of the HPE drop entry */
		return val == NP6X_DCE2_HPE;
	if (off == NP6X_SPV_PHTSIZE)	/* iswa/spvact/nptr/phtsize, the stock value only */
		return val == NP6X_SPV_PHTSIZE_VAL;
	/* host path of the egress switch (osw_host_init): one value each */
	{
		unsigned int i;

		for (i = 0; i < sizeof(fnp6x_osw_host_regs) / sizeof(fnp6x_osw_host_regs[0]); i++)
			if (off == fnp6x_osw_host_regs[i].off)
				return val == fnp6x_osw_host_regs[i].val;
	}
	if (off >= l->pcs0 && off < l->pcs0 + l->nr_pcs * l->pcs_step)
		return (off - l->pcs0) % l->pcs_step == 0;
	/*
	 * SERDES init (serdes_init path): the control, power
	 * and clock registers of the four lanes, and the clock-gate and
	 * reset registers of the SERDES top. Status registers stay read only.
	 */
	if (off >= l->serdes0 && off < l->serdes0 + 4 * l->serdes_step) {
		u32 r = (off - l->serdes0) % l->serdes_step;

		return r == NP6X_SDS_ETH_CTRL || r == NP6X_SDS_PWR_CTRL ||
		       r == NP6X_SDS_CMN_CTRL || r == NP6X_SDS_CLK_EN;
	}
	if (off == l->serdes_top || off == l->serdes_top + 0x20)
		return 1;
	/* rstln1..3 (serdes_full): 0xf only */
	if (off >= l->serdes_top + NP6X_SDS_RSTLN + 8 && off <= l->serdes_top + NP6X_SDS_RSTLN + 24 &&
	    !((off - l->serdes_top) & 7))
		return val == NP6X_SDS_RSTLN_ON;
	{
		const u32 t[] = { l->tbl_egr_tag, l->tbl_port_action, l->tbl_trunk_cfg,
				  l->tbl_lif_cfg, l->tbl_trunk_members, l->tbl_port_trunk,
				  l->tbl_htx_tcc };
		unsigned int i;

		for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
			if (off >= t[i] && off < t[i] + NP6X_TBL_LEN)
				return 1;
	}
	if (tbld_ok && fnp6x_tbld_wr_allowed(off, val))	/* tbl_init only */
		return 1;
	if (off == l->pin_mux)
		return pin_mux_ok && fnp6x_pin_mux_val_ok(val);
	/*
	 * GPIO of the PHY reset, each path opened by its own flag (<gpio_ok>,
	 * NP6X_GPIO_OK_*): line 7 low (pulse), line 6 low (dir out and out 1,
	 * never out 0: the stock firmware only sets it), line 25 high (pulse).
	 */
	if (off == l->gpio_lo + NP6X_GPIO_OUT_CLR || off == l->gpio_lo + NP6X_GPIO_OUT_SET ||
	    off == l->gpio_lo + NP6X_GPIO_DIR_SET)
		return (gpio_ok & NP6X_GPIO_OK_G7 && val == BIT(NP6X_PHY_RESET_GPIO)) ||
		       (gpio_ok & NP6X_GPIO_OK_G6 && val == BIT(NP6X_PHY_EN_GPIO) &&
			off != l->gpio_lo + NP6X_GPIO_OUT_CLR) ||
		       (gpio_ok & NP6X_GPIO_OK_80F && fnp6x_one_bit_of(val, NP6X_80F_RESET_LO)) ||
		       (gpio_ok & NP6X_GPIO_OK_100F && fnp6x_one_bit_of(val, NP6X_100F_RESET_LO));
	if (off == l->gpio_hi + NP6X_GPIO_OUT_CLR || off == l->gpio_hi + NP6X_GPIO_OUT_SET ||
	    off == l->gpio_hi + NP6X_GPIO_DIR_SET)
		return (gpio_ok & NP6X_GPIO_OK_H25 && val == BIT(NP6X_PHY_RESET_H25)) ||
		       (gpio_ok & NP6X_GPIO_OK_80F && fnp6x_one_bit_of(val, NP6X_80F_HI_LOW) &&
			off != l->gpio_hi + NP6X_GPIO_OUT_SET) ||
		       (gpio_ok & NP6X_GPIO_OK_100F && fnp6x_one_bit_of(val, NP6X_100F_HI_HIGH) &&
			off != l->gpio_hi + NP6X_GPIO_OUT_CLR);
	return 0;
}

/* reads stay in the window and out of the forbidden range */
static inline int fnp6x_rd_allowed(const struct fnp6x_layout *l, u32 off)
{
	return !(off & 3) && off < l->win_size &&
	       !(off >= l->hole_lo && off < l->hole_hi);
}

/*
 * cfg_jumbo_frame_cfg of the CWO. The stock
 * the stock CWO init writes (read & 0xffff0000) | 0x600 there (read back
 * 0x05dc0600 under FortiOS, .3), and the hwinit
 * file plays the same line ("wm 0xb688 0xffff 0x0600"). Its own guard,
 * never in fnp6x_wr_allowed: open only at probe, after hwinit and before
 * rx_enable (fnp6x_cfg_jumbo), for the value of the cfg_jumbo parameter
 * and the value found before it (put back on a mismatch); a write with
 * traffic on froze the 40F.
 */
#define NP6X_CWO_JUMBO_CFG		0xb688

static inline int fnp6x_cfgj_wr_allowed(u32 off, u32 val, int armed, u32 want, u32 back)
{
	return armed && want && off == NP6X_CWO_JUMBO_CFG && (val == want || val == back);
}

/*
 * xg_waitl / xg_waith of the xgmii block: per host queue credit thresholds
 * of the internal link, 16 bits each (q0 0:15, q1 16:31; q2, q3 the same
 * in xg_waith). 0 at reset; the stock driver writes the words below in
 * its PDQ set-up, before the ports receive. Its own guard, never in
 * fnp6x_wr_allowed: open only at probe (rx_credits), before the host
 * rings start, for the stock word of each offset or the word found
 * before (put back on a mismatch).
 */
#define NP6X_OSW_HRX_THR0		0x6800	/* q0 0:15, q1 16:31 */
#define NP6X_OSW_HRX_THR1		0x6808	/* q2, q3 */
#define NP6X_XG_WAITL			0x16ff0
#define NP6X_XG_WAITH			0x16ff8
#define NP6X_XG_WAITL_STOCK		0x03c003a0	/* q0 0x3a0, q1 0x3c0 */
#define NP6X_XG_WAITH_STOCK		0x040003e0	/* q2 0x3e0, q3 0x400 */

static inline int fnp6x_xgw_wr_allowed(u32 off, u32 val, int armed, u32 back_l, u32 back_h)
{
	if (!armed)
		return 0;
	if (off == NP6X_XG_WAITL)
		return val == NP6X_XG_WAITL_STOCK || val == back_l;
	if (off == NP6X_XG_WAITH)
		return val == NP6X_XG_WAITH_STOCK || val == back_h;
	return 0;
}

/*
 * osw hrx_thr0 / hrx_thr1: threshold of each host receive queue of the
 * egress switch, 16 bits per queue (q0 0:15, q1 16:31; q2, q3 the same in
 * hrx_thr1), 0xf in every field after a reset. The module parameter
 * hrx_thr gives one value for the four fields, 0x1 to 0x3f (a range kept
 * well inside the field). Its own guard, never in fnp6x_wr_allowed: open
 * only at probe (fnp6x_hrx_thr_setup), for a word whose two fields hold
 * the same value of that range, or for the word found before (put back
 * on a mismatch).
 */
#define NP6X_OSW_HRX_THR_RESET		0xf
#define NP6X_OSW_HRX_THR_MIN		0x1
#define NP6X_OSW_HRX_THR_MAX		0x3f
#define NP6X_OSW_HRX_THR_WORD(v)	(((u32)(v) << 16) | (u32)(v))

static inline int fnp6x_hrxt_word_ok(u32 val)
{
	u32 v = val & 0xffff;

	return val == NP6X_OSW_HRX_THR_WORD(v) &&
	       v >= NP6X_OSW_HRX_THR_MIN && v <= NP6X_OSW_HRX_THR_MAX;
}

static inline int fnp6x_hrxt_wr_allowed(u32 off, u32 val, int armed, u32 back0, u32 back1)
{
	if (!armed)
		return 0;
	if (off == NP6X_OSW_HRX_THR0)
		return fnp6x_hrxt_word_ok(val) || val == back0;
	if (off == NP6X_OSW_HRX_THR1)
		return fnp6x_hrxt_word_ok(val) || val == back1;
	return 0;
}

/* ---------------------------------------------------------------- egress queue words */
/*
 * Output queue of a MAC port (block NP6X_XPX_OFF(port, 0)): frames, buffer
 * and pointer words (+0x00..+0x30), then que_ctrl (+0x38), four admission
 * thresholds of 6 bits, one per class: q0 5:0, q1 13:8, q2 21:16, q3 29:24.
 * Which frames each class holds on this part is not established. Read
 * under load: bctrl 31:24 follows the frames in the queue, bctrl 11:0 the
 * limit in blocks (256), bctrlx 23:12 the blocks in use; bctrl 23:12
 * stays 0. A queue counts as empty at probe only with bctrl 31:12 and
 * bctrlx 23:12 all 0. Plain reads; the frame and block words are
 * counters, read by difference.
 * pdq_host_th sets the q0 field of que_ctrl, pdq_fwd_th the q1, q2 and q3
 * fields (classes 1 to 3), in one write of the final
 * word, every other bit as read. Its own guard, never in
 * fnp6x_wr_allowed: open only at probe, for one port at a time (the
 * offset armed), for the word armed or the word found before (put back
 * on a mismatch); the word armed differs from the word found in the four
 * fields only, each changed field 1 to 63 except 0xf (the value never put
 * in a queue field of the egress header path).
 */
#define NP6X_EGQ_WPCNT			0x00u
#define NP6X_EGQ_RPCNT			0x08u
#define NP6X_EGQ_WBCNT			0x10u
#define NP6X_EGQ_RBCNT			0x18u
#define NP6X_EGQ_PCTRL			0x30u
#define NP6X_EGQ_DBG_PBRD		0x68u
#define NP6X_EGQ_DBG_PBAC		0x70u
#define NP6X_EGQ_DBG_MISC		0x78u
#define NP6X_EGQ_BC_FRAMES		GENMASK(31, 24)	/* bctrl */
#define NP6X_EGQ_BC_MID			GENMASK(23, 12)	/* bctrl */
#define NP6X_EGQ_BC_LIMIT		GENMASK(11, 0)	/* bctrl */
#define NP6X_EGQ_BC_BUSY		GENMASK(31, 12)	/* bctrl: 0 on an empty queue */
#define NP6X_EGQ_BX_BLOCKS		GENMASK(23, 12)	/* bctrlx: 0 on an empty queue */
#define NP6X_EGQ_Q0			GENMASK(5, 0)
#define NP6X_EGQ_QFWD			(GENMASK(13, 8) | GENMASK(21, 16) | GENMASK(29, 24))
#define NP6X_EGQ_FIELDS			(NP6X_EGQ_Q0 | NP6X_EGQ_QFWD)
#define NP6X_EGQ_TH_MAX			0x3fu
#define NP6X_EGQ_TH_BAD			0xfu
/*
 * xpx_qctlx (+0x60) of the same port: htx_pbamax 9:0, the host transmit
 * buffer limit of the port (0xc from the boot loader on the 1G ports),
 * qx_limit 18:12. htx_pbamax sets 9:0, 1 to 0x1ff, every other bit as
 * read; a plain word of the base guard (also written at the open of a
 * lan port, qctlx).
 */
#define NP6X_EGQ_X_PBA			GENMASK(9, 0)
#define NP6X_EGQ_X_QXL			GENMASK(18, 12)
#define NP6X_EGQ_PBA_MAX		0x1ffu

static inline int fnp6x_egq_pba_ok(unsigned int pba)
{
	return pba >= 1 && pba <= NP6X_EGQ_PBA_MAX;
}

static inline u32 fnp6x_egq_pba_word(u32 old, unsigned int pba)
{
	return (old & ~NP6X_EGQ_X_PBA) | ((u32)pba & NP6X_EGQ_X_PBA);
}

static inline int fnp6x_egq_th_ok(unsigned int th)
{
	return th >= 1 && th <= NP6X_EGQ_TH_MAX && th != NP6X_EGQ_TH_BAD;
}

/*
 * que_ctrl with the q0 field = th (0: as read) and the q1, q2, q3 fields
 * = fwd (0: as read), every other bit as read
 */
static inline u32 fnp6x_egq_word(u32 old, unsigned int th, unsigned int fwd)
{
	u32 w = old;

	if (th)
		w = (w & ~NP6X_EGQ_Q0) | ((u32)th & NP6X_EGQ_Q0);
	if (fwd)
		w = (w & ~NP6X_EGQ_QFWD) | (((u32)fwd & NP6X_EGQ_TH_MAX) * 0x01010100u);
	return w;
}

static inline int fnp6x_egq_wr_allowed(u32 off, u32 val, u32 armed, u32 want, u32 back)
{
	unsigned int s;

	if (!armed || off != armed)
		return 0;
	if (val == back)
		return 1;
	if (val != want || ((val ^ back) & ~NP6X_EGQ_FIELDS))
		return 0;
	for (s = 0; s < 32; s += 8)
		if ((((val ^ back) >> s) & NP6X_EGQ_TH_MAX) &&
		    !fnp6x_egq_th_ok((val >> s) & NP6X_EGQ_TH_MAX))
			return 0;
	return 1;
}
/* ---------------------------------------------------------------- end egress queue words */

/* ---------------------------------------------------------------- host transmit priority meter */
/*
 * A token bucket per board port over the frames the host sends to it, in
 * bytes on the wire: frame + FCS 4 + preamble and SFD 8 + gap 12, the VLAN
 * tag of the host tag counted, at least 84. While the host stays under
 * txd_prio_mbps on a port, its frames take the descriptor bits of the
 * fast class (prio 1, spo_qwait 1): served ahead of the offloaded frames,
 * held in the ring rather than dropped. Once the bucket is empty, the
 * frames of that port take the bits of the normal class (prio 0,
 * spo_qwait 0: the descriptor of a frame with no setting) until the bucket
 * is full again: a port goes back to the fast class at most once per
 * burst/rate. A frame that finds tokens goes in whole (the bucket may go
 * below 0 by one frame): any frame size passes, the long-run rate is exact.
 *
 * Tokens in units of 2^-30 byte; refill = elapsed ns * mult, mult =
 * mbps * 2^30 / 8000 computed once per value of the rate: no division per
 * frame, no fraction of a byte lost between two frames. Clock =
 * ktime_get_ns(), monotonic and shared by all the CPUs (local_clock() may
 * drift between CPUs); a reading lower than the last one would add nothing.
 * A pause of 2^32 ns (4.29 s) or more fills the bucket (exact for a burst
 * up to rate * 4.29 s, 536 KB at 1 Mbit/s). No lock here: the caller holds
 * the lock of the transmit ring.
 */
#define NP6X_TXP_SHIFT			30
#define NP6X_TXP_MBPS_MAX		10000u
#define NP6X_TXP_DT_MAX			(1ULL << 32)
#define NP6X_TXP_WIRE_OVH		24u	/* FCS 4, preamble and SFD 8, gap 12 */
#define NP6X_TXP_WIRE_MIN		84u
#define NP6X_TXP_VLAN			4u
#define NP6X_TXP_BURST_MIN		NP6X_TXP_WIRE_MIN
#define NP6X_TXP_BURST_MAX		(1u << 24)
#define NP6X_TXD2_TXP_FAST		(FIELD_PREP(NP6X_TXD2_PRIO, 1) | NP6X_TXD2_QWAIT)
#define NP6X_TXD2_TXP_NORMAL		0u

struct fnp6x_txp {
	u64 t;			/* clock of the last refill, ns */
	s64 tok;		/* tokens, 2^-30 byte, at most the burst */
	bool over;		/* bucket emptied, not full again yet */
	u64 fast_frames, fast_bytes, normal_frames, overs;
};

/* refill factor of a rate (Mbit/s, 1 to NP6X_TXP_MBPS_MAX, higher taken as the max) */
static inline u32 fnp6x_txp_mult(unsigned int mbps)
{
	if (mbps > NP6X_TXP_MBPS_MAX)
		mbps = NP6X_TXP_MBPS_MAX;
	return (u32)(((u64)mbps << NP6X_TXP_SHIFT) / 8000);
}

/* bytes on the wire of a frame of flen bytes (no FCS, no host tag), VLAN tag added on the way out or not */
static inline unsigned int fnp6x_txp_wire(unsigned int flen, bool vlan)
{
	unsigned int w = flen + NP6X_TXP_WIRE_OVH + (vlan ? NP6X_TXP_VLAN : 0);

	return w < NP6X_TXP_WIRE_MIN ? NP6X_TXP_WIRE_MIN : w;
}

/* one frame of <wire> bytes at clock <now> (ns): true = fast class, its tokens taken */
static inline bool fnp6x_txp_take(struct fnp6x_txp *m, u64 now, u32 mult, unsigned int burst,
				  unsigned int wire)
{
	s64 cap, lim;

	if (burst < NP6X_TXP_BURST_MIN)
		burst = NP6X_TXP_BURST_MIN;
	if (burst > NP6X_TXP_BURST_MAX)
		burst = NP6X_TXP_BURST_MAX;
	cap = (s64)burst << NP6X_TXP_SHIFT;
	/*
	 * In the normal class the refill may pass the burst by this frame: the
	 * frame that ends the wait comes some time after the bucket is full,
	 * and that time is not lost (the rate stays exact whatever the burst
	 * and the frame spacing); the bucket is at most full again after it.
	 */
	lim = m->over ? cap + ((s64)wire << NP6X_TXP_SHIFT) : cap;
	if (now > m->t) {
		u64 dt = now - m->t;

		/* dt < 2^32 and mult < 2^31: the product fits */
		if (dt >= NP6X_TXP_DT_MAX || m->tok >= lim || dt * mult >= (u64)(lim - m->tok))
			m->tok = lim;
		else
			m->tok += dt * mult;
		m->t = now;
	}
	if (m->tok > lim)	/* burst lowered */
		m->tok = lim;
	if (m->over) {
		if (m->tok < cap) {
			m->normal_frames++;
			return false;
		}
		m->over = false;
	}
	m->tok -= (s64)wire << NP6X_TXP_SHIFT;
	if (m->tok <= 0) {
		m->over = true;
		m->overs++;
	}
	m->fast_frames++;
	m->fast_bytes += wire;
	return true;
}

/*
 * Small frames: those of at most <small> bytes on the wire (ping, ARP, TCP
 * SYN and pure ACK, DNS) take a bucket of their own, at a quarter of the
 * rate and of the burst. A large flow of the host that empties the bucket
 * of its port then leaves them in the fast class; the quarter bounds what
 * a flood of small frames takes ahead of the offloaded frames, the two
 * buckets together 1.25 times the rate. small under 84 (0): one bucket for
 * every frame, as before.
 */
#define NP6X_TXP_SMALL_SHIFT		2	/* a quarter */

/* one frame of <wire> bytes at clock <now> (ns), bucket by size: true = fast class */
static inline bool fnp6x_txp_frame(struct fnp6x_txp *big, struct fnp6x_txp *sm, u64 now, u32 mult,
				   unsigned int burst, unsigned int small, unsigned int wire)
{
	if (wire > small)
		return fnp6x_txp_take(big, now, mult, burst, wire);
	if (burst > NP6X_TXP_BURST_MAX)
		burst = NP6X_TXP_BURST_MAX;
	return fnp6x_txp_take(sm, now, mult >> NP6X_TXP_SMALL_SHIFT, burst >> NP6X_TXP_SMALL_SHIFT, wire);
}

/* control bits of word 2: <base> (the descriptor settings) while the meter is off */
static inline u32 fnp6x_txp_ctl(u32 base, bool on, bool fast)
{
	if (!on)
		return base;
	return fast ? NP6X_TXD2_TXP_FAST : NP6X_TXD2_TXP_NORMAL;
}
/* ---------------------------------------------------------------- end host transmit priority meter */

/*
 * Jumbo frame test:
 * frame_maxlen of the CWI, l_maxlen [0:15] (1514 under the stock firmware,
 * 0x400005ea) and t_maxlen [16:31] (16384). A frame longer than l_maxlen
 * is tagged before the SSE (debug_ff0 bit 16, l_maxlen_err; jumbo_ethtyp
 * 0xa658 = 0x8870, vld 1): the tagged frames go to the host. Its
 * own guard, never in fnp6x_wr_allowed, as cfg_jumbo: open only at probe,
 * after hwinit and before rx_enable (fnp6x_cwi_maxlen), for the word made
 * of the upper half read and the cwi_maxlen parameter, and for the value
 * found before it (put back on a mismatch). Reads of 0xa648, 0xa658 and
 * debug_ff0 0xa680 (debugfs freeze) are plain reads.
 */
#define NP6X_CWI_FRAME_MAXLEN		0xa648
#define NP6X_CWI_JUMBO_ETHTYP		0xa658
#define NP6X_CWI_DEBUG_FF0		0xa680
#define NP6X_CWI_LMAXLEN_MIN		1514	/* the stock l_maxlen: never below */

static inline int fnp6x_cwi_wr_allowed(u32 off, u32 val, int armed, u32 want, u32 back)
{
	return armed && want && off == NP6X_CWI_FRAME_MAXLEN && (val == want || val == back);
}

/*
 * jumbo_ethtyp of the CWI (0xa658: vld [16], the
 * ethertype [15:0] of the tag, 0x18870 read). Its own guard, never in
 * fnp6x_wr_allowed, as cwi_maxlen: open only at probe, after hwinit and
 * before rx_enable (fnp6x_cwi_ethtyp), for the word made of bits [31:17]
 * read and the cwi_ethtyp parameter, and for the value found before it.
 * The word may be 0 (vld 0, ethertype 0): armed alone opens it.
 */
#define NP6X_CWI_ETHTYP_MASK		0x1ffffU	/* vld [16] | ethertype [15:0] */

static inline int fnp6x_cwie_wr_allowed(u32 off, u32 val, int armed, u32 want, u32 back)
{
	return armed && off == NP6X_CWI_JUMBO_ETHTYP && (val == want || val == back);
}

/* MDIO writes: standard control registers, page select and LED page only */
static inline int fnp6x_mdio_wr_allowed(int reg, int page)
{
	if (reg == 22)			/* page select: 0 (copper), 3 (LED), 4 (QSGMII side, read only) */
		return page == 0 || page == 3 || page == 4;
	if (page == 3)			/* LED function, polarity, timer control */
		return reg >= 16 && reg <= 18;
	if (page != 0)			/* page 4 and any other: no register write */
		return 0;
	return reg == 0 || reg == 4 || reg == 9;	/* BMCR, ANAR, 1000BASE-T control */
}

/*
 * fast link down of the 88E1545 (lan1..3, a), page 0 register 26
 * (Copper Specific Control 3, marvell.c MII_88E1540_COPPER_CTRL3): bit 9
 * on, bits 11:10 the link down delay (0, 10, 20, 40 ms) instead of the
 * ~750 ms of 1000BASE-T. Not in fnp6x_mdio_wr_allowed: its own guard,
 * fnp6x_phy_fld_ok, for this register of this PHY and these bits only.
 */
#define NP6X_PHY_FLD_REG		26
#define NP6X_PHY_FLD_EN			BIT(9)
#define NP6X_PHY_FLD_DLY		GENMASK(11, 10)
#define NP6X_PHY_FLD_BITS		(NP6X_PHY_FLD_EN | NP6X_PHY_FLD_DLY)
#define NP6X_PHY_ID_88E1545		0x01410ea0
#define NP6X_PHY_ID_MASK		0xfffffff0

/* r26 with fast link down on, delay <ms> (10, 20, 40), the other bits kept */
static inline u16 fnp6x_phy_fld_val(u16 r26, unsigned int ms)
{
	unsigned int d = ms >= 40 ? 3 : ms >= 20 ? 2 : 1;

	return (r26 & ~NP6X_PHY_FLD_BITS) | NP6X_PHY_FLD_EN | FIELD_PREP(NP6X_PHY_FLD_DLY, d);
}

/* r26 with the fast link down bits of <saved> put back, the other bits kept */
static inline u16 fnp6x_phy_fld_back(u16 r26, u16 saved)
{
	return (r26 & ~NP6X_PHY_FLD_BITS) | (saved & NP6X_PHY_FLD_BITS);
}

/* the fast link down write: register 26 of page 0 of a 88E1545, bits 9..11 only */
static inline int fnp6x_phy_fld_ok(u32 id, int page, int reg, u16 before, u16 val)
{
	return (id & NP6X_PHY_ID_MASK) == NP6X_PHY_ID_88E1545 && page == 0 &&
	       reg == NP6X_PHY_FLD_REG && !((before ^ val) & ~NP6X_PHY_FLD_BITS);
}

/*
 * 80F: bring-up of the octal 88E1680 (internal1-6, a, b: PHY 8-15 of
 * mmi_0) as the stock firmware does it when a port opens: power on = BMCR
 * bit 11 and page 0 register 16 bit 2 cleared, then init = soft reset,
 * autonegotiation, page 2 register 21 bit 3, interrupt enable, LED. The
 * boot loader leaves BMCR 0x1940; the stock firmware clears 16_0 bit 2
 * too, on this PHY only (on the 88E1545 it clears BMCR bit 11 of pages 0
 * and 1). Register values observed on the stock firmware only.
 */
#define NP6X_PHY_ID_88E1680		0x01410ed0

enum { NP6X_P1680_RMW, NP6X_P1680_RESET, NP6X_P1680_DELAY };

struct fnp6x_p1680_step {
	u8 kind, page, reg;
	u16 clr, set;		/* new = (old & ~clr) | set; DELAY: set = ms */
};

static const struct fnp6x_p1680_step fnp6x_p1680_seq[] = {
	{ NP6X_P1680_RMW, 0, 0, 0x0800, 0 },		/* BMCR power-down off */
	{ NP6X_P1680_RMW, 0, 16, 0x0004, 0 },		/* 16_0 power-down off */
	{ NP6X_P1680_RESET, 0, 0, 0, 0x8000 },		/* BMCR |= reset, wait bit 15 clear */
	{ NP6X_P1680_RMW, 0, 4, 0xffff, 0x0de1 },	/* ANAR (autonegotiation, all speeds) */
	{ NP6X_P1680_RMW, 0, 0, 0, 0x1200 },		/* BMCR |= AN enable | AN restart */
	{ NP6X_P1680_RMW, 2, 21, 0, 0x0008 },		/* page 2 register 21 bit 3 */
	{ NP6X_P1680_DELAY, 0, 0, 0, 10 },		/* 10 x 1 ms */
	{ NP6X_P1680_RMW, 0, 18, 0xffff, 0x0400 },	/* interrupt enable, link change */
	{ NP6X_P1680_RMW, 3, 16, 0xffff, 0x1171 },	/* LED function */
	{ NP6X_P1680_RMW, 3, 17, 0xffff, 0x8800 },	/* LED polarity */
};

/* page select of the sequence: copper (0), page 2, LED (3) */
static inline int fnp6x_p1680_page_ok(int page)
{
	return page == 0 || page == 2 || page == 3;
}

/*
 * The writes of the 88E1680 sequence, for this PHY only: the step's
 * register of its page, the value of the step (the bits of clr changed
 * only to clear them, the bits of set set, nothing else changed).
 */
static inline int fnp6x_p1680_wr_ok(u32 id, const struct fnp6x_p1680_step *st, u16 before,
				    u16 val)
{
	unsigned int i;

	if ((id & NP6X_PHY_ID_MASK) != NP6X_PHY_ID_88E1680 || st->kind == NP6X_P1680_DELAY)
		return 0;
	for (i = 0; i < sizeof(fnp6x_p1680_seq) / sizeof(fnp6x_p1680_seq[0]); i++)
		if (st == &fnp6x_p1680_seq[i])
			break;
	if (i == sizeof(fnp6x_p1680_seq) / sizeof(fnp6x_p1680_seq[0]))
		return 0;
	return val == (u16)((before & ~st->clr) | st->set);
}

/*
 * LED test of the front ports (debugfs np6xlite/led):
 * page 3 of a port's PHY, register 16 (LED function, one
 * nibble per LED pin: LED[0] bits 3:0 .. LED[3] bits 15:12) and register
 * 17 (polarity) only; register 18 (timer control, bit 7 = INTn on LED[2]
 * of the wan 88E1514) is read, never written. Volatile (lost at the PHY
 * reset, at the GPIO 7 pulse and at power off); nothing is written unless
 * a command asks for it (led_test=1).
 * Pin modes (marvell.c): 0x8 forced off, 0x9 forced on.
 */
#define NP6X_PHY_PAGE_LED		3
#define NP6X_PHY_LED_FUNC		16
#define NP6X_PHY_LED_POL		17
#define NP6X_PHY_LED_TCR		18
#define NP6X_LED_PINS			4
#define NP6X_LED_MODE_OFF		0x8
#define NP6X_LED_MODE_ON		0x9

/* LED test writes: function and polarity only (a subset of the MDIO guard) */
static inline int fnp6x_led_wr_reg_ok(int reg)
{
	return reg == NP6X_PHY_LED_FUNC || reg == NP6X_PHY_LED_POL;
}

/* register 16 with LED <pin> forced off or on, the other three nibbles kept */
static inline u16 fnp6x_led_pin_force(u16 r16, unsigned int pin, int on)
{
	unsigned int sh = 4 * (pin % NP6X_LED_PINS);

	return (r16 & ~(0xfU << sh)) | (u16)((on ? NP6X_LED_MODE_ON : NP6X_LED_MODE_OFF) << sh);
}

enum {
	NP6X_LED_CMD_SET = 1,	/* set <port> <r16> <r17>: both values, hex */
	NP6X_LED_CMD_PIN,	/* pin <port> <0..3> <off|on>: one nibble of r16 */
	NP6X_LED_CMD_RESTORE,	/* restore <port|all>: r16 and r17 read at load */
};

struct fnp6x_led_cmd {
	int op;
	char port[8];
	unsigned int r16, r17, pin;
	int on;
};

/* one hex digit, or -1 */
static inline int fnp6x_led_xdigit(char ch)
{
	if (ch >= '0' && ch <= '9')
		return ch - '0';
	if (ch >= 'a' && ch <= 'f')
		return ch - 'a' + 10;
	if (ch >= 'A' && ch <= 'F')
		return ch - 'A' + 10;
	return -1;
}

/* a 16-bit value: optional 0x, then 1 to 4 hex digits, nothing else */
static inline int fnp6x_led_hex16(const char *t, unsigned int len, unsigned int *v)
{
	unsigned int i;

	if (len > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
		t += 2;
		len -= 2;
	}
	if (!len || len > 4)
		return -1;
	*v = 0;
	for (i = 0; i < len; i++) {
		int d = fnp6x_led_xdigit(t[i]);

		if (d < 0)
			return -1;
		*v = *v << 4 | d;
	}
	return 0;
}

/*
 * One command line, words separated by spaces or tabs, one trailing
 * newline allowed: 0 and <c> filled, or -1. Exactly the words of the
 * command; port name 1 to 7 characters (checked by the caller); values
 * 0x0..0xffff (1 to 4 hex digits); pin 0..3; nothing else accepted.
 */
static inline int fnp6x_led_parse(const char *s, struct fnp6x_led_cmd *c)
{
	const char *w[5];
	unsigned int wl[5], n = 0, len = 0, i;

	memset(c, 0, sizeof(*c));
	while (s[len] && s[len] != '\n')
		len++;
	if (s[len] == '\n' && s[len + 1])
		return -1;
	for (i = 0; i < len;) {
		if (s[i] == ' ' || s[i] == '\t') {
			i++;
			continue;
		}
		if (n == 5)
			return -1;
		w[n] = s + i;
		wl[n] = 0;
		while (i < len && s[i] != ' ' && s[i] != '\t') {
			if ((unsigned char)s[i] < 0x21 || (unsigned char)s[i] > 0x7e)
				return -1;
			wl[n]++;
			i++;
		}
		n++;
	}
	if (n < 2 || wl[1] > sizeof(c->port) - 1)
		return -1;
	memcpy(c->port, w[1], wl[1]);
	c->port[wl[1]] = 0;
	if (wl[0] == 3 && !memcmp(w[0], "set", 3)) {
		if (n != 4 || fnp6x_led_hex16(w[2], wl[2], &c->r16) ||
		    fnp6x_led_hex16(w[3], wl[3], &c->r17))
			return -1;
		c->op = NP6X_LED_CMD_SET;
		return 0;
	}
	if (wl[0] == 3 && !memcmp(w[0], "pin", 3)) {
		if (n != 4 || wl[2] != 1 || w[2][0] < '0' || w[2][0] >= '0' + NP6X_LED_PINS)
			return -1;
		c->pin = w[2][0] - '0';
		if (wl[3] == 2 && !memcmp(w[3], "on", 2))
			c->on = 1;
		else if (!(wl[3] == 3 && !memcmp(w[3], "off", 3)))
			return -1;
		c->op = NP6X_LED_CMD_PIN;
		return 0;
	}
	if (wl[0] == 7 && !memcmp(w[0], "restore", 7)) {
		if (n != 2)
			return -1;
		c->op = NP6X_LED_CMD_RESTORE;
		return 0;
	}
	return -1;
}

/*
 * Front port LEDs (leds=1): LED pins
 * of the PHYs, set at probe to the values of the stock firmware, then one
 * LED class device per wired pin, its nibble of page 3 r16 driven by the
 * netdev trigger in hardware control (or forced off/on).
 *   lan1-3, a (88E1545): LED[0] green speed (mode 7: link at 1000),
 *     LED[1] orange speed (mode 7: link at 100), LED[2] green link
 *     (mode 1: link, blinks on activity); LED[3] not wired (off, 8)
 *   wan (88E1514): LED[0] green speed (7: link at 1000), LED[1] green
 *     link (1: link and activity); LED[2] is the INTn pin (r18 bit 7) and
 *     LED[3] is not wired: neither is ever written. The orange speed LED
 *     of the wan is GPIO line 6 (gpio-leds, not this driver).
 * Register 17 (polarity) is written once at probe; register 18 never.
 */
#define NP6X_LED_LAN_R16		0x8177
#define NP6X_LED_LAN_R17		0x8800
#define NP6X_LED_WAN_R16		0x1017
#define NP6X_LED_WAN_R17		0x4400
#define NP6X_LED_MAX_PINS		3

/* wired pins of a port: LED[0..2] on the lan ports, LED[0..1] on the wan */
static inline unsigned int fnp6x_led_npins(int wan)
{
	return wan ? 2 : 3;
}

/* LED class name of a pin, with the port name for %s; NULL for a pin not wired */
static inline const char *fnp6x_led_name_fmt(int wan, unsigned int pin)
{
	if (pin >= fnp6x_led_npins(wan))
		return 0;
	if (pin == 0)
		return "green:speed-%s";
	if (wan || pin == 2)
		return "green:%s";
	return "orange:speed-%s";
}

/*
 * LED set-up of a port's PHY, per board and PHY (struct fnp6x_board
 * led[]): page 3 r16/r17 written at probe, LED class devices of LED[0..npins-1]
 * named by fmt[] (%s = port name). id: identifier of the PHY (registers 2-3,
 * NP6X_PHY_ID_MASK) required before any write, 0 = not checked (40F, as
 * before). int_led2: LED[2] gets no LED device when page 3 r18 bit 7 (INTn
 * on LED[2]) is set.
 *   40F: the values above, unchanged.
 *   80F: the words the stock firmware leaves in these PHYs
 *     wan1, wan2 (88E1545): r16 0x8117 (LED[0] mode 7, on at 1000;
 *       LED[1] and LED[2] mode 1, link and activity; LED[3] mode 8, off),
 *       r17 0x4400 (as the 40F wan);
 *     internal1-6, a, b (88E1680): r16 0x1171 (LED[0] mode 1, LED[1]
 *       mode 7, LED[2] and LED[3] mode 1), r17 0x8800.
 *     Which pin lights which front LED is not established (no colour or
 *     function claimed: <port>:led<n>). Not done: the stock firmware
 *     also rewrites r16 of the wan PHYs with the link (all three pins
 *     forced on at 100 Mbit/s, other words on a fibre link).
 */
#define NP6X_PHY_ID_88E1680		0x01410ed0
#define NP6X_LED_80F_WAN_R16		0x8117
#define NP6X_LED_80F_WAN_R17		0x4400
#define NP6X_LED_80F_LAN_R16		0x1171
#define NP6X_LED_80F_LAN_R17		0x8800
#define NP6X_LED_TCR_INT		0x0080	/* r18 bit 7: INTn on LED[2] */

struct fnp6x_led_prof {
	u32 id;
	u16 r16, r17;
	u8 npins;
	u8 int_led2;
	const char *fmt[NP6X_LED_MAX_PINS];
};

static const struct fnp6x_led_prof fnp6x_led_40f_wan = {
	.r16 = NP6X_LED_WAN_R16, .r17 = NP6X_LED_WAN_R17, .npins = 2,
	.fmt = { "green:speed-%s", "green:%s" },
};
static const struct fnp6x_led_prof fnp6x_led_40f_lan = {
	.r16 = NP6X_LED_LAN_R16, .r17 = NP6X_LED_LAN_R17, .npins = 3,
	.fmt = { "green:speed-%s", "orange:speed-%s", "green:%s" },
};
static const struct fnp6x_led_prof fnp6x_led_80f_wan = {
	.id = NP6X_PHY_ID_88E1545, .r16 = NP6X_LED_80F_WAN_R16, .r17 = NP6X_LED_80F_WAN_R17,
	.npins = 3, .int_led2 = 1, .fmt = { "%s:led0", "%s:led1", "%s:led2" },
};
static const struct fnp6x_led_prof fnp6x_led_80f_lan = {
	.id = NP6X_PHY_ID_88E1680, .r16 = NP6X_LED_80F_LAN_R16, .r17 = NP6X_LED_80F_LAN_R17,
	.npins = 3, .int_led2 = 1, .fmt = { "%s:led0", "%s:led1", "%s:led2" },
};

/* the PHY of a port may get the LED words of <lp>: identifier (regs 2-3) checked */
static inline int fnp6x_led_id_ok(const struct fnp6x_led_prof *lp, int id1, int id2)
{
	if (!lp->id)
		return 1;
	if (id1 < 0 || id2 < 0 || id1 > 0xffff || id2 > 0xffff)
		return 0;
	return (((u32)id1 << 16 | (u32)id2) & NP6X_PHY_ID_MASK) == lp->id;
}

/* LED devices of a port: npins, LED[2] dropped when INTn is on it (r18 read, or < 0) */
static inline unsigned int fnp6x_led_prof_npins(const struct fnp6x_led_prof *lp, int r18)
{
	unsigned int n = lp->npins > NP6X_LED_MAX_PINS ? NP6X_LED_MAX_PINS : lp->npins;

	if (lp->int_led2 && n > 2 && (r18 < 0 || (r18 & NP6X_LED_TCR_INT)))
		return 2;
	return n;
}

/* nibble of LED <pin> in register 16 */
static inline unsigned int fnp6x_led_nibble_get(u16 r16, unsigned int pin)
{
	return (r16 >> (4 * (pin % NP6X_LED_PINS))) & 0xf;
}

/* register 16 with the nibble of LED <pin> set to <mode>, the other three kept */
static inline u16 fnp6x_led_nibble_set(u16 r16, unsigned int pin, unsigned int mode)
{
	unsigned int sh = 4 * (pin % NP6X_LED_PINS);

	return (r16 & ~(0xfU << sh)) | (u16)((mode & 0xf) << sh);
}

/*
 * Bits of the netdev trigger rules (enum led_trigger_netdev_modes of
 * linux/leds.h, checked against it at build time in np6xlite-core.c):
 * kept here as plain numbers so that this file needs no kernel header.
 */
#define NP6X_LT_LINK			0
#define NP6X_LT_LINK_10			1
#define NP6X_LT_LINK_100		2
#define NP6X_LT_LINK_1000		3
#define NP6X_LT_TX			9
#define NP6X_LT_RX			10

/*
 * Hardware modes of LED[0..2] and the netdev trigger rules they stand for
 * (NP6X_LT_* bits): the tables of the 88E1318/1510
 * family of Linux marvell.c (marvell_led0/1/2), which the 88E1545 and
 * 88E1514 share. Several modes may share one rule set (the first wins
 * from rules to mode, as in marvell.c).
 */
struct fnp6x_led_rule {
	unsigned char mode;
	unsigned long rules;
};

#define NP6X_LR(b)	(1UL << (b))
static const struct fnp6x_led_rule fnp6x_led_rules0[] = {
	{ 0, NP6X_LR(NP6X_LT_LINK) },
	{ 1, NP6X_LR(NP6X_LT_LINK) | NP6X_LR(NP6X_LT_RX) | NP6X_LR(NP6X_LT_TX) },
	{ 3, NP6X_LR(NP6X_LT_RX) | NP6X_LR(NP6X_LT_TX) },
	{ 4, NP6X_LR(NP6X_LT_RX) | NP6X_LR(NP6X_LT_TX) },
	{ 5, NP6X_LR(NP6X_LT_TX) },
	{ 6, NP6X_LR(NP6X_LT_LINK) },
	{ 7, NP6X_LR(NP6X_LT_LINK_1000) },
	{ 8, 0 },
};

static const struct fnp6x_led_rule fnp6x_led_rules1[] = {
	{ 1, NP6X_LR(NP6X_LT_LINK) | NP6X_LR(NP6X_LT_RX) | NP6X_LR(NP6X_LT_TX) },
	{ 2, NP6X_LR(NP6X_LT_LINK) | NP6X_LR(NP6X_LT_RX) },
	{ 3, NP6X_LR(NP6X_LT_RX) | NP6X_LR(NP6X_LT_TX) },
	{ 4, NP6X_LR(NP6X_LT_RX) | NP6X_LR(NP6X_LT_TX) },
	{ 6, NP6X_LR(NP6X_LT_LINK_100) | NP6X_LR(NP6X_LT_LINK_1000) },
	{ 7, NP6X_LR(NP6X_LT_LINK_100) },
	{ 8, 0 },
};

static const struct fnp6x_led_rule fnp6x_led_rules2[] = {
	{ 0, NP6X_LR(NP6X_LT_LINK) },
	{ 1, NP6X_LR(NP6X_LT_LINK) | NP6X_LR(NP6X_LT_RX) | NP6X_LR(NP6X_LT_TX) },
	{ 3, NP6X_LR(NP6X_LT_RX) | NP6X_LR(NP6X_LT_TX) },
	{ 4, NP6X_LR(NP6X_LT_RX) | NP6X_LR(NP6X_LT_TX) },
	{ 5, NP6X_LR(NP6X_LT_TX) },
	{ 6, NP6X_LR(NP6X_LT_LINK_10) | NP6X_LR(NP6X_LT_LINK_1000) },
	{ 7, NP6X_LR(NP6X_LT_LINK_10) },
	{ 8, 0 },
};
#undef NP6X_LR

static inline const struct fnp6x_led_rule *fnp6x_led_rules_tab(unsigned int pin, unsigned int *n)
{
	switch (pin) {
	case 0: *n = ARRAY_SIZE(fnp6x_led_rules0); return fnp6x_led_rules0;
	case 1: *n = ARRAY_SIZE(fnp6x_led_rules1); return fnp6x_led_rules1;
	case 2: *n = ARRAY_SIZE(fnp6x_led_rules2); return fnp6x_led_rules2;
	}
	*n = 0;
	return 0;
}

/* hardware mode of LED <pin> for netdev <rules>, or -1 (not offloadable: software) */
static inline int fnp6x_led_mode_of_rules(unsigned int pin, unsigned long rules)
{
	const struct fnp6x_led_rule *t;
	unsigned int i, n;

	t = fnp6x_led_rules_tab(pin, &n);
	for (i = 0; i < n; i++)
		if (t[i].rules == rules)
			return t[i].mode;
	return -1;
}

/* netdev rules of LED <pin> in <mode>: 0 and *rules, or -1 (forced on, blink, other) */
static inline int fnp6x_led_rules_of_mode(unsigned int pin, unsigned int mode, unsigned long *rules)
{
	const struct fnp6x_led_rule *t;
	unsigned int i, n;

	t = fnp6x_led_rules_tab(pin, &n);
	for (i = 0; i < n; i++)
		if (t[i].mode == mode) {
			*rules = t[i].rules;
			return 0;
		}
	return -1;
}

/*
 * Speed and duplex of a link (ethtool, netdev trigger link_10/100/1000):
 * page 0 register 17 of the Marvell PHY (copper specific status), read
 * only: bit 11 speed and duplex resolved, bits 15:14 speed (0 10, 1 100,
 * 2 1000), bit 13 full duplex. 0 = unknown.
 */
#define NP6X_PHY_SSR			17
#define NP6X_PHY_SSR_RESOLVED		BIT(11)
#define NP6X_PHY_SSR_FULL		BIT(13)

static inline int fnp6x_phy_ssr_speed(int ssr)
{
	static const int sp[4] = { 10, 100, 1000, 0 };

	if (ssr < 0 || ssr > 0xffff || !(ssr & NP6X_PHY_SSR_RESOLVED))
		return 0;
	return sp[(ssr >> 14) & 3];
}

static inline int fnp6x_phy_ssr_full(int ssr)
{
	return fnp6x_phy_ssr_speed(ssr) && (ssr & NP6X_PHY_SSR_FULL);
}

/*
 * phy_wan_init (as the vendor PHY init): page 18 reg 20
 * (general control 1) of the wan 88E151x only, MODE[2:0] = 001
 * (SGMII to copper) then bit 15 (mode reset), as m88e1510_config_init.
 * No other register of page 18 and no other page is written by this path.
 */
#define NP6X_PHY_PAGE_MODE		18
#define NP6X_PHY_MODE_REG		20
#define NP6X_PHY_MODE_MASK		0x7
#define NP6X_PHY_MODE_SGMII		0x1
#define NP6X_PHY_MODE_RESET		0x8000
#define NP6X_PHY_WAN_ANAR		0x0de1	/* vendor autonegotiation: 10/100 FD/HD + pause */
#define NP6X_PHY_WAN_BMCR		0x1200	/* AN enable + restart */

static inline int fnp6x_mdio_wan_mode_ok(int page, int reg)
{
	return page == NP6X_PHY_PAGE_MODE && reg == NP6X_PHY_MODE_REG;
}

static inline u16 fnp6x_wan_mode_sgmii(u16 v)
{
	return (v & ~NP6X_PHY_MODE_MASK) | NP6X_PHY_MODE_SGMII;
}

/*
 * combo ports of the 80F (wan1, wan2: RJ45 or SFP cage on one PHY of
 * the 88E1545 family at MDIO address 7 / 6):
 * debugfs np6xlite/combo and the fibre carrier (combo_fiber). Pages
 * selected on these PHYs only: 0 (copper), 1 (fibre), 2, 3 (LED), 4
 * (QSGMII side), 18 (general control); registers 0..31 read. One register
 * written (debug build, combo_wr=1): page 18 register 20 (general control
 * 1), MODE[2:0] and bit 15 (mode reset) only, every other bit as read.
 * Fibre status: page 1 register 17, the layout of the copper one (bit 10
 * real-time link, 11 resolved, 13 full duplex, 15:14 speed).
 */
#define NP6X_PHY_PAGE_FIBER		1
#define NP6X_PHY_FIBER_SSR		17
#define NP6X_PHY_SSR_LINK		BIT(10)
#define NP6X_PHY_MODE_WR_BITS		(NP6X_PHY_MODE_RESET | NP6X_PHY_MODE_MASK)
#define NP6X_COMBO_PHY_LO		6
#define NP6X_COMBO_PHY_HI		7

static inline int fnp6x_combo_page_ok(int page)
{
	return (page >= 0 && page <= 4) || page == NP6X_PHY_PAGE_MODE;
}

static inline int fnp6x_combo_rd_ok(int page, int reg)
{
	return fnp6x_combo_page_ok(page) && reg >= 0 && reg <= 31;
}

/* a PHY of the 88E1545 family (wan1/wan2 of the 80F: 0x01410ea2) at address 6 or 7 */
static inline int fnp6x_combo_phy_ok(u32 id, int addr)
{
	return (id & NP6X_PHY_ID_MASK) == NP6X_PHY_ID_88E1545 &&
	       addr >= NP6X_COMBO_PHY_LO && addr <= NP6X_COMBO_PHY_HI;
}

static inline int fnp6x_combo_mode_wr_ok(int page, int reg, u16 before, u16 val)
{
	return page == NP6X_PHY_PAGE_MODE && reg == NP6X_PHY_MODE_REG &&
	       !((before ^ val) & ~NP6X_PHY_MODE_WR_BITS);
}

/* page 18 reg 20 with MODE[2:0] = <mode>, mode reset clear, the other bits as read */
static inline u16 fnp6x_combo_mode_val(u16 before, unsigned int mode)
{
	return (before & ~NP6X_PHY_MODE_WR_BITS) | (mode & NP6X_PHY_MODE_MASK);
}

/* fibre carrier: real-time link bit of page 1 register 17 */
static inline int fnp6x_combo_fiber_link(int ssr)
{
	return ssr >= 0 && ssr <= 0xffff && (ssr & NP6X_PHY_SSR_LINK);
}

/*
 * EEPROM of the SFP module of a combo port (ethtool -m), read only.
 * A0h at 0x50 (bytes 0-255), A2h at 0x51 (bytes 256-511) when the module
 * declares SFF-8472 (byte 94 non-zero) without the address change of byte
 * 92 bit 2, as sfp_module_info of Linux; read 16 bytes per transfer.
 */
#define NP6X_SFP_A0		0x50
#define NP6X_SFP_A2		0x51
#define NP6X_SFP_PAGE		256
#define NP6X_SFP_DIAGMON	92
#define NP6X_SFP_DIAGMON_ADDRMODE	0x04
#define NP6X_SFP_SFF8472	94
#define NP6X_SFP_CHUNK		16

static inline int fnp6x_sfp_has_a2(u8 sff8472, u8 diagmon)
{
	return sff8472 && !(diagmon & NP6X_SFP_DIAGMON_ADDRMODE);
}

/* bytes [off, off + len) inside an EEPROM of <size> bytes, len > 0 */
static inline int fnp6x_sfp_range_ok(u32 off, u32 len, u32 size)
{
	return len && off < size && len <= size - off;
}

/*
 * MDIO master of a port: command at mdio_cmd + 0x80 * bus. On the 40F the
 * stock firmware drives the wan PHY (address 0) on bus 0 (mmi_0) and the
 * quad PHY (addresses 7..4) on bus 1 (mmi_1), as the boot loader does.
 * <split> (mdio_split): that board split; otherwise every port on
 * <mdio_bus>.
 */
static inline unsigned int fnp6x_port_bus(int lan_bus, int mdio_bus, int split)
{
	return split ? !!lan_bus : !!mdio_bus;
}

static inline u32 fnp6x_mdio_cmd_reg(const struct fnp6x_layout *l, unsigned int bus)
{
	return bus ? l->mdio_cmd1 : l->mdio_cmd;
}

/*
 * Carrier from a BMSR read: 0xffff (nothing drives MDIO: no PHY, PHY in
 * reset) and 0x0000 are no PHY answer, never a link (
 * 0xffff was taken for a link); a negative value is an MDIO error.
 */
#define NP6X_BMSR_LSTATUS		0x0004

static inline int fnp6x_bmsr_present(int bmsr)
{
	return bmsr > 0 && bmsr < 0xffff;
}

static inline int fnp6x_bmsr_link(int bmsr)
{
	return fnp6x_bmsr_present(bmsr) && (bmsr & NP6X_BMSR_LSTATUS);
}

/*
 * Speed and duplex of a PHY whose register 17 is not the Marvell one
 * (identifier read, not 0x0141): clause 22 registers only, read only,
 * resolved as genphy_read_status does. No link (BMSR): unknown.
 * Autonegotiation off (BMCR): speed and duplex bits of BMCR.
 * Autonegotiation on: unknown until complete or on a master/slave
 * failure; else the best mode both ends advertise, 1000 first (CTRL1000
 * and STAT1000, when BMSR has extended status), then ADVERTISE & LPA.
 * A register read in error (< 0) = unknown. *full: full duplex.
 */
#define NP6X_MII_BMCR_SPEED1000		0x0040
#define NP6X_MII_BMCR_FULLDPLX		0x0100
#define NP6X_MII_BMCR_ANENABLE		0x1000
#define NP6X_MII_BMCR_SPEED100		0x2000
#define NP6X_MII_BMSR_ANEGCOMPLETE	0x0020
#define NP6X_MII_BMSR_ESTATEN		0x0100
#define NP6X_MII_ADV_10HALF		0x0020	/* ADVERTISE and LPA */
#define NP6X_MII_ADV_10FULL		0x0040
#define NP6X_MII_ADV_100HALF		0x0080
#define NP6X_MII_ADV_100FULL		0x0100
#define NP6X_MII_CTL1000_HALF		0x0100
#define NP6X_MII_CTL1000_FULL		0x0200
#define NP6X_MII_STAT1000_HALF		0x0400
#define NP6X_MII_STAT1000_FULL		0x0800
#define NP6X_MII_STAT1000_MSFAIL	0x8000

static inline int fnp6x_phy_std_speed(int bmcr, int bmsr, int adv, int lpa, int ctl1000,
				      int stat1000, int *full)
{
	int c;

	*full = 0;
	if (bmcr < 0 || !fnp6x_bmsr_link(bmsr))
		return 0;
	if (!(bmcr & NP6X_MII_BMCR_ANENABLE)) {
		*full = !!(bmcr & NP6X_MII_BMCR_FULLDPLX);
		if (bmcr & NP6X_MII_BMCR_SPEED1000)
			return 1000;
		return bmcr & NP6X_MII_BMCR_SPEED100 ? 100 : 10;
	}
	if (!(bmsr & NP6X_MII_BMSR_ANEGCOMPLETE))
		return 0;
	if (bmsr & NP6X_MII_BMSR_ESTATEN) {
		if (ctl1000 < 0 || stat1000 < 0 || (stat1000 & NP6X_MII_STAT1000_MSFAIL))
			return 0;
		if ((ctl1000 & NP6X_MII_CTL1000_FULL) && (stat1000 & NP6X_MII_STAT1000_FULL)) {
			*full = 1;
			return 1000;
		}
		if ((ctl1000 & NP6X_MII_CTL1000_HALF) && (stat1000 & NP6X_MII_STAT1000_HALF))
			return 1000;
	}
	if (adv < 0 || lpa < 0)
		return 0;
	c = adv & lpa;
	if (c & (NP6X_MII_ADV_100FULL | NP6X_MII_ADV_100HALF)) {
		*full = !!(c & NP6X_MII_ADV_100FULL);
		return 100;
	}
	if (c & (NP6X_MII_ADV_10FULL | NP6X_MII_ADV_10HALF)) {
		*full = !!(c & NP6X_MII_ADV_10FULL);
		return 10;
	}
	return 0;
}

/* register 17 in the Marvell layout: the PHY identifier says so (0x0141) */
static inline int fnp6x_phy_id_marvell(int id1)
{
	return id1 >= 0 && (id1 & 0xffff) == 0x0141;
}

static inline u32 fnp6x_mdio_cmd(int op, int phy, int reg, u16 data)
{
	return FIELD_PREP(NP6X_MDIO_C22, 1) | FIELD_PREP(NP6X_MDIO_OP, op) |
	       FIELD_PREP(NP6X_MDIO_PHY, phy) | FIELD_PREP(NP6X_MDIO_REG, reg) |
	       FIELD_PREP(NP6X_MDIO_DATA, data);
}

/* LIF output entry word 1 of a port: the boot loader's entry, port field replaced */
static inline u32 fnp6x_lif_cfg_w1(u32 loader_w1, unsigned int mac_port)
{
	return (loader_w1 & ~NP6X_LIF_CFG_PORT) |
	       FIELD_PREP(NP6X_LIF_CFG_PORT, mac_port << 2 | 1);
}

/* port tag written in the MAC: (port + 1) << 4, as read back from the stock firmware */
static inline u32 fnp6x_rx_tag(u32 old, unsigned int mac_port)
{
	return (old & ~NP6X_MAC_RX_PORT_TAG) |
	       FIELD_PREP(NP6X_MAC_RX_PORT_TAG, (mac_port + 1) << 4);
}

/* board variant from the high GPIO bank input: (bit 5 << 1) | bit 8 */
static inline unsigned int fnp6x_board_variant(u32 gpi_hi)
{
	return ((gpi_hi >> 5) & 1) << 1 | ((gpi_hi >> 8) & 1);
}

/*
 * 802.1Q tag of a host frame: the HIF moves
 * the C-tag (TPID 0x8100, the cwi/vlan_tag usage bit) between the wire and
 * bytes 2..3 of the host tag, TCI in network order. On receive, bit 6 of
 * byte 4 set = the frame came without a tag (bytes 2..3 then zero); on
 * transmit, a non-zero TCI in bytes 2..3 asks the NP for the tag on the wire.
 */
#define NP6X_HTAG_NO_VLAN		BIT(6)	/* byte 4, receive */
#define NP6X_WB_VTAG			BIT(27)	/* wb word 1: shown and counted only ([hyp.]) */

/* host tag of a transmitted frame: destination LIF, TCI (0: none), host queue */
static inline void fnp6x_tx_htag(u8 *t, unsigned int lif, unsigned int txq, u16 tci)
{
	unsigned int i;

	for (i = 0; i < NP6X_HTAG_LEN; i++)
		t[i] = 0;
	t[0] = 0x80 | ((lif >> 8) & 3);
	t[1] = lif & 0xff;
	t[2] = tci >> 8;
	t[3] = tci & 0xff;
	t[4] = (txq >> 8) & 3;
	t[5] = txq & 0xff;
}

/* TCI the host tag of a received frame carries: false when it says "no tag" */
static inline bool fnp6x_rx_htag_tci(const u8 *t, u16 *tci)
{
	*tci = (u16)t[2] << 8 | t[3];
	return !(t[4] & NP6X_HTAG_NO_VLAN);
}

/* C-tag still in line at offset 12 of an Ethernet frame of len bytes */
static inline bool fnp6x_vtag_inline(const u8 *eth, unsigned int len, u16 *tci)
{
	if (len < 18 || eth[12] != 0x81 || eth[13] != 0x00)
		return false;
	*tci = (u16)eth[14] << 8 | eth[15];
	return true;
}

/*
 * Receive: what the driver does with the TCI of the host tag, the port tag
 * already pulled out of the frame (eth, len). on = vlan_tci.
 */
enum {
	NP6X_RXV_NONE,		/* untagged (bit 6), or vlan_tci N: the frame as it came */
	NP6X_RXV_PUT,		/* TCI of the host tag put on the skb (hwaccel) */
	NP6X_RXV_INLINE,	/* a C-tag still in line: left there, the stack pulls it */
	NP6X_RXV_ZERO,		/* bit 6 clear and TCI 0: nothing put, counted (contract check) */
};

static inline unsigned int fnp6x_rx_vlan_act(bool on, const u8 *t, const u8 *eth,
					     unsigned int len, u16 *tci)
{
	u16 it;

	*tci = 0;
	if (!on || !fnp6x_rx_htag_tci(t, tci)) {
		*tci = 0;
		return NP6X_RXV_NONE;
	}
	if (fnp6x_vtag_inline(eth, len, &it))
		return NP6X_RXV_INLINE;
	return *tci ? NP6X_RXV_PUT : NP6X_RXV_ZERO;
}

/*
 * Transmit (vlan_tx): 0 the frame as it is, a tag of the skb put in line
 * 1 TCI in the host tag, in-line C-tag pulled out (the stock
 * transmit path, default); 2 TCI in the host tag, the C-tag kept in line
 * as well (fallback). hw: the skb carries a C-tag out of line (hwaccel),
 * other: an out-of-line tag of another TPID; inl: a C-tag in line.
 */
#define NP6X_TXV_PUSH		BIT(0)	/* the out-of-line tag put in line first */
#define NP6X_TXV_FROM_HW	BIT(1)	/* TCI of the out-of-line tag, then cleared */
#define NP6X_TXV_FROM_INL	BIT(2)	/* TCI of the in-line tag */
#define NP6X_TXV_STRIP		BIT(3)	/* the in-line tag pulled out of the frame */
#define NP6X_TXV_HTAG		BIT(4)	/* TCI written in the host tag */
#define NP6X_TXV_MAX		2

static inline unsigned int fnp6x_tx_vlan_plan(unsigned int mode, bool hw, bool other, bool inl)
{
	if (mode > NP6X_TXV_MAX)
		mode = 0;
	if (other || (hw && mode != 1))
		return NP6X_TXV_PUSH | (mode && !other ? NP6X_TXV_FROM_INL | NP6X_TXV_HTAG : 0);
	if (!mode)
		return 0;
	if (hw)
		return NP6X_TXV_FROM_HW | NP6X_TXV_HTAG;
	if (!inl)
		return 0;
	return NP6X_TXV_FROM_INL | NP6X_TXV_HTAG | (mode == 1 ? NP6X_TXV_STRIP : 0);
}

/* LIF of a received frame, from its host tag */
static inline unsigned int fnp6x_rx_lif(const u8 *t)
{
	return (t[4] & 3) << 8 | t[5];
}

/*
 * control bits of word 2 of a transmit descriptor: prio (0 to 7; out of
 * range: 0), prio_renew, spo_qwait; stock = prio 1 and spo_qwait 1, prio
 * then taken from stock only when prio is 0. All 0: none set.
 */
static inline u32 fnp6x_txd_ctl(int stock, unsigned int prio, int renew, int qwait)
{
	if (prio > NP6X_TXD2_PRIO_MAX)
		prio = 0;
	if (stock && !prio)
		prio = 1;
	return FIELD_PREP(NP6X_TXD2_PRIO, prio) | (renew ? NP6X_TXD2_PRIO_RENEW : 0) |
	       (qwait || stock ? NP6X_TXD2_QWAIT : 0);
}

/* transmit descriptor of a single-segment frame (len: host tag included; ctl: fnp6x_txd_ctl) */
static inline void fnp6x_txd(u32 *d, u32 dma, u32 addr_hi, unsigned int link,
			     unsigned int len, u32 ctl)
{
	d[0] = dma;
	d[1] = addr_hi | FIELD_PREP(NP6X_TXD1_PORT, link) |
	       FIELD_PREP(NP6X_TXD1_FRAME_LEN, len - NP6X_HTAG_LEN);
	d[2] = FIELD_PREP(NP6X_TXD2_SEG_LEN, len) | NP6X_TXD2_EOP | NP6X_TXD2_HOST_INIT |
	       (ctl & (NP6X_TXD2_QWAIT | NP6X_TXD2_PRIO | NP6X_TXD2_PRIO_RENEW));
	d[3] = 0;
}

/*
 * MAC receive control of a port: bits 3:0 and 26:24 written 0, bit 31 set
 * on ports 0 and 1 only, then gigabit (0) and enable (1); other bits as
 * found. Bit 24 reads 1 while the lane is up (0x010b0003 on a working lan
 * port) and must not be written back: the read-modify-write that kept it
 * lost both enable bits and bit 24 itself.
 */
#define NP6X_MAC_RX_KEEP		0x78fffff0
static inline u32 fnp6x_mac_rx_ctrl(u32 old, unsigned int port)
{
	return (old & NP6X_MAC_RX_KEEP) | (port <= 1 ? BIT(31) : 0) | NP6X_MAC_RX_CTRL_GIGA |
	       NP6X_MAC_RX_CTRL_EN;
}

/*
 * MAC transmit control of a port: slot 0x40, inter-frame field B 3, speed
 * 2 (gigabit), enable, SGMII/QSGMII framing, flow control, half duplex and
 * CRC disable cleared; the other bits as found. With flow control set this
 * is the value read under the stock firmware on wan and lan1 (0x3cb8d840).
 */
static inline u32 fnp6x_mac_tx_ctrl(u32 old)
{
	old &= ~(NP6X_MAC_TX_SLOT | NP6X_MAC_TX_IFSB | NP6X_MAC_TX_SPEED | NP6X_MAC_TX_FLOW_CTRL |
		 NP6X_MAC_TX_HALF | NP6X_MAC_TX_NO_CRC);
	return old | FIELD_PREP(NP6X_MAC_TX_SLOT, 0x40) | FIELD_PREP(NP6X_MAC_TX_IFSB, 3) |
	       FIELD_PREP(NP6X_MAC_TX_SPEED, 2) | NP6X_MAC_TX_CTRL_EN | NP6X_MAC_TX_SGMII;
}

/* mac_bios applied to the receive and transmit control values of a port */
static inline u32 fnp6x_mac_bios_rx(u32 rx, unsigned int bios)
{
	return bios & NP6X_MAC_BIOS_RX ? NP6X_MAC_RX_CTRL_BIOS : rx;
}

static inline u32 fnp6x_mac_bios_tx(u32 tx, unsigned int bios)
{
	if (!(bios & NP6X_MAC_BIOS_TX))
		return tx;
	return (tx & ~NP6X_MAC_TX_B13_10) | FIELD_PREP(NP6X_MAC_TX_B13_10, NP6X_MAC_TX_B13_10_BIOS);
}

/* mac_bios: -1 (board default) or bits 0..2 */
static inline int fnp6x_mac_bios_ok(int v)
{
	return v == -1 || (v >= 0 && !(v & ~NP6X_MAC_BIOS_ALL));
}

/*
 * Shutdown hook (quiesce, steps described above fnp6x_quiesce): the values
 * written. MAC receive control: enable cleared, with bits 3:1 and 26:24
 * written 0 as at set-up (bit 24 reads 1 while the lane is up and must not
 * be written back), bit 31 and gigabit as found. MAC transmit control:
 * enable cleared, the rest as found. SERDES: the boot loader's tear-down
 * before a disk boot (clk_en 0, cmn_ctrl bits 1:0 cleared). Default: all
 * steps but the TCE counter base (left out of the kernel's memory).
 */
#define NP6X_QUIESCE_PHY		BIT(0)
#define NP6X_QUIESCE_MAC		BIT(1)
#define NP6X_QUIESCE_SERDES		BIT(2)
#define NP6X_QUIESCE_TCE		BIT(3)
#define NP6X_QUIESCE_TCC		BIT(4)
#define NP6X_QUIESCE_ALL		GENMASK(4, 0)
#define NP6X_QUIESCE_DEFAULT		(NP6X_QUIESCE_ALL & ~NP6X_QUIESCE_TCE)
#define NP6X_SDS_CLK_OFF		0

/*
 * Host TX credit controller (htx tcc_ctrl): the last
 * write of the vendor host interface set-up, (read & 0xffff8000) | 0x7c32:
 * timer 0x32 (9:0), psel 7 (12:10), en (13), tmo_en (14). The boot loader
 * leaves it off (0x0100000f). Read-back compared on bits 14:0.
 */
static inline u32 fnp6x_tcc_ctrl_on(u32 old)
{
	return (old & 0xffff8000) | 0x7c32;
}

static inline u32 fnp6x_mac_rx_off(u32 cur)
{
	return cur & (NP6X_MAC_RX_KEEP | BIT(31) | NP6X_MAC_RX_CTRL_GIGA);
}

static inline u32 fnp6x_mac_tx_off(u32 cur)
{
	return cur & ~NP6X_MAC_TX_CTRL_EN;
}

static inline u32 fnp6x_sds_cmn_off(u32 cur)
{
	return cur & ~(u32)3;
}

/* indirect PCS command: read (wr 0) or write of <data> to <reg> of <lane> */
static inline u32 fnp6x_pcs_cmd(unsigned int lane, unsigned int reg, int wr, u16 data)
{
	return FIELD_PREP(NP6X_PCS_ADDR, (lane & 3) << 5 | (reg & 0x1f)) | NP6X_PCS_START |
	       (wr ? NP6X_PCS_WRITE | FIELD_PREP(NP6X_PCS_DATA, data) : 0);
}

/*
 * QSGMII set-up of the four lanes of a PCS block (pcs_lan), values and order
 * observed for interoperability: per lane, control 0x1020 twice, link timer
 * 0x30d40 then 0x61a80 (registers 0x12/0x13), interface mode 0x0b (SGMII
 * framing, PHY-driven autonegotiation, gigabit); then per lane,
 * autonegotiation word 1 (SGMII) and control 0x1340 (autonegotiation on and
 * restarted, full duplex, gigabit). <mask>: the bits compared on read-back.
 * Control register: only loopback (14), autonegotiation enable (12), power
 * down (11) and isolate (10) are compared; reset (15) and restart (9)
 * self-clear, and the speed/duplex bits read fixed (0x1020 written reads
 * back 0x1140, the reset value: bits 8 and 6 at 1, bit 5 at 0). So the
 * control register cannot show that a write took effect; the link timer
 * low word, written 0x0d40 then 0x1a80, can: it is compared on 16 bits.
 * Link timer high word and interface mode: 5 bits; autonegotiation word:
 * bit 0 (SGMII) only.
 */
struct fnp6x_pcs_step {
	u8 reg;
	u16 val, mask;
};

#define NP6X_PCS_CTRL_RB_MASK		0x5c00

static const struct fnp6x_pcs_step fnp6x_qsgmii_lane_steps[] = {
	{ 0x00, 0x1020, NP6X_PCS_CTRL_RB_MASK },
	{ 0x00, 0x1020, NP6X_PCS_CTRL_RB_MASK },
	{ 0x12, 0x0d40, 0xffff },
	{ 0x13, 0x0003, 0x001f },
	{ 0x12, 0x1a80, 0xffff },
	{ 0x13, 0x0006, 0x001f },
	{ 0x14, 0x000b, 0x001f },
};

static const struct fnp6x_pcs_step fnp6x_qsgmii_an_steps[] = {
	{ 0x04, 0x0001, 0x0001 },
	{ 0x00, 0x1340, NP6X_PCS_CTRL_RB_MASK },
};

/*
 * SGMII lane of a port of its own (100F: dmz and mgmt), the state the boot
 * loader leaves on the mgmt lane: link timer 0x30d40 (registers 0x12/0x13),
 * interface mode 0x4b (low five bits compared: 0x0b, SGMII framing,
 * PHY-driven autonegotiation, gigabit), autonegotiation word 1 (SGMII),
 * then control 0x1340 (autonegotiation on and restarted). Verified writes.
 */
static const struct fnp6x_pcs_step fnp6x_sgmii_lane_steps[] = {
	{ 0x12, 0x0d40, 0xffff },
	{ 0x13, 0x0003, 0x001f },
	{ 0x14, 0x004b, 0x001f },
	{ 0x04, 0x0001, 0x0001 },
	{ 0x00, 0x1340, NP6X_PCS_CTRL_RB_MASK },
};

/* PCS lane registers read (read commands only) before the set-up, for the log */
static const u8 fnp6x_pcs_dump_regs[] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x12, 0x13, 0x14 };

/* PCS block and lane of a MAC port (ports 2..17: four lanes per block) */
static inline int fnp6x_pcs_of_port(const struct fnp6x_layout *l, unsigned int port,
				    unsigned int *blk, unsigned int *lane)
{
	if (port < 2 || port >= l->nr_macs || (port - 2) / 4 >= l->nr_pcs)
		return -1;
	*blk = (port - 2) / 4;
	*lane = (port - 2) % 4;
	return 0;
}

/*
 * PCS blocks to set up as QSGMII at probe: the blocks of the MAC ports
 * of <n> board ports <mac>[] picked by <mask>, but port 0 when <wan_sgmii>
 * (40F: wan on its own SGMII lane, set up at open). 40F (lan1-3, a) = block 0;
 * 80F = blocks 0, 1 and 2.
 */
static inline unsigned int fnp6x_qsgmii_blocks_of(const struct fnp6x_layout *l, const u8 *mac,
						  unsigned int n, unsigned int mask, int wan_sgmii)
{
	unsigned int i, blk, lane, b = 0;

	for (i = 0; i < n; i++)
		if ((mask & (1u << i)) && !(i == 0 && wan_sgmii) &&
		    !fnp6x_pcs_of_port(l, mac[i], &blk, &lane))
			b |= 1u << blk;
	return b;
}

/* lane reset register of PCS block <blk> in the SERDES top (+0x20 + 8 * blk) */
static inline u32 fnp6x_pcs_rst_reg(const struct fnp6x_layout *l, unsigned int blk)
{
	return l->serdes_top + 0x20 + 8 * blk;
}

/* ------------------------------------------- host TX path */

/*
 * Link (MAC port + 1) of a port tag (port + 1) << 4 inserted by the MAC
 * (rx_tag), 0 when the tag is not one: low nibble set, link 0 or past the
 * last MAC. Looked up before the LIF of the host tag: the boot loader
 * classifies every port to its LIF 0, the tag tells the real port.
 * 
 */
static inline unsigned int fnp6x_ptag_link(const struct fnp6x_layout *l, u16 ptag)
{
	unsigned int link = ptag >> 4;

	if (ptag & 0xf || link > l->nr_macs)	/* tag 0: link 0 */
		return 0;
	return link;
}

/*
 * Class of the LIF of the descriptor for the port tag of a received frame:
 * PORT, every LIF but the boot loader's, the pmdef LIF, the trunk and the
 * VS faces (a port LIF 64.., a board LIF, a LIF with no port behind it,
 * whose port tags are then all dropped): the LIF decides the port; SHARED,
 * the boot loader's LIF 0 (every port classified to it), the pmdef LIF 254
 * (a frame of any port that missed port_map, a QinQ frame: two 0x88a8
 * tags), and a LIF with no port behind it under rx_tag_nolif: the port tag
 * names the port; NOTAG, the trunk LIF and the LIFs of the VS faces: never
 * a port tag.
 */
enum { NP6X_RXL_PORT, NP6X_RXL_SHARED, NP6X_RXL_NOTAG };

/*
 * What is done with the first tag of a frame: NONE, no port tag TPID;
 * PULL, the tag of the port of the LIF (the MAC's), pulled out (one tag
 * only: a client tag behind it stays), the port by LIF; TAG, shared LIF,
 * the tag names the port, pulled out; DROP, a LIF of the PORT class with
 * no port behind it (<lif_link> 0) and a tag of the port form: no port to
 * deliver to; IGN, a tag not trusted for this class, not of the port tag
 * form, or on a port LIF not the tag of its port (a client tag, 0x88a8
 * S-tag or 0x8200 alike): left in the frame, the frame delivered intact to
 * the port of the LIF. <tlink> is the link of the tag (fnp6x_ptag_link, 0:
 * not one), <lif_link> the link of the port of a PORT LIF (0: none),
 * <tport> whether a board port has the link <tlink>. The TPID 0x88a8 names
 * a port on a shared LIF only with <ad> (it is also the TPID of a client
 * S-tag).
 */
enum { NP6X_RXT_NONE, NP6X_RXT_PULL, NP6X_RXT_TAG, NP6X_RXT_DROP, NP6X_RXT_IGN };

static inline unsigned int fnp6x_rx_ptag_act(unsigned int cls, u16 tpid, unsigned int tlink,
					     unsigned int lif_link, bool tport, bool ad)
{
	bool ad_tag = tpid == NP6X_PORT_TAG_TPID_AD;

	if (tpid != NP6X_PORT_TAG_TPID && !ad_tag)
		return NP6X_RXT_NONE;
	if (cls == NP6X_RXL_NOTAG)
		return NP6X_RXT_IGN;
	if (cls == NP6X_RXL_PORT) {
		if (tlink && tlink == lif_link)
			return NP6X_RXT_PULL;
		/* never a redirection: the port of the LIF, or none */
		return tlink && !lif_link ? NP6X_RXT_DROP : NP6X_RXT_IGN;
	}
	if (!tlink || !tport || (ad_tag && !ad))
		return NP6X_RXT_IGN;
	return NP6X_RXT_TAG;
}

/*
 * The pmdef LIF closed (a port MAC puts no tag of its own, fnp6x_rx_lif_cls
 * <untag>) has no port behind it: a frame there with a port tag TPID is
 * dropped whatever its tag (not of the port form included, IGN otherwise)
 * and counted with the other port tags dropped (np_rx_tag_bad). Any other
 * LIF keeps the action given.
 */
static inline unsigned int fnp6x_rx_ptag_closed(unsigned int act, unsigned int cls, bool lif_port,
						unsigned int lif)
{
	return act == NP6X_RXT_IGN && cls == NP6X_RXL_PORT && !lif_port && lif == NP6X_LIF_PMDEF ?
	       NP6X_RXT_DROP : act;
}

/*
 * Class of a LIF that is neither a port LIF, the trunk LIF nor a VS face,
 * <board> whether a board port has it. The boot loader's LIF 0 is shared
 * (0x88a8 under <ad> as given). The pmdef LIF takes the frames of every
 * port that missed port_map: there the port tag is the one the ingress MAC
 * puts at the head of every frame (rxtag, set at the open of the port), not
 * frame contents, so it names the port, 0x8200 and 0x88a8 alike; a client
 * tag behind it is never read. <untag>: the ingress MAC of a port no
 * longer puts its tag (rx_tag field cleared, a debug write): its frames
 * fall on the pmdef LIF untagged, a port tag there may be a client's, so
 * the LIF is of the PORT class (its port tags dropped) until that tag is
 * back. Any other LIF with no port behind it is of the PORT class unless
 * <nolif>.
 */
static inline unsigned int fnp6x_rx_lif_cls(unsigned int lif, bool board, bool nolif, bool untag, bool *ad)
{
	if (lif == NP6X_LIF_LOADER)
		return NP6X_RXL_SHARED;
	if (board)
		return NP6X_RXL_PORT;
	if (lif == NP6X_LIF_PMDEF && untag)
		return NP6X_RXL_PORT;
	if (lif == NP6X_LIF_PMDEF || nolif) {
		*ad = true;
		return NP6X_RXL_SHARED;
	}
	return NP6X_RXL_PORT;
}

/*
 * board port index of a port LIF (oid) of the host tag, -1 when the
 * LIF is not one. The port LIFs are 64.. in the order of the board ports,
 * one per port (40F: 64..68, 80F: 64..73, fnp6x_port_oid); the range is the
 * board's <nports>, not the five LIFs of the 40F debug writer: with 64..68
 * only, the 80F frames of internal4, internal5, internal6, a and b (oid
 * 69..73) found no port and were counted np_rx_unknown.
 * 
 */
#define NP6X_PORT_LIF0			64
static inline int fnp6x_plif_idx(unsigned int lif, unsigned int nports)
{
	return lif >= NP6X_PORT_LIF0 && lif - NP6X_PORT_LIF0 < nports ?
	       (int)(lif - NP6X_PORT_LIF0) : -1;
}

/*
 * Egress trunk config of a direct port as the stock firmware leaves it
 * (otrunk/trunkcfg, dump: 0x0bb80000 0x2ee for MTU 1500):
 * mtu_v4 = MTU (word 1 bits 30:17), mtu_v6 = MTU (word 1 bit 31 and word 2
 * bits 12:0, below), no member (base 9:0, count 15:10 and valid 16 at 0):
 * fnp6x_trunk_cfg_stock, after the field helpers.
 * The vendor trunk egress update clears the valid bit when the trunk
 * has no member.
 */
#define NP6X_TRUNK_CFG_VALID		BIT(16)
#define NP6X_TRUNK_CFG_MTU6		GENMASK(12, 0)

/*
 * IPv6 MTU of an egress trunk entry (wan_mtu6): field 76:63 =
 * word 1 bit 31 (bit 0 of the MTU) and word 2 bits 12:0 (bits 13:1);
 * mtu_v4 = word 1 bits 30:17 (trunkcfg).
 * The boot loader leaves trunk_cfg[0] (LIF 0, the host path of wan) at
 * 00000000 7fc00000 00000000 00000000: mtu_v4 0x3fe0, mtu_v6 0, and the
 * NP then sends every IPv6 frame of the host on wan with an atomic
 * fragment header; hwinit zeroes the whole table.
 */
#define NP6X_TRUNK_CFG_MTU6_LO		BIT(31)		/* word 1 */
#define NP6X_TRUNK_CFG_MTU6_MAX		0x3fff
#define NP6X_TRUNK_CFG_MTU6_MIN		1280		/* IPv6 minimum link MTU */
static inline unsigned int fnp6x_trunk_cfg_mtu6(const u32 *d)
{
	return (FIELD_GET(NP6X_TRUNK_CFG_MTU6, d[2]) << 1) | !!(d[1] & NP6X_TRUNK_CFG_MTU6_LO);
}

static inline unsigned int fnp6x_trunk_cfg_mtu4(const u32 *d)
{
	return (d[1] >> 17) & 0x3fff;
}

static inline void fnp6x_trunk_cfg_set_mtu6(u32 *d, unsigned int mtu)
{
	d[1] = (d[1] & ~NP6X_TRUNK_CFG_MTU6_LO) | (mtu & 1 ? NP6X_TRUNK_CFG_MTU6_LO : 0);
	d[2] = (d[2] & ~NP6X_TRUNK_CFG_MTU6) | FIELD_PREP(NP6X_TRUNK_CFG_MTU6, mtu >> 1);
}

/* wan_mtu6: 0 (left alone) or an IPv6 MTU the field holds */
static inline int fnp6x_wan_mtu6_ok(unsigned int mtu)
{
	return !mtu || (mtu >= NP6X_TRUNK_CFG_MTU6_MIN && mtu <= NP6X_TRUNK_CFG_MTU6_MAX);
}

/* mtu_v4 (bits 62:49 = word 1 bits 30:17) of an egress trunk entry (wan_mtu4) */
#define NP6X_TRUNK_CFG_MTU4		GENMASK(30, 17)
#define NP6X_TRUNK_CFG_MTU4_MIN		68		/* IPv4 minimum MTU */
#define NP6X_TRUNK_CFG_MTU_STOCK		0x3fe0		/* host trunks of the stock firmware */
static inline void fnp6x_trunk_cfg_set_mtu4(u32 *d, unsigned int mtu)
{
	d[1] = (d[1] & ~NP6X_TRUNK_CFG_MTU4) | FIELD_PREP(NP6X_TRUNK_CFG_MTU4, mtu);
}

/* wan_mtu4: 0 (left alone) or an IPv4 MTU the field holds */
static inline int fnp6x_wan_mtu4_ok(unsigned int mtu)
{
	return !mtu || (mtu >= NP6X_TRUNK_CFG_MTU4_MIN && mtu <= 0x3fff);
}

/*
 * Egress trunk entry of a direct port at an MTU (trunk_cfg 1): both MTU
 * fields exact (an odd MTU too), no member; MTU 1500 = 00000000 0bb80000
 * 000002ee 00000000, the entry of the stock firmware.
 */
static inline void fnp6x_trunk_cfg_stock(u32 *d, unsigned int mtu)
{
	d[0] = d[1] = d[2] = d[3] = 0;
	fnp6x_trunk_cfg_set_mtu4(d, mtu);
	fnp6x_trunk_cfg_set_mtu6(d, mtu);
}

/*
 * trunkcfg[255], the host queue trunk the VS face sends to with fwd_tgtp
 * 0xff: hwinit zeroes the whole
 * table (tz 0x6480 256 77) and the stock firmware writes it at its HIF init:
 * mask 0xf0007000 (word 0, meaning not decoded), base 9:0, num 15:10 (host
 * receive queues base..base+num-1), vld 16, mtu_v4 30:17 and mtu_v6 76:63 at
 * 0x3fe0. Form 1 (HIF init, ioctl B): base 0, num = nq; form 2 (ioctl A):
 * base 1, num = nq - 1. 77 bits are stored (word 2 bits 12:0, no word 3).
 */
#define NP6X_TR255_IDX			255
#define NP6X_TR255_MASK			0xf0007000u
#define NP6X_TR255_BASE			GENMASK(9, 0)
#define NP6X_TR255_NUM			GENMASK(15, 10)
#define NP6X_TR255_INIT			1	/* base 0, num nq */
#define NP6X_TR255_IOCTL_A		2	/* base 1, num nq - 1 */
#define NP6X_TR255_NQ_MAX		16	/* queues osw qena0 can open */
#define NP6X_TBL77_D2			GENMASK(12, 0)

/* swdev_tr255 (0 not written, 1 or 2) and swdev_tr255_num (1..16) accepted */
static inline int fnp6x_tr255_ok(unsigned int form, unsigned int nq)
{
	return form <= NP6X_TR255_IOCTL_A && nq >= 1 && nq <= NP6X_TR255_NQ_MAX;
}

static inline void fnp6x_tr255_entry(u32 *d, unsigned int form, unsigned int nq)
{
	unsigned int base = form == NP6X_TR255_IOCTL_A ? 1 : 0;
	unsigned int num = form == NP6X_TR255_IOCTL_A ? nq - 1 : nq;

	d[0] = NP6X_TR255_MASK;
	d[1] = FIELD_PREP(NP6X_TRUNK_CFG_MTU4, NP6X_TRUNK_CFG_MTU_STOCK) | NP6X_TRUNK_CFG_VALID |
	       FIELD_PREP(NP6X_TR255_NUM, num) | FIELD_PREP(NP6X_TR255_BASE, base);
	d[2] = 0;
	d[3] = 0;
	fnp6x_trunk_cfg_set_mtu6(d, NP6X_TRUNK_CFG_MTU_STOCK);
}

/* two entries of a 77-bit table equal on their stored bits */
static inline int fnp6x_tbl77_eq(const u32 *a, const u32 *b)
{
	return a[0] == b[0] && a[1] == b[1] && !((a[2] ^ b[2]) & NP6X_TBL77_D2);
}

/*
 * htx/tcc entry of a link, as the vendor host interface set-up writes them: entry 0 and
 * entry 33 = every one of the 18 MAC ports (0x3ffff), entry n (1..18) =
 * BIT(n - 1), the MAC port of link n; the descriptor link field is the
 * index (port + 1). Other indexes: 0 (not written).
 */
#define NP6X_TCC_ALL_IDX		33
static inline u32 fnp6x_tcc_mask(const struct fnp6x_layout *l, unsigned int idx)
{
	if (idx == 0 || idx == NP6X_TCC_ALL_IDX)
		return GENMASK(l->nr_macs - 1, 0);
	if (idx <= l->nr_macs)
		return BIT(idx - 1);
	return 0;
}

/*
 * xpx_qctlx of a port with qx_limit (18:12) = qx, htx_pbamax and the other
 * bits as found. The vendor host interface set-up sets 0x10 on all 18 ports
 * (bits 15:12 cleared, 18:16 = 1; 0x0001000c under the stock firmware).
 * qx 0: the word as found; above the field: the field maximum (0x7f).
 */
#define NP6X_PQ_QX_STOCK		0x10u
static inline u32 fnp6x_xpx_qctlx(u32 old, unsigned int qx)
{
	if (!qx)
		return old;
	if (qx > FIELD_MAX(NP6X_PQ_QX_LIMIT))
		qx = FIELD_MAX(NP6X_PQ_QX_LIMIT);
	return (old & ~NP6X_PQ_QX_LIMIT) | FIELD_PREP(NP6X_PQ_QX_LIMIT, qx);
}

/*
 * htx_pbamax (9:0) of xpx_qctlx, host transmit buffer limit of the
 * port (0xc under the loader and the stock firmware); 1 to 0x1ff, else (0 included) kept.
 */
#define NP6X_PQ_HTX_PBAMAX		GENMASK(9, 0)
static inline u32 fnp6x_xpx_qctlx_pba(u32 v, unsigned int pba)
{
	if (!pba || pba > 0x1ff)
		return v;
	return (v & ~NP6X_PQ_HTX_PBAMAX) | FIELD_PREP(NP6X_PQ_HTX_PBAMAX, pba);
}

/*
 * Source/target action of a LIF as the vendor LIF set-up writes it
 * (forward target 255, SSE lookup), against the loader's (target 1 = host
 * queue, direct) the driver keeps by default.
 */
#define NP6X_ACT_STOCK_W0			0x0ff00000
#define NP6X_ACT_STOCK_W1			0x00020040
#define NP6X_ACT_HOST_W0		0x00100000
#define NP6X_ACT_HOST_W1		0x00040080

/*
 * Read-only registers of the host TX path in the diag (dump
 * names): host TX entry, its queue to the switch, the switch output
 * queues, the egress header queue, drop counters. Plain reads.
 */
struct fnp6x_diag_reg {
	u32 off;
	const char *name;
};

static const struct fnp6x_diag_reg fnp6x_tx_diag_regs[] = {
	{ 0x14610, "htx icp_ctrl" }, { 0x14618, "htx slink_ctrl" },
	{ 0x14620, "htx act_ctrl" }, { 0x14628, "htx act_drop" },
	{ 0x14670, "htx dbg_txpci0" }, { 0x14678, "htx dbg_txpci1" },
	{ 0x14680, "htx dbg_txpci_cnt0" }, { 0x14688, "htx dbg_txpci_cnt1" },
	{ 0x14690, "htx dbg_act_drop" }, { 0x14698, "htx dbg_slink_drop" },
	{ 0x146a0, "htx dbg_tso_drop" }, { 0x146a8, "htx dbg_pbuf_write" },
	{ 0x146c0, "htx tcc_ctrl" }, { 0x146d0, "htx dbg_pbaccess" },
	{ 0x2600, "iswq qhtx0 wpcnt" }, { 0x2608, "iswq qhtx0 rpcnt" },
	{ 0x2080, "iswq qihp1 wpcnt" }, { 0x2088, "iswq qihp1 rpcnt" },
	{ 0x6000, "osw qsse0 wpcnt" }, { 0x6008, "osw qsse0 rpcnt" },
	{ 0x6208, "osw qena0" }, { 0x6278, "osw pba_num" },
	{ 0x6228, "osw dbg_sdbff" }, { 0x6248, "osw dbg_dspff" },
	{ 0x7380, "ehp qosw wpcnt" }, { 0x7388, "ehp qosw rpcnt" },
	{ 0x4700, "iswa fwd_dis_drop" }, { 0x4708, "iswa 1x_drop" },
	{ 0x4710, "iswa uc_miss_drop" }, { 0x4718, "iswa mc_miss_drop" },
	{ 0x4720, "iswa bc_miss_drop" }, { 0x4728, "iswa misc_err_drop" },
	{ 0x47e8, "iswa igr_dir_drop" }, { 0x47f0, "iswa ulink_err_cpu" },
	{ 0x47f8, "iswa ulink_err_drop" },
	/* host path of the egress switch, left at zero by a boot from the eMMC */
	{ 0x6270, "osw pba_ctl" }, { 0x67e8, "osw dsp_qctl" },
	{ 0x6800, "osw hrx_thr0" }, { 0x6808, "osw hrx_thr1" },
};

/*
 * Read-only registers of the source action and of the SSE input (lookup
 * state), in the diag and in debugfs sse:
 * the action stage (the action last applied: src_act 23:22, tgt_act
 * 21:20, pkt_act 19:18, states visited 17:0; act_out_act 27:26,
 * act_out_route 22) and the input queues of the SSE (from the iswa, and
 * qlblc). Plain reads. The action stage belongs to the internal virtual
 * switch (IVS) of the NP6XLite, not to the iswa (
 * ivs_mac_dsp_debug2, ivs_mac_act_debug0 of the stock dump).
 */
#define NP6X_IVS_DSP_DEBUG2		0x47c8
#define NP6X_IVS_ACT_DEBUG0		0x47d0
#define  NP6X_IVS_DBG_SRC_ACT		GENMASK(23, 22)
#define  NP6X_IVS_DBG_TGT_ACT		GENMASK(21, 20)
#define  NP6X_IVS_DBG_PKT_ACT		GENMASK(19, 18)
#define  NP6X_IVS_DBG_STATES		GENMASK(17, 0)
#define  NP6X_IVS_DBG_OUT_ACT		GENMASK(27, 26)
#define  NP6X_IVS_DBG_OUT_ROUTE		BIT(22)

static const struct fnp6x_diag_reg fnp6x_sse_dbg_regs[] = {
	{ NP6X_IVS_DSP_DEBUG2, "ivs mac_dsp_debug2" },
	{ NP6X_IVS_ACT_DEBUG0, "ivs mac_act_debug0" },
	{ 0xc000, "sse qisw0 wpcnt" }, { 0xc008, "sse qisw0 rpcnt" },
	{ 0xc100, "sse qlblc wpcnt" },
};

/* ------------------------------------------ port buffers, frame classes */

/*
 * Buffer limits of a MAC port, in its rx_tag register next to the port tag:
 * receive 21:12, transmit 31:22. The boot loader leaves 0x18 / 0x20 on the
 * lan ports; 0x24 / 0x100 is read on a working port under the stock
 * firmware. With 0x20, a burst of host frames is dropped between the egress
 * header stage and the port queue (147 frames missing,
 * as many TCP retransmissions). <tx>, <rx> 0: field kept.
 */
#define  NP6X_MAC_RX_PBA_MAX		GENMASK(21, 12)
#define  NP6X_MAC_TX_PBA_MAX		GENMASK(31, 22)
static inline u32 fnp6x_rx_tag_pba(u32 old, unsigned int tx, unsigned int rx)
{
	if (tx)
		old = (old & ~NP6X_MAC_TX_PBA_MAX) | FIELD_PREP(NP6X_MAC_TX_PBA_MAX, tx);
	if (rx)
		old = (old & ~NP6X_MAC_RX_PBA_MAX) | FIELD_PREP(NP6X_MAC_RX_PBA_MAX, rx);
	return old;
}

/* bits compared after the rx_tag write: port tag, and each limit that was set */
static inline u32 fnp6x_rx_tag_mask(unsigned int tx, unsigned int rx)
{
	return NP6X_MAC_RX_PORT_TAG | (tx ? NP6X_MAC_TX_PBA_MAX : 0) |
	       (rx ? NP6X_MAC_RX_PBA_MAX : 0);
}

/* class of an Ethernet frame (destination and type), for the counters */
#define NP6X_FC_BCAST			BIT(0)
#define NP6X_FC_MCAST			BIT(1)	/* group address, broadcast excluded */
#define NP6X_FC_IP4			BIT(2)
#define NP6X_FC_ARP			BIT(3)
#define NP6X_FC_IP6			BIT(4)
#define NP6X_FC_VLAN			BIT(5)
#define NP6X_ETH_IP6_OFF		14	/* IPv6 header of an untagged frame */
static inline unsigned int fnp6x_frame_class(const u8 *e, unsigned int len)
{
	unsigned int c = 0, o = 12, t;
	static const u8 bc[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

	if (len < 14)
		return 0;
	if (!memcmp(e, bc, 6))
		c |= NP6X_FC_BCAST;
	else if (e[0] & 1)
		c |= NP6X_FC_MCAST;
	t = e[o] << 8 | e[o + 1];
	if (t == 0x8100 && len >= 18) {
		c |= NP6X_FC_VLAN;
		o += 4;
		t = e[o] << 8 | e[o + 1];
	}
	if (t == 0x0800)
		c |= NP6X_FC_IP4;
	else if (t == 0x0806)
		c |= NP6X_FC_ARP;
	else if (t == 0x86dd)
		c |= NP6X_FC_IP6;
	return c;
}

/*
 * rxdump: copy of the first bytes of
 * a received frame <e> (<len> bytes, after the NP header) into <d>, at most
 * NP6X_RXW_LEN, both MAC addresses masked (00). The EtherType is read past
 * up to three tags (0x8100, 0x88a8, 0x9100 and the port tag 0x8200); an
 * ARP of Ethernet and IPv4 is copied with its two hardware addresses
 * masked too (the forged tagged frames of the tag tests are ARP); any
 * other frame that may carry a MAC address past its header is not copied
 * (0 returned): another ARP, IPv6 (neighbour discovery), LLDP, slow
 * protocols, EAPOL, 802.3 with a length (LLC: STP). Returns the bytes
 * copied.
 */
#define NP6X_RXW_LEN			64
#define NP6X_RXW_MAX			16	/* frames per rxdump command */
#define NP6X_RXW_ALL			0	/* rxdump filter: any port but wan found by its tag */
#define NP6X_RXW_NOWAN			(-1)	/* rxdump filter: any frame not delivered to wan */

/*
 * Whether rxdump logs a frame delivered to port <pidx> (-1: none, a frame
 * dropped), <wan> the index of wan, <by_tag> found by its port tag, under
 * the filter <flt>: a port index + 1, that port's frames and the drops only.
 */
static inline bool fnp6x_rxw_want(int flt, int pidx, int wan, bool by_tag)
{
	if (flt == NP6X_RXW_ALL)
		return !(by_tag && pidx == wan);
	if (flt == NP6X_RXW_NOWAN)
		return pidx != wan;
	return pidx < 0 || pidx + 1 == flt;
}
static inline unsigned int fnp6x_rxw_copy(u8 *d, const u8 *e, unsigned int len)
{
	unsigned int o = 12, n, t;

	if (len < 14)
		return 0;
	t = e[12] << 8 | e[13];
	while ((t == 0x8100 || t == 0x88a8 || t == 0x9100 || t == NP6X_PORT_TAG_TPID) &&
	       o < 24 && len >= o + 6) {
		o += 4;
		t = e[o] << 8 | e[o + 1];
	}
	if (t == 0x0806) {	/* ARP: htype 1, ptype 0x0800, hlen 6, plen 4 */
		const u8 *a = e + o + 2;

		if (len < o + 2 + 28 || a[0] || a[1] != 1 || a[2] != 0x08 || a[3] ||
		    a[4] != 6 || a[5] != 4)
			return 0;
	} else if (t < 0x0600 || t == 0x86dd || t == 0x88cc || t == 0x8809 || t == 0x888e) {
		return 0;
	}
	n = len < NP6X_RXW_LEN ? len : NP6X_RXW_LEN;
	memcpy(d, e, n);
	memset(d, 0, 12);
	if (t == 0x0806) {	/* sender and target hardware addresses, within the copy */
		unsigned int sha = o + 2 + 8, tha = o + 2 + 18, i;

		for (i = 0; i < 6; i++) {
			if (sha + i < n)
				d[sha + i] = 0;
			if (tha + i < n)
				d[tha + i] = 0;
		}
	}
	return n;
}

/*
 * ICMPv6 checksum of an IPv6 packet <p> of <len> bytes without extension
 * header: 1 correct, 0 wrong, -1 not ICMPv6 or truncated.
 */
static inline int fnp6x_icmp6_csum_ok(const u8 *p, unsigned int len)
{
	unsigned int plen, i;
	u32 s;

	if (len < 40 || (p[0] >> 4) != 6 || p[6] != 58)
		return -1;
	plen = p[4] << 8 | p[5];
	if (plen < 4 || 40 + plen > len)
		return -1;
	s = plen + 58;
	for (i = 8; i < 40; i += 2)		/* source and destination addresses */
		s += p[i] << 8 | p[i + 1];
	for (i = 0; i + 1 < plen; i += 2)
		s += p[40 + i] << 8 | p[41 + i];
	if (plen & 1)
		s += p[40 + plen - 1] << 8;
	while (s >> 16)
		s = (s & 0xffff) + (s >> 16);
	return s == 0xffff;
}

/* IPv6 address shown in a log: group (ff00::/8) or unique local (fc00::/7) only */
static inline int fnp6x_v6_addr_shown(const u8 *a)
{
	return a[0] == 0xff || (a[0] & 0xfe) == 0xfc;
}

/* frames sent toward a port queue and not counted in it (32-bit counters) */
static inline u32 fnp6x_pq_missing(u32 posted, u32 pq_now, u32 pq_base)
{
	return posted - (pq_now - pq_base);
}

/*
 * Port queue frame counters are 16 bits wide (0xf244
 * then 0x594b under load). Extended in software: sampled at least every
 * 65 535 frames, the 16-bit step since the last sample is added.
 */
static inline void fnp6x_ctr16_ext(u64 *acc, u32 *last, u32 now)
{
	*acc += (u16)((now & 0xffff) - (*last & 0xffff));
	*last = now & 0xffff;
}

/* ------------------------------------------- session engine (SSE), tests */

/*
 * Session search engine (SSE): the NP6Lite block of the FortiSOC3 moved
 * from +0x6000 to +0xC000, same registers, same 128-byte entry, same
 * commands (insert 1, delete 2), same hash formula but the fixed part of
 * hashmask (0x35e0); one more register, sengena (0xC608, six engines,
 * 0x3f under the stock firmware). Its tables are in host DDR above the
 * memory of Linux, by board (struct fnp6x_ddr below): 40F counters of
 * the TCE at 0x7C000000 (never touched here), PHT at 0x7D000000 (32 MiB,
 * 256 Ki buckets of 128 bytes), OFT at 0x7F000000 (16 MiB, 128 Ki), or
 * its wide window; 80F TCE 0xF0000000, PHT 0xF3000000 (128 MiB, 1 Mi
 * buckets), OFT 0xFB000000 (80 MiB, 640 Ki), as its stock firmware.
 * Driven by hand only, for the SSE set-up steps (and itp yid of the fabric commands,
 * behind its own parameter): see the sse_cmd parameter of np6xlite-core.c.
 */
#define NP6X_SSE_IRQCSR			0xc400
#define  NP6X_SSE_IRQ_STATUS		GENMASK(12, 3)
#define  NP6X_SSE_IRQ_EN		(BIT(28) | BIT(29))	/* cfg_masena0/1 */
#define NP6X_SSE_SRHCTL			0xc408
#define  NP6X_SSE_SRHCTL_INIT		0x00812101	/* ORed in by the stock init */
#define NP6X_SSE_PHTCONF		0xc410
#define NP6X_SSE_OFTCONF		0xc418
#define NP6X_SSE_OFTFREE		0xc420
#define NP6X_SSE_INSTOT			0xc438
#define NP6X_SSE_INSSUCC		0xc440
#define NP6X_SSE_DELTOT			0xc448
#define NP6X_SSE_DELSUCC		0xc450
#define NP6X_SSE_ENTTOT			0xc468
#define NP6X_SSE_SRHTOT			0xc470
#define NP6X_SSE_SRHHIT			0xc478
#define NP6X_SSE_HASHPRCTL		0xc488
#define NP6X_SSE_HASHMASK		0xc490
#define  NP6X_SSE_HASHMASK_FIXED	0x35e0
#define  NP6X_SSE_HASHMASK_DEF		0x35fc	/* a single bucket */
#define NP6X_SSE_ETMOTUNIT		0xc498
#define  NP6X_SSE_ETMOTUNIT_UNIT	GENMASK(27, 0)
#define  NP6X_SSE_ETMOTUNIT_STOCK		0x005b8d80	/* stock firmware value */
#define NP6X_SSE_ETMOCTL		0xc4a0
#define  NP6X_SSE_ETMO_CLK_EN		BIT(24)
#define NP6X_SSE_ETMOTIMER		0xc4a8	/* read only (debugfs ft) */
#define NP6X_SSE_MAPSEL0		0xc568
#define NP6X_SSE_MAPSEL1		0xc570
#define NP6X_SSE_FLUSHCTL		0xc580
#define  NP6X_SSE_FLUSH			BIT(0)
#define NP6X_SSE_AFDIS			0xc590	/* read only here */
#define NP6X_SSE_SENGENA		0xc608
#define  NP6X_SSE_SENGENA_ALL		0x3f
#define NP6X_SSE_DBG_KLCTRL		0xc660	/* key log, read only here */
#define NP6X_SSE_DBG_KLDW0		0xc668	/* dbg_kldw_0, read only */
#define NP6X_SSE_DUMP_FIRST		0xc400
#define NP6X_SSE_DUMP_LAST		0xc6b0	/* dbg_kldw_9 */

/*
 * DDR of the NP, by board: the window it is given (NP addresses), its TCE
 * counter base and the SSE tables. One NP6X_DDR() entry describes a board:
 * window, PHT, OFT, and whether the CPU reaches the window.
 *
 * Every board: the first 16 MiB of the window hold the TCE counters and
 * the tables of the other blocks, at fixed distances from the TCE base
 * (fnp6x_ddr_blk and the SA tables of np6xlite-ipsec.h); the PHT is a power
 * of two of buckets, the OFT any number; bases on 16 MiB (bits 31:24 of the
 * registers), everything below 4 GiB on the NP side (32-bit registers), at
 * most 1 Mi buckets a table (the most the stock firmware uses for the PHT,
 * the width of the OFT chaining is not known above). fnp6x_ddr_sane checks
 * all of it; registers, limits and defaults follow from the sizes.
 *
 * 40F (2 GiB): the 64 MiB above the memory of Linux, the CPU sees them at
 * the same address and the driver zeroes the tables itself. 80F (4 GiB):
 * the stock firmware gives the NP 0xF0000000-0xFFFFFFFF, where the CPU has
 * its peripherals: never mapped by the CPU, zeroed by the NP (mdbg preset,
 * as the stock firmware). Layout and sizes of the stock firmware.
 *
 * wide window of the 40F (and of the FortiWiFi 40F), the 160 MiB
 * layout of the NP6Lite of the 60E: TCE 0x76000000, OFT 0x77000000
 * (80 MiB, 640 Ki buckets), PHT 0x7C000000 (64 MiB, 512 Ki).
 * Only taken when the device tree keeps it out of System RAM
 * (fnp6x_ddr_pick), else the 64 MiB window.
 */
struct fnp6x_ddr {
	u64 lo, end;			/* window of the NP, end exclusive */
	u32 tce, pht, oft;		/* bases */
	u32 pht_size, oft_size;		/* bytes */
	bool cpu;			/* the CPU reaches the window at the same address */
};

#define NP6X_MIB			0x100000U
#define NP6X_DDR(_base, _mib, _pht, _pht_mib, _oft, _oft_mib, _cpu) {		\
	.lo = (_base), .end = (_base) + (u64)(_mib) * NP6X_MIB, .tce = (_base),	\
	.pht = (_pht), .pht_size = (_pht_mib) * NP6X_MIB,			\
	.oft = (_oft), .oft_size = (_oft_mib) * NP6X_MIB, .cpu = (_cpu),	\
}

static const struct fnp6x_ddr fnp6x_ddr_40f =
	NP6X_DDR(0x7c000000U, 64, 0x7d000000U, 32, 0x7f000000U, 16, true);
static const struct fnp6x_ddr fnp6x_ddr_40f_wide =
	NP6X_DDR(0x76000000U, 160, 0x7c000000U, 64, 0x77000000U, 80, true);
static const struct fnp6x_ddr fnp6x_ddr_80f =
	NP6X_DDR(0xf0000000U, 256, 0xf3000000U, 128, 0xfb000000U, 80, false);
/*
 * 100F: the stock firmware gives the NP 0xEAC00000-0xFFFFFFFF (TCE at the
 * base, PHT 128 MiB at 0xEC000000, OFT 152 MiB at 0xF4000000), above the
 * first bank of the RAM of Linux (0-0xE97FFFFF) and over peripherals of
 * the CPU: never mapped by the CPU, as on the 80F. Within it, the rules
 * above: the window starts at 0xEB000000, the first 16 MiB boundary, its
 * low 16 MiB (TCE and the other blocks) right below the PHT; the PHT at
 * its stock place; the OFT at its stock base, bounded to 128 MiB (1 Mi
 * buckets, NP6X_SSE_MAX_BUCKETS): its 1216 Ki buckets would exceed the
 * most a table is known to hold here.
 */
static const struct fnp6x_ddr fnp6x_ddr_100f =
	NP6X_DDR(0xeb000000U, 336, 0xec000000U, 128, 0xf4000000U, 128, false);

#define NP6X_SSE_BUCKET			128
#define NP6X_SSE_MIN_BUCKETS		1024
#define NP6X_SSE_MAX_BUCKETS		0x100000U	/* of a table, see above */
#define NP6X_DDR_LOW_LEN		0x01000000U	/* TCE and the other blocks */

/*
 * Blocks whose base register the boot loader leaves at a low address, the
 * memory of Linux: policer (TPE), IP tunnel (ipt) and CWO tunnel tables.
 * Nothing here uses them; their base is moved into the window of the NP
 * once the zone is zeroed (fnp6x_ddr_blocks), their configuration left as it
 * is (the policer stays off). Distances from the TCE base and sizes of the
 * stock 40F. @ent: entry size in 64-bit words in the low bits of the
 * register (ipt, cwo), 0 for a plain address.
 */
#define NP6X_TPE_BASE			0x10588
#define NP6X_TPE_LEN			0x00600000U	/* 393216 entries of 16 bytes */
#define NP6X_IPT_TUNINFO		0x94b0
#define NP6X_CWO_TUNINFO		0xb230

struct fnp6x_ddr_blk {
	const char *name;
	u32 off, len;
	u32 reg, ent;
};

#define NP6X_DDR_BLK_N			3
static const struct fnp6x_ddr_blk fnp6x_ddr_blks[NP6X_DDR_BLK_N] = {
	{ "TPE base", 0x00100000, NP6X_TPE_LEN, NP6X_TPE_BASE, 0 },
	{ "ipt base", 0x00700000, 0x00100000, NP6X_IPT_TUNINFO, 0x10 },
	{ "cwo base", 0x00e00000, 0x00200000, NP6X_CWO_TUNINFO, 0x10 },
};

static inline u32 fnp6x_ddr_blk_val(const struct fnp6x_ddr *d, const struct fnp6x_ddr_blk *b)
{
	return (d->tce + b->off) | b->ent;
}

/* [a, a + al) and [b, b + bl) overlap */
static inline int fnp6x_ddr_over(u64 a, u64 al, u64 b, u64 bl)
{
	return a < b + bl && b < a + al;
}

static inline int fnp6x_ddr_buckets_ok(u32 size)
{
	u32 n = size / NP6X_SSE_BUCKET;

	return !(size % NP6X_SSE_BUCKET) && n >= NP6X_SSE_MIN_BUCKETS && n <= NP6X_SSE_MAX_BUCKETS;
}

/* the rules of struct fnp6x_ddr above: window, alignment, sizes, no overlap */
static inline int fnp6x_ddr_sane(const struct fnp6x_ddr *d)
{
	return d->lo < d->end && d->end <= 0x100000000ULL &&
	       !(d->pht & 0xffffffU) && !(d->oft & 0xffffffU) && !(d->tce & 0xffffffU) &&
	       fnp6x_ddr_buckets_ok(d->pht_size) && fnp6x_ddr_buckets_ok(d->oft_size) &&
	       !(d->pht_size & (d->pht_size - 1)) &&
	       d->pht >= d->lo && d->pht + (u64)d->pht_size <= d->end &&
	       d->oft >= d->lo && d->oft + (u64)d->oft_size <= d->end &&
	       d->tce >= d->lo && d->tce + (u64)NP6X_DDR_LOW_LEN <= d->end &&
	       !fnp6x_ddr_over(d->pht, d->pht_size, d->oft, d->oft_size) &&
	       !fnp6x_ddr_over(d->tce, NP6X_DDR_LOW_LEN, d->pht, d->pht_size) &&
	       !fnp6x_ddr_over(d->tce, NP6X_DDR_LOW_LEN, d->oft, d->oft_size);
}

/* whether a part of NP addresses [a, a + len) falls in the PHT or the OFT */
static inline int fnp6x_ddr_in_tables(const struct fnp6x_ddr *d, u64 a, u64 len)
{
	return fnp6x_ddr_over(a, len, d->pht, d->pht_size) ||
	       fnp6x_ddr_over(a, len, d->oft, d->oft_size);
}

/* a limit of the module (0: off) within what the tables in force hold */
static inline u32 fnp6x_ddr_lim(u32 v, u32 cap)
{
	return v < cap ? v : cap;
}

/*
 * Entries held by @pht buckets (a power of two) and @oft chained buckets
 * when the OFT runs out, keys spread evenly: the largest n with
 * n - pht * (1 - (1 - 1 / pht)^n) <= oft. Fixed point, 31 bits.
 */
static inline u32 fnp6x_ddr_first_refusal(u32 pht, u32 oft)
{
	u32 lo = oft, hi = pht + oft;

	while (lo < hi) {
		u32 n = lo + (hi - lo + 1) / 2, e;
		u64 q = (1ULL << 31) - (1ULL << 31) / pht, r = 1ULL << 31;

		for (e = n; e; e >>= 1) {
			if (e & 1)
				r = (r * q + (1U << 30)) >> 31;
			q = (q * q + (1U << 30)) >> 31;
		}
		/* r: share of the PHT buckets left empty by n keys */
		if (n - pht + (u32)((r * pht) >> 31) <= oft)
			lo = n;
		else
			hi = n - 1;
	}
	return lo;
}

/*
 * Default of host_guard_flows for the tables in force: 15/16 of the first
 * refusal, to the nearest 32768 (40F wide window: 1048576).
 */
#define NP6X_GUARD_STEP			32768U

static inline u32 fnp6x_ddr_guard_def(u32 pht, u32 oft)
{
	u32 n = fnp6x_ddr_first_refusal(pht, oft);

	n -= n / 16;
	return n < 4 * NP6X_GUARD_STEP ? n :
	       (n + NP6X_GUARD_STEP / 2) / NP6X_GUARD_STEP * NP6X_GUARD_STEP;
}

/* tables above the 48 MiB of the first layout: indexes of the largest size */
#define NP6X_DDR_ENT_SMALL		393216U

static inline int fnp6x_ddr_big(u32 entries)
{
	return entries > NP6X_DDR_ENT_SMALL;
}

/*
 * Wide window, decision from what the probe found: 0 = taken, else why
 * not. @mode: ddr_wide (0 off, 1 checked, 2 whatever the policer base);
 * @ram: the window overlaps System RAM; @below: the MiB under it is
 * System RAM (the memory of this board really goes up to it); @tpe: base
 * of the policer as the boot loader left it, its whole table checked.
 */
enum fnp6x_wide_why {
	NP6X_WIDE_OK,
	NP6X_WIDE_OFF,
	NP6X_WIDE_LAYOUT,
	NP6X_WIDE_RAM,
	NP6X_WIDE_BELOW,
	NP6X_WIDE_TPE,
};

static inline enum fnp6x_wide_why fnp6x_wide_dec(const struct fnp6x_ddr *w, u32 mode, int ram,
						 int below, u32 tpe)
{
	if (!mode)
		return NP6X_WIDE_OFF;
	if (!fnp6x_ddr_sane(w))
		return NP6X_WIDE_LAYOUT;
	if (ram)
		return NP6X_WIDE_RAM;
	if (!below)
		return NP6X_WIDE_BELOW;
	if (mode != 2 && fnp6x_ddr_in_tables(w, tpe, NP6X_TPE_LEN))
		return NP6X_WIDE_TPE;
	return NP6X_WIDE_OK;
}

/*
 * Registers of the blocks of the NP that hold or bound a DDR base, read at
 * probe before any write and again by debugfs ddr. Plain registers only:
 * no indirect table window, no counter.
 */
struct fnp6x_ddr_reg {
	const char *name;
	u32 off;
};

static const struct fnp6x_ddr_reg fnp6x_ddr_regs[] = {
	{ "tce_base", 0xe3a8 }, { "tce_398", 0xe398 }, { "tce_390", 0xe390 },
	{ "tce_3a0", 0xe3a0 },
	{ "tpe_base", NP6X_TPE_BASE }, { "tpe_cfg", 0x10580 },
	{ "tpe_rfsh_end", 0x105d8 }, { "tpe_null_shaper", 0x105f0 }, { "tpe_610", 0x10610 },
	{ "ipt_tuninfo", NP6X_IPT_TUNINFO }, { "ipt_4c0", 0x94c0 }, { "ipt_4c8", 0x94c8 },
	{ "ips_ib_tuninfo", 0xd030 }, { "ips_ib_040", 0xd040 }, { "ips_ib_048", 0xd048 },
	{ "ips_ob_tuninfo", 0xd0b0 }, { "ips_ob_0c0", 0xd0c0 }, { "ips_ob_0c8", 0xd0c8 },
	{ "cwo_tuninfo", NP6X_CWO_TUNINFO }, { "cwo_stsctl", 0xb240 }, { "cwo_248", 0xb248 },
	{ "cwo_628", 0xb628 },
	{ "mse_800", 0xc800 }, { "mse_900", 0xc900 }, { "mse_phtbase", 0xc908 },
	{ "mse_phtsize", 0xc910 }, { "mse_oftbase", 0xc918 }, { "mse_oftsize", 0xc920 },
	{ "phtconf", NP6X_SSE_PHTCONF }, { "oftconf", NP6X_SSE_OFTCONF },
	{ "oftfree", NP6X_SSE_OFTFREE }, { "sse_428", 0xc428 }, { "sse_430", 0xc430 },
	{ "hashprctl", NP6X_SSE_HASHPRCTL }, { "hashmask", NP6X_SSE_HASHMASK },
};

#define NP6X_DDR_REG_N	(sizeof(fnp6x_ddr_regs) / sizeof(fnp6x_ddr_regs[0]))

/*
 * mdbg memory preset of the NP (stock memory preset): a 128-byte
 * pattern in the swdata QWA (16 lines of two words), dat_ctrl set for a
 * write of <lines> 128-byte lines per command, then for each chunk
 * mem_ctrl = 0x40000000 (op 0, write) followed by mem_addr = NP address,
 * mem_ctrl bit 31 polled.
 */
#define NP6X_MDBG_SWDATA		0x10800	/* QWA ctrl, data at +8, +0x10, +0x18 */
#define NP6X_MDBG_SWDATA_N		16
#define NP6X_MDBG_MEM_ADDR		0x10880
#define NP6X_MDBG_MEM_CTRL		0x10888
#define  NP6X_MDBG_MEM_WRITE		0x40000000U	/* op 0 in bits 30:3 */
#define  NP6X_MDBG_MEM_BUSY		BIT(31)
#define NP6X_MDBG_DAT_CTRL		0x10890
#define NP6X_MDBG_LINE			128
#define NP6X_MDBG_LINES_MAX		256

/* lines per command: the lowest power of two of size / 128 up to 128, else 256 */
static inline u32 fnp6x_mdbg_lines(u32 size)
{
	u32 n = size >> 7, b;

	for (b = 1; b <= 0x80; b <<= 1)
		if (n & b)
			return b;
	return NP6X_MDBG_LINES_MAX;
}

/* dat_ctrl: byte 0 = (v & 0x83) | 0x40, byte 1 = lines (0 for 256), bit 16 cleared */
static inline u32 fnp6x_mdbg_dat_ctrl(u32 v, u32 lines)
{
	return (v & 0xfffe0083U) | 0x40 | (lines == NP6X_MDBG_LINES_MAX ? 0 : lines << 8);
}

/* [base, base + size) is exactly the zone of one of fnp6x_ddr_blks */
static inline int fnp6x_ddr_blk_zone(const struct fnp6x_ddr *d, u64 base, u64 size)
{
	unsigned int i;

	for (i = 0; i < NP6X_DDR_BLK_N; i++)
		if (base == (u64)d->tce + fnp6x_ddr_blks[i].off && size == fnp6x_ddr_blks[i].len)
			return 1;
	return 0;
}

/* a preset: exactly the PHT, the OFT or the zone of a block of fnp6x_ddr_blks */
static inline int fnp6x_mdbg_zero_ok(const struct fnp6x_ddr *d, u64 base, u64 size)
{
	if (!fnp6x_ddr_sane(d) || (base | size) & (NP6X_MDBG_LINE - 1))
		return 0;
	return (base == d->pht && size == d->pht_size) ||
	       (base == d->oft && size == d->oft_size) || fnp6x_ddr_blk_zone(d, base, size);
}

/* the base registers of fnp6x_ddr_blks, armed by fnp6x_ddr_blocks only: the one value of each */
static inline int fnp6x_ddr_blk_wr_allowed(const struct fnp6x_ddr *d, u32 off, u32 val, int armed)
{
	unsigned int i;

	if (!armed || !fnp6x_ddr_sane(d))
		return 0;
	for (i = 0; i < NP6X_DDR_BLK_N; i++)
		if (off == fnp6x_ddr_blks[i].reg)
			return val == fnp6x_ddr_blk_val(d, &fnp6x_ddr_blks[i]);
	return 0;
}

/* tables and registers of the frame path in front of the SSE */
#define NP6X_ITP_PORT_MAP		0x1000	/* hashed table, 0x180 rows */
#define NP6X_ITP_PORT_MAP_N		0x180
#define NP6X_ITP_PM_NPTR		0x1200	/* its chain, 0x60 rows */
#define NP6X_ITP_PM_NPTR_N		0x60
#define NP6X_ITP_YID			0x1408
/*
 * TPID 0x88a8 of the internal tag of the fabric (0xa888: network order),
 * valid: the stock firmware value of the 40F (core_tagx/tagy and xpx
 * cfg_vlan_tpid are 0xa888 too), not the 0x8200 of the port tag toward the
 * host
 */
#define  NP6X_ITP_YID_FABRIC		0x0001a888
#define NP6X_ITP_PMDEF			0x1420
#define NP6X_IHP_L4			0x7180	/* L4 parse, by IP protocol */
#define NP6X_IHP_L4_N			0x100
#define NP6X_OSW_QSSE0			0x6000	/* ppdq of the queue toward the SSE, read only */

/* openings of the SSE guard (np->sse_ok), set only while a command runs */
#define NP6X_SSE_OK_CFG			BIT(0)	/* set-up: SSE configuration, ihp L4, itp reads */
#define NP6X_SSE_OK_FABRIC			BIT(1)	/* fabric: itp yid to the fabric TPID */
#define NP6X_SSE_OK_YID_BACK		BIT(2)	/* itp yid back to its saved value */
#define NP6X_SSE_OK_QENA		BIT(3)	/* with fabric, osw qena0 to the 16 queues (qena 1 only) */
#define NP6X_SSE_OK_ISWAMAC		BIT(4)	/* iswa_mac[0], the one entry of "iswamac 0 <mode>" */
#define NP6X_SSE_OK_IVS			BIT(5)	/* ivs_mac_ctrl, the one value of "ivs <0|1>" */
#define NP6X_SSE_OK_IVSX		BIT(6)	/* ivsosw/ivsflush: the one register and value of the write under way */

/*
 * MAC stage of the iswa: iswa_mac, a
 * linear table by LIF at 0x4400 (the 0x2400 of the NP6Lite), command and
 * data words as port_action. Entry (8 bytes, datal and datah): MAC 47:0
 * (datal, datah 15:0), promiscuous 48, bmproc 49, mac_vld 50 (datah bits
 * 16, 17, 18). Neither the boot loader of the 40F nor this driver writes
 * it at load (residue of the SRAM). Reads ("tbl iswamac") are read
 * commands of the SSE guard; the one write ("iswamac 0 <mode>") goes
 * through fnp6x_iswamac_wr_allowed only.
 */
#define NP6X_ISWA_MAC			0x4400
#define NP6X_ISWA_MAC_N			256
#define  NP6X_ISWA_MAC_HI		GENMASK(15, 0)	/* datah: MAC 47:32 */
#define  NP6X_ISWA_MAC_PROMISC		BIT(16)
#define  NP6X_ISWA_MAC_BMPROC		BIT(17)
#define  NP6X_ISWA_MAC_VLD		BIT(18)
#define  NP6X_ISWA_MAC_REST		GENMASK(31, 19)	/* datah above the entry */
#define NP6X_ISWA_MAC_LIF		0	/* the one entry written (LIF 0) */
#define NP6X_ISWA_MAC_WORDS		3	/* data words written: +8, +0x10, +0x18 */
/* mode 1: promiscuous only, MAC 0 (the iswa_mac[0] of the 60E boot loader) */
#define NP6X_ISWA_MAC_P_W1		0x00010000
/* mode 3: promiscuous, bmproc, mac_vld, MAC 0 (iswa_mac[254] of the stock firmware) */
#define NP6X_ISWA_MAC_STOCK_W1		0x00070000
/* registers of the MAC stage, read only (diag, debugfs sse) */
#define NP6X_ISWA_MAC_FILTER		0x4488
#define NP6X_ISWA_TGTACTEN		0x4490
#define NP6X_ISWA_DEBUG_TOP		0x4500
#define NP6X_ISWA_DEBUG_C0ENG		0x4508
#define NP6X_ISWA_IVS_MAC_CTRL		0x4618

/* modes of "iswamac 0 <mode>" */
#define NP6X_ISWAMAC_BACK		0	/* the saved entry back */
#define NP6X_ISWAMAC_PROMISC		1	/* promiscuous */
#define NP6X_ISWAMAC_STOCK		3	/* stock entry */

/* MAC stage of the iswa (second reading), read only: diag and debugfs sse */
static const struct fnp6x_diag_reg fnp6x_iswa_mac_regs[] = {
	{ NP6X_ISWA_MAC_FILTER, "iswa mac_filter" },
	{ NP6X_ISWA_TGTACTEN, "iswa tgtacten" },
	{ NP6X_ISWA_DEBUG_TOP, "iswa debug_top" },
	{ NP6X_ISWA_DEBUG_C0ENG, "iswa debug_c0eng" },
	{ NP6X_ISWA_IVS_MAC_CTRL, "iswa ivs_mac_ctrl" },
};

/*
 * Data words (+8, +0x10, +0x18) "iswamac <lif> <mode>" writes, in <w>; 0 =
 * refused. LIF 0 only; PROMISC {0, 0x00010000, 0}, STOCK {0, 0x00070000, 0}
 * (MAC 0 in both); BACK the saved words <saved> (NULL: nothing saved,
 * refused). Any other LIF or mode is refused.
 */
static inline int fnp6x_iswamac_w(u32 lif, u32 mode, const u32 *saved, u32 *w)
{
	if (lif != NP6X_ISWA_MAC_LIF)
		return 0;
	switch (mode) {
	case NP6X_ISWAMAC_BACK:
		if (!saved)
			return 0;
		w[0] = saved[0];
		w[1] = saved[1];
		w[2] = saved[2];
		return 1;
	case NP6X_ISWAMAC_PROMISC:
		w[1] = NP6X_ISWA_MAC_P_W1;
		break;
	case NP6X_ISWAMAC_STOCK:
		w[1] = NP6X_ISWA_MAC_STOCK_W1;
		break;
	default:
		return 0;
	}
	w[0] = 0;
	w[2] = 0;
	/* MAC 0, promiscuous set, nothing above the entry */
	if (w[1] & (NP6X_ISWA_MAC_HI | NP6X_ISWA_MAC_REST) || !(w[1] & NP6X_ISWA_MAC_PROMISC))
		return 0;
	return 1;
}

/*
 * The one write of iswa_mac: with NP6X_SSE_OK_CFG and NP6X_SSE_OK_ISWAMAC
 * (set by "iswamac 0 <mode>" around its write only), the three data words
 * (+8, +0x10, +0x18) to the words <w> the command decided, and the command
 * word to LIF 0 with bit 30. Nothing else of the table, never +0x20.
 */
static inline int fnp6x_iswamac_wr_allowed(u32 off, u32 val, unsigned int sse_ok, const u32 *w)
{
	const unsigned int need = NP6X_SSE_OK_CFG | NP6X_SSE_OK_ISWAMAC;

	if ((sse_ok & need) != need || !w)
		return 0;
	if (off == NP6X_ISWA_MAC)
		return val == (NP6X_ISWA_MAC_LIF | NP6X_TBL_CMD_WRITE);
	if (off > NP6X_ISWA_MAC && off <= NP6X_ISWA_MAC + 8 * NP6X_ISWA_MAC_WORDS && !(off & 7))
		return val == w[(off - NP6X_ISWA_MAC) / 8 - 1];
	return 0;
}

/* an iswa_mac entry as written (datal, datah) compared to its read back */
static inline int fnp6x_iswamac_same(const u32 *w, const u32 *r)
{
	return w[0] == r[0] && w[1] == r[1];
}

/*
 * MAC of an iswa_mac entry in either byte order (<mac> from bits 47:40 down
 * to 7:0, <rev> from bits 7:0 up): matched against the ports, never shown
 */
static inline void fnp6x_iswamac_mac(const u32 *d, u8 *mac, u8 *rev)
{
	u64 m = (u64)(d[1] & NP6X_ISWA_MAC_HI) << 32 | d[0];
	unsigned int i;

	for (i = 0; i < 6; i++) {
		mac[i] = (m >> (40 - 8 * i)) & 0xff;
		rev[i] = (m >> (8 * i)) & 0xff;
	}
}

/*
 * Internal virtual switch (IVS) of the NP6XLite:
 * the stock firmware sets it at every NP init (its NP init runs
 * the IVS init: 0x4750 <- 0, ivs_mac_ctrl |= 1, osw_ivs_mac_ctrl
 * |= 1, tout, timer, then the MAC table of the IVS flushed); neither the
 * boot loader of the 40F nor this driver does (ivs_mac_ctrl read 0).
 * Reads only, but for "ivs <0|1>": ivs_mac_ctrl.en set (1, sse_fabric, init
 * complete, en read 0, nothing saved) on the value read, or the saved
 * value back (0). (ivsosw and ivsflush):
 * "ivsosw <1|2|0>" (osw_ivs_mac_ctrl |= en, then |= lpbk_src_xlt_en,
 * two distinct steps, or the value read before the first back) and
 * "ivsflush" (the flush of the MAC table of the IVS by its management
 * command, as the stock flush: dati0/1, mgm_cmd only).
 * Nothing else of the IVS is ever written (0x4750, tout, timer never).
 */
#define NP6X_IVS_MAC_CTRL		0x4618
#define  NP6X_IVS_MAC_CTRL_EN		BIT(0)
#define NP6X_OSW_IVS_MAC_CTRL		0x6780
#define  NP6X_OSW_IVS_EN		BIT(0)		/* stock IVS init */
#define  NP6X_OSW_IVS_LPBK_XLT		BIT(16)		/* lpbk_src_xlt_en, stock loopback set-up */
/* management of the MAC table of the IVS (stock flush) */
#define NP6X_IVS_MGM_CMD		0x46c0
#define  NP6X_IVS_MGM_CLR		0x4		/* cmd 4: dati (0) written to the address */
#define  NP6X_IVS_MGM_START		BIT(16)
#define  NP6X_IVS_MGM_DONE		BIT(17)
#define  NP6X_IVS_MGM_ADDR_SHIFT	3
#define NP6X_IVS_MGM_DATI0		0x46e0
#define NP6X_IVS_MGM_DATI1		0x46e8
#define NP6X_IVS_FLUSH_N		0x1010		/* addresses 0..0xfff, then 0x1000..0x100f */
#define NP6X_IVS_MGM_POLLS		1000		/* reads of done per command, as the stock helper */
/* tables, read commands of the SSE guard only (data words: +8..+0x20) */
#define NP6X_IVS_MB			0x5480	/* iswp ivs_mb: members of a virtual switch */
#define NP6X_IVS_MB_N			32	/* bound not read: by LIF (hypothesis); 0 and 5 are read */
#define NP6X_IVS_MAC			0x5500	/* iswp ivs_mac ent_0 = iswp_ent, the table of the mgm command */
/* 
 * the QWA index of iswp_ent is
 * the mgm address, 0..0xfff (1024 sets x 4 ways) then 0x1000..0x100f, the
 * range of the stock dump and flush (the proc reader of FortiOS shows 1024
 * rows only; our scan of 1024 missed the entries posed at 1268 and 3804).
 */
#define NP6X_IVS_MAC_N			0x1010

/*
 * Switchdev of production (values W1, W4, W6..W9):
 * the IVS virtual switch vsid 0x48 with a host face. Pure functions, checked
 * off-test A srctgtact entry is
 * { d0 = datal, d1 = datah, 0, 0 }; fwd_tgtp = d0 bits 29:20.
 *  - face mode NONE: context + chain + members, no face;
 *  - CTX: srctgtact[72] (W1, face LIF of the VS, oid = vsid) and the context
 *    W7 with their fwd_tgtp toward the host, written before the members;
 *  - FULL: CTX + iswa_mac[72] (W4, MAC of the bridge), the hidden face LIF 74
 *    (iswa_mac W6 with the bridge MAC as step sc2 of an earlier image, srctgtact W9) at
 *    the head of the member chain (W8: 74, then the ports), mb_num + 1.
 * fwd_tgtp of the face: TGTP_HOST (1, the host LIF: the misses of step r reach
 * the host, hwinit 909R) or TGTP_TRUNK (0xff, FortiOS form: trunk 255, whose
 * trunkcfg[255] hwinit zeroes: written at the VS creation now,
 * swdev_tr255, fnp6x_tr255_entry). Not written (values not decoded, order 2-4): the host LIFs 0..nq-1, portcfg/prt2tr[72] and [74] (queue block); bridge-MAC entry (static FDB
 * entry of the bridge MAC) needs the insert command of iswp/ent whose target
 * field is not decoded: not written.
 */
/*
 * First LIF of the VS (vsid of the VS of the non VLAN form, then 3 LIFs per
 * VS of the VLAN form), per board, where the stock firmware puts its VS:
 * after the port LIFs 64.., two vlink LIFs and one trunk LIF, so
 * 64 + ports + 3 (40F: 0x48, VS 72, context 73, ring head 74; 80F: 0x4d,
 * VS 77, ring head 79, its vlinks at 74/75 and trunk at 76). Below the
 * LAG LIF of the driver (fnp6x_board.vs0, .vl_n). One NP per system: set
 * once at probe (fnp6x_vs_set) before any VS is written.
 */
/*
 * LIF plan of a board of <n> ports, after the stock firmware (256 LIFs, the
 * vsid 8 bits in the FDB key):
 *   64 .. 64 + n - 1		ports
 *   64 + n + 3 ..		VS, three LIFs each, the last vsid at most
 *				NP6X_VSID_LAST (the bound of the stock firmware)
 *   after the last VS ..	ids of the outbound SA with ipsec_out_xlt
 *   247 - n .. 246		trunks, one per port
 *   247 .. 255			reserved: 249..252 ipsec vifs, 253 and 255 host
 *				trunks, 254 default of the packet memory
 * 40F (5 ports): VS 72..200 (43), ids 201..241, trunks 242..246; 80F (10):
 * VS 77..199 (41), ids 200..236, trunks 237..246.
 */
#define NP6X_VSID_LAST		198u
#define NP6X_LIF_TRUNK_END	247u
#define NP6X_PLAN_VS0(n)	(64u + (n) + 3u)
#define NP6X_PLAN_VL_N(n)	((NP6X_VSID_LAST - NP6X_PLAN_VS0(n)) / 3u + 1u)
#define NP6X_PLAN_VS_END(n)	(NP6X_PLAN_VS0(n) + 3u * NP6X_PLAN_VL_N(n))
#define NP6X_PLAN_LAG0(n)	(NP6X_LIF_TRUNK_END - (n))
/* a plan of <n> ports that holds: VS after the ports, ids then trunks after the VS, all below 247 */
#define NP6X_PLAN_OK(n)		((n) >= 1u && NP6X_PLAN_VS0(n) >= 64u + (n) && \
				 NP6X_PLAN_VS0(n) <= NP6X_VSID_LAST && \
				 NP6X_PLAN_VS_END(n) - 3u <= NP6X_VSID_LAST && \
				 NP6X_PLAN_VS_END(n) < NP6X_PLAN_LAG0(n) && \
				 NP6X_PLAN_LAG0(n) + (n) == NP6X_LIF_TRUNK_END)
#define NP6X_VS0_40F		NP6X_PLAN_VS0(5u)
#define NP6X_VS0_80F		NP6X_PLAN_VS0(10u)
#define NP6X_SWDEV_VS_REF	NP6X_VS0_40F	/* the VS the swdev_xlt72/xlt74/p2tr74 values are given for */
static unsigned int fnp6x_vs0 = NP6X_VS0_40F;
#define NP6X_SWDEV_VSID		fnp6x_vs0		/* vsid of the VS */
#define NP6X_SWDEV_FACE		NP6X_SWDEV_VSID		/* 72: face LIF (oid = vsid) */
#define NP6X_SWDEV_CTX		(NP6X_SWDEV_VSID + 1)	/* 73: context of the VS */
#define NP6X_SWDEV_HID		(NP6X_SWDEV_VSID + 2)	/* 74: hidden face, head member */
/*
 * Members of a VS: every board port, wan (port 0, oid 64) included unless
 * swdev_wan is off, a bond of ports counting as one. The member chain lives
 * in ivs_mb (1024 entries, nptr, mb_base and mb_num 10 bits each): its
 * length is the board's, one slot for the hidden face plus one per member
 * (40F 1 + 5, 80F 1 + 10; 1 + 4 and 1 + 9 without the wan).
 * NP6X_SWDEV_MB_ARR and NP6X_SWDEV_CHAIN_ARR bound the arrays (largest
 * board); NP6X_SWDEV_MB_MAX and NP6X_SWDEV_CHAIN_MAX are the board's, set
 * with fnp6x_vs0 before any VS write.
 */
#define NP6X_SWDEV_MB_ARR	NP6X_NR_BOARD_PORTS_MAX
#define NP6X_SWDEV_CHAIN_ARR	(NP6X_SWDEV_MB_ARR + 1u)
static unsigned int fnp6x_mb_max = 4;			/* 40F: lan1..lan3/a (oid 65..68) */
#define NP6X_SWDEV_MB_MAX	fnp6x_mb_max
#define NP6X_SWDEV_CHAIN_MAX	(NP6X_SWDEV_MB_MAX + 1)	/* + LIF 74 */
#define NP6X_IVS_MB_DEPTH	1024u			/* entries of ivs_mb (zeroed whole at init) */
#define NP6X_SWDEV_T_SRCTGT	0x4000			/* iswa srctgtact (port_action) */
#define NP6X_SWDEV_T_ISWAMAC	0x4400			/* iswa_mac */
#define NP6X_SWDEV_FACE_NONE	0
#define NP6X_SWDEV_FACE_CTX	1
#define NP6X_SWDEV_FACE_FULL	2
#define NP6X_SWDEV_TGTP_HOST	1
#define NP6X_SWDEV_TGTP_TRUNK	0xff
#define NP6X_SWDEV_TGTP_SHIFT	20
#define NP6X_SWDEV_TGTP_MASK	(0x3ffu << NP6X_SWDEV_TGTP_SHIFT)
/* W7: bits 31:30 of the FortiOS context cff00004, fwd_tgtp 29:20, mb_num 9:0 (mb_base 0) */
#define NP6X_SWDEV_CTX_D0_BASE	0xc0000000u
#define NP6X_SWDEV_CTX_D1	0x000e003fu
/*
 * W9 member entry: fwd_tgtp vsid, src_act 3, tgt_act 1, lrn/rfh/fwd 1;
 * D0 is the form of the VS 0x48, its fwd_tgtp replaced by the VS of the
 * board (80F: 0x4d, as the stock firmware's members of its VS)
 */
#define NP6X_SWDEV_W9_D0	0x04800000u
#define NP6X_SWDEV_W9_D1	0x003a00c0u
/* W1 face entry: src_act 1, tgt_act 1 (fwd_tgtp: mode parameter) */
#define NP6X_SWDEV_W1_D1	0x00020040u
/* routed entry of a port LIF left by hwinit (909R, step r): restore fallback */
#define NP6X_SWDEV_ROUTED_D0	0x00100000u
#define NP6X_SWDEV_ROUTED_D1	0x00020040u
/* lrn/rfh/fwd of a srctgtact entry: bits 51/52/53 = d1 bits 19/20/21 */
#define NP6X_SWDEV_LRN_D1	BIT(19)
#define NP6X_SWDEV_RFH_D1	BIT(20)
#define NP6X_SWDEV_FWD_D1	BIT(21)
#define NP6X_SWDEV_BITS_D1	(NP6X_SWDEV_LRN_D1 | NP6X_SWDEV_RFH_D1 | NP6X_SWDEV_FWD_D1)
#define NP6X_SWDEV_MACFL	0x00070000u	/* iswa_mac d1: promiscuous, bmproc, mac_vld (48..50) */
/* STP states (= BR_STATE_* of linux/if_bridge.h, checked by the module) */
#define NP6X_STP_DISABLED	0
#define NP6X_STP_LISTENING	1
#define NP6X_STP_LEARNING	2
#define NP6X_STP_FORWARDING	3
#define NP6X_STP_BLOCKING	4
#define NP6X_SWDEV_FACE_OPS	12	/* face writes of the FULL mode: 7 of an earlier image, 5 of the host face of an earlier image */

struct fnp6x_swdev_op {
	u32 tbl, idx, w[4];
};

static inline int fnp6x_swdev_tgtp_ok(unsigned int t)
{
	return t == NP6X_SWDEV_TGTP_HOST || t == NP6X_SWDEV_TGTP_TRUNK;
}

/*
 * (V2): mode of the face taken at the VS
 * creation. With swdev_vlan (<vlan>) the VLAN form needs the hidden face
 * LIF 74 at the head of the chain (FULL), the host face of the bridge VLAN
 * (bridge-MAC entry toward LIF 74): a VS created in the mode CTX (the default swdev_face
 * 1) left the DUT unreachable on br0.<vid> (ivs_mb without slif 74, mb_num
 * 2, the FDB entry of the DUT toward LIF 1). <full> = swdev_vlan_full.
 */
static inline unsigned int fnp6x_swdev_mode_eff(unsigned int mode, int vlan, int full)
{
	return mode == NP6X_SWDEV_FACE_CTX && vlan && full ? NP6X_SWDEV_FACE_FULL : mode;
}

static inline int fnp6x_swdev_mode_ok(unsigned int m)
{
	return m <= NP6X_SWDEV_FACE_FULL;
}

static inline void fnp6x_swdev_w4(u32 *w, u32 d0, u32 d1)
{
	w[0] = d0;
	w[1] = d1;
	w[2] = w[3] = 0;
}

/* W7: context srctgtact[73], <nchain> entries in the chain, fwd_tgtp <tgtp> */
static inline void fnp6x_swdev_ctx_entry(u32 *w, unsigned int nchain, unsigned int tgtp)
{
	fnp6x_swdev_w4(w, NP6X_SWDEV_CTX_D0_BASE | (tgtp & 0x3ff) << NP6X_SWDEV_TGTP_SHIFT |
			  (nchain & 0x3ff), NP6X_SWDEV_CTX_D1);
}

/* W1: srctgtact[72], the face LIF, fwd_tgtp <tgtp> */
static inline void fnp6x_swdev_face_entry(u32 *w, unsigned int tgtp)
{
	fnp6x_swdev_w4(w, (tgtp & 0x3ff) << NP6X_SWDEV_TGTP_SHIFT, NP6X_SWDEV_W1_D1);
}

/*
 * lrn/rfh/fwd of a member for a bridge STP state, as the vendor STP state set-up
 * forwarding: rfh, lrn, fwd; learning: rfh,
 * lrn, blocked (fwd 0); listening, blocking, disabled: none [disabled: hyp.,
 * FortiOS state 0 forwards]. lrn also needs the bridge flag <learning>.
 */
static inline u32 fnp6x_swdev_stp_bits(unsigned int state, int learning)
{
	u32 b;

	switch (state) {
	case NP6X_STP_FORWARDING:
		b = NP6X_SWDEV_LRN_D1 | NP6X_SWDEV_RFH_D1 | NP6X_SWDEV_FWD_D1;
		break;
	case NP6X_STP_LEARNING:
		b = NP6X_SWDEV_LRN_D1 | NP6X_SWDEV_RFH_D1;
		break;
	default:
		return 0;
	}
	return learning ? b : b & ~NP6X_SWDEV_LRN_D1;
}

/* W9 of a member (and of LIF 74) for an STP state and the learning flag */
static inline void fnp6x_swdev_member_entry(u32 *w, unsigned int state, int learning)
{
	fnp6x_swdev_w4(w, (NP6X_SWDEV_W9_D0 & ~NP6X_SWDEV_TGTP_MASK) |
			  (NP6X_SWDEV_VSID & 0x3ffu) << NP6X_SWDEV_TGTP_SHIFT,
		       (NP6X_SWDEV_W9_D1 & ~NP6X_SWDEV_BITS_D1) | fnp6x_swdev_stp_bits(state, learning));
}

/* W8 ivs_mb[k]: { slif 9:0 = <lif>, svid 21:10 = 0, nptr 31:22 = k + 1 } */
static inline u32 fnp6x_swdev_ivs_mb(unsigned int k, unsigned int lif)
{
	return (u32)(k + 1) << 22 | (lif & 0x3ff);
}

/* the chain of the VS: LIF 74 first in FULL mode, then the <n> members; its length */
static inline unsigned int fnp6x_swdev_chain(u8 *lifs, const u8 *mb, unsigned int n,
					     unsigned int mode)
{
	unsigned int k = 0, i;

	if (mode == NP6X_SWDEV_FACE_FULL)
		lifs[k++] = NP6X_SWDEV_HID;
	for (i = 0; i < n && i < NP6X_SWDEV_MB_MAX; i++)
		lifs[k++] = mb[i];
	return k;
}

/*
 * The chain is the flood list of the VS: a member the bridge does not
 * forward on (STP state other than forwarding: bit i of <fwd> clear for
 * mb[i]) is left out of it, as the bridge sends nothing to such a port.
 * Without the head LIF 74 (face modes 0 and 1), a chain left empty by the
 * states is written whole (the bits of its entries still stop what it
 * receives): an empty chain is never written.
 */
static inline unsigned int fnp6x_swdev_chain_fwd(u8 *lifs, const u8 *mb, unsigned int n,
						 unsigned int mode, u32 fwd)
{
	unsigned int k = 0, i;

	if (mode == NP6X_SWDEV_FACE_FULL)
		lifs[k++] = NP6X_SWDEV_HID;
	for (i = 0; i < n && i < NP6X_SWDEV_MB_MAX; i++)
		if (fwd & BIT(i))
			lifs[k++] = mb[i];
	if (!k)
		return fnp6x_swdev_chain(lifs, mb, n, mode);
	return k;
}

/* the port forwards (out of the chain otherwise) / learns in an STP state */
static inline int fnp6x_stp_fwd(unsigned int state)
{
	return state == NP6X_STP_FORWARDING;
}

static inline int fnp6x_stp_learns(unsigned int state)
{
	return state == NP6X_STP_FORWARDING || state == NP6X_STP_LEARNING;
}

/*
 * Bridge port flags and the VS: the IVS applies learning only. A port
 * whose flags ask for more (isolation, lock, MAB, hairpin, flood turned
 * off, ARP/ND suppression, multicast to unicast, VLAN tunnel) is never a
 * member: it stays routed and the bridge applies them in software. A
 * member whose flags would change that way is refused (-EINVAL): taking
 * it out of the VS there is left to a move out of the bridge.
 */
#define NP6X_BRF_SET_BAD	(BR_HAIRPIN_MODE | BR_ISOLATED | BR_PORT_LOCKED | BR_PORT_MAB | \
				 BR_MULTICAST_TO_UNICAST | BR_PROXYARP | BR_PROXYARP_WIFI | \
				 BR_NEIGH_SUPPRESS | BR_NEIGH_VLAN_SUPPRESS | BR_VLAN_TUNNEL)
#define NP6X_BRF_CLR_BAD	(BR_FLOOD | BR_MCAST_FLOOD | BR_BCAST_FLOOD)
#define NP6X_BRF_ALL		(NP6X_BRF_SET_BAD | NP6X_BRF_CLR_BAD)

static inline int fnp6x_brf_ok(unsigned long f)
{
	return !(f & NP6X_BRF_SET_BAD) && (f & NP6X_BRF_CLR_BAD) == NP6X_BRF_CLR_BAD;
}

/*
 * PRE_BRIDGE_FLAGS of a port (or of the bond of the trunk) whose flags are
 * <cur>, asked <val> under <mask>: not a member (<in_vs> 0), -EOPNOTSUPP
 * (the bridge applies them in software); a member, 0 if the flags it
 * would have still suit the VS, else -EINVAL (refused).
 */
static inline int fnp6x_brf_pre(int in_vs, unsigned long cur, unsigned long val,
				unsigned long mask)
{
	if (!in_vs)
		return -EOPNOTSUPP;
	return fnp6x_brf_ok((cur & ~mask) | (val & mask)) ? 0 : -EINVAL;
}

/* (lag 3) prt2tr of the board port <pi> is the trunk: the bond receives on it (<rxm>) */
static inline int fnp6x_lag_p2t_want(u32 rxm, unsigned int pi)
{
	return pi < 32 && !!(rxm & BIT(pi));
}

/* iswa_mac entry: MAC byte 0 at bits 7:0, flags promiscuous, bmproc, mac_vld */
static inline void fnp6x_swdev_iswamac(u32 *w, const u8 *mac)
{
	fnp6x_swdev_w4(w, mac[0] | mac[1] << 8 | mac[2] << 16 | (u32)mac[3] << 24,
		       (mac[4] | mac[5] << 8) | NP6X_SWDEV_MACFL);
}

/*
 * (rows 5 and 7): the queue block
 * of the faces. otrunk_portcfg (0x6500, 57 bits) = { src_mac 47:0 (byte 0 on
 * the wire at bits 7:0, as iswa_mac), sublink 54:48, link_id 56:55 }:
 * FortiOS portcfg[72] = MAC of the bridge, link_id 2, and portcfg[74] = MAC
 * of LIF 74, link_id 2; otrunk_prt2tr (0x6600) =
 * { trunk_id 9:0 }: prt2tr[72] = 0x48.
 */
#define NP6X_SWDEV_T_PORTCFG	0x6500			/* otrunk_portcfg (tbl_lif_cfg) */
#define NP6X_SWDEV_T_PRT2TR	0x6600			/* otrunk_prt2tr (tbl_port_trunk) */
#define NP6X_SWDEV_LINK_HOST	2			/* link_id of the faces 72 and 74 */
#define NP6X_SWDEV_LINK_SHIFT	23			/* bits 56:55 = datah 24:23 */
#define NP6X_SWDEV_TRUNK	NP6X_SWDEV_VSID		/* prt2tr[72] = 0x48 */
#define NP6X_SWDEV_PCFG_72	BIT(0)			/* swdev_pcfg: portcfg[72] + prt2tr[72] */
#define NP6X_SWDEV_PCFG_74	BIT(1)			/* swdev_pcfg: portcfg[74] (FULL mode) */
#define NP6X_SWDEV_PCFG_ALL	(NP6X_SWDEV_PCFG_72 | NP6X_SWDEV_PCFG_74)

static inline void fnp6x_swdev_portcfg(u32 *w, const u8 *mac, unsigned int link)
{
	fnp6x_swdev_w4(w, mac[0] | mac[1] << 8 | mac[2] << 16 | (u32)mac[3] << 24,
		       (mac[4] | mac[5] << 8) | (link & 3) << NP6X_SWDEV_LINK_SHIFT);
}

static inline void fnp6x_swdev_prt2tr(u32 *w, unsigned int trunk)
{
	fnp6x_swdev_w4(w, trunk & 0x3ff, 0);
}

/*
 * MAC of the hidden face LIF 74 (iswa_mac[74], portcfg[74]), from the MAC
 * of the bridge <br> (swdev_hid_mac): FortiOS gives LIF 74 a MAC of its own,
 * distinct from the bridge's (row 7). 0: the bridge MAC;
 * 1 (default): the bridge MAC + 0x11 on its 24 low bits, the offset
 * read between the MAC of "lan" and the MAC of LIF 74 on FortiOS (one
 * reading); 2: the bridge MAC with the
 * locally administered bit (byte 0 bit 1) flipped. Another value: 0.
 */
#define NP6X_SWDEV_HID_BR	0
#define NP6X_SWDEV_HID_STOCK	1
#define NP6X_SWDEV_HID_LA	2
#define NP6X_SWDEV_HID_OFF	0x11u
static inline void fnp6x_swdev_hid_mac(u8 *out, const u8 *br, unsigned int how)
{
	u32 nic;

	memcpy(out, br, 6);
	if (how == NP6X_SWDEV_HID_STOCK) {
		nic = ((u32)br[3] << 16 | br[4] << 8 | br[5]) + NP6X_SWDEV_HID_OFF;
		out[3] = (nic >> 16) & 0xff;
		out[4] = (nic >> 8) & 0xff;
		out[5] = nic & 0xff;
	} else if (how == NP6X_SWDEV_HID_LA) {
		out[0] ^= 0x02;
	}
}

/*
 * The face writes, before the context and the members
 * (3/4/5 for LIF 72, then 7 for LIF 74): CTX:
 * srctgtact[72] W1, then with NP6X_SWDEV_PCFG_72 portcfg[72] (<mac>, link_id
 * 2) and prt2tr[72] (0x48); FULL: iswa_mac[72] W4 first, the same, then
 * iswa_mac[74] W6 (<hid>), srctgtact[74] W9 (forwarding), and with
 * NP6X_SWDEV_PCFG_74 portcfg[74] (<hid>, link_id 2). <mac> = MAC of the
 * bridge, <hid> = MAC of LIF 74 (fnp6x_swdev_hid_mac). The teardown restores
 * them in reverse order. Count of writes (0 for NONE or a bad mode / tgtp).
 */
/* W9 form for the hidden face of VS <vsid> (fwd_tgtp = vsid; 0x48: W9 itself) */
static inline void fnp6x_swdev_member_entry_v(u32 *w, unsigned int vsid, unsigned int state,
					      int learning)
{
	fnp6x_swdev_member_entry(w, state, learning);
	w[0] = (w[0] & ~NP6X_SWDEV_TGTP_MASK) | (vsid & 0x3ff) << NP6X_SWDEV_TGTP_SHIFT;
}

/*
 * the host
 * face entries FortiOS has under its VS did not write, behind
 * swdev_face_fix (bits NP6X_SWDEV_FX_*; 0 = the plan):
 *  XLT  osw_lpbk_xlt_slif (QWA 0x6700, 8 bits in datal, written at the VS
 *       creation): [74] = 0x48 then [72] = 0x4a, the loopback
 *       translation lpbk_src_xlt_en (0x6780 bit 16, row 1) already enables;
 *  P2TR prt2tr[74] = 0x4a (pattern trunk_id = oid, as prt2tr[77] = 0x4d);
 *  TRK  trunkcfg[74] then [72] = (0, 0x0bb80000, 0x2ee, 0) (mtu 0x5dc, vld 0,
 *       per-LIF writer), 77 bits compared;
 *  MFLT 0x4488 (iswa mac_filter) |= bit 15 (stock loopback set-up): a
 *       register, written beside the plan (fnp6x_swdev_mflt_v); off by default.
 * The values are those of the RE for the VS 0x48, test parameters
 * (swdev_xlt72, swdev_xlt74, swdev_p2tr74, swdev_trk_w0..2) until the
 * FortiOS confirms them; the VS 0x48 + 3k of an earlier image gets them
 * shifted by 3k (LIF values: xlt, prt2tr) [hyp.], the trunkcfg words as they
 * are. FULL mode only (LIF 74 exists in it only), after the entries,
 * in the stock order.
 */
#define NP6X_SWDEV_T_LPBK	0x6700			/* osw_lpbk_xlt_slif (QWA, 8 bits) */
#define NP6X_SWDEV_T_TRUNKCFG	0x6480			/* otrunk trunkcfg (tbl_trunk_cfg, 77 bits) */
#define NP6X_SWDEV_LPBK_MASK	0xffu
#define NP6X_SWDEV_FX_XLT	BIT(0)
#define NP6X_SWDEV_FX_P2TR	BIT(1)
#define NP6X_SWDEV_FX_TRK	BIT(2)
#define NP6X_SWDEV_FX_MFLT	BIT(3)
#define NP6X_SWDEV_FX_DEF	(NP6X_SWDEV_FX_XLT | NP6X_SWDEV_FX_P2TR | NP6X_SWDEV_FX_TRK)
#define NP6X_SWDEV_FX_ALL	(NP6X_SWDEV_FX_DEF | NP6X_SWDEV_FX_MFLT)
#define NP6X_SWDEV_XLT72	0x4au			/* osw_lpbk_xlt_slif[72] */
#define NP6X_SWDEV_XLT74	0x48u			/* osw_lpbk_xlt_slif[74] */
#define NP6X_SWDEV_P2TR74	0x4au			/* prt2tr[74] */
#define NP6X_SWDEV_TRK_W0	0u
#define NP6X_SWDEV_TRK_W1	0x0bb80000u
#define NP6X_SWDEV_TRK_W2	0x000002eeu
#define NP6X_SWDEV_MFLT_BIT	BIT(15)
#define NP6X_SWDEV_FX_OPS	5

struct fnp6x_swdev_fx {
	unsigned int fix;		/* NP6X_SWDEV_FX_* */
	u32 xlt72, xlt74, p2tr74;	/* values for the VS 0x48 */
	u32 trk[3];			/* trunkcfg words 0..2 (word 3 zero) */
};

/* the RE defaults with the bits <fix> */
static inline void fnp6x_swdev_fx_def(struct fnp6x_swdev_fx *fx, unsigned int fix)
{
	fx->fix = fix;
	fx->xlt72 = NP6X_SWDEV_XLT72;
	fx->xlt74 = NP6X_SWDEV_XLT74;
	fx->p2tr74 = NP6X_SWDEV_P2TR74;
	fx->trk[0] = NP6X_SWDEV_TRK_W0;
	fx->trk[1] = NP6X_SWDEV_TRK_W1;
	fx->trk[2] = NP6X_SWDEV_TRK_W2;
}

/* bits known; LIF values that stay in their field for the last VS (vs0 + 3 (nvs - 1)) */
static inline int fnp6x_swdev_fx_ok(const struct fnp6x_swdev_fx *fx, unsigned int nvs)
{
	unsigned int top = NP6X_SWDEV_VSID - NP6X_SWDEV_VS_REF + 3 * (nvs ? nvs - 1 : 0);

	return !(fx->fix & ~NP6X_SWDEV_FX_ALL) && fx->xlt72 + top <= NP6X_SWDEV_LPBK_MASK &&
	       fx->xlt74 + top <= NP6X_SWDEV_LPBK_MASK && fx->p2tr74 + top <= 0x3ff;
}

/* 0x4488 with bit 15 set from the value read <old> */
static inline u32 fnp6x_swdev_mflt_v(u32 old)
{
	return old | NP6X_SWDEV_MFLT_BIT;
}

/* a table entry read back equal to the one written: trunkcfg on its 77 bits, 0x6700 on its 8, else 128 */
static inline int fnp6x_swdev_tbl_eq(u32 tbl, const u32 *a, const u32 *b)
{
	if (tbl == NP6X_SWDEV_T_TRUNKCFG)
		return fnp6x_tbl77_eq(a, b);
	if (tbl == NP6X_SWDEV_T_LPBK)
		return !((a[0] ^ b[0]) & NP6X_SWDEV_LPBK_MASK);
	return !memcmp(a, b, 4 * sizeof(u32));
}

/* the host face entries of <fx> for the VS <vsid> (face vsid, hidden face vsid + 2), appended at <op>; count */
static inline unsigned int fnp6x_swdev_face_fx(struct fnp6x_swdev_op *op, unsigned int vsid,
					       const struct fnp6x_swdev_fx *fx)
{
	unsigned int n = 0, sh = vsid >= NP6X_SWDEV_VS_REF ? vsid - NP6X_SWDEV_VS_REF : 0, i;
	unsigned int face = vsid, hl = vsid + 2;

	if (!fx)
		return 0;
	if (fx->fix & NP6X_SWDEV_FX_XLT) {
		op[n].tbl = NP6X_SWDEV_T_LPBK;
		op[n].idx = hl;
		fnp6x_swdev_w4(op[n++].w, (fx->xlt74 + sh) & NP6X_SWDEV_LPBK_MASK, 0);
		op[n].tbl = NP6X_SWDEV_T_LPBK;
		op[n].idx = face;
		fnp6x_swdev_w4(op[n++].w, (fx->xlt72 + sh) & NP6X_SWDEV_LPBK_MASK, 0);
	}
	if (fx->fix & NP6X_SWDEV_FX_P2TR) {
		op[n].tbl = NP6X_SWDEV_T_PRT2TR;
		op[n].idx = hl;
		fnp6x_swdev_prt2tr(op[n++].w, fx->p2tr74 + sh);
	}
	if (fx->fix & NP6X_SWDEV_FX_TRK)
		for (i = 0; i < 2; i++) {
			op[n].tbl = NP6X_SWDEV_T_TRUNKCFG;
			op[n].idx = i ? face : hl;
			fnp6x_swdev_w4(op[n].w, fx->trk[0], fx->trk[1]);
			op[n].w[2] = fx->trk[2];
			op[n++].w[3] = 0;
		}
	return n;
}

/*
 * the face plan of the VS <vsid> (face LIF vsid, hidden face vsid + 2,
 * prt2tr[vsid] = vsid), the form of the VS 0x48 (R3: VS v200 =
 * 0x4b/76/77, srctgtact[77] = W9 with fwd_tgtp 0x4b); vsid 0x48 gives the
 * plan bit for bit (fnp6x_swdev_face_plan) with <fx> NULL; the
 * host face entries of <fx> (fnp6x_swdev_face_fx) appended in FULL mode.
 */
static inline unsigned int fnp6x_swdev_face_plan_v(struct fnp6x_swdev_op *op, unsigned int vsid,
						   unsigned int mode, unsigned int tgtp,
						   const u8 *mac, const u8 *hid, unsigned int pcfg,
						   const struct fnp6x_swdev_fx *fx)
{
	unsigned int n = 0, face = vsid, hl = vsid + 2;

	if (!fnp6x_swdev_mode_ok(mode) || !fnp6x_swdev_tgtp_ok(tgtp) || mode == NP6X_SWDEV_FACE_NONE)
		return 0;
	if (mode == NP6X_SWDEV_FACE_FULL) {
		op[n].tbl = NP6X_SWDEV_T_ISWAMAC;
		op[n].idx = face;
		fnp6x_swdev_iswamac(op[n++].w, mac);
	}
	op[n].tbl = NP6X_SWDEV_T_SRCTGT;
	op[n].idx = face;
	fnp6x_swdev_face_entry(op[n++].w, tgtp);
	if (pcfg & NP6X_SWDEV_PCFG_72) {
		op[n].tbl = NP6X_SWDEV_T_PORTCFG;
		op[n].idx = face;
		fnp6x_swdev_portcfg(op[n++].w, mac, NP6X_SWDEV_LINK_HOST);
		op[n].tbl = NP6X_SWDEV_T_PRT2TR;
		op[n].idx = face;
		fnp6x_swdev_prt2tr(op[n++].w, vsid);
	}
	if (mode == NP6X_SWDEV_FACE_FULL) {
		op[n].tbl = NP6X_SWDEV_T_ISWAMAC;
		op[n].idx = hl;
		fnp6x_swdev_iswamac(op[n++].w, hid);
		op[n].tbl = NP6X_SWDEV_T_SRCTGT;
		op[n].idx = hl;
		fnp6x_swdev_member_entry_v(op[n++].w, vsid, NP6X_STP_FORWARDING, 1);
		if (pcfg & NP6X_SWDEV_PCFG_74) {
			op[n].tbl = NP6X_SWDEV_T_PORTCFG;
			op[n].idx = hl;
			fnp6x_swdev_portcfg(op[n++].w, hid, NP6X_SWDEV_LINK_HOST);
		}
		n += fnp6x_swdev_face_fx(op + n, vsid, fx);
	}
	return n;
}

static inline unsigned int fnp6x_swdev_face_plan(struct fnp6x_swdev_op *op, unsigned int mode,
						 unsigned int tgtp, const u8 *mac, const u8 *hid,
						 unsigned int pcfg, const struct fnp6x_swdev_fx *fx)
{
	return fnp6x_swdev_face_plan_v(op, NP6X_SWDEV_VSID, mode, tgtp, mac, hid, pcfg, fx);
}

/*
 * An entry of iswp_ent:
 * d[0..3] = datal, datah, datax, datay. Age datal 15:0; target LIF datah
 * 15:8 with its mask 0xff in 7:0; vsid datax 23:16 with its mask 0xff in
 * 31:24; MAC M = datay | datax[15:0] << 32, little endian: the first byte
 * on the wire in M[7:0]. Valid = both masks 0xff (learned and static
 * entries alike).
 */
#define NP6X_ISWP_MASK			0xffu
struct fnp6x_iswp_ent {
	u8 mac[6];		/* wire order */
	u8 vsid, lif;
	u16 age;		/* QWA: datal 15:0; cmd 5: dato1 15:0 (flags, bit 6 valid) */
	u16 vlan;		/* cmd 5: VLAN field of the key (key0 23:8, 0xffff = none; form: 15:0); QWA: 0 */
	u16 vout;		/* cmd 5, HW data form: VID of output, dato0 21:10 (0 untagged); QWA form: 0 */
	bool valid;
	s8 kform, dform;	/* cmd 5: form of the key / data read (NP6X_IVS_FORM_*), -1 unknown; QWA: -1 */
};

static inline void fnp6x_iswp_ent_dec(const u32 *d, struct fnp6x_iswp_ent *e)
{
	u64 m = (u64)(d[2] & 0xffff) << 32 | d[3];
	unsigned int i;

	for (i = 0; i < 6; i++)
		e->mac[i] = (m >> (8 * i)) & 0xff;
	e->age = d[0] & 0xffff;
	e->vlan = 0;
	e->vout = 0;
	e->kform = -1;
	e->dform = -1;
	e->lif = (d[1] >> 8) & 0xff;
	e->vsid = (d[2] >> 16) & 0xff;
	e->valid = (d[1] & 0xff) == NP6X_ISWP_MASK && (d[2] >> 24) == NP6X_ISWP_MASK;
}

/* the entry of <mac> (wire order) in VS <vsid> toward <lif> (bridge-MAC entry check) */
static inline int fnp6x_iswp_ent_match(const u32 *d, const u8 *mac, unsigned int vsid,
				       unsigned int lif)
{
	struct fnp6x_iswp_ent e;

	fnp6x_iswp_ent_dec(d, &e);
	return e.valid && e.vsid == (vsid & 0xff) && e.lif == (lif & 0xff) && !memcmp(e.mac, mac, 6);
}

/* an iswp_ent entry of the VS: valid, vsid 0x48, LIF non zero */
static inline int fnp6x_swdev_fdb_ours(const u32 *d)
{
	struct fnp6x_iswp_ent e;

	fnp6x_iswp_ent_dec(d, &e);
	return e.valid && e.vsid == NP6X_SWDEV_VSID && e.lif;
}

/* bound of the scans of iswp_ent (swdev_scan_n): 1..NP6X_IVS_MAC_N, else all */
static inline unsigned int fnp6x_swdev_scan_n(unsigned int n)
{
	return n && n <= NP6X_IVS_MAC_N ? n : NP6X_IVS_MAC_N;
}

/*
 * A MAC for a shared log: the last two bytes on the wire only ("**:**:**:**:ab:cd"),
 * whole with <full> (swdev_scan_full, local display only). Length written.
 */
#define NP6X_MAC_STR			18
static inline int fnp6x_mac_str(char *b, size_t n, const u8 *mac, int full)
{
	if (full)
		return snprintf(b, n, "%02x:%02x:%02x:%02x:%02x:%02x",
				mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
	return snprintf(b, n, "**:**:**:**:%02x:%02x", mac[4], mac[5]);
}

/* a frame received on a LIF of the VS face (72, 73, 74) without a port tag */
static inline int fnp6x_swdev_rx_face(unsigned int lif)
{
	return lif >= NP6X_SWDEV_FACE && lif <= NP6X_SWDEV_HID;
}

/*
 * whether a frame of the face of a VLAN VS reaches the bridge device
 * with the VID of the VS, as the bridge does for its own device on the way up:
 * the tag goes off when the VID is untagged in the bridge's own VLAN entry
 * (VLAN filtering on, entry found); no entry or no filtering: the tag stays.
 */
static inline bool fnp6x_face_vid_tag(bool filt, int err, bool untagged)
{
	return !(filt && !err && untagged);
}

/*
 * Static FDB entries of the VS: the management command of the
 * MAC table of the IVS. Keys: key0 =
 * M[47:40] << 24 | vsid << 16 | vlan, key1 = M[39:8], key2 = M[7:0], M =
 * the MAC as a 48-bit number. <rev> 1 (swdev_fdb_rev, default)
 * = M little endian, the first byte on the wire in M[7:0]: key0 = mac[5]
 * << 24 | vsid << 16 | vlan16, key1 = mac[1..4], key2 = mac[0], bit for bit
 * the key of the stock insert; <rev> 0 =
 * the reflected order of an earlier image,
 * whose hash the data path never compares. vlan16 (key0 15:0,
 * swdev_fdb_vlan, 0 by default) is not stored in the entry: residue.5, swept in testing (debugfs swdev_look). Data: D = 0xff << 24 | LIF << 16 (low 16 bits 0: age /
 * flags not located, unknown (b)), dati0 = D >> 8 (LIF in 15:8, 0xff in
 * 23:16), dati1 = D. Command word: [2:0] op, [15:3] address, bit 16 start,
 * 17 done, 18 hit, [31:19] bucket returned. Insert = op 1 or 2 (2 = static
 * [hyp.], unknown (a)), mgm_sta read after (bit 0 = -2, bit 1 = -3 of the
 * stock insert); delete = lookup (op 0) then op 3 on the word read back
 * (address and bucket kept); every command is acknowledged by its word
 * read back with start and done cleared.
 */
#define NP6X_IVS_MGM_KEY0		0x46c8
#define NP6X_IVS_MGM_KEY1		0x46d0
#define NP6X_IVS_MGM_KEY2		0x46d8
#define NP6X_IVS_MGM_DATO0		0x46f0
#define NP6X_IVS_MGM_DATO1		0x46f8
#define NP6X_IVS_MGM_STA		0x47e0
#define  NP6X_IVS_MGM_STA_E2		BIT(0)		/* -2 of the stock insert */
#define  NP6X_IVS_MGM_STA_E3		BIT(1)		/* -3 */
#define  NP6X_IVS_MGM_HIT		BIT(18)
#define  NP6X_IVS_MGM_OP		0x7u
#define  NP6X_IVS_MGM_BKT_SHIFT		19
#define  NP6X_IVS_MGM_ADDR_MASK		0x1fffu		/* 13 bits, 8192 addresses */
#define NP6X_IVS_OP_LOOKUP		0
#define NP6X_IVS_OP_INS_DYN		1		/* [hyp.] dynamic */
#define NP6X_IVS_OP_INS_STATIC		2		/* [hyp.] static (stock firmware) */
#define NP6X_IVS_OP_DEL			3
#define NP6X_IVS_OP_READ		5
#define NP6X_SWDEV_FDB_DMASK		0xffu		/* D bits 31:24 beside the LIF (bridge-MAC entry) */
#define NP6X_SWDEV_FDB_MAX		16		/* static entries kept by the driver */

/* key0..key2 (k[0..2]) of <mac> (wire order) in VS <vsid>, VLAN <vlan> */
static inline void fnp6x_ivs_key(u32 *k, const u8 *mac, unsigned int vsid, unsigned int vlan,
				 int rev)
{
	u8 m[6];
	unsigned int i;

	for (i = 0; i < 6; i++)
		m[i] = rev ? mac[5 - i] : mac[i];
	k[0] = (u32)m[0] << 24 | (vsid & 0xff) << 16 | (vlan & 0xffff);
	k[1] = m[4] | m[3] << 8 | m[2] << 16 | (u32)m[1] << 24;
	k[2] = m[5];
}

/* dati0, dati1 of an entry toward <lif> (di[0..1]), the form */
static inline void fnp6x_ivs_dati(u32 *di, unsigned int lif)
{
	u32 d = NP6X_SWDEV_FDB_DMASK << 24 | (lif & 0xff) << 16;

	di[0] = d >> 8;
	di[1] = d;
}

/*
 * (/3 boots): the entries LEARNED by the IVS
 * itself, read by op 5, give the key and the data of the data path:
 *  key0 = M[47:40] << 24 | 0xff << 16 | 0xff << 8 | vsid (0x48), key1 and
 *  key2 as fnp6x_ivs_key rev 1 (equal bit for bit to ours), i.e. key0 =
 *  m << 24 | vlanfield << 8 | vsid with a 16-bit VLAN field in 23:8 whose
 *  value is 0xffff on a bridge without VLAN (lan1/lan2 untagged); the
 * key (vsid in 23:16, vlan16 in 15:0, after the stock
 *  insert code read) differs from it on
 *  key0 23:0 only (ref xor k0 = 0x00b7ff48 on every learned entry);
 *  dato0 = xx0000LL: LIF in 7:0, 23:8 zero, 31:24 changing from one read
 *  to the next (age or engine state, never written: 0 here); dato1 a small
 *  changing value (flags/age [hyp.], written 0 here).
 * [hyp.] (H to number) vlanfield = 0xffff means "no VLAN"; a VLAN-aware
 * bridge would put the 802.1Q VID there (
 * IVL, the VID in the key): prepared (swdev_fdb_vlan 1..0xfff in the HW
 * form), never used by default (VLAN entries refused by the driver).
 * Forms: NP6X_IVS_FORM_QO74 (0) = NP6X_IVS_FORM_HW (1) =
 * the form of the learned entries (default), and for the data
 * NP6X_IVS_DATI_MIX (2) = dati0 HW, dati1 (fallback on dati1 alone).
 */
#define NP6X_IVS_FORM_QO74		0
#define NP6X_IVS_FORM_HW		1
#define NP6X_IVS_DATI_MIX		2
#define NP6X_IVS_VLAN_NONE		0xffffu
#define NP6X_IVS_VID_MAX		0xfffu

static inline int fnp6x_ivs_kform_ok(unsigned int f)
{
	return f == NP6X_IVS_FORM_QO74 || f == NP6X_IVS_FORM_HW;
}

static inline int fnp6x_ivs_dform_ok(unsigned int f)
{
	return f <= NP6X_IVS_DATI_MIX;
}

/* VLAN field (key0 23:8) of the HW form: 0 = none (0xffff), else <vlan> (VID 1..0xfff, or a test value) */
static inline unsigned int fnp6x_ivs_vlanfield(unsigned int vlan)
{
	return vlan ? vlan & 0xffff : NP6X_IVS_VLAN_NONE;
}

/* key0..key2 of <mac> in the form <form>: HW = m << 24 | vlanfield << 8 | vsid, else fnp6x_ivs_key */
static inline void fnp6x_ivs_key_f(u32 *k, const u8 *mac, unsigned int vsid, unsigned int vlan,
				   int rev, unsigned int form)
{
	fnp6x_ivs_key(k, mac, vsid, 0, rev);
	if (form != NP6X_IVS_FORM_HW) {
		k[0] |= vlan & 0xffff;
		return;
	}
	k[0] = (k[0] & 0xff000000u) | fnp6x_ivs_vlanfield(vlan) << 8 | (vsid & 0xff);
}

/* dati0, dati1 toward <lif> in the form <form>: HW = LIF in dati0 7:0, dati1 0; MIX = dati0 HW, dati1 */
static inline void fnp6x_ivs_dati_f(u32 *di, unsigned int lif, unsigned int form)
{
	fnp6x_ivs_dati(di, lif);
	if (form == NP6X_IVS_FORM_QO74)
		return;
	di[0] = lif & 0xff;
	if (form == NP6X_IVS_FORM_HW)
		di[1] = 0;
}

/*
 * The QWA window iswp_ent (0x5500, 1024 lines) seen from the mgm address A
 * (4/4 entries x 3 boots): line (A >> 2) mod 1024.
 */
#define NP6X_IVS_QWA_N			1024u
static inline u32 fnp6x_ivs_qwa_idx(u32 a)
{
	return (a >> 2) & (NP6X_IVS_QWA_N - 1);
}

/*
 * VLAN-aware bridge of the IVS:
 * one VS per VID of the bridge, LIF
 * triplet vsid = 72 + 3k (face vsid, context srctgtact[vsid + 1], hidden face
 * vsid + 2, head of the ivs_mb chain of the VS), ivs_mb chain of the VS k at
 * mb_base k * NP6X_SWDEV_CHAIN_MAX (40F 5k: hidden face + 4 members, the slots 0..4 of the VS 0x48
 * of an earlier image for k = 0), membership by iswa_spvact (0x4080, PHT, key 22 bits
 * src_lif 9:0 | src_vlan 21:10, VID 0 = untagged), the member port in the
 * VLAN form of srctgtact (src_act 1, fwd_tgtp 0xff, R1b), the VID of
 * output in ivs_mb.svid of each member (0 = untagged) and in dati0 21:10 of
 * the FDB entries; the FDB key keeps the VLAN field 0xffff.
 */
#define NP6X_VL_VS_MAX			43u	/* array bound: the VS of the board with the fewest ports (40F 43, ivs_mb 0..257; 80F 41, 0..450) */
_Static_assert(NP6X_VL_VS_MAX <= 64, "VS: one bit each in the mask of fnp6x_ft_swr_vsid");
/* VS of the board (fnp6x_board.vl_n: its VS LIFs end below the trunks), set with fnp6x_vs0 */
static unsigned int fnp6x_vl_n = NP6X_VL_VS_MAX;
#define NP6X_VL_VSID(k)			(NP6X_SWDEV_VSID + 3u * (k))
#define NP6X_VL_MB_BASE(k)		(NP6X_SWDEV_CHAIN_MAX * (k))
/*
 * iswa_spvact: 384 lines of 4 banks, entry index = line * 4 + bank. The first
 * lines are the heads of the buckets, the others are chained after a full head
 * by the next line table at NP6X_SPV_NPT (one entry of 9 bits per line,
 * NP6X_SPV_NPT_END at the end of a chain). Heads and index mask: NP6X_SPV_PHTSIZE.
 */
#define NP6X_VL_SPV_LINES		384u
#define NP6X_VL_SPV_BANKS		4u
#define NP6X_VL_SPV_ROWS		(NP6X_VL_SPV_LINES * NP6X_VL_SPV_BANKS)
#define NP6X_VL_SPV_BKTS		32u	/* heads with the chains (stock firmware) */
#define NP6X_VL_SPV_BKTS_NC		256u	/* heads without them (reset value of the register) */
#define NP6X_SPV_NPT			0x4280
#define NP6X_SPV_NPT_END		0x1ffu
#define NP6X_VL_SPV_ENTV		BIT(24)	/* w2: entv (bit 88) */
#define NP6X_VL_SPV_ACT			(3u << 8)	/* w2: action 73:72 = 3 */
#define NP6X_VL_SPV_LRN			BIT(15)	/* w2: lrn 79, rfh 80, fwd 81 */
#define NP6X_VL_SPV_RFH			BIT(16)
#define NP6X_VL_SPV_FWD			BIT(17)
#define NP6X_VL_CTX_D1_TAG		0x0000003fu	/* context d1 once a member is tagged */
#define NP6X_VL_PORT_D0			0x0ff00000u	/* member port, VLAN form: fwd_tgtp 0xff */
#define NP6X_VL_PORT_D1			0x00020040u	/* src_act 1 (+ bit 49), lrn/rfh/fwd after STP */
#define NP6X_VL_PFWD_RFH		2u	/* swdev_vlan_pfwd 2 = form 0 with rfh (FortiOS d1 00120040) */
#define NP6X_VL_PFWD_PVID		3u	/* rfh + lrn on a PVID member, form 0 otherwise (default) */
#define NP6X_VL_PFWD_MAX		NP6X_VL_PFWD_PVID
#define NP6X_VL_SRCACT_MASK		0xc0u		/* d1 7:6 */

/* MAC of the hidden face of the VS k, from that of the VS 0 <mac>: + 3k on its last three bytes */
static inline void fnp6x_vl_hid_mac(u8 *mac, unsigned int k)
{
	u32 nic = ((u32)mac[3] << 16 | mac[4] << 8 | mac[5]) + 3 * k;

	mac[3] = (nic >> 16) & 0xff;
	mac[4] = (nic >> 8) & 0xff;
	mac[5] = nic & 0xff;
}

/*
 * bucket hash of iswa_spvact (our reimplementation, validated
 * 7/7 on): h = 0xffff; for each byte b of the 24-bit key, high first:
 * h = (h >> 8 & 0xff) | h << 8; w = b ^ h; w ^= (w >> 4) & 0xf;
 * w ^= w << 12; h = w ^ ((w & 0xff) << 5). Bucket: fnp6x_spvt_bkt.
 */
static inline u32 fnp6x_vl_hash(u32 key)
{
	u32 h = 0xffff, w;
	int i;

	for (i = 2; i >= 0; i--) {
		h = ((h >> 8) & 0xff) | (h << 8);
		w = ((key >> (8 * i)) & 0xff) ^ h;
		w ^= (w >> 4) & 0xf;
		w ^= w << 12;
		h = w ^ ((w & 0xff) << 5);
	}
	return h;
}

static inline u32 fnp6x_vl_key(unsigned int lif, unsigned int vlan)
{
	return (vlan & 0xfff) << 10 | (lif & 0x3ff);
}

/* what the driver has in iswa_spvact, line by line (the next line table is never read back) */
struct fnp6x_spvt {
	u16 heads;			/* buckets: NP6X_VL_SPV_BKTS, _BKTS_NC without chains */
	u8 used[NP6X_VL_SPV_LINES];	/* bit b: bank b taken */
	u16 next[NP6X_VL_SPV_LINES];	/* line after this one, NP6X_SPV_NPT_END none */
};

static inline void fnp6x_spvt_init(struct fnp6x_spvt *t, int chain)
{
	unsigned int i;

	t->heads = chain ? NP6X_VL_SPV_BKTS : NP6X_VL_SPV_BKTS_NC;
	for (i = 0; i < NP6X_VL_SPV_LINES; i++) {
		t->used[i] = 0;
		t->next[i] = NP6X_SPV_NPT_END;
	}
}

/* bucket of a key: the hash under the index mask (2 * heads - 1), less the heads when past them */
static inline unsigned int fnp6x_spvt_bkt(const struct fnp6x_spvt *t, unsigned int lif, unsigned int vlan)
{
	unsigned int b = fnp6x_vl_hash(fnp6x_vl_key(lif, vlan)) & (2u * t->heads - 1);

	return b < t->heads ? b : b - t->heads;
}

/*
 * a free entry for the bucket <bkt>: a free bank of its head, of its chained
 * lines, else the first bank of a free line, to be linked after <*prev> (-1:
 * no link to write); -1 when the table is full
 */
static inline int fnp6x_spvt_place(const struct fnp6x_spvt *t, unsigned int bkt, int *prev)
{
	unsigned int l = bkt, b, n;

	*prev = -1;
	for (n = 0; n < NP6X_VL_SPV_LINES; n++) {
		for (b = 0; b < NP6X_VL_SPV_BANKS; b++)
			if (!(t->used[l] & (1u << b)))
				return l * NP6X_VL_SPV_BANKS + b;
		if (t->next[l] >= NP6X_VL_SPV_LINES)
			break;
		l = t->next[l];
	}
	if (t->heads != NP6X_VL_SPV_BKTS)
		return -1;
	for (n = t->heads; n < NP6X_VL_SPV_LINES; n++)
		if (!t->used[n]) {	/* a line without an entry is in no chain */
			*prev = l;
			return n * NP6X_VL_SPV_BANKS;
		}
	return -1;
}

static inline void fnp6x_spvt_take(struct fnp6x_spvt *t, unsigned int row, int prev)
{
	unsigned int l = row / NP6X_VL_SPV_BANKS;

	t->used[l] |= 1u << row % NP6X_VL_SPV_BANKS;
	if (prev >= 0)
		t->next[prev] = l;
}

/* the line before <l> in the chain of <bkt>, -1 for a head or a line of another chain */
static inline int fnp6x_spvt_prev(const struct fnp6x_spvt *t, unsigned int bkt, unsigned int l)
{
	unsigned int p = bkt, n;

	for (n = 0; n < NP6X_VL_SPV_LINES && p < NP6X_VL_SPV_LINES; n++, p = t->next[p])
		if (t->next[p] == l)
			return p;
	return -1;
}

/*
 * what the entry <row> of the bucket <bkt> takes with it when it leaves the
 * table: <*prev> the line to link to <*next> when the line of the entry has
 * no other one and is chained, -1 none. The table does not change.
 */
/* rows whose removal failed, kept apart until it goes through: all of the table at most */
#define NP6X_SPV_LOST_MAX	NP6X_VL_SPV_ROWS

/* a line of a chain, with no entry but <row>: in its chain, or already out of it when its own link failed */
static inline bool fnp6x_spvt_empties(const struct fnp6x_spvt *t, unsigned int row)
{
	unsigned int l = row / NP6X_VL_SPV_BANKS;

	return l >= t->heads && !(t->used[l] & ~(1u << row % NP6X_VL_SPV_BANKS));
}

static inline void fnp6x_spvt_peek(const struct fnp6x_spvt *t, unsigned int bkt, unsigned int row,
				   int *prev, unsigned int *next)
{
	unsigned int l = row / NP6X_VL_SPV_BANKS;

	*prev = -1;
	*next = t->next[l];
	if (fnp6x_spvt_empties(t, row))
		*prev = fnp6x_spvt_prev(t, bkt, l);
}

/*
 * the entry <row> of the bucket <bkt> leaves the table. The line that has no
 * other entry leaves its chain: <*prev> is the line to link to <*next> before
 * the entry is cleared, -1 none.
 */
static inline void fnp6x_spvt_drop(struct fnp6x_spvt *t, unsigned int bkt, unsigned int row,
				   int *prev, unsigned int *next)
{
	unsigned int l = row / NP6X_VL_SPV_BANKS;

	*prev = -1;
	*next = t->next[l];
	t->used[l] &= ~(1u << row % NP6X_VL_SPV_BANKS);
	if (t->used[l] || l < t->heads)
		return;
	*prev = fnp6x_spvt_prev(t, bkt, l);
	if (*prev >= 0)
		t->next[*prev] = *next;
	t->next[l] = NP6X_SPV_NPT_END;
}

/* a write of the next line table: its command (line, write) and data words, while armed */
static inline int fnp6x_spv_npt_wr_ok(u32 off, u32 val)
{
	if (off == NP6X_SPV_NPT)
		return (val & NP6X_TBL_CMD_WRITE) && (val & ~NP6X_TBL_CMD_WRITE) < NP6X_VL_SPV_LINES;
	if (off == NP6X_SPV_NPT + 8)
		return val <= NP6X_SPV_NPT_END;
	return (off == NP6X_SPV_NPT + 16 || off == NP6X_SPV_NPT + 24 || off == NP6X_SPV_NPT + 32) && !val;
}

/* the valid entry <w> has the key (lif, vlan) */
static inline int fnp6x_vl_spv_is(const u32 *w, unsigned int lif, unsigned int vlan)
{
	return !!(w[2] & NP6X_VL_SPV_ENTV) && (w[0] & 0x3fffff) == fnp6x_vl_key(lif, vlan);
}

/*
 * the (port, VID) entry of a member of VID <vid>: written for a tagged
 * member and for an untagged member whose PVID is not <vid>; an untagged
 * PVID member has its (port, 0) entry only (FortiOS R2: (65, 657) tagged,
 * (66, 0) PVID), unless <untag_vid> (swdev_vlan_untag_vid, earlier behaviour).
 */
static inline int fnp6x_vl_spv_vid_want(int tagged, int pvid_is_vid, int untag_vid)
{
	return tagged || !pvid_is_vid || untag_vid;
}

/* spvact entry (w0..w3): (lif, vlan) -> vsid, action 3, lrn/rfh/fwd, entv 1 */
static inline void fnp6x_vl_spv_entry(u32 *w, unsigned int lif, unsigned int vlan,
				      unsigned int vsid, u32 bits)
{
	w[0] = fnp6x_vl_key(lif, vlan);
	w[1] = (vsid & 0x3fffff) << 10;
	w[2] = NP6X_VL_SPV_ACT | (bits & (NP6X_VL_SPV_LRN | NP6X_VL_SPV_RFH | NP6X_VL_SPV_FWD)) |
	       NP6X_VL_SPV_ENTV;
	w[3] = 0;
}

static inline int fnp6x_vl_spv_valid(const u32 *w)
{
	return !!(w[2] & NP6X_VL_SPV_ENTV);
}

static inline unsigned int fnp6x_vl_spv_vif(const u32 *w)
{
	return w[1] >> 10;
}

/* lrn/rfh/fwd of a spvact entry from the srctgtact bits of the port (STP state, learning flag) */
static inline u32 fnp6x_vl_spv_bits(u32 stp_d1)
{
	return (stp_d1 & NP6X_SWDEV_LRN_D1 ? NP6X_VL_SPV_LRN : 0) |
	       (stp_d1 & NP6X_SWDEV_RFH_D1 ? NP6X_VL_SPV_RFH : 0) |
	       (stp_d1 & NP6X_SWDEV_FWD_D1 ? NP6X_VL_SPV_FWD : 0);
}

/* ivs_mb entry: slif 9:0, svid 21:10 (VID of output, 0 untagged), nptr 31:22 */
static inline u32 fnp6x_vl_ivs_mb(unsigned int nptr, unsigned int lif, unsigned int svid)
{
	return (u32)(nptr & 0x3ff) << 22 | (svid & 0xfff) << 10 | (lif & 0x3ff);
}

/* context srctgtact[vsid + 1] of a VS: mb_base 19:10, mb_num 9:0, d1 0x3f once a member is tagged */
static inline void fnp6x_vl_ctx_entry(u32 *w, unsigned int nchain, unsigned int base,
				      unsigned int tgtp, int tagged)
{
	fnp6x_swdev_ctx_entry(w, nchain, tgtp);
	w[0] |= (base & 0x3ff) << 10;
	if (tagged)
		w[1] = NP6X_VL_CTX_D1_TAG;
}

/* member port in the VLAN form (R1b: src_act 1, fwd_tgtp 0xff), lrn/rfh/fwd after STP */
static inline void fnp6x_vl_port_entry(u32 *w, unsigned int state, int learning)
{
	fnp6x_swdev_w4(w, NP6X_VL_PORT_D0, NP6X_VL_PORT_D1 | fnp6x_swdev_stp_bits(state, learning));
}

/*
 * member port in the VLAN form after swdev_vlan_pfwd <pfwd>: 0 the
 * FortiOS form (R2: 0ff00000 00020040 whatever the STP state, lrn/rfh/fwd
 * in the spvact entries only), 1 the earlier behaviour (above);
 * 2 the form 0 with rfh (d1 00120040, FortiOS r0..r6).
 * (
 * (b), (d)): 3 (default) a member with a PVID (<pvid>: its (port, 0) spvact
 * entry, the vlan 0 path of the vendor refresh and
 * learning enables) gets rfh (d1 bit 20) and, when the STP state
 * and the bridge flag learning allow it, lrn (d1 bit 19): 00120040, or
 * 001a0040 learning; a member without a PVID (tagged only) and a blocked
 * one keep the form 0.
 */
static inline void fnp6x_vl_port_entry_p(u32 *w, unsigned int state, int learning, unsigned int pfwd,
					 bool pvid)
{
	u32 stp = fnp6x_swdev_stp_bits(state, learning), d1 = NP6X_VL_PORT_D1;

	if (pfwd == 1) {
		fnp6x_vl_port_entry(w, state, learning);
		return;
	}
	if (pfwd == NP6X_VL_PFWD_RFH)
		d1 |= NP6X_SWDEV_RFH_D1;
	else if (pfwd == NP6X_VL_PFWD_PVID && pvid && stp)
		d1 |= NP6X_SWDEV_RFH_D1 | (stp & NP6X_SWDEV_LRN_D1);
	fnp6x_swdev_w4(w, NP6X_VL_PORT_D0, d1);
}

/* dati0, dati1 toward <lif> with the VID of output <vout> (HW form: dati0 21:10, R4a) */
static inline void fnp6x_ivs_dati_vf(u32 *di, unsigned int lif, unsigned int vout,
				     unsigned int form)
{
	fnp6x_ivs_dati_f(di, lif, form);
	if (form != NP6X_IVS_FORM_QO74)
		di[0] |= (vout & 0xfff) << 10;
}

/* an iswp_ent entry of one of the <nvs> VS of the driver (0x48 + 3k), LIF non zero */
static inline int fnp6x_swdev_fdb_ours_n(const u32 *d, unsigned int nvs)
{
	struct fnp6x_iswp_ent e;
	unsigned int k;

	fnp6x_iswp_ent_dec(d, &e);
	if (!e.valid || !e.lif)
		return 0;
	for (k = 0; k < nvs && k < NP6X_VL_VS_MAX; k++)
		if (e.vsid == NP6X_VL_VSID(k))
			return 1;
	return 0;
}

/* 
 * the entries the IVS
 * learned toward a member port of the VS are told to the bridge as
 * extern_learn (SWITCHDEV_FDB_ADD_TO_BRIDGE / DEL_TO_BRIDGE): the bridge
 * then knows the port behind a station (br_fill_forward_path), which a
 * flow routed between two members needs to reach the driver. The NP has no
 * learning interrupt known: a periodic scan of the table by op 5
 * (swdev_ext_ms), diffed against what was told. Pure helpers here; the
 * work, the lookups and the notifier calls in np6xlite-core.c.
 */
#define NP6X_EXT_LIF0			65u	/* member LIFs: the board ports but port 0 (40F 65..68, 80F 65..73) */
#define NP6X_EXT_NLIF			(NP6X_NR_BOARD_PORTS_MAX - 1u)	/* <in_mask> keeps the board's own */
#define NP6X_EXT_PLIF0			64u	/* LIF of board port 0 (wan) */
#define NP6X_EXT_MAX			256u	/* entries told to the bridge at once */
#define NP6X_EXT_CUR_MAX		512u	/* candidates kept by one scan */
#define NP6X_EXT_PASS_DEF		64u	/* events per pass (swdev_ext_max) */
#define NP6X_EXT_FORCE			16u	/* a whole scan at least once every that many passes */
#define NP6X_EXT_IDLE_MS		1000u	/* repoll while swdev_ext_ms is 0 */
#define NP6X_EXT_MS_MIN			200u
#define NP6X_EXT_MS_MAX			60000u
#define NP6X_EXT_LOOKUP_OFF		0	/* op 5 trusted, whole scan at each pass */
#define NP6X_EXT_LOOKUP_HIT		1	/* the lookup of the echoed key must hit (default) */
#define NP6X_EXT_LOOKUP_LIF		2	/* and give back the same LIF */

struct fnp6x_ext_ent {
	u8 mac[6];		/* wire order, never logged */
	u8 vsid, lif;
	u16 vid;		/* told with (set at the ADD, kept for the DEL) */
	u32 k[3];		/* key echoed by op 5 (lookups of the gated passes) */
};

struct fnp6x_ext_ev {
	struct fnp6x_ext_ent e;
	bool add;
	u16 slot;		/* DEL: index in the told table */
};

/* period of the scan: 0 off, else clamped to 200..60000 ms */
static inline unsigned int fnp6x_ext_ms(unsigned int ms)
{
	if (!ms)
		return 0;
	return ms < NP6X_EXT_MS_MIN ? NP6X_EXT_MS_MIN : ms > NP6X_EXT_MS_MAX ? NP6X_EXT_MS_MAX : ms;
}

/* events per pass: 1..NP6X_EXT_MAX, 0 = the default */
static inline unsigned int fnp6x_ext_cap(unsigned int n)
{
	if (!n)
		return NP6X_EXT_PASS_DEF;
	return n > NP6X_EXT_MAX ? NP6X_EXT_MAX : n;
}

/*
 * May the decoded op 5 read <e> be told to the bridge? Valid, one of the
 * <nvs> VS of the driver, a member LIF 65.. whose board port is in the
 * VS (<in_mask>: bit j = port j, LIF 64 + j), a unicast non-zero MAC. The
 * host face (72, 73, 74: bridge-MAC entry, MAC of the bridge) and the wan never are.
 * The board port index, or -1.
 */
static inline int fnp6x_ext_cand(const struct fnp6x_iswp_ent *e, unsigned int nvs, u32 in_mask)
{
	unsigned int k, j;

	if (!e->valid || e->lif < NP6X_EXT_LIF0 || e->lif >= NP6X_EXT_LIF0 + NP6X_EXT_NLIF)
		return -1;
	j = e->lif - NP6X_EXT_PLIF0;
	if (!(in_mask & BIT(j)) || (e->mac[0] & 1) ||
	    !(e->mac[0] | e->mac[1] | e->mac[2] | e->mac[3] | e->mac[4] | e->mac[5]))
		return -1;
	for (k = 0; k < nvs && k < NP6X_VL_VS_MAX; k++)
		if (e->vsid == NP6X_VL_VSID(k))
			return (int)j;
	return -1;
}

/*
 * swdev_ext_trunk: the same test for the trunk LIF of a bond slot, the
 * bond a port of the bridge of the VS through its trunk: <lif0> the trunk
 * LIF of slot 0, <ntr> slots, <tr_in> bit b = the trunk of slot b a member
 * of the VS (0: none, nothing told). The slot, or -1.
 */
static inline int fnp6x_ext_cand_tr(const struct fnp6x_iswp_ent *e, unsigned int nvs, u32 tr_in,
				    unsigned int lif0, unsigned int ntr)
{
	unsigned int k, b;

	if (!tr_in || !e->valid || e->lif < lif0 || e->lif >= lif0 + ntr)
		return -1;
	b = e->lif - lif0;
	if (b >= 32 || !(tr_in & BIT(b)) || (e->mac[0] & 1) ||
	    !(e->mac[0] | e->mac[1] | e->mac[2] | e->mac[3] | e->mac[4] | e->mac[5]))
		return -1;
	for (k = 0; k < nvs && k < NP6X_VL_VS_MAX; k++)
		if (e->vsid == NP6X_VL_VSID(k))
			return (int)b;
	return -1;
}

/*
 * a told entry toward <lif> still has its port in the VS: a member LIF
 * (bit lif - 64 of <in_mask>) or the trunk LIF of a slot (bit of <tr_in>)
 */
static inline int fnp6x_ext_lif_in(unsigned int lif, u32 in_mask, u32 tr_in, unsigned int lif0,
				   unsigned int ntr)
{
	if (lif >= lif0 && lif < lif0 + ntr)
		return lif - lif0 < 32 && (tr_in & BIT(lif - lif0));
	if (lif < NP6X_EXT_PLIF0 || lif - NP6X_EXT_PLIF0 >= 32)
		return 0;
	return !!(in_mask & BIT(lif - NP6X_EXT_PLIF0));
}

/* the same station toward the same LIF in the same VS (the VID is not compared) */
static inline int fnp6x_ext_same(const struct fnp6x_ext_ent *a, const struct fnp6x_ext_ent *b)
{
	return a->vsid == b->vsid && a->lif == b->lif && !memcmp(a->mac, b->mac, 6);
}

static inline int fnp6x_ext_find(const struct fnp6x_ext_ent *t, unsigned int n,
				 const struct fnp6x_ext_ent *e)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		if (fnp6x_ext_same(&t[i], e))
			return (int)i;
	return -1;
}

/*
 * <snap> (<ns> entries told to the bridge) against <cur> (<nc> entries of
 * the scan): the events, at most <cap>, into <ev>. DEL first, of each told
 * entry absent from <cur> (only if <dels>: a scan cut short tells nothing
 * gone); then ADD of each entry of <cur> absent from <snap> (a duplicate of
 * <cur> once), while the table keeps room (<max> entries: <ns> - DELs +
 * ADDs). *full: ADDs left for want of room; *defer: events left past
 * <cap> (retried at the next pass). The number of events.
 */
static inline unsigned int fnp6x_ext_diff(const struct fnp6x_ext_ent *snap, unsigned int ns,
					  const struct fnp6x_ext_ent *cur, unsigned int nc, bool dels,
					  struct fnp6x_ext_ev *ev, unsigned int cap, unsigned int max,
					  unsigned int *full, unsigned int *defer)
{
	unsigned int i, n = 0, nd = 0, na = 0;

	*full = 0;
	*defer = 0;
	if (dels)
		for (i = 0; i < ns; i++) {
			if (fnp6x_ext_find(cur, nc, &snap[i]) >= 0)
				continue;
			if (n >= cap) {
				(*defer)++;
				continue;
			}
			ev[n].e = snap[i];
			ev[n].add = false;
			ev[n].slot = (u16)i;
			n++;
			nd++;
		}
	for (i = 0; i < nc; i++) {
		if (fnp6x_ext_find(snap, ns, &cur[i]) >= 0 || fnp6x_ext_find(cur, i, &cur[i]) >= 0)
			continue;
		if (ns - nd + na >= max) {
			(*full)++;
			continue;
		}
		if (n >= cap) {
			(*defer)++;
			continue;
		}
		ev[n].e = cur[i];
		ev[n].e.vid = 0;
		ev[n].add = true;
		ev[n].slot = 0;
		n++;
		na++;
	}
	return n;
}

/* the VID a told entry carries: the VID of its VS if any, else <pvid> (bridge VLAN-aware) or 0 */
static inline u16 fnp6x_ext_vid(unsigned int vs_vid, int filt, unsigned int pvid)
{
	if (vs_vid)
		return vs_vid & 0xfff;
	return filt ? pvid & 0xfff : 0;
}

/* command word starting <op> (at <addr> for op 5) */
static inline u32 fnp6x_ivs_mgm_word(unsigned int op, u32 addr)
{
	return NP6X_IVS_MGM_START | (addr & NP6X_IVS_MGM_ADDR_MASK) << NP6X_IVS_MGM_ADDR_SHIFT |
	       (op & NP6X_IVS_MGM_OP);
}

/* second pass of the delete: op 3 on the word read back by the lookup */
static inline u32 fnp6x_ivs_mgm_del_word(u32 found)
{
	return (found & ~(NP6X_IVS_MGM_START | NP6X_IVS_MGM_DONE | NP6X_IVS_MGM_OP)) |
	       NP6X_IVS_MGM_START | NP6X_IVS_OP_DEL;
}

/* acknowledge: the word read back, start and done cleared */
static inline u32 fnp6x_ivs_mgm_ack(u32 v)
{
	return v & ~(NP6X_IVS_MGM_START | NP6X_IVS_MGM_DONE);
}

static inline unsigned int fnp6x_ivs_mgm_bkt(u32 v)
{
	return v >> NP6X_IVS_MGM_BKT_SHIFT;
}

static inline int fnp6x_ivs_mgm_hit(u32 v)
{
	return !!(v & NP6X_IVS_MGM_HIT);
}

/* result of an insert from mgm_sta, as the stock insert: 0, -2 (bit 0) or -3 (bit 1) */
static inline int fnp6x_ivs_sta_res(u32 sta)
{
	if (sta & NP6X_IVS_MGM_STA_E2)
		return -2;
	if (sta & NP6X_IVS_MGM_STA_E3)
		return -3;
	return 0;
}

static inline int fnp6x_swdev_fdb_cmd_ok(unsigned int c)
{
	return c == NP6X_IVS_OP_INS_DYN || c == NP6X_IVS_OP_INS_STATIC;
}

/* 
 * 
 * the static mark is the command itself (insert w2 = 1 -> cmd 2), not a bit
 * of dati; op 1 refuses a key present and op 2 a key absent, so
 * a static entry (bridge-MAC entry, bridge fdb add) is: lookup op 0, then op 1 (create)
 * if it missed and op 2 (mark static) — op 2 alone if it hit (a learned
 * entry of the same key). swdev_fdb_static: NP6X_IVS_STATIC_STOCK (1, default)
 * this sequence; NP6X_IVS_STATIC_ONE (0) the single op swdev_fdb_cmd. <c> gets the commands, their count returned (0: bad form or
 * command).
 */
#define NP6X_IVS_STATIC_ONE		0
#define NP6X_IVS_STATIC_STOCK		1
#define NP6X_IVS_STATIC_OPS		2
static inline int fnp6x_ivs_static_ok(unsigned int f)
{
	return f <= NP6X_IVS_STATIC_STOCK;
}

static inline unsigned int fnp6x_ivs_static_seq(unsigned int form, int hit, unsigned int cmd, u8 *c)
{
	if (form == NP6X_IVS_STATIC_STOCK) {
		if (hit) {
			c[0] = NP6X_IVS_OP_INS_STATIC;
			return 1;
		}
		c[0] = NP6X_IVS_OP_INS_DYN;
		c[1] = NP6X_IVS_OP_INS_STATIC;
		return 2;
	}
	if (form != NP6X_IVS_STATIC_ONE || !fnp6x_swdev_fdb_cmd_ok(cmd))
		return 0;
	c[0] = cmd;
	return 1;
}

/*
 * removal of an entry of the table (stock delete): lookup op
 * 0 of its key, then op 3 on the word read back if it hit (bit 18);
 * swdev_del_form NP6X_IVS_DEL_STOCK (1, default) at the teardown with the key
 * echoed by op 5, NP6X_IVS_DEL_ADDR (0) the op 3 at the address of an earlier image..
 * (no-op in testing). Aging: dato1 bit 6 valid/hit
 * (cleared by the ager, lookups miss then), bit 5 set by the ager, age in
 * dato0 15:0; ageing set-up: 0x46a0 = threshold 15:0 | cur_timer 29:16 (HW),
 * 0x46a8 = interval = threshold * 0x4b000 (FortiOS 10 -> 0x2ee000), aged
 * count 0x4768. [hyp.] the age field: dato0 15:0 per the RE verdict, read as
 * the datal of the QWA line in the survey; both shown by debugfs.
 */
#define NP6X_IVS_DEL_ADDR		0
#define NP6X_IVS_DEL_STOCK		1
#define NP6X_IVS_DEL_CLR		2	/* op 5 then cmd 4 (dati 0) at the address */
#define NP6X_IVS_AGE_THR		0x46a0
#define NP6X_IVS_AGE_INT		0x46a8
#define NP6X_IVS_HW_AGE			0x4768
#define NP6X_IVS_AGE_TICKS		0x4b000u
#define NP6X_IVS_DATO1_AGED		BIT(5)
static inline int fnp6x_ivs_del_ok(unsigned int f)
{
	return f <= NP6X_IVS_DEL_CLR;
}

static inline unsigned int fnp6x_ivs_age_thr(u32 r46a0)
{
	return r46a0 & 0xffff;
}

static inline unsigned int fnp6x_ivs_age_cur(u32 r46a0)
{
	return (r46a0 >> 16) & 0x3fff;
}

/* the interval the ageing set-up derives from <thr> (64 bits: no wrap for a 16-bit threshold) */
static inline u64 fnp6x_ivs_age_int(unsigned int thr)
{
	return (u64)(thr & 0xffff) * NP6X_IVS_AGE_TICKS;
}

/* 
 * aging written at the VS creation as the stock ageing set-up, a
 * threshold 1..0x369d (interval in 32 bits); 0x46a0 written with the
 * threshold alone (cur_timer 29:16 is the HW counter), read back on 15:0.
 */
static inline int fnp6x_ivs_age_thr_ok(unsigned int thr)
{
	return thr >= 1 && fnp6x_ivs_age_int(thr) <= 0xffffffffull;
}

static inline int fnp6x_ivs_age_rb_ok(u32 off, u32 want, u32 rb)
{
	return off == NP6X_IVS_AGE_THR ? !((want ^ rb) & 0xffff) : want == rb;
}

/* the aging state of an op 5 read: valid (dato1 bit 6), aged (bit 5), age (dato0 15:0) */
static inline void fnp6x_ivs_age_dec(const u32 *dato, unsigned int *live, unsigned int *aged,
				     unsigned int *age)
{
	*live = !!(dato[1] & BIT(6));
	*aged = !!(dato[1] & NP6X_IVS_DATO1_AGED);
	*age = dato[0] & 0xffff;
}

/*
 * Target LIF of the bridge-MAC entry (MAC of the bridge toward the host face  (a)): <force> 1..255 if set; else FULL mode: the
 * hidden face 74; CTX mode: the host LIF 1, whatever fwd_tgtp (with
 * fwd_tgtp 255, the default since (a), the misses flood
 * through trunk 255 and the unicast to the bridge MAC goes to LIF 1, the
 * host LIF of step r [hyp.]); else 0 (no face).
 */
static inline unsigned int fnp6x_swdev_brentry_lif(unsigned int mode, unsigned int tgtp,
					       unsigned int force)
{
	if (mode == NP6X_SWDEV_FACE_NONE || !fnp6x_swdev_mode_ok(mode))
		return 0;
	if (force)
		return force <= 0xff ? force : 0;
	if (mode == NP6X_SWDEV_FACE_FULL)
		return NP6X_SWDEV_HID;
	return fnp6x_swdev_tgtp_ok(tgtp) ? NP6X_SWDEV_TGTP_HOST : 0;
}

/*
 * Guard of the static FDB commands (np->swdev_mgm armed by them only):
 * key0..2 and dati0/1 any value; mgm_cmd: a word that starts op 0, 1, 2, 3
 * or 5 (never the clear op 4, nor 6/7), or a word that starts nothing (the
 * acknowledge).
 */
static inline int fnp6x_swdev_mgm_wr_ok(u32 off, u32 val)
{
	switch (off) {
	case NP6X_IVS_MGM_KEY0:
	case NP6X_IVS_MGM_KEY1:
	case NP6X_IVS_MGM_KEY2:
	case NP6X_IVS_MGM_DATI0:
	case NP6X_IVS_MGM_DATI1:
		return 1;
	case NP6X_IVS_MGM_CMD:
		if (!(val & NP6X_IVS_MGM_START))
			return 1;
		switch (val & NP6X_IVS_MGM_OP) {
		case NP6X_IVS_OP_LOOKUP:
		case NP6X_IVS_OP_INS_DYN:
		case NP6X_IVS_OP_INS_STATIC:
		case NP6X_IVS_OP_DEL:
		case NP6X_IVS_OP_READ:
			return 1;
		}
		return 0;
	}
	return 0;
}

/*
 * (verdict): the table of the
 * IVS is read by the mgm command op 5 (address in bits 15:3, as the stock
 * dump and flush_by_port), not by the QWA window 0x5500 whose index is not
 * shown to be the mgm address. After op 5: dato0/1 (0x46f0/0x46f8)
 * and the key echoed in key0..2 (0x46c8/d0/d8). Decoded: MAC from the key
 * (inverse of fnp6x_ivs_key rev 1: key2 = byte 0 on the wire, key1 = bytes
 * 1..4, key0 31:24 = byte 5), vsid key0 23:16, vlan16 key0 15:0; LIF dato0
 * 15:8 with its mask 0xff in 23:16 (as dati0 = D >> 8); valid = mask 0xff and
 * dato1 bit 6 ((b): dato1 0x40..
 * 0x5f); dato1 15:0 kept as age/flags [hyp.]. The command word: [31:19]
 * bucket returned (get), [15:3] address (op 3/4/5), bit 18 hit, 17 done.
 */
#define NP6X_IVS_DATO1_VLD		BIT(6)
static inline unsigned int fnp6x_ivs_mgm_addr(u32 v)
{
	return (v >> NP6X_IVS_MGM_ADDR_SHIFT) & NP6X_IVS_MGM_ADDR_MASK;
}

/* the op 5 read of <addr>: start, op 5, address in 15:3 */
static inline u32 fnp6x_ivs_read_word(u32 addr)
{
	return fnp6x_ivs_mgm_word(NP6X_IVS_OP_READ, addr);
}

/* op 3 at <addr> on the word <v> read back (bucket 31:19 kept, as the stock delete) */
static inline u32 fnp6x_ivs_del_at(u32 v, u32 addr)
{
	return (fnp6x_ivs_mgm_del_word(v) & ~(NP6X_IVS_MGM_ADDR_MASK << NP6X_IVS_MGM_ADDR_SHIFT)) |
	       (addr & NP6X_IVS_MGM_ADDR_MASK) << NP6X_IVS_MGM_ADDR_SHIFT;
}

/*
 * form of an echoed key0. HW: VLAN field 23:8 = 0xffff (none) or a
 * 12-bit VID (23:20 zero); else the form (vsid in 23:16: 0x48
 * for the VS, so 23:20 non zero). A key of a vsid below 0x10 or a HW
 * key of a test VLAN field above 0xfff (swdev_fdb_vlan) is read in the
 * other form (never used by the driver).
 */
static inline unsigned int fnp6x_ivs_kform_of(u32 k0)
{
	unsigned int f = (k0 >> 8) & 0xffff;

	return f == NP6X_IVS_VLAN_NONE || f <= NP6X_IVS_VID_MAX ? NP6X_IVS_FORM_HW : NP6X_IVS_FORM_QO74;
}

/*
 * form of dato0 and the LIF. form: mask 0xff in 23:16, LIF in
 * 15:8 (our inserts of an earlier image); HW form: LIF in 7:0, VID of output
 * in 21:10 (the entries learned in the VLAN
 * form, dato0 0x0a5041 = LIF 65 | 660 << 10, form of FortiOS and of
 * our inserts fnp6x_ivs_dati_vf now), 23:22 and 9:8 zero (vout 0:
 * 23:8 zero, as before); else -1 (LIF 0, vout 0). 31:24 ignored. The two
 * forms never overlap: a HW dato0 has 23:22 zero, so 23:16 is never 0xff.
 * <vout> may be NULL.
 */
#define NP6X_IVS_DATO0_HW_ZERO		0x00c00300u	/* 23:22 and 9:8 */
#define NP6X_IVS_DATO0_VOUT_SHIFT	10
static inline int fnp6x_ivs_dform_of_v(u32 d0, unsigned int *lif, unsigned int *vout)
{
	unsigned int vo = 0;
	int f = -1;

	*lif = 0;
	if (((d0 >> 16) & 0xff) == NP6X_ISWP_MASK) {
		*lif = (d0 >> 8) & 0xff;
		f = NP6X_IVS_FORM_QO74;
	} else if (!(d0 & NP6X_IVS_DATO0_HW_ZERO)) {
		*lif = d0 & 0xff;
		vo = (d0 >> NP6X_IVS_DATO0_VOUT_SHIFT) & NP6X_IVS_VID_MAX;
		f = NP6X_IVS_FORM_HW;
	}
	if (vout)
		*vout = vo;
	return f;
}

static inline int fnp6x_ivs_dform_of(u32 d0, unsigned int *lif)
{
	return fnp6x_ivs_dform_of_v(d0, lif, NULL);
}

/*
 * Decoded op 5 read (4): MAC from the key (as
 * before); vsid and VLAN field after the form of the key; LIF after the
 * form of dato0. Valid: a non-zero key and a non-zero LIF, plus dato1 bit
 * 6 for the data form (as before: dato1 0x40..0x5f on our inserts);
 * the HW form has no valid bit located (dato1 changing on the
 * learned entries): the "valid" of an earlier image (mask 0xff and bit 6) never held
 * for them. [hyp.] an address deleted by op 3 keeps its
 * data (bridge-MAC entry stale, lookup hit 0): it may read valid; swdev_echo
 * tells it by the lookup of its key.
 */
static inline void fnp6x_ivs_raw_dec(const u32 *k, const u32 *dato, struct fnp6x_iswp_ent *e)
{
	unsigned int lif, vout;
	int df;

	e->mac[0] = k[2] & 0xff;
	e->mac[1] = k[1] & 0xff;
	e->mac[2] = (k[1] >> 8) & 0xff;
	e->mac[3] = (k[1] >> 16) & 0xff;
	e->mac[4] = (k[1] >> 24) & 0xff;
	e->mac[5] = (k[0] >> 24) & 0xff;
	e->kform = fnp6x_ivs_kform_of(k[0]);
	if (e->kform == NP6X_IVS_FORM_HW) {
		e->vsid = k[0] & 0xff;
		e->vlan = (k[0] >> 8) & 0xffff;
	} else {
		e->vsid = (k[0] >> 16) & 0xff;
		e->vlan = k[0] & 0xffff;
	}
	df = fnp6x_ivs_dform_of_v(dato[0], &lif, &vout);
	e->dform = df;
	e->lif = lif;
	e->vout = vout;
	e->age = dato[1] & 0xffff;
	e->valid = (k[0] || k[1] || k[2]) && lif &&
		   (df == NP6X_IVS_FORM_HW || (df == NP6X_IVS_FORM_QO74 && (dato[1] & NP6X_IVS_DATO1_VLD)));
}

/*
 * The 4 words of the entry rebuilt from an op 5 read, in the iswp_ent form
 * (datal, datah, datax, datay: what the stock proc prints), datal 0
 * (age not located), both masks 0xff if and only if the read is valid:
 * fnp6x_iswp_ent_dec of them = fnp6x_ivs_raw_dec but for the age, vlan,
 * vout and forms (fnp6x_ivs_raw_ent_dec keeps them).
 */
static inline void fnp6x_ivs_raw_ent(const u32 *k, const u32 *dato, u32 *d)
{
	struct fnp6x_iswp_ent e;

	fnp6x_ivs_raw_dec(k, dato, &e);
	d[0] = 0;
	d[1] = (u32)e.lif << 8 | (e.valid ? NP6X_ISWP_MASK : 0);
	d[2] = (e.valid ? NP6X_ISWP_MASK << 24 : 0) | (u32)e.vsid << 16 | e.mac[4] | e.mac[5] << 8;
	d[3] = e.mac[0] | e.mac[1] << 8 | e.mac[2] << 16 | (u32)e.mac[3] << 24;
}

/*
 * the entry rebuilt (fnp6x_ivs_raw_ent) into <d> and decoded into <e>
 * as fnp6x_iswp_ent_dec of <d> (same mac, vsid, lif, valid, age 0), plus the
 * fields the iswp_ent form does not carry: VLAN field of the key, VID of
 * output (dato0 21:10) and the two forms (display only: swdev_scan,
 * swdev_vlan, never a write path).
 */
static inline void fnp6x_ivs_raw_ent_dec(const u32 *k, const u32 *dato, u32 *d,
					 struct fnp6x_iswp_ent *e)
{
	struct fnp6x_iswp_ent r;

	fnp6x_ivs_raw_ent(k, dato, d);
	fnp6x_iswp_ent_dec(d, e);
	fnp6x_ivs_raw_dec(k, dato, &r);
	e->vlan = r.vlan;
	e->vout = r.vout;
	e->kform = r.kform;
	e->dform = r.dform;
}

/* an op 5 read of the VS: valid, vsid 0x48, LIF non zero */
static inline int fnp6x_ivs_raw_ours(const u32 *k, const u32 *dato)
{
	struct fnp6x_iswp_ent e;

	fnp6x_ivs_raw_dec(k, dato, &e);
	return e.valid && e.vsid == NP6X_SWDEV_VSID && e.lif;
}

/*
 * an op 5 read of one of the <nvs> VS of the driver (0x48 + 3k):
 * 0 not ours, 1 ours and live (dato1 bit 6: the lookup of its key hits),
 * 2 ours and stale (bit 6 clear: aged or deleted, lookups miss).
 */
static inline int fnp6x_ivs_raw_ours_n(const u32 *k, const u32 *dato, unsigned int nvs)
{
	struct fnp6x_iswp_ent e;
	unsigned int i;

	fnp6x_ivs_raw_dec(k, dato, &e);
	if (!e.valid || !e.lif)
		return 0;
	for (i = 0; i < nvs && i < NP6X_VL_VS_MAX; i++)
		if (e.vsid == NP6X_VL_VSID(i))
			return dato[1] & NP6X_IVS_DATO1_VLD ? 1 : 2;
	return 0;
}

/* 
 * an op 5 read (key, dato) of the bridge-MAC entry
 * of <mac> in the VS <vsid> toward <lif>, live or aged: key in the HW form
 * (vsid in key0 7:0, the form fnp6x_ivs_clr_vs and the clear of
 * swdev_del_form 2 test), MAC, vsid and LIF of the data, data present;
 * dato1 bit 6 (valid) not tested, so the entry the lookup no longer finds
 * once aged is matched too (remac sweep, swdev_remac_clr).
 * <mode> NP6X_REMAC_CLR_OLD: <mac> only; NP6X_REMAC_CLR_LIF: every MAC
 * toward <lif> in the VS except <keep> (stale bridge-MAC entry of earlier changes).
 */
#define NP6X_REMAC_CLR_OFF		0	/* delete by lookup only */
#define NP6X_REMAC_CLR_OLD		1	/* the old MAC (default) */
#define NP6X_REMAC_CLR_LIF		2	/* every MAC toward the bridge-MAC entry LIF but the new one */

/* <mac> as fnp6x_ivs_raw_dec reads it back from a key written with <rev> (swdev_fdb_rev) */
static inline void fnp6x_ivs_key_mac(u8 *out, const u8 *mac, int rev)
{
	unsigned int i;

	for (i = 0; i < 6; i++)
		out[i] = rev ? mac[i] : mac[5 - i];
}

static inline int fnp6x_remac_clr_ok(unsigned int m)
{
	return m <= NP6X_REMAC_CLR_LIF;
}

static inline int fnp6x_ivs_raw_brentry(const u32 *k, const u32 *dato, unsigned int mode,
				    const u8 *mac, const u8 *keep, unsigned int vsid,
				    unsigned int lif)
{
	struct fnp6x_iswp_ent e;

	if (!(k[0] | k[1] | k[2]) || !(dato[0] | dato[1]) || !(lif & 0xff))
		return 0;
	fnp6x_ivs_raw_dec(k, dato, &e);
	if (e.kform != NP6X_IVS_FORM_HW || e.vsid != (vsid & 0xff) || e.lif != (lif & 0xff))
		return 0;
	if (mode == NP6X_REMAC_CLR_OLD)
		return !memcmp(e.mac, mac, 6);
	if (mode == NP6X_REMAC_CLR_LIF)
		return !!memcmp(e.mac, keep, 6);
	return 0;
}

/*
 * An entry read by op 5 to clear when its port leaves the VS, a VLAN of it
 * or the forwarding states (as the fast age of DSA): key in the form of
 * the entries the IVS learns, data present (aged included), toward <lif>,
 * in the VS <vsid> (< 0: any of the <nvs> VS of the driver).
 */
static inline int fnp6x_ivs_raw_port(const u32 *k, const u32 *dato, unsigned int nvs, int vsid,
				     unsigned int lif)
{
	struct fnp6x_iswp_ent e;
	unsigned int i;

	if (!(k[0] | k[1] | k[2]) || !(dato[0] | dato[1]) || !(lif & 0xff))
		return 0;
	fnp6x_ivs_raw_dec(k, dato, &e);
	if (e.kform != NP6X_IVS_FORM_HW || e.lif != (lif & 0xff))
		return 0;
	if (vsid >= 0)
		return e.vsid == ((unsigned int)vsid & 0xff);
	for (i = 0; i < nvs && i < NP6X_VL_VS_MAX; i++)
		if (e.vsid == NP6X_VL_VSID(i))
			return 1;
	return 0;
}

/*
 * ivs_mac_eng_debug3: mb0_igr_dir bit 10,
 * mb1_igr_dir bit 26 (FortiOS: mb0 = LIF 74 = 1, mb1 = 0).
 * ivs_mac_eng_debug0 (0x4788): vsid of the context in 23:16.
 */
#define NP6X_IVS_ENG_DEBUG0		0x4788
#define NP6X_IVS_ENG_DEBUG3		0x47a0
#define NP6X_IVS_SRCH			0x46b0
#define NP6X_IVS_SRCH_HIT		0x46b8
#define NP6X_IVS_HW_LRN			0x4758
#define NP6X_IVS_FL_TX			0x4770
#define NP6X_IVS_UC_TX			0x4780
#define NP6X_IVS_IGR_DIR_DROP		0x47e8
static inline unsigned int fnp6x_ivs_igr_dir(u32 dbg3, unsigned int mb)
{
	return (dbg3 >> (mb ? 26 : 10)) & 1;
}

static inline unsigned int fnp6x_ivs_dbg0_vsid(u32 dbg0)
{
	return (dbg0 >> 16) & 0xff;
}

/*
 * row 1: ivs_mac_ctrl (0x4618) and osw_ivs_mac_ctrl
 * (0x6780) at the FortiOS values (stock IVS init +
 * loopback set-up), written at the VS creation (swdev_ivs), read
 * before, read back, put back at the teardown. Guard: these two offsets,
 * any value, while np->swdev_reg is armed by those writes only (and by the
 * test pokes, swdev_dbg).
 */
#define NP6X_SWDEV_IVS_CTRL_STOCK		0x00000001u
#define NP6X_SWDEV_OSW_IVS_STOCK		0x00010001u
static inline int fnp6x_swdev_reg_ok(u32 off)
{
	return off == NP6X_IVS_MAC_CTRL || off == NP6X_OSW_IVS_MAC_CTRL ||
	       off == NP6X_ISWA_MAC_FILTER ||	/* swdev_face_fix bit 3, read before, put back */
	       off == NP6X_IVS_AGE_THR || off == NP6X_IVS_AGE_INT;	/* swdev_age */
}

#define NP6X_SPVACT			0x4080	/* iswa spvact (cleared by the boot loader, 0x600) */
#define NP6X_SPVACT_N			0x600

/*
 * (H4 (c), G4-G6): the TCE tables of the
 * VLAN form. tce_map (0xe080, QWA, 0x600 entries, index = bucket * 4 +
 * bank as spvact) and iswp slif_tce_act (0x5900, QWA,
 * 256 entries, index = source LIF); both zeroed by stage z, never written by
 * the driver otherwise. Their command and data windows are opened to the
 * test pokes only (np->swdev_pokew, fnp6x_swdev_poke_wr_off).
 */
#define NP6X_SWDEV_T_TCE		0xe080			/* tce map/ent[0] (QWA) */
#define NP6X_SWDEV_T_SLIFTCE		0x5900			/* iswp slif_tce_act (QWA) */
#define NP6X_SWDEV_POKE_LIF_A		65			/* source LIFs of lan1 / lan2 */
#define NP6X_SWDEV_POKE_LIF_B		66

static inline int fnp6x_swdev_poke_wr_off(u32 off)
{
	return (off >= NP6X_SWDEV_T_TCE && off < NP6X_SWDEV_T_TCE + NP6X_TBL_LEN) ||
	       (off >= NP6X_SWDEV_T_SLIFTCE && off < NP6X_SWDEV_T_SLIFTCE + NP6X_TBL_LEN);
}

/*
 * Test pokes (debugfs swdev_poke, swdev_dbg=1, VS up): the tables and
 * entries only — srctgtact 65..68 and 72..74, iswa_mac 72/74,
 * portcfg 72/74 (and 65/66), prt2tr 72/74, trunkcfg 72/74/255
 * osw_lpbk_xlt_slif 72/74, ivs_mb 0..chain of the board - 1 (40F 0..5); spvact
 * rows 0..NP6X_VL_SPV_ROWS - 1 (the rows swdev_vlan may place an entry in,
 * any layout), tce_map rows 0..NP6X_VL_SPV_ROWS - 1 (same index rule),
 * slif_tce_act 65/66 — and the registers of fnp6x_swdev_reg_ok. Never
 * iswp_ent (mgm command only). Volatile, read before, read back, "undo".
 */
#define NP6X_SWDEV_POKE_MAX		16
static inline int fnp6x_swdev_poke_tbl_ok(u32 tbl, u32 idx)
{
	switch (tbl) {
	case NP6X_SWDEV_T_SRCTGT:
		return (idx >= 65 && idx <= 68) || (idx >= NP6X_SWDEV_FACE && idx <= NP6X_SWDEV_HID);
	case NP6X_SWDEV_T_PORTCFG:	/* G6, the source LIFs 65/66 */
		return idx == NP6X_SWDEV_FACE || idx == NP6X_SWDEV_HID ||
		       idx == NP6X_SWDEV_POKE_LIF_A || idx == NP6X_SWDEV_POKE_LIF_B;
	case NP6X_SPVACT:		/* G4 */
	case NP6X_SWDEV_T_TCE:		/* G5 */
		return idx < NP6X_VL_SPV_ROWS;
	case NP6X_SWDEV_T_SLIFTCE:	/* G5 */
		return idx == NP6X_SWDEV_POKE_LIF_A || idx == NP6X_SWDEV_POKE_LIF_B;
	case NP6X_SWDEV_T_ISWAMAC:
	case NP6X_SWDEV_T_PRT2TR:
	case NP6X_SWDEV_T_LPBK:
		return idx == NP6X_SWDEV_FACE || idx == NP6X_SWDEV_HID;
	case NP6X_SWDEV_T_TRUNKCFG:
		return idx == NP6X_SWDEV_FACE || idx == NP6X_SWDEV_HID || idx == 255;
	case NP6X_IVS_MB:
		return idx < NP6X_SWDEV_CHAIN_MAX;
	}
	return 0;
}

/*
 * A word of an entry that holds MAC bytes, for a shared log: <keep> low nibbles
 * shown (the last two bytes of the MAC), the others as '*' (8 characters);
 * whole with <full>. Length written.
 */
static inline int fnp6x_hex_mask(char *b, size_t n, u32 v, unsigned int keep_hi, unsigned int keep_lo,
				 int full)
{
	static const char hx[] = "0123456789abcdef";
	unsigned int i;

	if (n < 9)
		return 0;
	for (i = 0; i < 8; i++) {
		unsigned int nib = (v >> (28 - 4 * i)) & 0xf;

		b[i] = (full || i < keep_hi || i >= 8 - keep_lo) ? hx[nib] : '*';
	}
	b[8] = 0;
	return 8;
}

/* L1: diag and debugfs sse (line "ivs"), plain reads */
static const struct fnp6x_diag_reg fnp6x_ivs_regs[] = {
	{ NP6X_IVS_MAC_CTRL, "ivs mac_ctrl" },
	{ NP6X_OSW_IVS_MAC_CTRL, "ivs osw_mac_ctrl" },
	{ 0x4750, "ivs l3_l4_fltr_ctrl" },
	{ 0x4698, "ivs pht_sz" }, { 0x46a0, "ivs tout" }, { 0x46a8, "ivs timer" },
	{ 0x46b0, "ivs srch" }, { 0x46b8, "ivs srch_hit" }, { 0x46c0, "ivs mgm_cmd" },
	{ 0x47e0, "ivs mgm_sta" }, { 0x4758, "ivs hw_lrn_cnt" },
	{ 0x4770, "ivs fl_tx_cnt" }, { 0x4780, "ivs uc_tx_cnt" },
	{ 0x4788, "ivs eng_debug0" }, { 0x4790, "ivs eng_debug1" },
	{ 0x4798, "ivs eng_debug2" }, { 0x47a0, "ivs eng_debug3" },
	{ 0x47a8, "ivs eng_debug4" }, { 0x47b0, "ivs eng_debug5" },
	{ 0x47b8, "ivs dsp_debug0" }, { 0x47c0, "ivs dsp_debug1" },
	{ 0x4700, "ivs fwd_dis_drop" }, { 0x4708, "ivs 1x_drop" },
	{ 0x4710, "ivs uc_miss_drop" }, { 0x4718, "ivs mc_miss_drop" },
	{ 0x4720, "ivs bc_miss_drop" }, { 0x4728, "ivs misc_err_drop" },
	{ NP6X_IVS_MGM_DATI0, "ivs mgm_dati0" }, { NP6X_IVS_MGM_DATI1, "ivs mgm_dati1" },
};

/*
 * the registers (b) (H4, insertion of
 * the learnt FDB entry missing in the VLAN form), read by debugfs
 * swdev_dbgregs, one "name=value" line each. All plain reads of reg_bank
 * registers classed RO or RO-CNT; <cnt> = RO-CNT
 * (counter, auto_clear possible, reg-bank: compare two reads, the
 * ivs_mac counters srch/srch_hit/hw_lrn read monotonic in testing).
 * Left out: spvact/nptr/qwa/ctrl 0x4280 (RO-QWA!, destructive read,
 * reg-bank) and every QWA window; nothing in the p2a hole (0x1f100).
 */
struct fnp6x_h4_reg {
	u32 off;
	const char *name;
	u8 cnt;
};

static const struct fnp6x_h4_reg fnp6x_swdev_h4_regs[] = {
	{ 0x4760, "hw_rfh_cnt", 1 },
	{ 0x4700, "fwd_dis_drop_cnt", 1 }, { 0x4708, "1x_drop_cnt", 1 },
	{ 0x4710, "uc_miss_drop_cnt", 1 }, { 0x4718, "mc_miss_drop_cnt", 1 },
	{ 0x4720, "bc_miss_drop_cnt", 1 }, { 0x4728, "misc_err_drop_cnt", 1 },
	{ 0x47f0, "ulink_err_to_cpu_cnt", 1 }, { 0x47f8, "ulink_err_drop_cnt", 1 },
	{ 0x4800, "tbl_debug0", 0 }, { 0x4808, "tbl_debug1", 0 },
	{ 0x4880, "ins_hit_rp_fail_cnt", 1 }, { 0x4888, "ins_mis_rp_fail_cnt", 1 },
	{ 0x4890, "hw_ow_cnt", 1 },
	{ 0x4790, "eng_debug1", 0 }, { 0x4798, "eng_debug2", 0 },
	{ 0x47a8, "eng_debug4", 0 }, { 0x47b0, "eng_debug5", 0 },
	{ 0x47b8, "dsp_debug0", 0 }, { 0x47c0, "dsp_debug1", 0 }, { 0x47c8, "dsp_debug2", 0 },
	{ 0x4698, "pht_sz", 0 },
	{ 0x4730, "l3_proto_fltr0", 0 }, { 0x4738, "l3_proto_fltr1", 0 },
	{ 0x4740, "l4_type_fltr0", 0 }, { 0x4748, "l4_type_fltr1", 0 },
	{ 0x4750, "l3_l4_fltr_ctrl", 0 },
	{ 0x42c0, "spvact_p0debug", 0 }, { 0x42c8, "spvact_p1debug", 0 },
	{ 0x42d0, "spvact_p2debug", 0 }, { 0x42d8, "spvact_p3debug", 0 },
	{ 0x42b8, "spvact_phtsize", 0 },
	{ 0x1240, "port_map_p0debug", 0 }, { 0x1248, "port_map_p1debug", 0 },
	{ 0x1250, "port_map_p2debug", 0 }, { 0x1258, "port_map_p3debug", 0 },
};
#define NP6X_SWDEV_H4_N			ARRAY_SIZE(fnp6x_swdev_h4_regs)
#define NP6X_SWDEV_H4_ENG1		14	/* index of eng_debug1, decoded (fnp6x_bf_eng1) */
#define NP6X_SWDEV_H4_DSP2		20	/* index of dsp_debug2, decoded (fnp6x_bf_dsp2: fdb_wren 30) */

/* states of the action machine, ivs_mac_act_debug0 bits 0..17 (stock dump) */
static const char *const fnp6x_ivs_act_states[] = {
	"idl", "start", "wait0", "mir_wait", "mir_done", "ivs_l2_wait",
	"ivs_l2_mir_done", "ivs_l2_pr2tr", "ivs_l2_src", "ivs_l2_src_wait",
	"ivs_l2_pp", "ivs_l2_pp_wait", "ivs_l2_fltr", "ivs_l2_cpy", "ivs_l2_mac",
	"ivs_l3_start", "ivs_l3_wait", "ivs_l3_pr2tr",
};

/*
 * The states set in <act> (bits 17:0), comma separated, in <buf> (always
 * terminated; "-" when none, cut at <n> - 1). Returns the length written.
 */
static inline size_t fnp6x_ivs_states(u32 act, char *buf, size_t n)
{
	size_t k = 0;
	unsigned int i;
	const char *q;

	if (!n)
		return 0;
	for (i = 0; i < ARRAY_SIZE(fnp6x_ivs_act_states); i++) {
		if (!(act & BIT(i)))
			continue;
		if (k && k + 1 < n)
			buf[k++] = ',';
		for (q = fnp6x_ivs_act_states[i]; *q && k + 1 < n; q++)
			buf[k++] = *q;
	}
	if (!k && n > 1)
		buf[k++] = '-';
	buf[k] = 0;
	return k;
}

/*
 * Value "ivs <on>" writes to ivs_mac_ctrl, in <v>; 0 = refused. on 1: the
 * value read <old> with en set, only when en reads 0 and nothing is saved
 * (<saved> NULL); on 0: the saved value exact (<saved> not NULL).
 */
static inline int fnp6x_ivs_v(u32 on, u32 old, const u32 *saved, u32 *v)
{
	if (on == 1) {
		if (saved || (old & NP6X_IVS_MAC_CTRL_EN))
			return 0;
		*v = old | NP6X_IVS_MAC_CTRL_EN;
		return 1;
	}
	if (on == 0 && saved) {
		*v = *saved;
		return 1;
	}
	return 0;
}

/*
 * Guard of "ivs <0|1>", beside the others (it widens nothing else): with
 * NP6X_SSE_OK_CFG and NP6X_SSE_OK_IVS (set by that command around its
 * write only), ivs_mac_ctrl to the value decided (<v>) only.
 */
static inline int fnp6x_ivs_wr_allowed(u32 off, u32 val, unsigned int sse_ok, const u32 *v)
{
	const unsigned int need = NP6X_SSE_OK_CFG | NP6X_SSE_OK_IVS;

	if ((sse_ok & need) != need || !v)
		return 0;
	return off == NP6X_IVS_MAC_CTRL && val == *v;
}

/*
 * Value "ivsosw <step>" writes to osw_ivs_mac_ctrl, in <v>; 0 = refused.
 * ivsosw 1: en (bit 0) set on the value read, only
 * when en reads 0 and nothing is saved (<saved> NULL); ivsosw 2:
 * lpbk_src_xlt_en (bit 16) set on the value read, only after ivsosw 1 (saved,
 * en read 1) and while bit 16 reads 0; ivsosw 0: the saved value exact.
 */
static inline int fnp6x_ivsosw_v(u32 step, u32 old, const u32 *saved, u32 *v)
{
	switch (step) {
	case 1:
		if (saved || (old & NP6X_OSW_IVS_EN))
			return 0;
		*v = old | NP6X_OSW_IVS_EN;
		return 1;
	case 2:
		if (!saved || !(old & NP6X_OSW_IVS_EN) || (old & NP6X_OSW_IVS_LPBK_XLT))
			return 0;
		*v = old | NP6X_OSW_IVS_LPBK_XLT;
		return 1;
	case 0:
		if (!saved)
			return 0;
		*v = *saved;
		return 1;
	}
	return 0;
}

/* word of the flush command for address <addr> of the MAC table of the IVS; 0 = out of range */
static inline u32 fnp6x_ivs_flush_word(u32 addr)
{
	if (addr >= NP6X_IVS_FLUSH_N)
		return 0;
	return NP6X_IVS_MGM_START | addr << NP6X_IVS_MGM_ADDR_SHIFT | NP6X_IVS_MGM_CLR;
}

/* a word of mgm_cmd that starts a command is a flush word, nothing else */
static inline int fnp6x_ivs_mgm_ok(u32 val)
{
	u32 a = (val >> NP6X_IVS_MGM_ADDR_SHIFT) & 0x1fff;

	if (!(val & NP6X_IVS_MGM_START))
		return 1;
	return val == fnp6x_ivs_flush_word(a);
}

/*
 * Guard of "ivsosw" and "ivsflush", beside the others (it widens
 * nothing else): with NP6X_SSE_OK_CFG and NP6X_SSE_OK_IVSX (set by those
 * commands around each write only), the one register and value decided
 * (<w>: offset, value), among osw_ivs_mac_ctrl, mgm_cmd (a flush word, or
 * a word that starts nothing) and dati0/1.
 */
static inline int fnp6x_ivsx_wr_allowed(u32 off, u32 val, unsigned int sse_ok, const u32 *w)
{
	const unsigned int need = NP6X_SSE_OK_CFG | NP6X_SSE_OK_IVSX;

	if ((sse_ok & need) != need || !w || off != w[0] || val != w[1])
		return 0;
	switch (off) {
	case NP6X_OSW_IVS_MAC_CTRL:
	case NP6X_IVS_MGM_DATI0:
	case NP6X_IVS_MGM_DATI1:
		return 1;
	case NP6X_IVS_MGM_CMD:
		return fnp6x_ivs_mgm_ok(val);
	}
	return 0;
}

/*
 * buckets of a table: 0 or max = max, else from 1024 to max, a power of two
 * for the PHT (@pow2), a multiple of 1024 for the OFT
 */
static inline u32 fnp6x_sse_buckets(u32 want, u32 max, int pow2)
{
	if (!want || want == max)
		return max;
	if (want < NP6X_SSE_MIN_BUCKETS || want > max ||
	    (pow2 ? want & (want - 1) : want % NP6X_SSE_MIN_BUCKETS))
		return 0;	/* refused: the caller keeps max and says so */
	return want;
}

/* 
 * admission of a new flow by the capacity
 * of the engine, as the NP6Lite of the 60E. One flow =
 * one SSE entry here (one direction, one ingress LIF). Causes, checked in
 * this order: the fixed bound ft_max (0: none; flows held plus flows whose
 * delete is not posted yet), the host guard (0: none; flows held), the
 * OFT: admitted while the OFT free count, less the inserts posted since it
 * was read, less this one, stays at or above min_free (0: no check).
 */
enum fnp6x_ft_adm {
	NP6X_FT_ADM_OK,
	NP6X_FT_ADM_MAX,
	NP6X_FT_ADM_GUARD,
	NP6X_FT_ADM_OFT,
};

/* whether @n more inserts would leave fewer than @min_free OFT buckets free */
static inline int fnp6x_ft_oft_short(u32 oft_free, u32 posted, u32 n, u32 min_free)
{
	return (u64)oft_free < (u64)posted + n + min_free;
}

/*
 * min_free in force: oft_min_free, or 1 once the engine refused an insert
 * on this engine set-up (@refused) while oft_min_free is 0: a flow is
 * then never offered while the OFT shows no free bucket at all (without
 * it, a refused flow would be inserted, refused and inserted again at
 * each refresh of the flow table, the loop measured on the 60E).
 */
static inline u32 fnp6x_ft_min_free(u32 oft_min_free, u32 refused)
{
	return oft_min_free ? oft_min_free : (refused ? 1 : 0);
}

/*
 * @oft_ok: the OFT count may be judged (engine set up, count read); the
 * OFT is not judged without it, nor with min_free 0.
 */
static inline enum fnp6x_ft_adm fnp6x_ft_admit_dec(u32 flows, u32 dead, u32 max, u32 guard,
						   u32 min_free, int oft_ok, u32 oft_free,
						   u32 posted)
{
	if (max && (u64)flows + dead >= max)
		return NP6X_FT_ADM_MAX;
	if (guard && flows >= guard)
		return NP6X_FT_ADM_GUARD;
	if (min_free && oft_ok && fnp6x_ft_oft_short(oft_free, posted, 1, min_free))
		return NP6X_FT_ADM_OFT;
	return NP6X_FT_ADM_OK;
}

/*
 * Inserts refused by the engine, from instot (INSERTS) and inssucc
 * (INSERTS_OK), read only once the commands posted are taken: an insert
 * counted in instot at the previous sample (@ins_prev) is completed at the
 * next, oft_poll_ms later at least; the inserts refused are at least
 * @ins_prev - @ok_now - @gap0 (gap0: instot - inssucc at the engine
 * set-up), exactly that when no insert came in between. The count only
 * grows to that bound: how many to add to @refused (0 if none). Wraps of
 * the 32-bit counters cancel in the differences.
 */
static inline u32 fnp6x_ins_refused_new(u32 ins_prev, u32 ok_now, u32 gap0, u32 refused)
{
	u32 d = ins_prev - ok_now - gap0 - refused;

	return d < 0x80000000U ? d : 0;	/* (s32)d > 0, or 0 */
}

/*
 * matching of the refusals of the engine to their flows. Each
 * sample of instot/inssucc taken (fnp6x_ins_refused_new) opens a new
 * epoch; a flow keeps the epoch of its last insert. A refusal counted at
 * epoch @cur is one of the inserts counted in instot at the previous
 * sample, completed since: posted at epoch @cur - 2 or before, taken at
 * @cur - 1: inserted 2 to NP6X_FT_RP_SPAN epochs back (one more for a
 * slow completion), never later. Those flows get a query at once
 * (targeted), ahead of the rotation; a recent flow found missing is the
 * refused one: an entry the engine ages out is older than
 * NP6X_FT_RP_AGE_MS (no hardware ageing by default; ft_etmo_ms 30 s). The credit left
 * after the targeted rounds (np_ref_rounds) is dropped and counted: the
 * flow table runs the flow it belongs to in software, and the rotation
 * marks it lost (gone) as any other entry missing.
 */
#define NP6X_FT_RP_SPAN		3	/* epochs back targeted at a refusal counted */
#define NP6X_FT_RP_ROUNDS_MAX	16	/* np_ref_rounds at most */
#define NP6X_FT_RP_MAX		16384	/* recent flows kept at most (oldest out first) */
#define NP6X_FT_RP_AGE_MS	5000	/* a recent flow older than this: out, never matched */

/* whether a flow inserted at epoch @ep is within @span epochs of @cur (wraps cancel) */
static inline int fnp6x_rp_win(u32 ep, u32 cur, u32 span)
{
	return cur - ep <= span;
}

/* whether a flow inserted at epoch @ep may hold a refusal counted at @cur (2 to NP6X_FT_RP_SPAN back) */
static inline int fnp6x_rp_target(u32 ep, u32 cur)
{
	u32 d = cur - ep;

	return d >= 2 && d <= NP6X_FT_RP_SPAN;
}

/*
 * Whether a flow stays recent (matchable): younger than NP6X_FT_RP_AGE_MS
 * (@age_ms) and, past @keep epochs (@d), only while its targeted query
 * is not posted (@rpq).
 */
static inline int fnp6x_rp_stay(u32 d, u32 keep, int rpq, u32 age_ms)
{
	return age_ms < NP6X_FT_RP_AGE_MS && (d <= keep || rpq);
}

/* epochs a flow stays matchable: the targeting span plus the rounds */
static inline u32 fnp6x_rp_keep(u32 rounds)
{
	return NP6X_FT_RP_SPAN + rounds;
}

enum fnp6x_rp_act {
	NP6X_RP_NONE,
	NP6X_RP_TARGET,		/* query the recent flows not yet targeted for this refusal */
	NP6X_RP_ABANDON,	/* drop the credit left, counted */
};

/*
 * At a sample: @n refusals newly counted, @credit left to match (these
 * included), @pend targeted queries not posted yet, *@left rounds left,
 * @rounds (1..NP6X_FT_RP_ROUNDS_MAX) per refusal counted. A refusal
 * counted starts @rounds rounds (target now); each later sample with
 * credit and every targeted query posted spends one round, targets the
 * recent flows inserted since, and drops the credit at the last.
 */
static inline enum fnp6x_rp_act fnp6x_rp_step(u32 n, u32 credit, u32 pend, u32 *left, u32 rounds)
{
	if (n) {
		*left = rounds;
		return NP6X_RP_TARGET;
	}
	if (!credit) {
		*left = 0;
		return NP6X_RP_NONE;
	}
	if (pend)
		return NP6X_RP_NONE;	/* replies not all asked yet: no round spent */
	if (*left > 1) {
		(*left)--;
		return NP6X_RP_TARGET;
	}
	*left = 0;
	return NP6X_RP_ABANDON;
}

/*
 * Whether the last command posted on the transmit ring was taken by the
 * NP: ring of @size, @head = next entry not yet released (the done index
 * of the NP once cleaned), @tail = next entry to fill, @cmd_end = @tail
 * right after the last command was posted. Taken when @head reached
 * @cmd_end, or went past it (the distance from @head to @cmd_end is then
 * larger than the entries in flight); @cmd_end out of the ring = no
 * command posted yet (taken).
 */
static inline int fnp6x_cmd_taken(u32 head, u32 tail, u32 cmd_end, u32 size)
{
	u32 pend, dist;

	if (!size || head >= size || tail >= size || cmd_end >= size)
		return 1;
	pend = (tail + size - head) % size;
	dist = (cmd_end + size - head) % size;
	return !dist || dist > pend;
}

/*
 * One pass of the queries over a list rotated in place: at most
 * @scan flows looked at from the head, each due one queried while fewer
 * than @burst were, then moved to the tail with the flows not due; the
 * pass stops at the first due flow past the burst, which stays at the
 * head for the next pass. Every flow is so looked at within
 * flows / scan passes and none starves (before: the walk started again
 * from the head at each pass, the flows past the first burst-worth of
 * due ones were never queried). Returns the action for the flow at
 * position @i of the pass that is due (@due) after @queried queries:
 * 0 stop, 1 query and move, 2 move without query.
 */
static inline int fnp6x_ft_qpass_step(unsigned int i, unsigned int scan, int due,
				      unsigned int queried, unsigned int burst)
{
	if (i >= scan)
		return 0;
	if (!due)
		return 2;
	return queried < burst ? 1 : 0;
}

/* phtconf / oftconf: base 31:24, size in buckets 23:0 */
static inline u32 fnp6x_sse_tblconf(u32 base, u32 buckets)
{
	return (base & 0xff000000U) | (buckets & 0xffffffU);
}

/* hashprctl and hashmask from the PHT size (values of the stock firmware for 256 Ki buckets) */
static inline void fnp6x_sse_hash(u32 buckets, u32 *prctl, u32 *mask)
{
	u32 n = (buckets - 1) & 0xffffffU, h = 0;

	if (!n) {
		*prctl = 0;
		*mask = NP6X_SSE_HASHMASK_DEF;
		return;
	}
	while (n >> (h + 1))
		h++;
	*prctl = (h + 1) << 27 | n << (23 - h);
	*mask = (27 - h) | NP6X_SSE_HASHMASK_FIXED;
}

/*
 * the hwinit sequence files carry bases and table sizes; the value to
 * write instead at the five registers that depend on the window (@d) and
 * on the buckets in force (@n, @oft_n), else @val.
 */
static inline u32 fnp6x_ddr_seq_val(const struct fnp6x_layout *l, const struct fnp6x_ddr *d,
				    u32 n, u32 oft_n, u32 off, u32 val)
{
	u32 prctl, mask;

	fnp6x_sse_hash(n, &prctl, &mask);
	if (off == l->tce_base)
		return d->tce;
	switch (off) {
	case NP6X_SSE_PHTCONF:
		return fnp6x_sse_tblconf(d->pht, n);
	case NP6X_SSE_OFTCONF:
		return fnp6x_sse_tblconf(d->oft, oft_n);
	case NP6X_SSE_HASHPRCTL:
		return prctl;
	case NP6X_SSE_HASHMASK:
		return mask;
	}
	return val;
}

/* a CPU mapping of the tables: PHT or OFT of a board whose CPU sees them; the TCE is never mapped */
static inline int fnp6x_ddr_allowed(const struct fnp6x_ddr *d, u64 base, u64 size)
{
	if (!d->cpu || !fnp6x_ddr_sane(d) || !size)
		return 0;
	/* no base + size: it could wrap around, the size is checked first */
	return (base >= d->pht && size <= d->pht_size && base - d->pht <= d->pht_size - size) ||
	       (base >= d->oft && size <= d->oft_size && base - d->oft <= d->oft_size - size);
}

/* command word of an indirect table: index below n, bit 30 only if <wr> */
static inline int fnp6x_sse_tbl_cmd_ok(u32 val, u32 n, int wr)
{
	if (val & NP6X_TBL_CMD_WRITE) {
		if (!wr)
			return 0;
		val &= ~NP6X_TBL_CMD_WRITE;
	}
	return val < n;
}

/*
 * Guard of the SSE steps, beside fnp6x_wr_allowed (which it never widens
 * outside <sse_ok>): with NP6X_SSE_OK_CFG, the SSE configuration registers
 * the init writes (phtconf/oftconf only toward the PHT/OFT of the DDR,
 * within their size; srhtot and mapsel0/1 to zero only; sengena 0x3f
 * only), the ihp L4 table (index < 0x100) and the read commands of the
 * itp port_map and its chain, of iswa_mac, ivs_mb, ivs_mac and spvact; with NP6X_SSE_OK_FABRIC as well, itp yid to the
 * fabric TPID (0x88a8 valid) only; with NP6X_SSE_OK_YID_BACK, itp yid to
 * <yid_saved> only (the value read before the first change: restores do
 * not need sse_fabric); with NP6X_SSE_OK_FABRIC and NP6X_SSE_OK_QENA (set by "qena 1"
 * only), osw qena0 to NP6X_OSW_QENA_ALL only, its way back (BIT(0)) being
 * the one of the base guard. Any other register of the egress switch and
 * of the EHP stays refused. The itp port_map is a hashed table: none of its
 * rows is ever written here.
 * The tables of the base guard (port_action, lif_cfg, trunk, port_trunk…)
 * and the host queues stay with fnp6x_wr_allowed. Everything else is
 * refused: the AXI hole, the queue DMA parameters, any EHP register.
 */
static inline int fnp6x_sse_wr_allowed(const struct fnp6x_layout *l, const struct fnp6x_ddr *d,
				       u32 off, u32 val, unsigned int sse_ok, u32 yid_saved)
{
	int e2 = !!(sse_ok & NP6X_SSE_OK_FABRIC);

	if (!(sse_ok & NP6X_SSE_OK_CFG))
		return 0;
	if (off & 3 || off >= l->win_size || (off >= l->hole_lo && off < l->hole_hi))
		return 0;
	if (off == l->osw_qena0)
		return e2 && (sse_ok & NP6X_SSE_OK_QENA) && val == NP6X_OSW_QENA_ALL;
	switch (off) {
	case NP6X_SSE_IRQCSR:
	case NP6X_SSE_SRHCTL:
	case NP6X_SSE_HASHPRCTL:
	case NP6X_SSE_HASHMASK:
	case NP6X_SSE_ETMOTUNIT:
	case NP6X_SSE_ETMOCTL:
	case NP6X_SSE_FLUSHCTL:
		return 1;
	case NP6X_SSE_PHTCONF:
		return fnp6x_ddr_sane(d) && (val & 0xff000000U) == d->pht && (val & 0xffffffU) &&
		       (val & 0xffffffU) <= d->pht_size / NP6X_SSE_BUCKET;
	case NP6X_SSE_OFTCONF:
		return fnp6x_ddr_sane(d) && (val & 0xff000000U) == d->oft && (val & 0xffffffU) &&
		       (val & 0xffffffU) <= d->oft_size / NP6X_SSE_BUCKET;
	case NP6X_SSE_SRHTOT:
	case NP6X_SSE_MAPSEL0:
	case NP6X_SSE_MAPSEL1:
		return val == 0;
	case NP6X_SSE_SENGENA:
		return val == NP6X_SSE_SENGENA_ALL;
	case NP6X_ITP_YID:
		return (e2 && val == NP6X_ITP_YID_FABRIC) ||
		       ((sse_ok & NP6X_SSE_OK_YID_BACK) && val == yid_saved);
	case NP6X_IHP_L4:
		return fnp6x_sse_tbl_cmd_ok(val, NP6X_IHP_L4_N, 1);
	case NP6X_ITP_PORT_MAP:
		return fnp6x_sse_tbl_cmd_ok(val, NP6X_ITP_PORT_MAP_N, 0);
	case NP6X_ITP_PM_NPTR:
		return fnp6x_sse_tbl_cmd_ok(val, NP6X_ITP_PM_NPTR_N, 0);
	case NP6X_ISWA_MAC:	/* read commands; its one write: fnp6x_iswamac_wr_allowed */
		return fnp6x_sse_tbl_cmd_ok(val, NP6X_ISWA_MAC_N, 0);
	case NP6X_IVS_MB:	/* IVS tables and spvact: read commands only */
		return fnp6x_sse_tbl_cmd_ok(val, NP6X_IVS_MB_N, 0);
	case NP6X_IVS_MAC:
		return fnp6x_sse_tbl_cmd_ok(val, NP6X_IVS_MAC_N, 0);
	case NP6X_SPVACT:
		return fnp6x_sse_tbl_cmd_ok(val, NP6X_SPVACT_N, 0);
	}
	if (off > NP6X_IHP_L4 && off < NP6X_IHP_L4 + NP6X_TBL_LEN && !(off & 7))
		return 1;
	return 0;
}

/*
 * Session command: an 8-byte header (byte 0 = 0x80 | command, byte 1 =
 * total length / 8, byte 2 = 0, byte 3 = host queue, word 1 = argument,
 * 0 for an insert and an IPv4 delete), then the entry (insert, 128 bytes)
 * or its key (delete, 16 bytes).
 */
#define NP6X_SSE_CMD_INSERT		1
#define NP6X_SSE_CMD_DELETE		2
#define NP6X_SSE_ENTRY_LEN		128
#define NP6X_SSE_KEY4_LEN		16
#define NP6X_SSE_HDR_LEN		8
#define NP6X_TXD2_SSE_CMD		BIT(17)	/* bit 81: command to the SSE, not a frame */

static inline unsigned int fnp6x_sse_hdr(u8 *msg, unsigned int cmd, unsigned int body,
					 unsigned int hostq)
{
	unsigned int i;

	for (i = 0; i < NP6X_SSE_HDR_LEN; i++)
		msg[i] = 0;
	msg[0] = 0x80 | (cmd & 0x7f);
	msg[1] = (NP6X_SSE_HDR_LEN + body) / 8;
	msg[3] = hostq & 0xff;
	return NP6X_SSE_HDR_LEN + body;
}

/*
 * Transmit descriptor of a command: buffer address, length in word 1 bits 31:16 and word 2 bits
 * 15:0, end of packet (bit 80) and the SSE command bit (bit 81); no host
 * tag, no port, none of the frame control fields.
 */
static inline void fnp6x_sse_txd(u32 *d, u32 dma, u32 addr_hi, unsigned int len)
{
	d[0] = dma;
	d[1] = addr_hi | FIELD_PREP(NP6X_TXD1_FRAME_LEN, len);
	d[2] = FIELD_PREP(NP6X_TXD2_SEG_LEN, len) | NP6X_TXD2_EOP | NP6X_TXD2_SSE_CMD;
	d[3] = 0;
}

/*
 * Read only, debugfs txq0 and
 * txq0regs and the line after "freeze: host rings frozen (tx)". At the
 * TX freezes seen, the fetch index of the
 * host TX queue read done + 7/8: the descriptors done .. done + 7 are the
 * ones the NP took, shown with the last one posted (tail - 1).
 */
#define NP6X_TXQ0_NFETCH		8
#define NP6X_TXD1_ADDR_HI		GENMASK(7, 0)

struct fnp6x_txd_dec {
	u64 addr;		/* word 0 | word 1 bits 7:0 << 32 */
	u32 port, flen;		/* word 1 bits 15:8, 31:16 */
	u32 slen;		/* word 2 bits 15:0 */
	u32 rest;		/* word 2, other bits (frame control fields) */
	bool eop, sse;		/* bits 80, 81 */
};

static inline void fnp6x_txd_decode(const u32 *d, struct fnp6x_txd_dec *o)
{
	o->addr = d[0] | (u64)FIELD_GET(NP6X_TXD1_ADDR_HI, d[1]) << 32;
	o->port = FIELD_GET(NP6X_TXD1_PORT, d[1]);
	o->flen = FIELD_GET(NP6X_TXD1_FRAME_LEN, d[1]);
	o->slen = FIELD_GET(NP6X_TXD2_SEG_LEN, d[2]);
	o->eop = !!(d[2] & NP6X_TXD2_EOP);
	o->sse = !!(d[2] & NP6X_TXD2_SSE_CMD);
	o->rest = d[2] & ~(NP6X_TXD2_SEG_LEN | NP6X_TXD2_EOP | NP6X_TXD2_SSE_CMD);
}

/* command buffer slot that <addr> points at, -1 when out of the buffer or not on a slot start */
static inline int fnp6x_cmd_slot(u64 addr, u64 base, unsigned int size, unsigned int slot)
{
	if (!slot || addr < base || addr - base >= (u64)size * slot || (addr - base) % slot)
		return -1;
	return (int)((addr - base) / slot);
}

/*
 * Guard of debugfs txq0regs: words of a host queue register block that
 * the driver never read, 8 apart, below NP6X_Q_REGS_END: between DONE and
 * CTRL (0x058..0x0b0), between CTRL and IRQ_IDLE_TIMER (0x0c0..0x128),
 * past it (0x138..0x210). Anything else refused.
 */
static inline int fnp6x_txq0regs_ok(u32 qoff)
{
	if ((qoff & 7) || qoff >= NP6X_Q_REGS_END)
		return 0;
	return (qoff >= 0x058 && qoff <= 0x0b0) || (qoff >= 0x0c0 && qoff <= 0x128) ||
	       (qoff >= 0x138 && qoff <= 0x210);
}

/*
 * The console dump at a TX freeze prints the
 * words of txq0regs by runs of consecutive words (8 apart) that the guard
 * admits, at most NP6X_GEL_REGS_LINE a line: the number of words of the
 * run starting at <qoff>, 0 when <qoff> is not admitted.
 */
#define NP6X_GEL_REGS_LINE		8

static inline unsigned int fnp6x_txq0regs_run(u32 qoff)
{
	unsigned int n = 0;

	while (n < NP6X_GEL_REGS_LINE && fnp6x_txq0regs_ok(qoff + 8 * n))
		n++;
	return n;
}

/*
 * the dump is due once a TX freeze (16 or more in flight, done and
 * fetch still for ring_wd_ms, whether the guard declared a poll freeze
 * first or not), before freeze_panic; again only after the TX ring moved
 * (tx_ms back to 0).
 */
static inline int fnp6x_freeze_dump_due(u32 tx_ms, u32 lim_ms, int dumped)
{
	return lim_ms && tx_ms >= lim_ms && !dumped;
}

/*
 * Session entry, the NP6Lite one bit for bit:
 * fnp6l_sse_entry4 of the FortiSOC3 driver, unchanged but for the names.
 * Addresses and ports as on the wire; key = bytes 0-15 (protocol 103:96,
 * in_vid 115:104, pid_in 125:116, KEY_VALID 127); without options, the key
 * alone (a delete). Options: output (ACT_OUT_VALID, out_lif 489:480), dmac
 * (ACT_SET_DMAC, bytes 66-71), mtu, NAT (nsip/ndip/nsport/ndport: ACT_NAT_*
 * bits of bytes 19/21, translated tuple at bytes 72-83), out_vid, and a full
 * entry (ACT_SET_SMAC, ACT_DEC_TTL, multicast pointers, translated tuple at
 * bytes 72-83, bytes 104-127 = 0xff shaper null, form). Bit 176 is
 * never set (it inhibits the action of an IPv4 hit).
 */
struct fnp6x_sse_opt {
	u32 out, mtu;
	u8 dmac[6];
	bool has_out, has_mtu, has_dmac, full, smac, ttl, fch, fmc, fmtu, fform, fnd, fnip, fres;
	bool r104, r122, r125;	/* decomposition of the 104-127 block on top of the default (110+ = 0xff) */
	bool rz, rz123, rz124, rz126, rz127;	/* /55s: bytes 123,124,126,127 back to 0 */
	bool fresbad;	/* old fres form (it froze the engine), kept for comparison */
	u16 out_vid;
	bool has_nat;	/* any ns* != key */
	u32 nsip, ndip;		/* network order (__be32 in the driver) */
	u16 nsport, ndport;	/* network order */
};

#define NP6X_IPPROTO_TCP		6
#define NP6X_IPPROTO_UDP		17

static inline void fnp6x_sse_put_le16(u8 *p, u16 v)
{
	p[0] = v & 0xff;
	p[1] = v >> 8;
}

/* NAT action bits whenever the translated tuple differs from the key:
 * ACT_NAT_SADDR/DADDR = bits 4/5 of byte 19 (156/157), ACT_NAT_SPORT/DPORT =
 * bits 1/2 of byte 21 (169/170) */
static inline void fnp6x_sse_nat_bits(u8 *e, const struct fnp6x_sse_opt *o,
				      u32 sip, u16 sport, u32 dip, u16 dport)
{
	if (!o->has_nat)
		return;
	if (o->nsip != sip)
		e[19] |= BIT(4);		/* ACT_NAT_SADDR */
	if (o->ndip != dip)
		e[19] |= BIT(5);		/* ACT_NAT_DADDR */
	if (o->nsport != sport)
		e[21] |= BIT(1);		/* ACT_NAT_SPORT */
	if (o->ndport != dport)
		e[21] |= BIT(2);		/* ACT_NAT_DPORT */
}

/* addresses and ports in network order (u32/u16: the header also builds in a user-space test) */
static inline void fnp6x_sse_entry4(u8 *e, u8 proto, u32 sip, u16 sport,
				    u32 dip, u16 dport, u32 in_lif, u32 vid,
				    u32 hostq, u32 tmo, const struct fnp6x_sse_opt *o)
{
	u32 w;

	memcpy(e + 0, &sip, 4);
	memcpy(e + 4, &dip, 4);
	memcpy(e + 8, &sport, 2);
	memcpy(e + 10, &dport, 2);
	/* bits 103:96 protocol, 115:104 in_vid, 125:116 pid_in, 126 IPv6, 127 KEY_VALID */
	w = proto | FIELD_PREP(GENMASK(19, 8), vid) |
	    FIELD_PREP(GENMASK(29, 20), in_lif) | BIT(31);
	e[12] = w & 0xff;
	e[13] = (w >> 8) & 0xff;
	e[14] = (w >> 16) & 0xff;
	e[15] = w >> 24;
	if (!o)
		return;
	if (proto == NP6X_IPPROTO_TCP)
		e[22] |= GENMASK(3, 1);		/* bits 177-179 */
	e[23] = (e[23] & BIT(0)) | (hostq & 0x7f) << 1;	/* act_hqid 191:185 */
	fnp6x_sse_put_le16(e + 26, tmo);	/* shp_tmo 223:208 */
	if (o->full || o->smac)
		e[19] |= BIT(1);		/* ACT_SET_SMAC */
	if (o->full || o->ttl)
		e[19] |= BIT(6);		/* ACT_DEC_TTL */
	fnp6x_sse_nat_bits(e, o, sip, sport, dip, dport);
	if (o->full || o->fch || o->fmc) {
		memset(e + 32, 0xff, 3);	/* mc_nptr */
		memset(e + 36, 0xff, 3);	/* mc_tail */
	}
	if (o->full || o->fch || o->fmtu)
		fnp6x_sse_put_le16(e + 58, o->has_mtu ? o->mtu : 1500);
	if (o->full || o->fch || o->fform || o->fnd || o->fnip || o->fres || o->fresbad) {
		/* the translated tuple is written whenever has_nat, even
		 * without the full form (ns* alone, or with out/dmac) */
		if (o->full || o->fch || o->fform || o->fnd || o->has_nat) {
			memcpy(e + 72, &o->nsport, 2);	/* new_sport */
			memcpy(e + 74, &o->ndport, 2);	/* new_dport */
		}
		if (o->full || o->fch || o->fform || o->fnip || o->has_nat) {
			memcpy(e + 76, &o->nsip, 4);	/* new_sip */
			memcpy(e + 80, &o->ndip, 4);	/* new_dip */
		}
		if (o->full || o->fch || o->fform || o->fres) {
			/* stock form: 104-127 all 0xff (pshrp shaper null),
			   NO 0x0f at 122 nor proto at 125 */
			memset(e + 104, 0xff, 24);
		}
		if (o->fresbad) {	/* old form (it froze the engine), kept for comparison */
			memset(e + 104, 0xff, 18);
			e[122] = 0x0f;
			e[125] = proto == NP6X_IPPROTO_TCP ? 0x0b : 0x0c;
		}
	} else {
		memset(e + 110, 0xff, NP6X_SSE_ENTRY_LEN - 110);	/* reserved, all ones */
		/* fres = default + these three; each option alone isolates one piece */
		if (o->r104)
			memset(e + 104, 0xff, 6);	/* bytes 104-109 (110+ already 0xff) */
		if (o->r122)
			e[122] = 0x0f;
		if (o->r125)
			e[125] = proto == NP6X_IPPROTO_TCP ? 0x0b : 0x0c;
		if (o->rz) {	/* what fres really adds over r104+r122+r125 */
			e[123] = 0; e[124] = 0; e[126] = 0; e[127] = 0;
		}
		if (o->rz123) e[123] = 0;
		if (o->rz124) e[124] = 0;
		if (o->rz126) e[126] = 0;
		if (o->rz127) e[127] = 0;
		if (o->has_nat) {	/* translated tuple without the full form */
			memcpy(e + 72, &o->nsport, 2);
			memcpy(e + 74, &o->ndport, 2);
			memcpy(e + 76, &o->nsip, 4);
			memcpy(e + 80, &o->ndip, 4);
		}
		if (o->has_mtu)
			fnp6x_sse_put_le16(e + 58, o->mtu);
	}
	if (o->has_out) {
		e[19] |= BIT(3);		/* ACT_OUT_VALID (act_tgtv) */
		e[60] = o->out & 0xff;		/* pid_out 489:480 */
		e[61] = (e[61] & ~GENMASK(1, 0)) | (o->out >> 8 & 3);
	}
	if (o->out_vid) {
		e[62] = (o->out_vid >> 8) & 0x0f;	/* vtag_out, big-endian VID */
		e[63] = o->out_vid & 0xff;
	}
	if (o->has_dmac) {
		e[19] |= BIT(2);		/* ACT_SET_DMAC */
		memcpy(e + 66, o->dmac, 6);	/* dmac_addr0..5 */
	}
}

/*
 * Production entry of one IPv4 flow, the form
 * validated in testing: key, act_hqid, shp_tmo,
 * ACT_SET_SMAC + ACT_DEC_TTL, mc_nptr/mc_tail 0xff, mtu, new_* (the key when
 * nothing is translated), bytes 104-127 all 0xff (never 0x0f in 122 nor the
 * protocol in 125), ACT_NAT_* only for the fields changed, out LIF and
 * destination MAC. The same bytes as fnp6x_sse_entry4 with "full",
 * has_out and has_dmac (tests).
 * Addresses and ports in network order.
 */
struct fnp6x_sse_flow4 {
	u8 proto;
	u32 sip, dip, nsip, ndip;
	u16 sport, dport, nsport, ndport;
	u32 in_lif, out_lif, vid, hostq, tmo, mtu;
	bool count;
	bool acct;	/* (ft_acct): act_tatyp (172) next to act_taena (171) */
	u8 dmac[6];
	u16 out_vid;	/* (ft_vlan): VID of the 802.1Q tag put on output, 0 untagged */
	bool mcena;	/* (mcast_offload): act_mcena (175), routed multicast, one oif */
};

/*
 * 
 * act_mcena = bit 175 of the entry = bit 7 of byte 21, set by the stock
 * firmware on the entry of a routed multicast flow with one oif (mc_nptr
 * 0xffffff, mc_cnt 0, mc_tail_ptr 0xffffff: the null pointers of the full
 * form). The replication list of two oifs or more is not established.
 */
#define NP6X_SSE_E21_MCENA		BIT(7)

static inline void fnp6x_sse_entry4_stock(u8 *e, const struct fnp6x_sse_flow4 *f)
{
	struct fnp6x_sse_opt o = {
		.out = f->out_lif, .has_out = true,
		.mtu = f->mtu, .has_mtu = f->mtu != 0,
		.has_dmac = true, .full = true,
		.nsip = f->nsip, .ndip = f->ndip, .nsport = f->nsport, .ndport = f->ndport,
		.out_vid = f->out_vid,
	};

	memcpy(o.dmac, f->dmac, 6);
	o.has_nat = f->nsip != f->sip || f->ndip != f->dip ||
		    f->nsport != f->sport || f->ndport != f->dport;
	memset(e, 0, NP6X_SSE_ENTRY_LEN);
	fnp6x_sse_entry4(e, f->proto, f->sip, f->sport, f->dip, f->dport, f->in_lif, f->vid,
			 f->hostq, f->tmo, &o);
	if (f->count)
		e[21] |= BIT(3);	/* ACT_COUNT (bit 171) */
	if (f->acct)
		e[21] |= BIT(4);	/* act_tatyp (bit 172) */
	if (f->mcena)
		e[21] |= NP6X_SSE_E21_MCENA;	/* act_mcena (bit 175) */
}

/*
 * (mcast_offload): routed IPv4 multicast, one MFC of the kernel to
 * one entry. Reasons for an MFC left in software (debugfs np6xlite/mcast).
 */
enum {
	NP6X_MC_R_OK,
	NP6X_MC_R_OFF,		/* mcast_offload 0, or the engine stopping */
	NP6X_MC_R_GRP,		/* not a routable group (224.0.0.0/24, or not 224/4) */
	NP6X_MC_R_IIF,		/* iif vif unknown */
	NP6X_MC_R_NOOIF,	/* no oif */
	NP6X_MC_R_OIFS,		/* two oifs or more: replication list not established */
	NP6X_MC_R_TTL,		/* TTL threshold above 1 on the oif */
	NP6X_MC_R_PORT,		/* iif or oif not one port of ours (bridge of one port admitted) */
	NP6X_MC_R_VS,		/* member of the VS (the rule of fnp6x_ft_vs_ok) */
	NP6X_MC_R_MTU,		/* MTU of the oif above ft_mtu_max */
	NP6X_MC_R_BUSY,		/* key held by a flow of the flow table, or a delete still owed */
	NP6X_MC_R_FULL,		/* NP6X_MC_HW_MAX entries already */
	NP6X_MC_R_POST,		/* insert not posted (engine not ready, ring full): tried again */
	NP6X_MC_R_NOKEY,	/* admitted, no flow seen yet (key learned from the first packet) */
	NP6X_MC_R_NR
};

/* destination MAC of an IPv4 group (network order): 01-00-5e and the low 23 bits (RFC 1112 6.4, arp_mc_map) */
static inline void fnp6x_mc_dmac(u32 grp, u8 *mac)
{
	const u8 *g = (const u8 *)&grp;

	mac[0] = 0x01;
	mac[1] = 0x00;
	mac[2] = 0x5e;
	mac[3] = g[1] & 0x7f;
	mac[4] = g[2];
	mac[5] = g[3];
}

/* a group (network order) the NP may route: 224/4 but 224.0.0.0/24 (link-local, never routed) */
static inline int fnp6x_mc_grp_ok(u32 grp)
{
	const u8 *g = (const u8 *)&grp;

	return g[0] >= 224 && g[0] <= 239 && !(g[0] == 224 && g[1] == 0 && g[2] == 0);
}

/*
 * oifs of an MFC (<ttls>: TTL thresholds of the <n> vifs, 255 = not an oif),
 * its iif <parent> left out: their number; *oif the lowest, *thr the highest
 * threshold among them, *mask one bit per vif (n <= 32)
 */
static inline unsigned int fnp6x_mc_oifs(const u8 *ttls, unsigned int n, unsigned int parent,
					 int *oif, unsigned int *thr, u32 *mask)
{
	unsigned int i, c = 0;

	*oif = -1;
	*thr = 0;
	*mask = 0;
	for (i = 0; i < n && i < 32; i++) {
		if (ttls[i] >= 255 || i == parent)
			continue;
		if (!c++)
			*oif = i;
		if (ttls[i] > *thr)
			*thr = ttls[i];
		*mask |= 1u << i;
	}
	return c;
}

/* reason of the oif part: exactly one oif, threshold 0 or 1 */
static inline int fnp6x_mc_oif_reason(unsigned int noif, unsigned int thr)
{
	if (!noif)
		return NP6X_MC_R_NOOIF;
	if (noif > 1)
		return NP6X_MC_R_OIFS;
	if (thr > 1)
		return NP6X_MC_R_TTL;
	return NP6X_MC_R_OK;
}

/* 
 * the engine never hits an entry
 * whose key has protocol and ports 0 (wildcard); with the 5-tuple of the
 * flow (17/40100/5001) every frame hits. The stock firmware keys a routed
 * multicast session as any session: addresses, ports, protocol
 * (session dump). The key of a multicast entry is therefore learned
 * from the flow: a UDP datagram forwarded by ipmr in software (FORWARD hook,
 * after the firewall) gives (source, group, ports, iif, oif).
 *
 * Seen table (hook, softirq): one slot per flow seen, kept <hold> jiffies
 * after it was handed to the work so that the frames still in software
 * until the insert do not kick it again. Addresses and ports in network
 * order (u32/u16: the header also builds in a user-space test).
 */
struct fnp6x_mc_seen {
	u32 sip, grp;
	u16 sport, dport;
	int in, out;		/* ifindex of the iif and of the oif */
	unsigned long t;	/* jiffies of the last hand-over */
	bool used, pend;	/* pend: for the work */
};

static inline bool fnp6x_mc_seen_eq(const struct fnp6x_mc_seen *a, const struct fnp6x_mc_seen *b)
{
	return a->sip == b->sip && a->grp == b->grp && a->sport == b->sport &&
	       a->dport == b->dport && a->in == b->in && a->out == b->out;
}

/*
 * <c> seen at <now>: 1 = new for the work (kick it), 0 = already pending or
 * handed over less than <hold> ago, -1 = no slot (all pending or recent)
 */
static inline int fnp6x_mc_seen_put(struct fnp6x_mc_seen *s, unsigned int n,
				    const struct fnp6x_mc_seen *c, unsigned long now,
				    unsigned long hold)
{
	unsigned int i;
	int fr = -1;

	for (i = 0; i < n; i++) {
		if (s[i].used && fnp6x_mc_seen_eq(&s[i], c)) {
			if (s[i].pend || (long)(now - s[i].t) < (long)hold)
				return 0;
			s[i].pend = true;
			s[i].t = now;
			return 1;
		}
		if (fr < 0 && (!s[i].used || (!s[i].pend && (long)(now - s[i].t) >= (long)hold)))
			fr = i;
	}
	if (fr < 0)
		return -1;
	s[fr] = *c;
	s[fr].used = true;
	s[fr].pend = true;
	s[fr].t = now;
	return 1;
}

/* key of one flow of an MFC (network order); seq: order learned */
struct fnp6x_mc_key {
	u32 sip;
	u16 sport, dport;
	u8 proto;
	bool used;
	u64 seq;
};

/*
 * slot of <k> among the <n> keys of an MFC: its own if learned already
 * (*isnew 0), else a free one, else the oldest learned (*isnew 1: the caller
 * writes the key, the entry of the slot replaced is deleted by the sync)
 */
static inline int fnp6x_mc_key_slot(const struct fnp6x_mc_key *ks, unsigned int n,
				    const struct fnp6x_mc_key *k, int *isnew)
{
	unsigned int i;
	int fr = -1, old = -1;

	*isnew = 0;
	for (i = 0; i < n; i++) {
		if (!ks[i].used) {
			if (fr < 0)
				fr = i;
			continue;
		}
		if (ks[i].sip == k->sip && ks[i].sport == k->sport &&
		    ks[i].dport == k->dport && ks[i].proto == k->proto)
			return i;
		if (old < 0 || ks[i].seq < ks[old].seq)
			old = i;
	}
	*isnew = 1;
	return fr >= 0 ? fr : old;
}

/*
 * Flow table offload: one FLOW_ACTION_MANGLE of nf_flow_table_offload.c
 * applied to a copy of the header it edits (Ethernet 14 bytes, IPv4 20,
 * TCP/UDP ports 4), as act_pedit does: word = (word & mask) | val, both in
 * network order, at a 4-aligned offset. <set> collects the bytes written
 * (bit i = byte i, mask bits clear). -1 when the word does not fit.
 */
static inline int fnp6x_ft_mangle(u8 *hdr, unsigned int len, u32 off, u32 val, u32 mask,
				  u32 *set)
{
	unsigned int i;
	u32 w;

	if ((off & 3) || off + 4 > len || len > 32)
		return -1;
	memcpy(&w, hdr + off, 4);
	w = (w & mask) | (val & ~mask);
	memcpy(hdr + off, &w, 4);
	for (i = 0; i < 4; i++)
		if (((const u8 *)&mask)[i] != 0xff)
			*set |= 1u << (off + i);
	return 0;
}

/*
 * may a routed flow from a port to another be offloaded, given that
 * each is a member of the VS (<in_vs>, <out_vs>)? Neither member: yes.
 * Both members (the only VS of the driver: the same VS): with
 * ft_sw_routed (<swr>). One member only (a routed port to or from the
 * bridge of the VS, as with the default lan bridge of two lan ports or
 * more): with ft_sw_mixed (<mix>); the end on the member is the one of a
 * flow between two members (key of a frame switched by the IVS on input,
 * LIF of the member on output).
 */
static inline int fnp6x_ft_vs_ok(int in_vs, int out_vs, int swr, int mix)
{
	if (!in_vs && !out_vs)
		return 1;
	if (in_vs && out_vs)
		return swr;
	return mix;
}

/* 
 * key of the SSE entry of a flow
 * whose input is a member of the VS (<swr>: a flow between two members,
 * or from a member to a port out of the VS). A frame switched by the IVS while
 * the members are in the untagged form (not <vl_form>) is looked up with pid_in
 * = the vsid of the VS and in_vid 0 (grid of sse_cmd: 200/200 at (72, 0), 0
 * at the 18 other points, the LIF of the member 65/0 included); a flow
 * whose input is out of the VS or <vskey> 0 (ft_swr_vskey N) keep the LIF of input
 * and its VID. In the VLAN form (<vl_form>, not measured) the key
 * candidate is <vkey> (ft_swr_vkey): 0 = the LIF of the
 * member and its VID, 1 = vsid and vid 0 (the measured untagged form), 2 = vsid
 * and the VID, 3 = the LIF of the member and vid 0. Writes <*lif> <*vid>.
 */
static inline void fnp6x_ft_swr_key(int swr, int vl_form, int vskey, unsigned int vkey,
				    unsigned int vsid, unsigned int in_lif, u32 in_vid,
				    unsigned int *lif, u32 *vid)
{
	if (swr && !vl_form && vskey) {
		*lif = vsid;
		*vid = 0;
		return;
	}
	if (swr && vl_form) {
		switch (vkey) {
		case 1:
			*lif = vsid;
			*vid = 0;
			return;
		case 2:
			*lif = vsid;
			*vid = in_vid;
			return;
		case 3:
			*lif = in_lif;
			*vid = 0;
			return;
		default:
			break;	/* 0 and the rest: the LIF of the member and its VID */
		}
	}
	*lif = in_lif;
	*vid = in_vid;
}

/*
 * vsid given to fnp6x_ft_swr_key for a flow whose input is a member of
 * the VS. In the VLAN form (<vl_on>, one VS per VID, vsid 0x48 + 3k) the
 * IVS switches a frame in the VS of its VID: the tag <in_vid>, or the PVID
 * <pvid> of the input port when untagged. That VS is the one whose face
 * the frame reaches, hence its vsid in the key, as the VS 0x48 in the untagged
 * form. <vids>[k] = VID of the VS k (0: slot free), <hw> bit k = the VS k
 * written (k 0 always). The VS 0x48 when <on> is 0 or out of the VLAN form;
 * 0 (no VS) with no VID or a VID without a written VS: the NP does not switch
 * such a frame, no key of a VS ever matches it.
 */
static inline unsigned int fnp6x_ft_swr_vsid(int on, int vl_on, u32 in_vid, u16 pvid,
					     const u16 *vids, u64 hw, unsigned int n)
{
	u32 v = in_vid ? in_vid : pvid;
	unsigned int k;

	if (!on || !vl_on)
		return NP6X_SWDEV_VSID;
	if (!v)
		return 0;
	for (k = 0; k < n && k < NP6X_VL_VS_MAX; k++)
		if (vids[k] == v)
			return k && !(hw & BIT_ULL(k)) ? 0 : NP6X_VL_VSID(k);
	return 0;
}

/* the key candidate <vkey> is made of the vsid (fnp6x_ft_swr_key) */
static inline int fnp6x_ft_swr_need_vs(int swr, int vl_form, unsigned int vkey)
{
	return swr && vl_form && (vkey == 1 || vkey == 2);
}

/*
 * VLANs of the bridge the hardware does not hold: <sw>[vid] = the members
 * (bits of fnp6x_vl_vs.mbr) that asked for it and were refused. One member
 * refused refuses the VID on every member, as long as one of them has it: a
 * VID half in the hardware would lose its frames, the bridge forwards nothing
 * that comes marked as switched already. Returns 1 when <vid> stays in software.
 */
static inline int fnp6x_vl_sw_add(u32 *sw, unsigned int vid, u32 bit)
{
	if (!sw[vid])
		return 0;
	sw[vid] |= bit;
	return 1;
}

/* VID of a frame received on a member: its 802.1Q tag, else the PVID of the member (0 none) */
static inline unsigned int fnp6x_vl_rx_vid(int tagged, u16 tci, u16 pvid)
{
	unsigned int v = tagged ? tci & 0xfff : 0;

	return v ? v : pvid;
}

/*
 * (B-ii): what the driver does with iswa_mac[LIF]
 * of a member port (the source the NP writes on the wire, act_smac): set to
 * the bridge MAC <brmac> while <n> flows between two members of the VS
 * whose rule writes the bridge MAC leave by it, with <on> (ft_swr_iswamac),
 * the VS up (<up>), the port a member (<member>) in the untagged form (not
 * <vl_form>); put back once <applied> (the MAC written, 0 none) is no longer
 * wanted; written again when the bridge MAC changed. NP6X_BII_*.
 */
enum { NP6X_BII_KEEP, NP6X_BII_SET, NP6X_BII_BACK, NP6X_BII_MAC };

static inline int fnp6x_bii_act(unsigned int n, int on, int up, int member, int vl_form,
				u64 brmac, u64 applied)
{
	int want = n && on && up && member && !vl_form && brmac;

	if (!applied)
		return want ? NP6X_BII_SET : NP6X_BII_KEEP;
	if (!want)
		return NP6X_BII_BACK;
	return applied == brmac ? NP6X_BII_KEEP : NP6X_BII_MAC;
}

/*
 * (B-ii): the iswa_mac entry <w> of a member LIF with the MAC <mac>
 * (byte 0 at bits 7:0, as fnp6x_swdev_iswamac and step l), the flags, the
 * bits of datah above the MAC and the words +0x18/+0x20 of the entry read
 * before (<saved>) kept.
 */
static inline void fnp6x_bii_w(u32 *w, const u32 *saved, const u8 *mac)
{
	w[0] = mac[0] | mac[1] << 8 | mac[2] << 16 | (u32)mac[3] << 24;
	w[1] = (saved[1] & ~(u32)NP6X_ISWA_MAC_HI) | mac[4] | mac[5] << 8;
	w[2] = saved[2];
	w[3] = saved[3];
}

/* why a flow is not offloaded (debugfs ft: refused_<reason>) */
enum {
	NP6X_FT_OK,
	NP6X_FT_R_PORT,		/* in/out port not allowed (ft_in_ports/ft_out_ports, VS member, LIF) */
	NP6X_FT_R_MAC,		/* destination MAC not whole, source MAC not the one of the out LIF */
	NP6X_FT_R_NAT,		/* a header field other than addresses/ports, or SNAT and DNAT together */
	NP6X_FT_R_PROTO,	/* not IPv4/IPv6 TCP/UDP, IPv6 off (ft_v6), or the protocol not enabled (ft_tcp/ft_udp) */
	NP6X_FT_R_BUSY,		/* key still held by another flow (live or being deleted) */
	NP6X_FT_R_OTHER,	/* keys, actions, MTU */
	NP6X_FT_R_NR
};

#define NP6X_FT_ETH_DST		0x03fu	/* bytes 0-5 of the Ethernet header copy */
#define NP6X_FT_ETH_SRC		0xfc0u	/* bytes 6-11 */
#define NP6X_FT_IP_ADDRS	0xff000u	/* bytes 12-19 of the IPv4 header copy */
#define NP6X_FT_L4_PORTS	0xfu	/* bytes 0-3 of the TCP/UDP header copy */
/* the core bounds it by ft_mtu_max (1500 by default); 1500 for a header read alone */
#ifndef NP6X_FT_MTU_MAX
#define NP6X_FT_MTU_MAX		1500
#endif

/* 
 * the source MAC the
 * decision (fnp6x_ft_decide/decide6) checks a rewritten source against.
 * The out LIF's (<lif_mac>), as before; for a flow out of a member of the
 * VS (<swr>: between two members, or from a port out of the VS; <brm> =
 * ft_swr_brmac) that rewrites the whole source to the MAC of the bridge
 * (<br_mac>, non-NULL: out through br0, the only source the stack writes),
 * that MAC: both directions admitted.
 * The NP writes the source of the out LIF on the wire anyway (act_smac,
 * iswa_mac of the out LIF; no source field in the entry). *alt = 1 when
 * the bridge MAC is the one returned.
 */
static inline const u8 *fnp6x_ft_smac_ref(const u8 *eth, u32 eth_set, const u8 *lif_mac,
					  const u8 *br_mac, int swr, int brm, int *alt)
{
	*alt = 0;
	if (!swr || !brm || !br_mac || (eth_set & NP6X_FT_ETH_SRC) != NP6X_FT_ETH_SRC ||
	    !memcmp(eth + 6, lif_mac, 6) || memcmp(eth + 6, br_mac, 6))
		return lif_mac;
	*alt = 1;
	return br_mac;
}

/*
 * Former MACs of the bridge of the VS. The flow table resolves the source
 * MAC of a flow once, when the flow is created, and keeps it with the flow:
 * a flow created before the bridge changed its MAC still rewrites the
 * source to the former MAC when it is offered again (the flows out of a
 * member are deleted at the change), and is refused until it ends. With
 * <on>, a whole source equal to one of the <n> former MACs <old> (big
 * endian, as ether_addr_to_u64; 0 = empty slot) of a flow out of a member
 * (<swr>, <brm>, the bridge MAC <br_mac> set) is admitted as the bridge
 * MAC: the NP writes the current bridge MAC on the wire (act_smac, ft_swr_smac),
 * the source of every flow created since. Applied only when
 * fnp6x_ft_smac_ref admitted neither the LIF MAC nor the bridge MAC
 * (<ref> its return, *alt 0); *alt = NP6X_FT_BRMAC_OLD when admitted.
 */
#define NP6X_BRMAC_OLD_N	4
#define NP6X_FT_BRMAC_OLD	2
static inline const u8 *fnp6x_ft_smac_old(const u8 *eth, u32 eth_set, const u8 *ref,
					  const u8 *lif_mac, const u8 *br_mac, int swr, int brm,
					  int on, const u64 *old, unsigned int n, int *alt)
{
	u64 s = 0;
	unsigned int i;

	if (*alt || !on || !swr || !brm || !br_mac ||
	    (eth_set & NP6X_FT_ETH_SRC) != NP6X_FT_ETH_SRC || !memcmp(eth + 6, lif_mac, 6))
		return ref;
	for (i = 0; i < 6; i++)
		s = s << 8 | eth[6 + i];
	for (i = 0; i < n; i++)
		if (old[i] && old[i] == s) {
			*alt = NP6X_FT_BRMAC_OLD;
			return eth + 6;
		}
	return ref;
}

/*
 * (ft_br1_smac): a port of ours alone in a bridge (the only NP port among
 * its lowers, out of the VS) stays a routed port: its flows leave the stack
 * through the bridge with the bridge MAC as the source. That MAC is the
 * MAC of the port only while the bridge took it; a bridge whose MAC came
 * from another port (a member gone since: the bridge keeps the MAC it was
 * given) or that was given one leaves every flow out of the port refused.
 * While src_mac of otrunk_portcfg[LIF of the port] holds the bridge MAC
 * (<br1_mac>, non-NULL only then: the source the NP writes on the wire),
 * a whole source equal to it is admitted for a flow out of the port
 * outside the VS (<vs_out> 0). Applied only when nothing was admitted
 * before (<ref> = <lif_mac>); *alt = 1 when admitted.
 */
static inline const u8 *fnp6x_ft_smac_br1(const u8 *eth, u32 eth_set, const u8 *ref,
					  const u8 *lif_mac, const u8 *br1_mac, int vs_out,
					  int on, int *alt)
{
	*alt = 0;
	if (ref != lif_mac || !on || vs_out || !br1_mac ||
	    (eth_set & NP6X_FT_ETH_SRC) != NP6X_FT_ETH_SRC || !memcmp(eth + 6, lif_mac, 6) ||
	    memcmp(eth + 6, br1_mac, 6))
		return ref;
	*alt = 1;
	return br1_mac;
}

/*
 * (ft_br1_smac): the MAC src_mac of otrunk_portcfg[LIF] of a port should
 * hold (ether_addr_to_u64, 0 = the MAC of the port, nothing held): <on>,
 * the port enslaved to a bridge (<bridge>) whose NP ports number <n_np>
 * (1: this port alone), not a member of the VS (<member>), its LIF MAC
 * known (<ok>), the bridge MAC <br> other than the port MAC <port>.
 */
static inline u64 fnp6x_br1_mac(int on, int bridge, unsigned int n_np, int member, int ok,
				u64 br, u64 port)
{
	if (!on || !bridge || n_np != 1 || member || !ok || !br || br == port)
		return 0;
	return br;
}

/* (ft_br1_smac): what to do with the entry holding <have> (0 none) when <want> is asked (NP6X_BII_*) */
static inline int fnp6x_br1_act(u64 want, u64 have)
{
	if (!have)
		return want ? NP6X_BII_SET : NP6X_BII_KEEP;
	if (!want)
		return NP6X_BII_BACK;
	return want == have ? NP6X_BII_KEEP : NP6X_BII_MAC;
}

/*
 * (lag_smac, C1): a
 * flow out through the bond (lag_out) leaves the stack with the source of
 * the bond, or of the bridge above the bond, not of the member it is sent
 * by (<ref>, its lif_mac, or the bridge MAC of fnp6x_ft_smac_ref): with
 * <on>, the reference is the MAC of the bond (<bond_mac>, non-NULL), and
 * the MAC of its bridge upper (<up_mac>, NULL: none) is the alternate one.
 * No source rewritten whole: <ref> (the decision refuses a partial one
 * anyway). Software only: what the NP writes on the wire is unchanged
 * (C2, out of scope). *alt = 1 the bond MAC, 2 the bridge one, 0 <ref>.
 */
#define NP6X_FT_LAGMAC_BOND	1
#define NP6X_FT_LAGMAC_UP	2
static inline const u8 *fnp6x_ft_smac_lag(const u8 *eth, u32 eth_set, const u8 *ref, int lag_out,
					  int on, const u8 *bond_mac, const u8 *up_mac, int *alt)
{
	*alt = 0;
	if (!on || !lag_out || !bond_mac || (eth_set & NP6X_FT_ETH_SRC) != NP6X_FT_ETH_SRC)
		return ref;
	if (up_mac && !memcmp(eth + 6, up_mac, 6)) {
		*alt = NP6X_FT_LAGMAC_UP;
		return up_mac;
	}
	*alt = NP6X_FT_LAGMAC_BOND;
	return bond_mac;
}

/*
 * Flow table offload: decision on one flow once the MANGLE actions of its
 * rule are applied (fnp6x_ft_mangle) to the header copies <eth> (16), <ip>
 * (20, addresses of the key in 12-19 beforehand) and <l4> (4, ports of the
 * key beforehand), <*_set> the bytes written. <f> holds the key (proto,
 * sip, dip, sport, dport); filled here: dmac, new_*, mtu. The destination
 * MAC must be written whole; a source MAC written must be the one the out
 * LIF got at probe (<lif_mac>, valid when <lif_mac_ok>); only addresses and
 * ports may change, never SNAT and DNAT together (an entry the engine does
 * not take); MTU of the out port at most NP6X_FT_MTU_MAX. Returns NP6X_FT_OK or the
 * reason (NP6X_FT_R_*).
 */
static inline int fnp6x_ft_decide(struct fnp6x_sse_flow4 *f, const u8 *eth, u32 eth_set,
				  const u8 *ip, u32 ip_set, const u8 *l4, u32 l4_set,
				  const u8 *lif_mac, bool lif_mac_ok, unsigned int mtu)
{
	bool snat, dnat;

	if ((eth_set & NP6X_FT_ETH_DST) != NP6X_FT_ETH_DST || !lif_mac_ok ||
	    (eth_set & ~(NP6X_FT_ETH_DST | NP6X_FT_ETH_SRC)) ||
	    ((eth_set & NP6X_FT_ETH_SRC) && memcmp(eth + 6, lif_mac, 6)))
		return NP6X_FT_R_MAC;
	if ((ip_set & ~NP6X_FT_IP_ADDRS) || (l4_set & ~NP6X_FT_L4_PORTS))
		return NP6X_FT_R_NAT;
	memcpy(f->dmac, eth, 6);
	memcpy(&f->nsip, ip + 12, 4);
	memcpy(&f->ndip, ip + 16, 4);
	memcpy(&f->nsport, l4 + 0, 2);
	memcpy(&f->ndport, l4 + 2, 2);
	snat = f->nsip != f->sip || f->nsport != f->sport;
	dnat = f->ndip != f->dip || f->ndport != f->dport;
	if (snat && dnat)
		return NP6X_FT_R_NAT;
	if (mtu > NP6X_FT_MTU_MAX)
		return NP6X_FT_R_OTHER;
	f->mtu = mtu;
	return NP6X_FT_OK;
}

/*
 * IPv6 entry: the form of the IPv6 session
 * builder of the stock driver on the
 * actions of the IPv4 production entry (fnp6x_sse_entry4_stock). Key bytes
 * 0-15 as in IPv4 but for bit 126 (t, IPv6): source address bytes 0-3 at
 * 0-3 and 4-15 at 84-95, destination 0-3 at 4-7 and 4-15 at 96-107; bit 176
 * (act_nl3tp) set; bytes 116-127 all 0xff (104-115 hold addresses, never
 * 0xff); one translated address only (16 bytes: 0-7 at 76-83, 8-15 at
 * 108-115) with ACT_NAT_SADDR or ACT_NAT_DADDR, both together refused
 * (fnp6x_ft_decide6). The delete and query key is 40 bytes:
 * bytes 0-15 of the entry, then source address 4-15 and destination 4-15
 * (laid out so by the stock delete of an IPv6 session).
 * <quirk>: test switches for the IPv6 unknowns (NP6X_FT6_Q_*),
 * 0 = the form above.
 */
#define NP6X_SSE_KEY6_LEN		40
#define NP6X_FT6_Q_NO_NL3TP		0x1	/* bit 176 left clear */
#define NP6X_FT6_Q_NO_T			0x2	/* bit 126 left clear in the entry (the key keeps it) */
#define NP6X_FT6_Q_DKEY_NOV		0x4	/* KEY_VALID (127) clear in the 40-byte key, as the stock delete */
#define NP6X_FT6_Q_MC0			0x8	/* mc_nptr/mc_tail (32-34, 36-38) left 0 */
#define NP6X_FT6_Q_MASK			0xf

struct fnp6x_sse_flow6 {
	u32 in_lif, out_lif, vid, hostq, tmo, mtu;
	u16 sport, dport, nsport, ndport;		/* network order */
	u16 out_vid;	/* (ft_vlan): VID of the 802.1Q tag put on output, 0 untagged */
	u8 proto;
	bool count;
	bool acct;	/* (ft_acct): act_tatyp (172) */
	u8 dmac[6];
	u8 quirk;	/* NP6X_FT6_Q_* bits only */
	u8 sip[16], dip[16], nsip[16], ndip[16];	/* network order */
};

/* bytes 0-15: addresses 0-3, ports, protocol 103:96, in_vid 115:104, pid_in 125:116, t 126, v 127 */
static inline void fnp6x_sse_key6_head(u8 *e, const struct fnp6x_sse_flow6 *f, bool t, bool v)
{
	u32 w;

	memcpy(e + 0, f->sip, 4);
	memcpy(e + 4, f->dip, 4);
	memcpy(e + 8, &f->sport, 2);
	memcpy(e + 10, &f->dport, 2);
	w = f->proto | FIELD_PREP(GENMASK(19, 8), f->vid) |
	    FIELD_PREP(GENMASK(29, 20), f->in_lif) | (t ? BIT(30) : 0) | (v ? BIT(31) : 0);
	e[12] = w & 0xff;
	e[13] = (w >> 8) & 0xff;
	e[14] = (w >> 16) & 0xff;
	e[15] = w >> 24;
}

/* the 40-byte key of a delete or query of an IPv6 session */
static inline void fnp6x_sse_key6(u8 *k, const struct fnp6x_sse_flow6 *f)
{
	memset(k, 0, NP6X_SSE_KEY6_LEN);
	fnp6x_sse_key6_head(k, f, true, !(f->quirk & NP6X_FT6_Q_DKEY_NOV));
	memcpy(k + 16, f->sip + 4, 12);
	memcpy(k + 28, f->dip + 4, 12);
}

static inline void fnp6x_sse_entry6_stock(u8 *e, const struct fnp6x_sse_flow6 *f)
{
	bool snat = memcmp(f->nsip, f->sip, 16) != 0, dnat = memcmp(f->ndip, f->dip, 16) != 0;
	const u8 *na = snat ? f->nsip : f->ndip;

	memset(e, 0, NP6X_SSE_ENTRY_LEN);
	fnp6x_sse_key6_head(e, f, !(f->quirk & NP6X_FT6_Q_NO_T), true);
	memcpy(e + 84, f->sip + 4, 12);
	memcpy(e + 96, f->dip + 4, 12);
	memset(e + 116, 0xff, NP6X_SSE_ENTRY_LEN - 116);	/* pshrp v6, shaper null */
	e[19] |= BIT(1) | BIT(6);		/* ACT_SET_SMAC, ACT_DEC_TTL (hop limit) */
	if (f->proto == NP6X_IPPROTO_TCP)
		e[22] |= GENMASK(3, 1);		/* bits 177-179 */
	if (!(f->quirk & NP6X_FT6_Q_NO_NL3TP))
		e[22] |= BIT(0);		/* act_nl3tp (176) */
	e[23] = (f->hostq & 0x7f) << 1;		/* act_hqid 191:185 */
	fnp6x_sse_put_le16(e + 26, f->tmo);	/* shp_tmo 223:208 */
	if (!(f->quirk & NP6X_FT6_Q_MC0)) {
		memset(e + 32, 0xff, 3);	/* mc_nptr */
		memset(e + 36, 0xff, 3);	/* mc_tail */
	}
	fnp6x_sse_put_le16(e + 58, f->mtu ? f->mtu : 1500);
	memcpy(e + 72, &f->nsport, 2);		/* new_sport */
	memcpy(e + 74, &f->ndport, 2);		/* new_dport */
	if (f->nsport != f->sport)
		e[21] |= BIT(1);		/* ACT_NAT_SPORT */
	if (f->ndport != f->dport)
		e[21] |= BIT(2);		/* ACT_NAT_DPORT */
	if (snat != dnat) {			/* one address only: SNAT and DNAT never reach here */
		e[19] |= snat ? BIT(4) : BIT(5);	/* ACT_NAT_SADDR / ACT_NAT_DADDR */
		memcpy(e + 76, na, 8);		/* new_addr 0-7 */
		memcpy(e + 108, na + 8, 8);	/* new_addr 8-15 */
	}
	e[19] |= BIT(3);			/* ACT_OUT_VALID */
	e[60] = f->out_lif & 0xff;		/* pid_out 489:480 */
	e[61] = f->out_lif >> 8 & 3;
	if (f->out_vid) {			/* vtag_out 511:496, as IPv4 */
		e[62] = (f->out_vid >> 8) & 0x0f;
		e[63] = f->out_vid & 0xff;
	}
	e[19] |= BIT(2);			/* ACT_SET_DMAC */
	memcpy(e + 66, f->dmac, 6);
	if (f->count)
		e[21] |= BIT(3);		/* ACT_COUNT (bit 171) */
	if (f->acct)
		e[21] |= BIT(4);		/* act_tatyp (bit 172) */
}

/* fnp6x_ft_mangle on the 40-byte IPv6 header copy: <set> on 64 bits */
static inline int fnp6x_ft_mangle6(u8 *hdr, unsigned int len, u32 off, u32 val, u32 mask,
				   u64 *set)
{
	unsigned int i;
	u32 w;

	if ((off & 3) || off + 4 > len || len > 64)
		return -1;
	memcpy(&w, hdr + off, 4);
	w = (w & mask) | (val & ~mask);
	memcpy(hdr + off, &w, 4);
	for (i = 0; i < 4; i++)
		if (((const u8 *)&mask)[i] != 0xff)
			*set |= 1ULL << (off + i);
	return 0;
}

#define NP6X_FT_IP6_ADDRS	0xffffffff00ULL	/* bytes 8-39 of the IPv6 header copy */

/*
 * fnp6x_ft_decide for IPv6: <ip> = copy of the IPv6 header (40, addresses
 * of the key in 8-39 beforehand), <ip_set> its bytes written; same rules
 * (destination MAC whole, source MAC of the out LIF, only addresses and
 * ports, SNAT and DNAT never together, MTU at most NP6X_FT_MTU_MAX). Fills dmac,
 * new_*, mtu of <f>.
 */
static inline int fnp6x_ft_decide6(struct fnp6x_sse_flow6 *f, const u8 *eth, u32 eth_set,
				   const u8 *ip, u64 ip_set, const u8 *l4, u32 l4_set,
				   const u8 *lif_mac, bool lif_mac_ok, unsigned int mtu)
{
	bool snat, dnat;

	if ((eth_set & NP6X_FT_ETH_DST) != NP6X_FT_ETH_DST || !lif_mac_ok ||
	    (eth_set & ~(NP6X_FT_ETH_DST | NP6X_FT_ETH_SRC)) ||
	    ((eth_set & NP6X_FT_ETH_SRC) && memcmp(eth + 6, lif_mac, 6)))
		return NP6X_FT_R_MAC;
	if ((ip_set & ~NP6X_FT_IP6_ADDRS) || (l4_set & ~NP6X_FT_L4_PORTS))
		return NP6X_FT_R_NAT;
	memcpy(f->dmac, eth, 6);
	memcpy(f->nsip, ip + 8, 16);
	memcpy(f->ndip, ip + 24, 16);
	memcpy(&f->nsport, l4 + 0, 2);
	memcpy(&f->ndport, l4 + 2, 2);
	snat = memcmp(f->nsip, f->sip, 16) || f->nsport != f->sport;
	dnat = memcmp(f->ndip, f->dip, 16) || f->ndport != f->dport;
	if (snat && dnat)
		return NP6X_FT_R_NAT;
	if (mtu > NP6X_FT_MTU_MAX)
		return NP6X_FT_R_OTHER;
	f->mtu = mtu;
	return NP6X_FT_OK;
}

/*
 * (ft_vlan): 802.1Q in the offloaded flows.
 * The parser of the NP always removes the C-tag (TPID 0x8100,
 * itp vlanid) of a frame it receives and puts its VID in the key of the
 * session lookup (in_vid 115:104); on output the engine tags the frame
 * with vtag_out (bytes 62-63, big-endian VID) when it is not zero, and
 * sends it untagged otherwise. The entry has no push/pop bit: the VLAN
 * part of a flow rule is only the VID of the key and the VID of output.
 * The rule of nf_flow_table_offload.c, path of a flow table whose devices
 * are the ports (forward path, XMIT_DIRECT): a flow entering through an
 * 802.1Q upper of a port matches the VLAN key of that VID with one
 * VLAN_POP; a flow leaving through one has one VLAN_PUSH of its VID; the
 * neighbour path (the upper itself in the table) redirects to the upper,
 * whose VID is then the one of output. Accepted: TPID 0x8100 only, VID
 * 1..4094 matched whole and nothing else of the tag (priority, inner
 * tag), at most one tag each way. Refused (NP6X_FT_R_OTHER): a CVLAN key,
 * a VLAN mangle, a match without its pop or a pop without a match, two
 * pops or two pushes, a push next to a redirect to an upper, 802.1ad.
 * VIDs in host order. 0 = accepted, <in_vid>/<out_vid> set (0 = untagged).
 */
#define NP6X_FT_TPID_8021Q		0x8100
#define NP6X_FT_VID_MASK		0x0fff
#define NP6X_ITP_VLANID			0x1410
/* itp vlanid: TPID 0x8100 (wire order 0x0081) recognised on input, valid (16) */
#define NP6X_ITP_VLANID_C		0x00010081

struct fnp6x_ft_vl {
	bool key;		/* FLOW_DISSECTOR_KEY_VLAN in the rule */
	u16 key_vid, key_vid_mask, key_tpid, key_tpid_mask;
	u8 key_prio_mask;
	bool cvlan;		/* FLOW_DISSECTOR_KEY_CVLAN in the rule */
	unsigned int pop, push, mangle;
	u16 push_vid, push_proto;
	u8 push_prio;
	u16 out_dev_vid;	/* redirect to an 802.1Q upper of a port: its VID */
	bool out_dev_bad;	/* redirect to an upper of another protocol */
};

static inline bool fnp6x_ft_vid_ok(unsigned int vid)
{
	return vid >= 1 && vid <= 4094;
}

static inline int fnp6x_ft_vlan(const struct fnp6x_ft_vl *v, u32 *in_vid, u32 *out_vid)
{
	*in_vid = 0;
	*out_vid = 0;
	if (v->cvlan || v->mangle || v->pop > 1 || v->push > 1 || v->out_dev_bad)
		return NP6X_FT_R_OTHER;
	if (v->key) {
		if (!v->pop || v->key_tpid != NP6X_FT_TPID_8021Q || v->key_tpid_mask != 0xffff ||
		    v->key_vid_mask != NP6X_FT_VID_MASK || v->key_prio_mask ||
		    !fnp6x_ft_vid_ok(v->key_vid))
			return NP6X_FT_R_OTHER;
		*in_vid = v->key_vid;
	} else if (v->pop) {
		return NP6X_FT_R_OTHER;
	}
	if (v->push) {
		if (v->out_dev_vid || v->push_proto != NP6X_FT_TPID_8021Q || v->push_prio ||
		    !fnp6x_ft_vid_ok(v->push_vid))
			return NP6X_FT_R_OTHER;
		*out_vid = v->push_vid;
	} else if (v->out_dev_vid) {
		if (!fnp6x_ft_vid_ok(v->out_dev_vid))
			return NP6X_FT_R_OTHER;
		*out_vid = v->out_dev_vid;
	}
	return NP6X_FT_OK;
}

/* itp vlanid at the activation of ft_vlan: the value to write, or 0 when it already is the C-tag one */
static inline u32 fnp6x_ft_vlid_want(u32 cur)
{
	return cur == NP6X_ITP_VLANID_C ? 0 : NP6X_ITP_VLANID_C;
}

/* the guard of that register: the C-tag value, or back to the value read before (<saved>) */
static inline int fnp6x_ft_vlid_wr_ok(u32 off, u32 val, bool armed, u32 saved)
{
	return armed && off == NP6X_ITP_VLANID && (val == NP6X_ITP_VLANID_C || val == saved);
}

/* query of one IPv4 session: the 16-byte key of a delete, reply as an NP message */
#define NP6X_SSE_CMD_QUERY		3

/*
 * Header of a message of the NP (ft6q): as read on the replies to
 * insert and delete ("01 01 11 00" for an insert of
 * 136 bytes, "01 02 04 00" for a delete of 32): byte 0 status [hyp.],
 * byte 1 command, byte 2 total length / 8, byte 3 host queue [hyp.],
 * word 1 (bytes 4-7, little endian) argument [hyp.]. Returns 0 when <len>
 * holds the header, -1 otherwise.
 */
struct fnp6x_sse_rsp {
	unsigned int st, cmd, words, q, arg;
};

static inline int fnp6x_sse_rsp_decode(const u8 *m, unsigned int len, struct fnp6x_sse_rsp *r)
{
	if (len < NP6X_SSE_HDR_LEN)
		return -1;
	r->st = m[0];
	r->cmd = m[1];
	r->words = m[2];
	r->q = m[3];
	r->arg = m[4] | m[5] << 8 | m[6] << 16 | (u32)m[7] << 24;
	return 0;
}

/*
 * Messages of the NP read for the flows.
 * Type = byte 1 (the stock message dispatch), length =
 * byte 2 x 8 (several messages may share one receive buffer):
 *   1  session data: reply to a query (cmd 3) or echo of an insert; a query
 *      reply carries back in bytes 4-7 the cookie (24 bits) posted in word 1
 *      of the query (the stock handler matches [rx+4]); words > 16
 *      = hit, the whole 128-byte entry at +8; otherwise a miss;
 *   2  "session closed" (hdl_sess_timeout): reply to a delete, and 7-8 a
 *      second for a live TCP flow: key at +8
 *      (16 bytes IPv4, 40 IPv6 with bit 126 = t), then two words (+24/+28
 *      IPv4, +48/+52 IPv6), bytes then packets of the entry since its last
 *      such message, not totals.
 * Counters of an entry: bits 335:312 tac_bcnt, 351:336 tac_pcnt (width
 * [hyp.]), timestamp 255:224 (last hit [hyp.]). A data message without
 * cookie (insert echo, or a query whose cookie the engine does not give
 * back [hyp.]) carries its key for a match by key: bytes 0-15 of the
 * entry, and for IPv6 (t, bit 126) the address bytes 84-107 (the 40-byte
 * key of fnp6x_sse_key6).
 */
#define NP6X_SSE_MSG_DATA		1
#define NP6X_SSE_MSG_CLOSED		2
#define NP6X_SSE_QHIT_WORDS		17	/* words of a hit (> 16) */
#define NP6X_SSE_COOKIE_MASK		0xffffffU
#define NP6X_SSE_TS_OFF			28
#define NP6X_SSE_BCNT_OFF		39
#define NP6X_SSE_PCNT_OFF		42
#define NP6X_SSE_BCNT_BITS		24
#define NP6X_SSE_PCNT_BITS		16
#define NP6X_FT_EV_N			256	/* bound of the query replies awaited (ft_q_evcap, ft_q_burst) */
#define NP6X_FT_EV_RING			8192	/* events queued from the receive path (ft_ev_ring) */
#define NP6X_FT_EV_LOT_MAX		1024	/* events of one lot of ft_ev_work at most (ft_ev_lot) */
#define NP6X_FT_HBITS0			10	/* embedded flow indexes (fallback of ft_hash_bits) */
#define NP6X_SSE_CLOSED4_LEN		32
#define NP6X_SSE_CLOSED6_LEN		56

/* header of a query: as fnp6x_sse_hdr, with the cookie in word 1 */
static inline unsigned int fnp6x_sse_query_hdr(u8 *msg, unsigned int keylen, unsigned int hostq,
					       u32 cookie)
{
	unsigned int len = fnp6x_sse_hdr(msg, NP6X_SSE_CMD_QUERY, keylen, hostq);

	cookie &= NP6X_SSE_COOKIE_MASK;
	msg[4] = cookie & 0xff;
	msg[5] = (cookie >> 8) & 0xff;
	msg[6] = cookie >> 16;
	msg[7] = 0;
	return len;
}

enum { NP6X_SSE_EV_NONE, NP6X_SSE_EV_QHIT, NP6X_SSE_EV_QMISS, NP6X_SSE_EV_CLOSED };

struct fnp6x_sse_ev {
	u8 type;		/* NP6X_SSE_EV_* */
	u8 keylen;		/* CLOSED, and QHIT without cookie: 16 or 40 */
	u32 cookie;		/* QHIT/QMISS; 0: match by key */
	u32 pcnt, bcnt, ts;	/* QHIT: raw counters of the entry */
	u32 byte, pkt;		/* CLOSED: the two words after the key, in that order (not totals) */
	u8 key[40];
	u32 seq;		/* order of its queueing by the receive path (ft_ev_rx) */
	u64 t;			/* local_clock() at its queueing (age at its dequeue) */
};

/*
 * (ft_del_closed) Order of an event against the post of a delete: <seq>
 * its rank in the event ring, <mark> the rank the next event would take,
 * read once the delete was posted. True when the event was queued after
 * that read, so after the post: only such a type-2 message can be the
 * reply of the engine to that delete. Ranks wrap (u32).
 */
static inline bool fnp6x_ev_after(u32 seq, u32 mark)
{
	return (s32)(seq - mark) >= 0;
}

static inline u32 fnp6x_le32(const u8 *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

/*
 * One message at <m> (<len> bytes left in the buffer) to <ev>: returns its
 * length (to step to the next), 0 when no message fits (end of buffer).
 * ev->type NONE for any message the flows do not read (insert echo: cookie 0).
 */
static inline unsigned int fnp6x_sse_msg_parse(const u8 *m, unsigned int len,
					       struct fnp6x_sse_ev *ev)
{
	unsigned int ml, words;
	const u8 *e;

	memset(ev, 0, sizeof(*ev));
	if (len < NP6X_SSE_HDR_LEN)
		return 0;
	words = m[2];
	ml = words * 8;
	if (!words || ml > len)
		return 0;
	switch (m[1]) {
	case NP6X_SSE_MSG_DATA:
		ev->cookie = fnp6x_le32(m + 4) & NP6X_SSE_COOKIE_MASK;
		if (words < NP6X_SSE_QHIT_WORDS) {
			if (ev->cookie)
				ev->type = NP6X_SSE_EV_QMISS;
			break;
		}
		e = m + NP6X_SSE_HDR_LEN;
		ev->type = NP6X_SSE_EV_QHIT;
		memcpy(ev->key, e, NP6X_SSE_KEY4_LEN);
		ev->keylen = NP6X_SSE_KEY4_LEN;
		if (e[15] & 0x40) {	/* t: IPv6 */
			memcpy(ev->key + 16, e + 84, 12);
			memcpy(ev->key + 28, e + 96, 12);
			ev->keylen = NP6X_SSE_KEY6_LEN;
		}
		ev->ts = fnp6x_le32(e + NP6X_SSE_TS_OFF);
		ev->bcnt = e[NP6X_SSE_BCNT_OFF] | e[NP6X_SSE_BCNT_OFF + 1] << 8 |
			   e[NP6X_SSE_BCNT_OFF + 2] << 16;
		ev->pcnt = e[NP6X_SSE_PCNT_OFF] | e[NP6X_SSE_PCNT_OFF + 1] << 8;
		break;
	case NP6X_SSE_MSG_CLOSED:
		if (ml >= NP6X_SSE_CLOSED6_LEN && (m[23] & 0x40)) {
			ev->keylen = NP6X_SSE_KEY6_LEN;
		} else if (ml >= NP6X_SSE_CLOSED4_LEN) {
			ev->keylen = NP6X_SSE_KEY4_LEN;
		} else {
			break;
		}
		ev->type = NP6X_SSE_EV_CLOSED;
		memcpy(ev->key, m + NP6X_SSE_HDR_LEN, ev->keylen);
		/* bytes first (+24 IPv4, +48 IPv6), then packets, as the stock firmware reads them */
		ev->byte = fnp6x_le32(m + NP6X_SSE_HDR_LEN + ev->keylen);
		ev->pkt = fnp6x_le32(m + NP6X_SSE_HDR_LEN + ev->keylen + 4);
		break;
	}
	return ml;
}

/*
 * b2: the
 * FLUSHCTL bit of the init clears about 10 s before the engine takes
 * commands again (the first inserts were answered 11 s after "engine on",
 * the first flow stayed in software meanwhile). After the flush, one query
 * of a key no flow has (UDP 0.0.0.0:0 -> 0.0.0.0:0, LIF 0, VID 0,
 * KEY_VALID set) is posted with its own cookie; any message received after
 * it (a query that misses is answered, "neg ... msg +1")
 * proves the round-trip. The flow cookies stay below the probe one
 * (idr_alloc in fnp6x_ft_sinit).
 */
#define NP6X_SSE_PROBE_COOKIE		NP6X_SSE_COOKIE_MASK
/* cookies of the queries confirming the deletes of SA sessions, below the probe; flows below these */
#define NP6X_IPS_QCK_N			4096u
#define NP6X_IPS_QCK0			(NP6X_SSE_PROBE_COOKIE - NP6X_IPS_QCK_N)
#define NP6X_IPS_PD_KEYS		8u	/* cookies of a pending SA delete: one batch of its keys */
#define NP6X_IPS_PD_HIT			2
#define NP6X_IPS_PD_MISS		1
#define NP6X_SSE_RT_MIN_MS		100
#define NP6X_SSE_RT_MAX_MS		60000

enum {
	NP6X_SSE_RT_NONE,	/* not run (engine set up before, or not yet) */
	NP6X_SSE_RT_WAIT,	/* query posted, no message yet */
	NP6X_SSE_RT_OK,		/* a message after the query: commands taken */
	NP6X_SSE_RT_LATE,	/* none within sse_rt_ms: engine on anyway (as before) */
	NP6X_SSE_RT_NOPOST,	/* query not posted: engine on anyway (as before) */
	NP6X_SSE_RT_STOP,	/* shutdown meanwhile: engine left off */
};

static inline unsigned int fnp6x_sse_probe_query(u8 *msg, unsigned int hostq)
{
	unsigned int i;

	for (i = 0; i < NP6X_SSE_HDR_LEN + NP6X_SSE_KEY4_LEN; i++)
		msg[i] = 0;
	fnp6x_sse_entry4(msg + NP6X_SSE_HDR_LEN, NP6X_IPPROTO_UDP, 0, 0, 0, 0, 0, 0,
			 hostq, 0, NULL);
	return fnp6x_sse_query_hdr(msg, NP6X_SSE_KEY4_LEN, hostq, NP6X_SSE_PROBE_COOKIE);
}

static inline unsigned int fnp6x_sse_rt_limit(unsigned int ms)
{
	if (ms < NP6X_SSE_RT_MIN_MS)
		return NP6X_SSE_RT_MIN_MS;
	if (ms > NP6X_SSE_RT_MAX_MS)
		return NP6X_SSE_RT_MAX_MS;
	return ms;
}

/*
 * b2, relecture M1: the whole bring-up under fnp6x_sse_lock (flush,
 * then the wait for the reply) bounded to NP6X_SSE_LOCK_MAX_MS, whatever
 * sse_rt_ms (a bind waits on that lock under RTNL): the wait gets <limit>
 * (fnp6x_sse_rt_limit) or what is left of the bound after <spent_ms>,
 * the smaller, never less than NP6X_SSE_RT_MIN_MS.
 */
#define NP6X_SSE_LOCK_MAX_MS		15000

static inline unsigned int fnp6x_sse_rt_budget(unsigned int limit, unsigned int spent_ms)
{
	unsigned int left = NP6X_SSE_RT_MIN_MS;

	if (spent_ms < NP6X_SSE_LOCK_MAX_MS - NP6X_SSE_RT_MIN_MS)
		left = NP6X_SSE_LOCK_MAX_MS - spent_ms;
	return limit < left ? limit : left;
}

/* one step of the wait: rx_msg m0 before the post, m now, waited_ms so far */
static inline int fnp6x_sse_rt_step(u64 m0, u64 m, unsigned int waited_ms,
				    unsigned int limit_ms, bool stopping)
{
	if (m != m0)
		return NP6X_SSE_RT_OK;
	if (stopping)
		return NP6X_SSE_RT_STOP;
	if (waited_ms >= limit_ms)
		return NP6X_SSE_RT_LATE;
	return NP6X_SSE_RT_WAIT;
}

/* bounded fallback: only a shutdown leaves the engine off */
static inline bool fnp6x_sse_rt_ready(int st)
{
	return st == NP6X_SSE_RT_OK || st == NP6X_SSE_RT_LATE || st == NP6X_SSE_RT_NOPOST;
}

/* the reply to the probe query (hit or miss with its cookie): not a flow's */
static inline bool fnp6x_sse_ev_probe(const struct fnp6x_sse_ev *ev)
{
	return (ev->type == NP6X_SSE_EV_QMISS || ev->type == NP6X_SSE_EV_QHIT) &&
	       ev->cookie == NP6X_SSE_PROBE_COOKIE;
}

static inline const char *fnp6x_sse_rt_name(int st)
{
	static const char *const n[] = { "none", "wait", "ok", "late", "nopost", "stop" };

	return st >= 0 && st < (int)(sizeof(n) / sizeof(n[0])) ? n[st] : "?";
}

/* keys equal but for t (126) and KEY_VALID (127): the engine may drop v on a timeout */
static inline int fnp6x_sse_key_eq(const u8 *a, const u8 *b, unsigned int len)
{
	return len >= NP6X_SSE_KEY4_LEN && !memcmp(a, b, 15) && ((a[15] ^ b[15]) & 0x3f) == 0 &&
	       !memcmp(a + 16, b + 16, len - 16);
}

/* a counter of <bits> extended in software: the step since the last read added */
static inline u64 fnp6x_ctr_ext(u64 *acc, u32 *last, u32 now, unsigned int bits)
{
	u32 mask = bits >= 32 ? 0xffffffffU : (1U << bits) - 1;
	u32 d = (now - *last) & mask;

	*acc += d;
	*last = now & mask;
	return d;
}

/*
 * Counters of a flow. The engine counts in the entry (tac_pcnt 16 bits,
 * tac_bcnt 24 bits) since its last type-2 message: it sends one, and starts
 * again from zero with a new timestamp, at the overflow of either counter,
 * at the first packet past shp_tmo, and at the delete. The total is so the
 * sum of the messages plus what the entry holds now: nothing is estimated,
 * and a counter that went back is never taken for an overflow.
 *
 * "Segment": what the entry counts between two messages, known by its
 * timestamp. sp/sb: the messages. lp/lb: the open segment as last read (by a
 * query or in the DDR). wp/wb: what was read of segments closed since, whose
 * message is still on its way (<wait> of them): it takes their place when it
 * comes; lost, what was read of them stays (fnp6x_ctr2_late). pk/by: the
 * total, which never goes back.
 */
#define NP6X_CTR_LATE_MS		5000	/* a message on its way for longer: lost */

struct fnp6x_ctr2 {
	u64 pk, by;			/* totals */
	u64 sp, sb;			/* settled: the messages, and the segments whose message was lost */
	u32 lp, lb, ts;			/* open segment as last read, <known> */
	u32 wp, wb, wj;			/* closed, message awaited; jiffies of the last one closed */
	u32 cp, cb, cts;		/* segment closed by the last message, as read before it, <cknown> */
	u8 wait;
	bool known, cknown;
};

/* the totals after a step, the steps returned in <dp>/<db> */
static inline void fnp6x_ctr2_sum(struct fnp6x_ctr2 *c, u32 *dp, u32 *db)
{
	u64 p = c->sp + c->wp + c->lp, b = c->sb + c->wb + c->lb;

	*dp = p > c->pk ? p - c->pk : 0;
	*db = b > c->by ? b - c->by : 0;
	c->pk += *dp;
	c->by += *db;
}

/*
 * the entry read: raw counters and timestamp. True when it moved since the
 * last read or message. A read older than what is known counts for nothing:
 * timestamp behind, counters behind at the same timestamp, or the segment the
 * last message closed (a reply it overtook, one at most).
 */
static inline bool fnp6x_ctr2_read(struct fnp6x_ctr2 *c, u32 p, u32 b, u32 ts, u32 now,
				   u32 *dp, u32 *db)
{
	bool moved;

	p &= (1U << NP6X_SSE_PCNT_BITS) - 1;
	b &= (1U << NP6X_SSE_BCNT_BITS) - 1;
	*dp = 0;
	*db = 0;
	if (c->cknown) {
		c->cknown = false;
		if (ts == c->cts && p >= c->cp && b >= c->cb)
			return false;
	}
	if (c->known && ts == c->ts) {
		if (p < c->lp || b < c->lb)
			return false;
		moved = p != c->lp || b != c->lb;
	} else if (c->known) {
		if ((s32)(ts - c->ts) < 0)
			return false;
		/* closed since, its message not seen yet */
		c->wp += c->lp;
		c->wb += c->lb;
		c->wj = now;
		if (c->wait < 255)
			c->wait++;
		moved = true;
	} else {
		moved = p || b;
	}
	c->known = true;
	c->ts = ts;
	c->lp = p;
	c->lb = b;
	fnp6x_ctr2_sum(c, dp, db);
	return moved;
}

/* a type-2 message: the whole of a closed segment */
static inline void fnp6x_ctr2_msg(struct fnp6x_ctr2 *c, u32 p, u32 b, u32 *dp, u32 *db)
{
	c->sp += p;
	c->sb += b;
	if (c->wait) {			/* of a segment already seen closed */
		c->wp -= p < c->wp ? p : c->wp;
		c->wb -= b < c->wb ? b : c->wb;
		if (!--c->wait) {
			c->wp = 0;
			c->wb = 0;
		}
	} else if (!c->known || (p >= c->lp && b >= c->lb)) {	/* of the open one */
		c->cknown = c->known;
		c->cts = c->ts;
		c->cp = c->lp;
		c->cb = c->lb;
		c->known = false;
		c->lp = 0;
		c->lb = 0;
	}				/* else of one never read, before the open one */
	fnp6x_ctr2_sum(c, dp, db);
}

/* messages awaited for too long taken as lost: their count returned, what was read kept */
static inline unsigned int fnp6x_ctr2_late(struct fnp6x_ctr2 *c, u32 now, u32 bound)
{
	unsigned int n = c->wait;

	if (!n || now - c->wj <= bound)
		return 0;
	c->sp += c->wp;
	c->sb += c->wb;
	c->wp = 0;
	c->wb = 0;
	c->wait = 0;
	return n;
}

/* the entry inserted (again): counters from zero, totals kept */
static inline void fnp6x_ctr2_open(struct fnp6x_ctr2 *c)
{
	c->sp = c->pk;
	c->sb = c->by;
	c->wp = 0;
	c->wb = 0;
	c->wait = 0;
	c->lp = 0;
	c->lb = 0;
	c->known = false;
	c->cknown = false;
}

/*
 * A delete of a flow (or of a session of an SA) is not taken as done when
 * posted: its key is queried after it, and only a miss of a query posted
 * after the last delete confirms it (a type-2 message alone also comes for
 * a live entry; with ft_del_closed, one queued after the post of the
 * delete confirms it, fnp6x_del_step_cl). Step of one pending delete: OK confirmed;
 * TMO past the age bound unconfirmed (the caller decides); WAIT a reply
 * awaited, or no cookie to query with; QUERY a query to post (none in
 * flight, or the last one unanswered for too long); REPOST the entry
 * still answered a hit: the delete posted again while <posts> is below
 * <max_posts>, else queried again.
 */
enum { NP6X_DEL_WAIT, NP6X_DEL_OK, NP6X_DEL_TMO, NP6X_DEL_QUERY, NP6X_DEL_REPOST };

#define NP6X_DEL_POSTS		3	/* deletes posted per key at most while its entry answers */
#define NP6X_DEL_QLATE_MS	100	/* a query unanswered this long is posted again */
#define NP6X_DEL_PASS_MS	10	/* pass of the dead list while a delete awaits its confirmation */

static inline int fnp6x_del_step(bool miss, bool hit, bool q_inflight, bool q_late,
				 unsigned int posts, unsigned int max_posts, bool aged, bool can_query)
{
	if (miss)
		return NP6X_DEL_OK;
	if (aged)
		return NP6X_DEL_TMO;
	if (!can_query)
		return NP6X_DEL_WAIT;
	if (hit)
		return posts < max_posts ? NP6X_DEL_REPOST : NP6X_DEL_QUERY;
	if (q_inflight && !q_late)
		return NP6X_DEL_WAIT;
	return NP6X_DEL_QUERY;
}

/*
 * (ft_del_closed) A delete of a flow confirmed by the type-2 message of
 * its key, once posted: the engine sends one for each entry it takes out.
 * A query of the key is then only a fallback, posted when no such message
 * came within NP6X_DEL_FB_MS of the last post; a hit or a miss of a query
 * already posted, or the age bound, is taken as before (fnp6x_del_step).
 * The fallback awaits the reply of any query left unreplied, as the
 * queries of the counters do (ft_q_ack_ms).
 * <by_closed> ft_del_closed set; <fb_due> the fallback window passed.
 */
#define NP6X_DEL_FB_MS		200

static inline int fnp6x_del_step_cl(bool by_closed, bool fb_due, bool miss, bool hit, bool q_inflight,
				    bool q_late, unsigned int posts, unsigned int max_posts, bool aged,
				    bool can_query)
{
	if (by_closed && !fb_due && !miss && !hit && !aged)
		return NP6X_DEL_WAIT;
	return fnp6x_del_step(miss, hit, q_inflight, q_late, posts, max_posts, aged, can_query);
}

/*
 * (ft_del_closed) Budget of the fallback queries confirming deletes, on top
 * of the reply awaited, apart from the step of the counters' queries: <rate> a second, <ms> since the last
 * refill, at most <cap> held. Returns the tokens now held.
 */
static inline unsigned int fnp6x_dq_refill(unsigned int tok, unsigned int ms, unsigned int rate,
					   unsigned int cap)
{
	u64 t = tok + (u64)ms * rate / 1000;

	return t > cap ? cap : (unsigned int)t;
}

/*
 * Batch of the keys of a pending SA delete (its own session, the e4i of
 * its flows): the NP6X_IPS_PD_KEYS cookies of its slot confirm the keys
 * [base, base + w), w = min(n - base, NP6X_IPS_PD_KEYS), one batch after
 * the other. <ok> keys of the batch missed; <quiet> no query posted with
 * a cookie of the slot is left unanswered. WAIT the batch is not
 * confirmed yet; NEXT the cookies of the slot go to the next batch; MOVE
 * the next batch needs another (quiet) slot: a reply still awaited on
 * this one (late, or lost) must never be read as one of a key of the next
 * batch; DONE every key of every batch missed.
 */
enum { NP6X_PDB_WAIT, NP6X_PDB_NEXT, NP6X_PDB_MOVE, NP6X_PDB_DONE };

static inline unsigned int fnp6x_pd_batch_w(unsigned int base, unsigned int n)
{
	if (base >= n)
		return 0;
	return n - base < NP6X_IPS_PD_KEYS ? n - base : NP6X_IPS_PD_KEYS;
}

static inline int fnp6x_pd_batch(unsigned int base, unsigned int n, unsigned int ok, bool quiet)
{
	unsigned int w = fnp6x_pd_batch_w(base, n);

	if (ok < w)
		return NP6X_PDB_WAIT;
	if (base + w >= n)
		return NP6X_PDB_DONE;
	return quiet ? NP6X_PDB_NEXT : NP6X_PDB_MOVE;
}

/*
 * A key of a freed SA taken by a live session: every session found
 * holding it was inserted after the last delete of it posted (<hseq>, the
 * oldest insert of its holders, against <dseq>, both numbered in the
 * order of the single command queue of the engine, 0 = none). Its query
 * would hit the holder's session, not ours: it is not queried.
 */
static inline bool fnp6x_pd_key_taken(bool live, u64 hseq, u64 dseq)
{
	return live && dseq && hseq > dseq;
}

/*
 * What a pass does with a key of a freed SA not yet confirmed: QUERY, the
 * usual steps (fnp6x_del_step); DONE, a key taken (fnp6x_pd_key_taken)
 * whose holder's insert is known run (<hseq> no later than <ranseq>, the
 * last command known run by the engine: one posted before a query whose
 * reply came): the insert went through the one command queue after our
 * delete, and an insert on a key still present replaces its session in
 * the engine. Either way no session of the freed SA is left on that key.
 * PROVE, a key taken whose holder's insert may still wait in the queue:
 * the old session may still name our entry until it runs; a query of the
 * key posted now (its hit is the holder's, its result unused) proves it
 * run once answered. No key waits on a holder that may live as long as
 * its tunnel.
 */
enum { NP6X_PDK_QUERY, NP6X_PDK_DONE, NP6X_PDK_PROVE };

static inline int fnp6x_pd_key_act(bool live, u64 hseq, u64 dseq, u64 ranseq)
{
	if (!fnp6x_pd_key_taken(live, hseq, dseq))
		return NP6X_PDK_QUERY;
	return hseq <= ranseq ? NP6X_PDK_DONE : NP6X_PDK_PROVE;
}

/*
 * The session of a live SA <siseq> holding the key of a freed SA whose
 * DELETE <dseq> was posted after it (an inbound SA reinstalled at the same
 * SPI before the deferred free of the old one): that DELETE took the only
 * session of the key out of the engine, the live SA is left without one.
 * Its session is posted again, after the DELETE: it then holds the key
 * (fnp6x_pd_key_act: the key of the freed SA confirmed) and the frames of
 * the live SA reach the engine again. Never for a holder inserted after the DELETE (already its own).
 */
static inline bool fnp6x_ips_retake(bool live, u64 siseq, u64 dseq)
{
	return live && dseq && siseq && siseq < dseq;
}

/*
 * A session of a live inbound SA whose repost (fnp6x_ips_retake) failed,
 * after the DELETE <dseq>: posted again by the work, NP6X_IPS_RTK_TRIES
 * times at most, NP6X_IPS_RTK_MS apart. NONE nothing to do (none failed,
 * the SA deleted, or its session posted after the DELETE since); TRY post
 * it again; GIVEUP the tries spent (the key of the freed SA then waits for
 * the age bound, as before).
 */
enum { NP6X_IPS_RTK_NONE, NP6X_IPS_RTK_TRY, NP6X_IPS_RTK_GIVEUP };

#define NP6X_IPS_RTK_TRIES	5
#define NP6X_IPS_RTK_MS		50

static inline int fnp6x_ips_rtk_step(bool live, u64 siseq, u64 dseq, unsigned int tries)
{
	if (!fnp6x_ips_retake(live, siseq, dseq))
		return NP6X_IPS_RTK_NONE;
	return tries < NP6X_IPS_RTK_TRIES ? NP6X_IPS_RTK_TRY : NP6X_IPS_RTK_GIVEUP;
}

/*
 * A slot whose queries are not all answered (a reply lost: event ring
 * full) is taken as quiet once <bound> jiffies passed since its last
 * query, its counts realigned: far longer than any reply takes, so no
 * reply to an older query can still land on one of its cookies.
 */
#define NP6X_IPS_PD_STALE_MS	10000u

static inline bool fnp6x_pd_slot_stale(bool quiet, bool queried, unsigned long last,
				       unsigned long now, unsigned long bound)
{
	return !quiet && queried && (long)(now - last - bound) > 0;
}

/*
 * Message type 2: the bytes and packets the entry counted since the one
 * before (+24/+28 words, +48/+52 in IPv6), sent at an overflow, at the first
 * packet past shp_tmo and at the delete: credited to the flow
 * (fnp6x_ctr2_msg), and a sign of life; never the end of a flow. Class of one
 * message: FREE no live flow of that key (reply to a delete of ours), LIVE a
 * live flow, YOUNG and ETMO a live flow within or past its young window under
 * ft_etmo (counted apart).
 */
enum { NP6X_FT_T2_FREE, NP6X_FT_T2_LIVE, NP6X_FT_T2_YOUNG, NP6X_FT_T2_ETMO };

static inline int fnp6x_ft_t2_class(int live, int etmo, int young)
{
	if (!live)
		return NP6X_FT_T2_FREE;
	if (!etmo)
		return NP6X_FT_T2_LIVE;
	return young ? NP6X_FT_T2_YOUNG : NP6X_FT_T2_ETMO;
}

/*
 * Raw record of a type-2 message (debugfs ft_t2, for a later RE): the
 * bytes of the known layout only, header + key + two words (32 IPv4, 56
 * with t on 7 words or more); bytes beyond are not kept (unknown content,
 * a MAC is possible). Returns the bytes copied to <raw> (NP6X_FT_T2_RAW
 * at most, the rest zeroed), 0 when <m> is not a type-2 message.
 */
#define NP6X_FT_T2_N			8	/* type-2 messages kept raw */
#define NP6X_FT_T2_RAW			NP6X_SSE_CLOSED6_LEN

struct fnp6x_ft_t2 {
	u64 seq;			/* rank among the type-2 messages since probe */
	unsigned long jif;		/* jiffies at reception */
	u16 ml, n;			/* length of the message, bytes kept */
	u8 raw[NP6X_FT_T2_RAW];
};

static inline unsigned int fnp6x_sse_t2_keep(const u8 *m, unsigned int ml, u8 *raw)
{
	unsigned int n;

	memset(raw, 0, NP6X_FT_T2_RAW);
	if (ml < NP6X_SSE_HDR_LEN || m[1] != NP6X_SSE_MSG_CLOSED)
		return 0;
	n = ml >= NP6X_SSE_CLOSED6_LEN && (m[23] & 0x40) ? NP6X_SSE_CLOSED6_LEN : NP6X_SSE_CLOSED4_LEN;
	if (n > ml)
		n = ml;
	memcpy(raw, m, n);
	return n;
}

/*
 * Period of the queries of one flow: halved down to <min> while one step
 * fills a quarter of a counter (it would wrap unseen within two), doubled
 * up to <max> while the steps stay below a sixteenth.
 */
static inline unsigned int fnp6x_ft_qperiod(unsigned int cur, u32 dp, u32 db, unsigned int min,
					    unsigned int max)
{
	if (min > max)
		min = max;
	if (dp >= 1U << (NP6X_SSE_PCNT_BITS - 2) || db >= 1U << (NP6X_SSE_BCNT_BITS - 2))
		cur /= 2;
	else if (dp < 1U << (NP6X_SSE_PCNT_BITS - 4) && db < 1U << (NP6X_SSE_BCNT_BITS - 4))
		cur *= 2;
	if (cur < min)
		cur = min;
	if (cur > max)
		cur = max;
	return cur;
}

/*
 * (ft_ddr_stats): an entry of the session tables read by the CPU in the
 * DDR, 128 bytes a slot, the PHT bucket or the chained OFT slot alike (an
 * entry is only in the OFT when its PHT bucket is taken, so both tables are
 * walked: slot 0..pht_n - 1 = PHT, then OFT). Little-endian words of 8
 * bytes: key in words 0-1 (v 127, t 126), IPv6 addresses in bytes 84-107,
 * timestamp 28-31, tac_bcnt 39-41, tac_pcnt 42-43 (fnp6x_sse_msg_parse).
 * A read is kept only when the counters read twice agree and the key read
 * again after them did not move.
 */
#define NP6X_DDS_NONE			0xffffffffU	/* no slot known */
#define NP6X_DDS_TRIES			4	/* reads of the counters of a slot, twice each */
#define NP6X_DDS_BATCH			32	/* entries matched per hold of ft_lock */
#define NP6X_DDS_SLOTS			512	/* slots read per batch at most */
/* work of a pass (reads, holds), then a tick at least of rest */
#define NP6X_DDS_PASS_US		4000
#define NP6X_DDS_READ_US		1000	/* reads of a batch, us at most */
#define NP6X_DDS_HOLD_US		1000	/* hold of ft_lock by a batch, us at most */
#define NP6X_DDS_TSTEP			8	/* slots or entries between two clock reads */
/* passes ended on a busy ft_lock in a row, then the walk waits for it */
#define NP6X_DDS_LOCK_MISS		8
/* whole rounds since its insert a refused flow is missing from */
#define NP6X_DDS_ABSENT_ROUNDS		3
/* flow inserted since less: the slot may hold its former entry */
#define NP6X_DDS_YOUNG_MS		500
#define NP6X_DDS_FAST			512	/* targeted reads per pass at most */
#define NP6X_DDS_FAST_SCAN		4096	/* fast flows looked at per pass at most */

enum { NP6X_DDS_OK, NP6X_DDS_EMPTY, NP6X_DDS_TORN, NP6X_DDS_OTHER };

struct fnp6x_dds_ent {
	u32 slot;
	u32 pcnt, bcnt, ts;
	u8 keylen;
	u8 key[40];
};

static inline bool fnp6x_dds_v(u64 w1)
{
	return w1 >> 63;
}

static inline bool fnp6x_dds_t(u64 w1)
{
	return w1 >> 62 & 1;
}

static inline void fnp6x_put_le64(u8 *p, u64 w)
{
	unsigned int i;

	for (i = 0; i < 8; i++)
		p[i] = w >> (8 * i);
}

/* words 0, 1 (key) and 10-13 (IPv6 only) to the key of the entry */
static inline void fnp6x_dds_key(struct fnp6x_dds_ent *e, u64 w0, u64 w1, const u64 *w6)
{
	u8 b[32];
	unsigned int i;

	fnp6x_put_le64(e->key, w0);
	fnp6x_put_le64(e->key + 8, w1);
	e->keylen = NP6X_SSE_KEY4_LEN;
	if (!fnp6x_dds_t(w1))
		return;
	for (i = 0; i < 4; i++)
		fnp6x_put_le64(b + 8 * i, w6[i]);
	memcpy(e->key + 16, b + 4, 24);	/* bytes 84-107 */
	e->keylen = NP6X_SSE_KEY6_LEN;
}

/* words 3 (timestamp high), 4 (bcnt low byte) and 5 (bcnt, pcnt) */
static inline void fnp6x_dds_ctr(struct fnp6x_dds_ent *e, u64 w3, u64 w4, u64 w5)
{
	e->ts = w3 >> 32;
	e->bcnt = (u32)(w4 >> 56) | (u32)(w5 & 0xffff) << 8;
	e->pcnt = w5 >> 16 & 0xffff;
}

/* the two reads of the counters agree on the fields kept */
static inline bool fnp6x_dds_same(const struct fnp6x_dds_ent *a, const struct fnp6x_dds_ent *b)
{
	return a->ts == b->ts && a->bcnt == b->bcnt && a->pcnt == b->pcnt;
}

/*
 * Period of a flow after a read of the walk, @dt ms after the one before:
 * a step of a quarter of a counter or more (or a reset, a step of that size
 * as a rule): the shortest at once, the targeted reads then lengthen it
 * (fnp6x_ft_qperiod); below a sixteenth: the walk alone; between: @dt.
 */
static inline unsigned int fnp6x_dds_period(unsigned int dt, u32 dp, u32 db, unsigned int min,
					    unsigned int max)
{
	if (min > max)
		min = max;
	if (dp >= 1U << (NP6X_SSE_PCNT_BITS - 2) || db >= 1U << (NP6X_SSE_BCNT_BITS - 2))
		return min;
	if ((dp < 1U << (NP6X_SSE_PCNT_BITS - 4) && db < 1U << (NP6X_SSE_BCNT_BITS - 4)) ||
	    dt > max)
		return max;
	return dt < min ? min : dt;
}

/* slots to have walked @ms after the start of a round of @period ms; the round ends in time */
static inline u32 fnp6x_dds_target(u32 total, unsigned int ms, unsigned int period)
{
	return ms >= period ? total : (u32)((u64)total * ms / period);
}

/* ms until the walk is due again at slot @pos of @total */
static inline unsigned int fnp6x_dds_wait(u32 pos, u32 total, unsigned int ms, unsigned int period)
{
	unsigned int due = total ? (unsigned int)((u64)pos * period / total) : period;

	return due > ms ? due - ms : 0;
}

/*
 * a recent flow judged by the walk, its insert during round @gen0,
 * @done the last whole round: found held by the engine (@seen, past its
 * youth), absent from NP6X_DDS_ABSENT_ROUNDS whole rounds started since
 * (two of them read every slot past its youth: never on one read), or
 * still to wait (wraps cancel)
 */
enum fnp6x_dds_rp {
	NP6X_DDS_RP_WAIT,
	NP6X_DDS_RP_HELD,
	NP6X_DDS_RP_ABSENT,
};

static inline enum fnp6x_dds_rp fnp6x_dds_rp_judge(bool seen, u32 gen0, u32 done)
{
	if (seen)
		return NP6X_DDS_RP_HELD;
	return (s32)(done - gen0) >= NP6X_DDS_ABSENT_ROUNDS ? NP6X_DDS_RP_ABSENT : NP6X_DDS_RP_WAIT;
}

/*
 * an entry behind the last reply to a query of its flow (its counters held
 * by the NP, not in the DDR)
 */
static inline bool fnp6x_dds_behind(const struct fnp6x_dds_ent *e, u32 ts, u32 lp, u32 lb)
{
	if (e->ts != ts)
		return ts && (s32)(e->ts - ts) < 0;
	return e->pcnt < lp || e->bcnt < lb;
}

/*
 * shp_tmo of an entry for an ETMO delay of <ms>, the tick of the engine
 * being <tick_us> (etmotunit = 0x5b8d80 in FortiOS: 20 ms per tick if the
 * clock is 300 MHz [hyp.]); 1..0xffff, 0 when <tick_us> is 0.
 */
static inline u32 fnp6x_etmo_tmo(unsigned int ms, unsigned int tick_us)
{
	u64 t;

	if (!tick_us)
		return 0;
	t = ((u64)ms * 1000 + tick_us - 1) / tick_us;
	if (t < 1)
		t = 1;
	return t > 0xffff ? 0xffff : (u32)t;
}

/*
 * (ft_stats_src) Activity of the flows by the type-2 messages. An entry of
 * traffic sends one at the first packet past shp_tmo since the one before:
 * silent for longer, the flow had no packet later than that delay after its
 * last sign of life. The last activity reported is that bound
 * (fnp6x_act_claim): never too early, so a busy flow does not age out
 * whatever the timeout, changed since its insert or not; a stopped one leaves
 * at most the delay late.
 *
 * Delay of an entry: a third of the timeout of its flow (two messages in a row
 * may be lost), 2000 ticks at most (40 s, the stock value), 1 s at least; less
 * up to a quarter by the hash of its key, so that flows inserted together
 * spread out. Ticks of 20.2 ms, as measured.
 */
#define NP6X_ACT_TICK_US		20200
#define NP6X_ACT_TMO_MAX		2000
#define NP6X_ACT_TMO_MIN		50

static inline u32 fnp6x_act_tmo(u32 tmo_ms, u32 hash)
{
	u32 t = tmo_ms / 3 * 10 / (NP6X_ACT_TICK_US / 100);

	if (t > NP6X_ACT_TMO_MAX)
		t = NP6X_ACT_TMO_MAX;
	if (t < NP6X_ACT_TMO_MIN)
		t = NP6X_ACT_TMO_MIN;
	return t - ((t / 4 * (hash & 0xff)) >> 8);
}

/* the delay of <ticks> in ms, rounded up */
static inline u32 fnp6x_act_ms(u32 ticks)
{
	return (ticks * (NP6X_ACT_TICK_US / 100) + 9) / 10;
}

/* latest activity possible: <d> after the last sign of life, not past <now> (jiffies) */
static inline unsigned long fnp6x_act_claim(unsigned long now, unsigned long last, unsigned long d)
{
	return (long)(now - last - d) < 0 ? now : last + d;
}

/*
 * A message may be lost (event ring or host ring full): then only
 * (fnp6x_act_doubt), a silent flow is queried before it ages out, twice, or
 * more while messages are being lost. FIRST, once the loss is seen: what its
 * entry counted since the last message (credited), to compare with; LAST,
 * half a timeout after the bound: moved since, the flow is alive; LAST again
 * after each HOLD. Not moved proves nothing on the loss itself, older than
 * FIRST: HOLD, near the end, while messages were lost since its last sign of
 * life: kept half a timeout more, NP6X_ACT_HOLDS times, answered or not.
 * <over>: ms since the bound above.
 */
#define NP6X_ACT_HOLDS			3
/* checks held that long after messages were seen lost (fnp6x_act_post) */
#define NP6X_ACT_LOSS_QUIET		HZ
/*
 * Most flows held with one query each in turn (ft_stats_src 3): 380000 were
 * steady for 10 minutes on the 80F, the engine stopped twice out of two about
 * a minute after 500000, and once at 380000 with more flows offered: no setting
 * of a production build leads there (NP6X_SRC_MAX). The other sources are
 * bounded by host_guard_flows.
 */
#define NP6X_QUERY_FLOWS_MAX		380000
enum { NP6X_ACT_NONE, NP6X_ACT_FIRST, NP6X_ACT_LAST, NP6X_ACT_HOLD };

/*
 * a silent flow past its delay is looked at (checks, holds) on a doubt only:
 * messages possibly lost since its last sign of life (<lost>), or a check of
 * it queued or posted (<pending>, unanswered ones asked again). Otherwise the
 * bound reported keeps it as long as a message may still come.
 */
static inline bool fnp6x_act_doubt(bool lost, bool pending)
{
	return lost || pending;
}

static inline int fnp6x_act_step(u32 over, u32 tmo_ms, unsigned int asked, bool pending, bool doubt,
				 unsigned int holds)
{
	if (doubt && holds < NP6X_ACT_HOLDS && over >= tmo_ms - tmo_ms / 8)
		return NP6X_ACT_HOLD;
	if (pending)
		return NP6X_ACT_NONE;
	if (!asked)
		return over >= (tmo_ms / 8 < 1000 ? tmo_ms / 8 : 1000) ? NP6X_ACT_FIRST : NP6X_ACT_NONE;
	if (asked == 1)
		return over >= tmo_ms / 2 ? NP6X_ACT_LAST : NP6X_ACT_NONE;
	/* still in doubt: once more after each hold, half a timeout past the bound (<asked> counts them) */
	return doubt && asked < 2 + holds && over >= tmo_ms / 2 ? NP6X_ACT_LAST : NP6X_ACT_NONE;
}

/* (ft_stats_src) where the counters and the activity come from: asked <want>, <ddr> the CPU reaches the tables */
enum { NP6X_SRC_AUTO, NP6X_SRC_T2, NP6X_SRC_DDR, NP6X_SRC_QUERY };

/* the periodic queries can stop the engine: in a debug build only */
#ifdef CONFIG_FORTINET_NP6XLITE_DEBUG
#define NP6X_SRC_MAX			NP6X_SRC_QUERY
#else
#define NP6X_SRC_MAX			NP6X_SRC_DDR
#endif

static inline int fnp6x_src(unsigned int want, bool ddr)
{
	if (want == NP6X_SRC_AUTO || want > NP6X_SRC_MAX)
		return ddr ? NP6X_SRC_DDR : NP6X_SRC_T2;
	return want == NP6X_SRC_DDR && !ddr ? NP6X_SRC_T2 : want;
}

/*
 * A bucket of the PHT holds an entry when its key (bytes 0-15, KEY_VALID =
 * bit 127) is not zero. Once flushed, an empty bucket reads zero but for
 * bytes 16-18 = ff ff ff: those never make it used.
 * "odd": key zero, yet a byte outside 16-18 not zero (counted apart).
 */
#define NP6X_SSE_EMPTY_HI		18	/* last byte of ff ff ff, right after the key */

static inline int fnp6x_sse_bucket_used(const u8 *e)
{
	unsigned int i;

	for (i = 0; i < NP6X_SSE_KEY4_LEN; i++)
		if (e[i])
			return 1;
	return 0;
}

static inline int fnp6x_sse_bucket_odd(const u8 *e)
{
	unsigned int i;

	if (fnp6x_sse_bucket_used(e))
		return 0;
	for (i = NP6X_SSE_EMPTY_HI + 1; i < NP6X_SSE_ENTRY_LEN; i++)
		if (e[i])
			return 1;
	return 0;
}

/* fields of a used bucket, as fnp6x_sse_entry4 lays them out (no MAC) */
struct fnp6x_sse_bkt {
	u8 proto, act;		/* act = byte 19: SET_SMAC 1, DMAC 2, OUT 3, DEC_TTL 6 */
	u32 sip, dip;		/* network order */
	u16 sport, dport;	/* network order */
	u32 vid, pid_in, valid, out, hostq, tmo, mtu;
};

static inline void fnp6x_sse_bucket_decode(const u8 *e, struct fnp6x_sse_bkt *b)
{
	u32 w = e[12] | e[13] << 8 | e[14] << 16 | (u32)e[15] << 24;

	memcpy(&b->sip, e + 0, 4);
	memcpy(&b->dip, e + 4, 4);
	memcpy(&b->sport, e + 8, 2);
	memcpy(&b->dport, e + 10, 2);
	b->proto = w & 0xff;
	b->vid = (w >> 8) & 0xfff;
	b->pid_in = (w >> 20) & 0x3ff;
	b->valid = w >> 31;
	b->act = e[19];
	b->hostq = e[23] >> 1;
	b->tmo = e[26] | e[27] << 8;
	b->mtu = e[58] | e[59] << 8;
	b->out = e[60] | (e[61] & 3) << 8;
}

/* MAC rx_tag without its port tag: the MAC inserts no 82 00 00 yy */
static inline u32 fnp6x_rx_tag_none(u32 old)
{
	return old & ~NP6X_MAC_RX_PORT_TAG;
}

/*
 * srctgtact of a LIF (port_action word 1, datah): src_act in bits 7:6 (bits
 * 39:38 of the entry), tgt_act in bits 18:17 (50:49), as the NP6Lite
 * and as the stock firmware's LIF dump prints them.
 * src_act 1 = SSE lookup, 2 = straight to
 * fwd_tgtp (no lookup). The earlier set-up steps took bits 18:17
 * for src_act: they set tgt_act 1 and kept src_act 2.
 */
#define NP6X_ACT_SRC_ACT		GENMASK(7, 6)
#define NP6X_ACT_TGT_ACT		GENMASK(18, 17)
#define NP6X_ACT_SRC_HOST_W1		0x00040080	/* the boot loader's: src_act 2, tgt_act 2 */
#define NP6X_ACT_SRC_LOOKUP_W1		0x00040040	/* lookup: src_act 1, tgt_act 2 kept */
#define NP6X_ACT_SRC_SSE_W1		0x00020040	/* the stock one: src_act 1, tgt_act 1 */
#define NP6X_ACT_STOCK_LIF		0	/* the one LIF the stock word may go to (fallback) */

/* modes of fnp6x_act_w1 */
#define NP6X_ACT_MODE_LOOKUP		2	/* "srcact <lif> 2" */
#define NP6X_ACT_MODE_STOCK		3	/* "srcstock 0" (fallback) */

/*
 * Word 1 a source action step may write over the word 1 <old> of
 * port_action[<lif>], in <*w1>; 0 = refused. Both start from the boot
 * loader's word only (a word already changed is restored first):
 *   LOOKUP  src_act 1 only, any LIF: 0x00040080 -> 0x00040040, tgt_act and
 *           every other bit kept (lookup state);
 *   STOCK     the stock word, port_action[0] only: 0x00040080 -> 0x00020040
 *           (src_act 1 and tgt_act 1; fallback).
 * Any other mode (the mode 1 of an earlier image among them), LIF or old word
 * is refused. Word 0 (fwd_tgtp) is never changed by these steps.
 */
static inline int fnp6x_act_w1(u32 lif, u32 mode, u32 old, u32 *w1)
{
	u32 v;

	if (lif >= NP6X_MAX_LIF || old != NP6X_ACT_SRC_HOST_W1)
		return 0;
	switch (mode) {
	case NP6X_ACT_MODE_LOOKUP:
		v = (old & ~NP6X_ACT_SRC_ACT) | FIELD_PREP(NP6X_ACT_SRC_ACT, 1);
		/* tgt_act never changed, and the one value admitted */
		if ((v ^ old) & ~NP6X_ACT_SRC_ACT || FIELD_GET(NP6X_ACT_TGT_ACT, v) != 2 ||
		    v != NP6X_ACT_SRC_LOOKUP_W1)
			return 0;
		break;
	case NP6X_ACT_MODE_STOCK:
		if (lif != NP6X_ACT_STOCK_LIF)
			return 0;
		v = NP6X_ACT_SRC_SSE_W1;
		if (FIELD_GET(NP6X_ACT_SRC_ACT, v) != 1 || FIELD_GET(NP6X_ACT_TGT_ACT, v) != 1)
			return 0;
		break;
	default:
		return 0;
	}
	*w1 = v;
	return 1;
}
/* ihp L4 parse entry of TCP / UDP with the L4 key length (fnp6l_ft_apply) */
static inline void fnp6x_ihp_l4_entry(u32 *d, u8 proto)
{
	d[0] = 0x40000002;
	d[1] = (proto == NP6X_IPPROTO_TCP ? 20 : 8) << 3;
	d[2] = 0;
	d[3] = 0;
}

/* ------------------------------------------- host face of the VS */

/*
 * (verdict): the face of the VS
 * leaves by fwd_tgtp 0xff = trunk 255 (trunkcfg[255], base 0, num nq), whose
 * member i is the host queue tr2prt[base + i] (QWA 0x6580, 11 bits: opid
 * 9:0, valid 10; FortiOS tr2prt[0..3] = 0x400..0x403, written at the HIF
 * init; zero under our boot). hif_tr2prt (probe) and swdev_hostq bit 1 (VS
 * creation) write tr2prt[i] = 0x400 | i for i < n, read back on 11 bits.
 */
#define NP6X_TR2PRT			0x6580
#define NP6X_TR2PRT_VALID		BIT(10)
#define NP6X_TR2PRT_OPID		GENMASK(9, 0)
#define NP6X_TR2PRT_BITS		GENMASK(10, 0)
#define NP6X_TR2PRT_MAX			16u	/* the queues osw qena0 can open */
static inline void fnp6x_tr2prt_entry(u32 *d, unsigned int i)
{
	d[0] = NP6X_TR2PRT_VALID | (i & NP6X_TR2PRT_OPID);
	d[1] = 0;
	d[2] = 0;
	d[3] = 0;
}

/* tr2prt entries compared on their 11 stored bits */
static inline int fnp6x_tr2prt_eq(const u32 *a, const u32 *b)
{
	return !((a[0] ^ b[0]) & NP6X_TR2PRT_BITS);
}

/* hif_tr2prt: 0 (not written) .. NP6X_TR2PRT_MAX entries */
static inline int fnp6x_tr2prt_n_ok(unsigned int n)
{
	return n <= NP6X_TR2PRT_MAX;
}

/* tr2prt[i] already the identity entry of queue i (valid, opid i) */
static inline int fnp6x_tr2prt_is_id(const u32 *d, unsigned int i)
{
	u32 w[4];

	fnp6x_tr2prt_entry(w, i);
	return fnp6x_tr2prt_eq(d, w);
}

/* 
 * the opid of tr2prt is an output port of
 * otrunk_portcfg. FortiOS has portcfg[0..3] = link 1 (host), sublink 0..3,
 * so 0x400 | i reaches host queue i there; under our boot portcfg[0] is the
 * sublink of the wan (0x29) and portcfg[1] the host link 0x80 (boot step
 * lif_cfg 1), so member 0 of trunk 255 must be port 1: 0x400 | (1 + i).
 * hif_tr2prt (and swdev_hostq bit 1) takes the form: 0 nothing written
 * 1 port i, 2 port 1 + i (default). Only port 1 is a host
 * link before the driver: form 2 serves one member (n = 1) at most.
 */
#define NP6X_TR2PRT_FORM_OFF		0u	/* not written */
#define NP6X_TR2PRT_FORM_ID		1u	/* member i -> port i */
#define NP6X_TR2PRT_FORM_HOST		2u	/* member i -> port 1 + i */
#define NP6X_TR2PRT_HOST_PORT		1u	/* portcfg[1] = 0x80, host link 1 sublink 0 */
#define NP6X_TR2PRT_HOST_N		1u	/* host ports set before the driver */
static inline int fnp6x_tr2prt_form_ok(unsigned int form)
{
	return form <= NP6X_TR2PRT_FORM_HOST;
}

/* entries of <form> the driver may write: 0 off, 1..16 port i, 1 port 1 + i */
static inline unsigned int fnp6x_tr2prt_form_n(unsigned int form, unsigned int n)
{
	if (form == NP6X_TR2PRT_FORM_ID)
		return n < NP6X_TR2PRT_MAX ? n : NP6X_TR2PRT_MAX;
	if (form == NP6X_TR2PRT_FORM_HOST)
		return n < NP6X_TR2PRT_HOST_N ? n : NP6X_TR2PRT_HOST_N;
	return 0;
}

/* output port of member <i> under <form> */
static inline unsigned int fnp6x_tr2prt_port(unsigned int form, unsigned int i)
{
	return form == NP6X_TR2PRT_FORM_HOST ? NP6X_TR2PRT_HOST_PORT + i : i;
}

static inline void fnp6x_tr2prt_form_entry(u32 *d, unsigned int form, unsigned int i)
{
	fnp6x_tr2prt_entry(d, fnp6x_tr2prt_port(form, i));
}

/* tr2prt[i] already the entry of <form> */
static inline int fnp6x_tr2prt_is_form(const u32 *d, unsigned int form, unsigned int i)
{
	u32 w[4];

	fnp6x_tr2prt_form_entry(w, form, i);
	return fnp6x_tr2prt_eq(d, w);
}

/* 
 * no static mark of the IVS was found
 * (op 1 then op 2 still ages in 40-60 s), so the static entries of the
 * driver (bridge-MAC entry of each VS, bridge fdb add, bridge-MAC entry of the VLAN VS) are refreshed
 * by software every swdev_static_refresh_ms: lookup op 0, then op 1 + op 2
 * when absent (reinsert), op 2 when present (refresh), i.e. the sequence of
 * fnp6x_ivs_static_seq(STOCK). 0 = off; else clamped to MIN..MAX.
 */
#define NP6X_SWDEV_REFRESH_MS_DEF	5000u
#define NP6X_SWDEV_REFRESH_MS_MIN	500u
#define NP6X_SWDEV_REFRESH_MS_MAX	60000u
static inline unsigned int fnp6x_swdev_refresh_ms(unsigned int ms)
{
	if (!ms)
		return 0;
	if (ms < NP6X_SWDEV_REFRESH_MS_MIN)
		return NP6X_SWDEV_REFRESH_MS_MIN;
	return ms > NP6X_SWDEV_REFRESH_MS_MAX ? NP6X_SWDEV_REFRESH_MS_MAX : ms;
}

/* osw qena0: the queues 0..nq-1 of trunk 255 open */
static inline u32 fnp6x_qena_need(unsigned int nq)
{
	return nq >= 32 ? ~0u : (u32)(BIT(nq) - 1);
}

static inline int fnp6x_qena_covers(u32 v, unsigned int nq)
{
	return (v & fnp6x_qena_need(nq)) == fnp6x_qena_need(nq);
}

/*
 * swdev_hostq (VS creation, read before, read back, put back at the
 * teardown): bit 0 osw qena0 to NP6X_OSW_QENA_ALL when it does not open the
 * queues 0..nq-1 of trunk 255; bit 1 tr2prt[0..nq-1] written when not the
 * identity entry. Default 3; 0 =.
 */
#define NP6X_SWDEV_HQ_QENA		BIT(0)
#define NP6X_SWDEV_HQ_TR2PRT		BIT(1)
#define NP6X_SWDEV_HQ_ALL		(NP6X_SWDEV_HQ_QENA | NP6X_SWDEV_HQ_TR2PRT)
static inline int fnp6x_swdev_hostq_ok(unsigned int v)
{
	return !(v & ~NP6X_SWDEV_HQ_ALL);
}

/* hrx hst_cfg wanted from the value read <old>: enable set, threshold kept */
static inline u32 fnp6x_hst_cfg_want(u32 old)
{
	return (old & NP6X_HRX_HST_THR) | NP6X_HRX_HST_EN;
}

/*
 * Other hrx registers shown by debugfs (reads only): ext_cfg[i]
 * 0x14888 + 8i (i 0..3: enable 0, threshold 8:1, qid 28:24), tcmd_ctl[i]
 * 0x14900 + 8i (i 0..31: adr 8:0, num 17:9, qid 22:18, spo 30, bsy 31),
 * slif_map QWA 0x14b00 (32 rows).
 */
#define NP6X_HRX_EXT_CFG		0x14888
#define NP6X_HRX_EXT_N			4
#define NP6X_HRX_TCMD_CTL		0x14900
#define NP6X_HRX_TCMD_N			32
#define NP6X_HRX_SLIF_MAP		0x14b00
#define NP6X_TR_FACE_253		253

/* one bit field of a debug register: name, lsb, width */
struct fnp6x_bf {
	const char *n;
	u8 lo, w;
};

static inline u32 fnp6x_bf_get(u32 v, const struct fnp6x_bf *f)
{
	return f->w >= 32 ? v : (v >> f->lo) & (u32)(BIT(f->w) - 1);
}

/*
 * "name=val" of every field of <t> (<n> entries), the zero fields
 * included (diffable lines), into <buf> of <len>; the length written.
 */
static inline size_t fnp6x_bf_fmt(char *buf, size_t len, u32 v, const struct fnp6x_bf *t,
				  unsigned int n)
{
	size_t k = 0;
	unsigned int i;
	int r;

	if (!len)
		return 0;
	buf[0] = 0;
	for (i = 0; i < n && k + 1 < len; i++) {
		r = snprintf(buf + k, len - k, "%s%s=%#x", i ? " " : "", t[i].n, fnp6x_bf_get(v, &t[i]));
		if (r < 0)
			break;
		k += (size_t)r;
		if (k >= len) {
			k = len - 1;
			break;
		}
	}
	return k;
}

/* eng_debug0 0x4788 */
static const struct fnp6x_bf fnp6x_bf_eng0[] = {
	{ "uc_miss", 0, 2 }, { "bc_miss", 2, 2 }, { "mc_miss", 4, 2 }, { "mb_num", 6, 3 },
	{ "mb_base", 9, 7 }, { "vsid", 16, 8 }, { "x_mode", 24, 2 }, { "fwd", 26, 1 },
	{ "rfh", 27, 1 }, { "lrn", 28, 1 }, { "dlink_vld", 29, 1 }, { "bcast", 30, 1 },
	{ "mcast", 31, 1 },
};

/* eng_debug1 0x4790 */
static const struct fnp6x_bf fnp6x_bf_eng1[] = {
	{ "cst", 0, 3 }, { "rd_cnt", 3, 6 }, { "wr_cnt", 9, 6 }, { "srh_match", 15, 1 },
	{ "srh_done", 16, 1 }, { "srh_gnt", 17, 1 }, { "srh_req", 18, 1 }, { "mb_ack", 19, 1 },
	{ "mb_req", 20, 1 }, { "mb_rff_rmty", 21, 1 }, { "mb_rff_rd", 22, 1 },
	{ "ivs_isw_rmty", 23, 1 }, { "ivs_isw_rd", 24, 1 }, { "ivs_isw_full", 25, 1 },
	{ "ivs_isw_wr", 26, 1 }, { "isw_ivs_rmty", 27, 1 }, { "isw_ivs_rd", 28, 1 },
	{ "isw_ivs_full", 29, 1 }, { "isw_ivs_wr", 30, 1 },
};

/* eng_debug2 0x4798: the source LIFs of the members */
static const struct fnp6x_bf fnp6x_bf_eng2[] = {
	{ "mb0_slif", 0, 8 }, { "mb1_slif", 8, 8 }, { "mb2_slif", 16, 8 }, { "mb3_slif", 24, 8 },
};

/* eng_debug3 0x47a0 / eng_debug4 0x47a8 [inferred]: one member per 16 bits (mb0 low) */
static const struct fnp6x_bf fnp6x_bf_mb[] = {
	{ "tgtv", 0, 1 }, { "tlif", 1, 8 }, { "igr_dir_err", 9, 1 }, { "igr_dir", 10, 1 },
	{ "act", 11, 2 }, { "eop", 13, 1 }, { "sop", 14, 1 },
};

/* dsp_debug2 0x47c8 */
static const struct fnp6x_bf fnp6x_bf_dsp2[] = {
	{ "mc_sop", 0, 1 }, { "ftag_s_vld", 1, 1 }, { "igr_dir", 2, 1 }, { "type", 3, 2 },
	{ "num", 5, 10 }, { "sop", 15, 1 }, { "eop", 16, 1 }, { "cpy", 17, 1 },
	{ "icpen", 18, 1 }, { "dnsen", 19, 1 }, { "synen", 20, 1 }, { "drop", 21, 1 },
	{ "route", 22, 1 }, { "actsid", 23, 3 }, { "act", 26, 2 }, { "pkt_act", 28, 2 },
	{ "fdb_wren", 30, 1 },
};

/* act_debug0 0x47d0: the encoded fields (the state bits 17:0 by fnp6x_ivs_states) */
static const struct fnp6x_bf fnp6x_bf_act0[] = {
	{ "pkt_act", 18, 2 }, { "tgt_act", 20, 2 }, { "src_act", 22, 2 }, { "mir_vld_lt", 24, 1 },
	{ "mir_tpri", 25, 3 }, { "mir_spri", 28, 3 },
};

/* tcmd_ctl[i] */
static const struct fnp6x_bf fnp6x_bf_tcmd[] = {
	{ "adr", 0, 9 }, { "num", 9, 9 }, { "qid", 18, 5 }, { "spo", 30, 1 }, { "bsy", 31, 1 },
};

/* ext_cfg[i] */
static const struct fnp6x_bf fnp6x_bf_ext[] = {
	{ "en", 0, 1 }, { "thr", 1, 8 }, { "qid", 24, 5 },
};

/* member <mb> (0 or 1) of eng_debug3/4: sop, eop and act high bit (bits 14:12), 7 = copy complete */
static inline unsigned int fnp6x_ivs_mb_sea(u32 dbg, unsigned int mb)
{
	return (dbg >> (16 * (mb & 1) + 12)) & 7;
}

/* the 16 bits of member <mb> */
static inline u32 fnp6x_ivs_mb_half(u32 dbg, unsigned int mb)
{
	return (dbg >> (16 * (mb & 1))) & 0xffff;
}

/*
 * (verdict 6): the teardown flush of
 * swdev_del_form NP6X_IVS_DEL_CLR, as the stock flush of one VS: op 5 at the
 * address, the vsid tested on key0 7:0 (the key of the entries learned by
 * the IVS), then cmd 4 on the word read back (dati0/1 zeroed before) at that
 * address: the entry is cleared even when aged (dato1 bit 6 clear, lookups
 * miss).
 */
static inline int fnp6x_ivs_clr_vs(const u32 *k, unsigned int nvs)
{
	unsigned int i, vsid = k[0] & 0xff;

	if (!(k[0] | k[1] | k[2]))
		return 0;
	for (i = 0; i < nvs && i < NP6X_VL_VS_MAX; i++)
		if (vsid == NP6X_VL_VSID(i))
			return 1;
	return 0;
}

/* data of an op 5 read: something to clear (dato0/dato1 not both zero) */
static inline int fnp6x_ivs_dato_set(const u32 *dato)
{
	return !!(dato[0] | dato[1]);
}

/* cmd 4 at <addr> on the op 5 word <v>: bucket 31:19 kept, start, address 15:3, op 4 */
static inline u32 fnp6x_ivs_clr_at(u32 v, u32 addr)
{
	return (v & ~(NP6X_IVS_MGM_START | NP6X_IVS_MGM_DONE | NP6X_IVS_MGM_OP |
		      NP6X_IVS_MGM_ADDR_MASK << NP6X_IVS_MGM_ADDR_SHIFT)) |
	       NP6X_IVS_MGM_START | (addr & NP6X_IVS_MGM_ADDR_MASK) << NP6X_IVS_MGM_ADDR_SHIFT |
	       NP6X_IVS_MGM_CLR;
}

/*
 * Guard of that flush (np->swdev_mgm4, armed around it only): dati0/1 zero
 * only, mgm_cmd a word that starts op 5 or cmd 4, or starts nothing; keys
 * never (the op 5 echo stays in them).
 */
static inline int fnp6x_swdev_mgm4_wr_ok(u32 off, u32 val)
{
	switch (off) {
	case NP6X_IVS_MGM_DATI0:
	case NP6X_IVS_MGM_DATI1:
		return !val;
	case NP6X_IVS_MGM_CMD:
		if (!(val & NP6X_IVS_MGM_START))
			return 1;
		return (val & NP6X_IVS_MGM_OP) == NP6X_IVS_OP_READ ||
		       (val & NP6X_IVS_MGM_OP) == NP6X_IVS_MGM_CLR;
	}
	return 0;
}

/* cur_timer of ivs_mac_tout as it counts (wraps at 2^13) and a step between two reads */
#define NP6X_IVS_AGE_CUR_WRAP		0x2000u
static inline unsigned int fnp6x_ivs_age_cur13(u32 r46a0)
{
	return (r46a0 >> 16) & (NP6X_IVS_AGE_CUR_WRAP - 1);
}

static inline unsigned int fnp6x_ivs_age_step(u32 a, u32 b)
{
	return (fnp6x_ivs_age_cur13(b) - fnp6x_ivs_age_cur13(a)) & (NP6X_IVS_AGE_CUR_WRAP - 1);
}

/*
 * 
 * guards of the host rings against the freeze seen under an earlier image at a high
 * OFT occupancy (TX full, fetch stopped, RX stopped). Pure helpers, the
 * driver applies them (core.c); each guard has its own module parameter,
 * 0 = the earlier behaviour.
 */

/* entries of a ring posted by the host, not yet done by the NP (@done from the write-back) */
static inline u32 fnp6x_ring_inflight(u32 done, u32 tail, u32 size)
{
	if (!size)
		return 0;
	if (done >= size || tail >= size)
		return size - 1;	/* index out of the ring: judged full */
	return (tail + size - done) % size;
}

/* C1: targeted queries a pass at most; @rq_burst 0 = (half the event ring) */
static inline u32 fnp6x_rq_burst(u32 rq_burst, u32 burst, u32 ev_n)
{
	u32 b = burst ? burst : 1;

	if (!rq_burst)
		return ev_n / 2;
	if (rq_burst > ev_n / 2)
		rq_burst = ev_n / 2;
	return rq_burst < b ? rq_burst : b;
}

/*
 * C1: delay (in ticks) of the query work asked at a refusal counted:
 * 0 once @gap ticks passed since the start of the last pass (@last), the
 * rest of the gap otherwise (coalesced); @gap 0 = (at once). Tick
 * counters compared as time_after does (wrap).
 */
static inline unsigned long fnp6x_rq_delay(unsigned long now, unsigned long last,
					   unsigned long gap)
{
	long d = (long)(last + gap - now);

	if (!gap || d <= 0)
		return 0;
	return (unsigned long)d > gap ? gap : (unsigned long)d;
}

/*
 * C1: a query may be posted: commands in flight on the host TX ring under
 * @cap, replies waiting (event ring of the receive path) under @ev_cap;
 * 0 = no bound
 */
static inline bool fnp6x_q_room(u32 inflight, u32 cap, u32 ev_q, u32 ev_cap)
{
	if (cap && inflight >= cap)
		return false;
	return !ev_cap || ev_q < ev_cap;
}

/* 
 * with @ack_j (ft_q_ack_ms in jiffies, 0 = off) a query may
 * be posted when none is awaited (@awaited the cookie, 0 = none) or the
 * one awaited was posted at @posted @ack_j or more before @now (given up)
 */
#define NP6X_QACK_GO		0
#define NP6X_QACK_HOLD		1
#define NP6X_QACK_TMO		2

/*
 * Queries and waves of writes kept apart. The engine stopped taking the host
 * queue twice out of two when queries met the expiry of 500000 flows
 * (deletes and inserts by the thousand); the same wave without a query, and
 * the same queries without a wave, went through. A wave: more than
 * NP6X_WAVE_MAX inserts and deletes posted in one of the last two windows of
 * NP6X_WAVE_MS, or as many deletes still to post or to confirm.
 */
#define NP6X_WAVE_MS			100
#define NP6X_WAVE_MAX			16
#define NP6X_WAVE_WAIT_US		2000	/* a write waits this long for the query in flight */
#define NP6X_WAVE_QRY_MS		500	/* a query unreplied for longer: given up for the writes */

struct fnp6x_wave {
	u32 j, cur, prev;		/* start of the window (jiffies), writes in it, in the one before */
};

static inline void fnp6x_wave_roll(struct fnp6x_wave *w, u32 now, u32 win)
{
	u32 d = now - w->j;

	if (d < win)
		return;
	w->prev = d < 2 * win ? w->cur : 0;
	w->cur = 0;
	w->j = d < 2 * win ? w->j + win : now;
}

static inline bool fnp6x_wave_on(struct fnp6x_wave *w, u32 now, u32 win)
{
	fnp6x_wave_roll(w, now, win);
	return w->cur > NP6X_WAVE_MAX || w->prev > NP6X_WAVE_MAX;
}

/*
 * A reply lost or late: the bound of the next one doubled (<lost> replies in
 * a row, 32 times at most), so an engine behind gets fewer queries, not more.
 */
#define NP6X_QACK_LOST_MAX		5

static inline unsigned long fnp6x_q_ack_bound(unsigned long ack_j, unsigned int lost)
{
	return ack_j << (lost < NP6X_QACK_LOST_MAX ? lost : NP6X_QACK_LOST_MAX);
}

static inline int fnp6x_q_ack_gate(unsigned long ack_j, u32 awaited, unsigned long posted,
				   unsigned long now)
{
	if (!ack_j || !awaited)
		return NP6X_QACK_GO;
	return (long)(now - posted) < (long)ack_j ? NP6X_QACK_HOLD : NP6X_QACK_TMO;	/* time_before */
}

/*
 * A query given up at the bound (NP6X_QACK_TMO) may still be answered
 * late, under its cookie; a later query of the same cookie must not take
 * that reply for its own (two queries unreplied). A cookie of a flow is
 * renewed (RENEW: the late reply finds no flow and no gate); a cookie of
 * an SA delete is fixed to its slot, so it is not queried again (HOLD)
 * until that late reply came or NP6X_IPS_PD_STALE_MS passed.
 */
enum { NP6X_QLOST_NONE, NP6X_QLOST_RENEW, NP6X_QLOST_HOLD };
#define NP6X_QLOST_N		8	/* SA cookies held at once; past it, the one held longest is dropped */

static inline int fnp6x_q_lost_kind(u32 ck)
{
	if (!ck)
		return NP6X_QLOST_NONE;
	if (ck < NP6X_IPS_QCK0)
		return NP6X_QLOST_RENEW;
	return ck < NP6X_IPS_QCK0 + NP6X_IPS_QCK_N ? NP6X_QLOST_HOLD : NP6X_QLOST_NONE;
}

/* @ck held: the cookie @lost given up at @lost_t (0: none), less than @win_j before @now */
static inline bool fnp6x_q_lost_holds(u32 lost, unsigned long lost_t, u32 ck, unsigned long now,
				      unsigned long win_j)
{
	return lost && ck == lost && (long)(now - lost_t) < (long)win_j;	/* time_before */
}

/*
 * (ft_q_ack_kick): the query work run at once on the reply awaited:
 * @kick set, replies awaited (@ack_ms), queries on (@stats_ms), not
 * stopping, flows left (@nflows)
 */
static inline bool fnp6x_q_kick_due(unsigned int kick, unsigned int ack_ms, unsigned int stats_ms,
				    bool stopping, unsigned int nflows)
{
	return kick && ack_ms && stats_ms && !stopping && nflows;
}

/* (ft_ev_lot) events taken in one lot out of @n waiting: all of them without a bound (0), else @lot at most */
static inline unsigned int fnp6x_ev_lot_n(unsigned int n, unsigned int lot)
{
	return !lot || n < lot ? n : lot;
}

/*
 * (ft_ev_lot) @k events of the ring @r of @cap entries, from @head, copied
 * in their order into @dst (the ring may wrap); returns the new head
 */
static inline unsigned int fnp6x_ev_take(struct fnp6x_sse_ev *dst, const struct fnp6x_sse_ev *r,
					 unsigned int cap, unsigned int head, unsigned int k)
{
	unsigned int a = cap - head < k ? cap - head : k;

	memcpy(dst, r + head, a * sizeof(*r));
	memcpy(dst + a, r, (k - a) * sizeof(*r));
	return (head + k) % cap;
}

/* a maximum kept since its last read: @cur or @v, clamped to 32 bits */
static inline unsigned int fnp6x_umax32(unsigned int cur, u64 v)
{
	if (v <= cur)
		return cur;
	return v > 0xffffffffULL ? 0xffffffffU : (unsigned int)v;
}

/* elapsed time from @t0 to @t1 (ns, clocks of two CPUs: 0 when @t1 reads earlier) in us */
static inline u64 fnp6x_ns_us(u64 t0, u64 t1)
{
	return t1 > t0 ? (t1 - t0) / 1000 : 0;
}

/* (ft_ev_wq) ft_ev_work on its own queue: asked (@wq 1 or 2) and the queue allocated (@have) */
static inline bool fnp6x_ev_own_wq(unsigned int wq, bool have)
{
	return wq && have;
}

/* (ft_ev_wq 2) the dead list work of the driver on system_unbound_wq */
static inline bool fnp6x_dead_unbound(unsigned int wq)
{
	return wq >= 2;
}

/* (ft_q_unbound): the query work on system_unbound_wq */
static inline bool fnp6x_q_unbound(unsigned int unbound)
{
	return unbound != 0;
}

/* C6: an insert may be posted: entries in flight on the host TX ring under @cap (0 = no bound) */
static inline bool fnp6x_ins_room(u32 inflight, u32 cap)
{
	return !cap || inflight < cap;
}

/*
 * Freeze guard (ring_wd_ms): one sample every NP6X_WD_TICK_MS. TX stalled
 * = NP6X_WD_INFL_MIN entries in flight at least while neither the done index (write-back) nor the
 * fetch register moved; NAPI stalled = no poll ran. Each held for @lim_ms
 * at least ⇒ the state (NAPI first: it stops the cleaning of TX too).
 */
#define NP6X_WD_TICK_MS			250
#define NP6X_WD_INFL_MIN		16	/* fewer in flight: idle (write-back may lag a few) */
enum { NP6X_WD_OK, NP6X_WD_TX, NP6X_WD_NAPI };

struct fnp6x_wd_s {
	u32 done, fetch, polls;
	u32 tx_ms, napi_ms;
};

static inline u32 fnp6x_wd_add(u32 a, u32 dt)
{
	return a > 0x7fffffffU - dt ? 0x7fffffffU : a + dt;
}

static inline int fnp6x_wd_step(struct fnp6x_wd_s *s, u32 inflight, u32 done, u32 fetch,
				u32 polls, u32 dt_ms, u32 lim_ms)
{
	s->napi_ms = polls != s->polls ? 0 : fnp6x_wd_add(s->napi_ms, dt_ms);
	s->tx_ms = (inflight < NP6X_WD_INFL_MIN || done != s->done || fetch != s->fetch) ? 0 :
		   fnp6x_wd_add(s->tx_ms, dt_ms);
	s->done = done;
	s->fetch = fetch;
	s->polls = polls;
	if (!lim_ms)
		return NP6X_WD_OK;
	if (s->napi_ms >= lim_ms)
		return NP6X_WD_NAPI;
	if (s->tx_ms >= lim_ms)
		return NP6X_WD_TX;
	return NP6X_WD_OK;
}

/*
 * (M2b, b2: 91 refusals dropped, their replies
 * processed after the drop): the rounds of fnp6x_rp_step start only once
 * every targeted query is posted (@pend) and answered (@wait); a reply on
 * its way may be the refused flow. A flow whose reply is awaited stays
 * recent (fnp6x_rp_stay) up to NP6X_FT_RP_AGE_MS: the wait is bounded, a
 * reply lost (ft_ev_drop) delays the drop by that much at most.
 */
static inline u32 fnp6x_rp_unsettled(u32 pend, u32 wait)
{
	return pend || wait;
}

/*
 * counters of the host receive path, read by
 * the test setup in debugfs freeze (lines hpath, hpdrop, hprate, hphw). Counting
 * only: no register written, no decision taken from them.
 *
 * Descriptors taken per poll, by class (fnp6x_hp_done_bucket): none, 1-15,
 * 16-31, 32-47, 48 to budget - 1, the whole budget (NAPI polls again).
 */
#define NP6X_HP_DONE_NB			6

static inline unsigned int fnp6x_hp_done_bucket(int done, int budget)
{
	if (done <= 0)
		return 0;
	if (done >= budget)
		return 5;
	if (done < 16)
		return 1;
	if (done < 32)
		return 2;
	if (done < 48)
		return 3;
	return 4;
}

/*
 * Occupancy of the host receive ring at the start of a poll: the NP writes
 * the entries in order from head, so the write-back of entry head + o
 * done means at least o + 1 entries waiting. The class is the number of
 * offsets of fnp6x_hp_occ_off met in a row (0: nothing waiting, 1: 1-15,
 * 2: 16-31, 3: 32-63, 4: 64-127, 5: 128-191, 6: 192 or more); offsets
 * beyond the ring (size - 1, one entry kept empty) are not probed. Reads
 * of the write-back words only (@wb1: word 1 of entry i).
 */
#define NP6X_HP_OCC_NB			7

static inline unsigned int fnp6x_hp_occ_off(unsigned int k)
{
	return k == 0 ? 0 : k < 5 ? (16U << (k - 1)) - 1 : 191;	/* 0, 15, 31, 63, 127, 191 */
}

static inline unsigned int fnp6x_hp_occ_class(const void *wb, unsigned int head, unsigned int size,
					      u32 (*wb1)(const void *wb, unsigned int i))
{
	unsigned int k, c = 0;

	if (!wb || !size)
		return 0;
	for (k = 0; k < NP6X_HP_OCC_NB - 1; k++) {
		unsigned int o = fnp6x_hp_occ_off(k);

		if (o >= size - 1)
			break;
		if (!(wb1(wb, (head + o) % size) & NP6X_WB_DONE))
			break;
		c++;
	}
	return c;
}

/*
 * Time from arming the poll timer (end of a poll that emptied the ring)
 * to the start of the next poll, by class against poll_us: up to 1.5 times,
 * 2, 5, 10, 100 times, beyond.
 */
#define NP6X_HP_GAP_NB			6

static inline unsigned int fnp6x_hp_gap_bucket(u64 gap_ns, u32 poll_us)
{
	u64 p = (u64)(poll_us ? poll_us : 1) * 1000;

	if (gap_ns <= p + p / 2)
		return 0;
	if (gap_ns <= 2 * p)
		return 1;
	if (gap_ns <= 5 * p)
		return 2;
	if (gap_ns <= 10 * p)
		return 3;
	if (gap_ns <= 100 * p)
		return 4;
	return 5;
}

/*
 * Rate of a counter that only grows, per second, over windows of at least
 * NP6X_HP_RATE_MS (fed by the freeze guard every NP6X_WD_TICK_MS with the
 * time really elapsed): last full window and highest window since load.
 * The first call only takes the starting value; a counter seen going down
 * gives 0 for that window.
 */
#define NP6X_HP_RATE_MS			1000

struct fnp6x_hp_rate {
	u64 last;		/* counter at the start of the window */
	u64 last_ps, max_ps;	/* per second: last window, highest window */
	u32 acc_ms;		/* time in the current window */
	bool primed;
};

static inline void fnp6x_hp_rate_step(struct fnp6x_hp_rate *r, u64 now, u32 dt_ms)
{
	if (!r->primed) {
		r->primed = true;
		r->last = now;
		r->acc_ms = 0;
		return;
	}
	r->acc_ms = r->acc_ms > 0x7fffffffU - dt_ms ? 0x7fffffffU : r->acc_ms + dt_ms;
	if (r->acc_ms < NP6X_HP_RATE_MS)
		return;
	r->last_ps = now >= r->last ? (now - r->last) * 1000 / r->acc_ms : 0;
	if (r->last_ps > r->max_ps)
		r->max_ps = r->last_ps;
	r->last = now;
	r->acc_ms = 0;
}

/* 
 * debugfs np6xlite/hrxdbg, one snapshot at each read of the file
 * of the registers that may count or latch the frames lost between the
 * queue of the internal link (int_pq) and the host receive ring. Plain
 * 32-bit reads, aligned on 8 like every register of the bank, of offsets
 * the register bank of the device names readable (
 * RO or RO-CNT);
 * never a QWA window, a FIFO, the RNG/TRNG zone, the misc block (p2a hole,
 * GPIO) nor an offset the bank does not name. RO-CNT: compare two reads.
 * Nothing written. Host receive queues 0..3: the named registers of
 * +0x38..+0x210 only (beyond NP6X_Q_REGS_END: not named, not read).
 * read-only extension to the unnamed zones listed
 * below (hrx 0x14740-0x14778, 0x147a0-0x147b8, 0x147d0; osw 0x6250-0x6268;
 * npvrx[q] words past +0x210 up to +0x238, every 8 bytes), printed raw as u_<offset hex>
 * with no field decode; the guard still admits the listed offsets only.
 */
struct fnp6x_hrxdbg_reg {
	u32 off;
	const char *name;
	u8 cnt;
};

static const struct fnp6x_hrxdbg_reg fnp6x_hrxdbg_regs[] = {
	/* hrx, host receive engine (reg-bank l. 2211-2320) */
	{ 0x146f8, "hrx.dbg_rxpci_cnt0", 1 },
	{ 0x14700, "hrx.ppdq.wpcnt", 1 }, { 0x14708, "hrx.ppdq.rpcnt", 1 },
	{ 0x14710, "hrx.ppdq.wbcnt", 1 }, { 0x14718, "hrx.ppdq.rbcnt", 1 },
	{ 0x14720, "hrx.ppdq.bctrl", 0 }, { 0x14728, "hrx.ppdq.bctrlx", 0 },
	{ 0x14730, "hrx.ppdq.pctrl", 0 }, { 0x14738, "hrx.qctrl", 0 },
	{ 0x14780, "hrx.qfd0", 0 }, { 0x14788, "hrx.qfd1", 0 },
	{ 0x14790, "hrx.qfd2", 0 }, { 0x14798, "hrx.qfd3", 0 },
	{ 0x147c0, "hrx.dbg_rxpci0", 0 }, { 0x147c8, "hrx.dbg_rxpci1", 0 },
	{ 0x147d8, "hrx.dbg_top", 0 }, { 0x14880, "hrx.hst_cfg", 0 },
	{ 0x148d0, "hrx.chk_dis_ctrl0", 0 }, { 0x148d8, "hrx.chk_dis_ctrl1", 0 },
	{ 0x148e0, "hrx.qfwait_ctrl0", 0 }, { 0x148e8, "hrx.qfwait_ctrl1", 0 },
	/* unnamed hrx words, raw hex reads, no field decode */
	{ 0x14740, "u_14740", 0 }, { 0x14748, "u_14748", 0 },
	{ 0x14750, "u_14750", 0 }, { 0x14758, "u_14758", 0 },
	{ 0x14760, "u_14760", 0 }, { 0x14768, "u_14768", 0 },
	{ 0x14770, "u_14770", 0 }, { 0x14778, "u_14778", 0 },
	{ 0x147a0, "u_147a0", 0 }, { 0x147a8, "u_147a8", 0 },
	{ 0x147b0, "u_147b0", 0 }, { 0x147b8, "u_147b8", 0 },
	{ 0x147d0, "u_147d0", 0 },
	/* xgmii, queue of the internal link toward the host (l. 2821-2836) */
	{ 0x16f80, "xgmii.ppdq.wpcnt", 1 }, { 0x16f88, "xgmii.ppdq.rpcnt", 1 },
	{ 0x16f90, "xgmii.ppdq.wbcnt", 1 }, { 0x16f98, "xgmii.ppdq.rbcnt", 1 },
	{ 0x16fa0, "xgmii.ppdq.bctrl", 0 }, { 0x16fa8, "xgmii.ppdq.bctrlx", 0 },
	{ 0x16fb0, "xgmii.ppdq.pctrl", 0 }, { 0x16fb8, "xgmii.que_ctrl", 0 },
	{ 0x16fc0, "xgmii.xpx_vlan", 0 }, { 0x16fc8, "xgmii.xpx_qctlx", 0 },
	{ 0x16fd0, "xgmii.dbgxg_pbuf", 0 }, { 0x16fd8, "xgmii.dbgxg_pbac", 0 },
	{ 0x16fe0, "xgmii.dbgxg_misc", 0 }, { 0x16fe8, "xgmii.pbufmux", 0 },
	{ 0x16ff0, "xgmii.xg_waitl", 0 }, { 0x16ff8, "xgmii.xg_waith", 0 },
	/* osw and otrunk, host path of the egress switch (l. 456-463, 507-511) */
	{ 0x6208, "osw.qena0", 0 }, { 0x6228, "osw.dbg_sdbff", 0 },
	{ 0x6230, "osw.dbg_preff", 0 }, { 0x6238, "osw.dbg_spa0", 0 },
	{ 0x6240, "osw.dbg_spa1", 0 }, { 0x6248, "osw.dbg_dspff", 0 },
	{ 0x6270, "osw.pba_ctl", 0 }, { 0x6278, "osw.pba_num", 0 },
	{ 0x67e8, "osw.dsp_qctl", 0 }, { 0x6800, "osw.hrx_thr_0_1", 0 },
	{ 0x6808, "osw.hrx_thr_2_3", 0 },
	/* unnamed osw words, raw hex reads, no field decode */
	{ 0x6250, "u_6250", 0 }, { 0x6258, "u_6258", 0 },
	{ 0x6260, "u_6260", 0 }, { 0x6268, "u_6268", 0 },
	/* wan port (MAC 10): its port queue and its MAC control words (l. 1987-1996) */
	{ 0x13500, "wan.ppdq.wpcnt", 1 }, { 0x13508, "wan.ppdq.rpcnt", 1 },
	{ 0x13510, "wan.ppdq.wbcnt", 1 }, { 0x13518, "wan.ppdq.rbcnt", 1 },
	{ 0x13520, "wan.ppdq.bctrl", 0 }, { 0x13528, "wan.ppdq.bctrlx", 0 },
	{ 0x13530, "wan.ppdq.pctrl", 0 }, { 0x13538, "wan.que_ctrl", 0 },
	{ 0x13540, "wan.rxctl", 0 }, { 0x13548, "wan.txctl", 0 },
};

/* registers of a host receive queue read by hrxdbg (npvrx[q] + off, l. 4359-4390) */
static const struct fnp6x_hrxdbg_reg fnp6x_hrxdbg_qregs[] = {
	{ 0x038, "que.qlen", 0 }, { 0x040, "que.qwp", 0 }, { 0x048, "que.qrp", 0 },
	{ 0x050, "que.qdp", 0 }, { 0x058, "que.qpp", 0 },
	{ 0x080, "ctl.qfn", 0 }, { 0x088, "ctl.qft", 0 }, { 0x090, "ctl.qwn", 0 },
	{ 0x098, "ctl.qwt", 0 }, { 0x0a0, "ctl.ppr", 0 }, { 0x0b8, "ctl.dev", 0 },
	{ 0x0c0, "ctl.sph", 0 }, { 0x0c8, "ctl.spt", 0 }, { 0x0d0, "ctl.spw", 0 },
	{ 0x0d8, "ctl.dbg", 0 },
	{ 0x118, "intc.pnum", 0 }, { 0x120, "intc.ptmr", 0 }, { 0x128, "intc.atmr", 0 },
	{ 0x130, "intc.xtmr", 0 }, { 0x138, "intc.itr", 0 }, { 0x140, "intc.pnum_pq", 0 },
	{ 0x148, "intc.ptmr_pq", 0 },
	{ 0x180, "ints_pq.isr", 0 }, { 0x188, "ints_pq.imr", 0 }, { 0x190, "ints_pq.imrc", 0 },
	{ 0x200, "ints_vq.isr", 0 }, { 0x208, "ints_vq.imr", 0 }, { 0x210, "ints_vq.imrc", 0 },
	/*
	 * unnamed words past +0x210 up to +0x238,
	 * 8-aligned like the bank, raw hex
	 */
	{ 0x218, "u_218", 0 }, { 0x220, "u_220", 0 }, { 0x228, "u_228", 0 },
	{ 0x230, "u_230", 0 }, { 0x238, "u_238", 0 },
};

#define NP6X_HRXDBG_NQ			4	/* host receive queues 0..3 (the four of the host trunk) */
#define NP6X_HRXDBG_N			(sizeof(fnp6x_hrxdbg_regs) / sizeof(fnp6x_hrxdbg_regs[0]))
#define NP6X_HRXDBG_QN			(sizeof(fnp6x_hrxdbg_qregs) / sizeof(fnp6x_hrxdbg_qregs[0]))
/* past the last listed qreg (0x238), unnamed zone */
#define NP6X_HRXDBG_QEXT_END		0x240

/* the blocks hrxdbg may read: the hrx, xgmii, osw/otrunk and wan port ranges above */
static inline int fnp6x_hrxdbg_in_blocks(u32 off)
{
	return (off >= 0x146f8 && off <= 0x148e8) || (off >= 0x16f80 && off <= 0x16ff8) ||
	       (off >= 0x6208 && off <= 0x6808) || (off >= 0x13500 && off <= 0x13548);
}

/*
 * The read guard of hrxdbg: <off> is one of the listed registers (a fixed
 * one, or a listed register of host receive queue 0..3), aligned on 8, in
 * the generic read guard, and in none of the excluded zones;
 * admits the listed qregs up to +0x238
 * (NP6X_HRXDBG_QEXT_END), nothing beyond the listed offsets.
 */
static inline int fnp6x_hrxdbg_rd_ok(const struct fnp6x_layout *l, u32 off)
{
	unsigned int i, q;

	if ((off & 7) || !fnp6x_rd_allowed(l, off))
		return 0;
	if (off >= 0x1f000 && off < 0x20000)	/* misc block: p2a hole, GPIO, TRNG */
		return 0;
	for (i = 0; i < NP6X_HRXDBG_N; i++)
		if (off == fnp6x_hrxdbg_regs[i].off)
			return fnp6x_hrxdbg_in_blocks(off);
	if (off < l->hrxq0 || off >= l->hrxq0 + NP6X_HRXDBG_NQ * l->q_step)
		return 0;
	q = (off - l->hrxq0) / l->q_step;
	for (i = 0; i < NP6X_HRXDBG_QN; i++)
		if (off == l->hrxq0 + q * l->q_step + fnp6x_hrxdbg_qregs[i].off)
			return fnp6x_hrxdbg_qregs[i].off < NP6X_HRXDBG_QEXT_END;
	return 0;
}

/* decoded fields (names and bits as the register bank of the device shows them) */
static const struct fnp6x_bf fnp6x_bf_hrx_rxpci1[] = {
	{ "rx_desc_qid", 0, 6 }, { "state", 6, 4 }, { "desc_rx_drop", 14, 1 },
	{ "desc_rx_req", 15, 1 }, { "desc_rx_qfd", 16, 1 }, { "qfd_timeout", 17, 1 },
	{ "msg_pend", 18, 1 }, { "rx_desc_busy", 25, 1 },
};
static const struct fnp6x_bf fnp6x_bf_hrx_rxpci0[] = { { "desc_rx_wbusy", 30, 1 } };
static const struct fnp6x_bf fnp6x_bf_hrx_top[] = {
	{ "ipdq_rempty", 4, 1 }, { "opdq_wfull", 5, 1 }, { "pfifo_wfull", 6, 1 },
	{ "lfifo_wfull", 8, 1 }, { "synfifo_wfull", 10, 1 }, { "rx_desc_qid", 14, 6 },
	{ "ipdq_rid", 20, 6 }, { "msg_rid", 26, 6 },
};
static const struct fnp6x_bf fnp6x_bf_bctrl[] = {
	{ "buf_limit", 0, 12 }, { "buf_cnt", 12, 12 }, { "qcnt", 24, 8 },
};
static const struct fnp6x_bf fnp6x_bf_xg_misc[] = {
	{ "pdq_o_wfull", 10, 8 }, { "pdq_i_wfull", 18, 1 },
};
static const struct fnp6x_bf fnp6x_bf_xg_waitl[] = { { "q0_thr", 0, 16 }, { "q1_thr", 16, 16 } };
static const struct fnp6x_bf fnp6x_bf_xg_waith[] = { { "q2_thr", 0, 16 }, { "q3_thr", 16, 16 } };
static const struct fnp6x_bf fnp6x_bf_osw_dspff[] = {
	{ "dsp0_dsp_idle", 6, 1 }, { "dsp0_opdq_wfull_x", 9, 1 },
};
static const struct fnp6x_bf fnp6x_bf_vq_isr[] = { { "dfatal", 2, 1 }, { "pfatal", 3, 1 } };

struct fnp6x_hrxdbg_fld {
	u32 off;
	const struct fnp6x_bf *bf;
	unsigned int n;
};

#define NP6X_HRXDBG_F(o, t)	{ o, t, sizeof(t) / sizeof(t[0]) }
static const struct fnp6x_hrxdbg_fld fnp6x_hrxdbg_flds[] = {
	NP6X_HRXDBG_F(0x147c8, fnp6x_bf_hrx_rxpci1), NP6X_HRXDBG_F(0x147c0, fnp6x_bf_hrx_rxpci0),
	NP6X_HRXDBG_F(0x147d8, fnp6x_bf_hrx_top), NP6X_HRXDBG_F(0x14720, fnp6x_bf_bctrl),
	NP6X_HRXDBG_F(0x16fa0, fnp6x_bf_bctrl), NP6X_HRXDBG_F(0x13520, fnp6x_bf_bctrl),
	NP6X_HRXDBG_F(0x16fe0, fnp6x_bf_xg_misc), NP6X_HRXDBG_F(0x16ff0, fnp6x_bf_xg_waitl),
	NP6X_HRXDBG_F(0x16ff8, fnp6x_bf_xg_waith), NP6X_HRXDBG_F(0x6248, fnp6x_bf_osw_dspff),
};
#define NP6X_HRXDBG_FN		(sizeof(fnp6x_hrxdbg_flds) / sizeof(fnp6x_hrxdbg_flds[0]))
#define NP6X_HRXDBG_VQ_ISR	0x200	/* fields of ints_vq.isr decoded for each queue */

/*
 * ("writes needed for
 * several host receive queues"): rx_nq, the host receive queues served,
 * default 1 = queue 0 alone, the path as before (nothing more allocated,
 * started or written). Above 1, queues 1..rx_nq-1 each get a ring (reset,
 * bases, size, index, control, idle timer: fnp6x_ring_start), a NAPI and a
 * poll timer pinned to CPU q % nr_cpu_ids (fnp6x_rxq_cpu). The trunk of the
 * host queues and its members stay with their own parameters
 * (swdev_tr255_num, hif_tr2prt_n); osw qena0 already opens 16 queues.
 *
 * Refused at load above 1 while NP6X_RXNQ_READY is 0, two things not being
 * established:
 *  - the output port of members 1..3 of the host trunk: under this boot
 *    only port 1 is a host link (otrunk portcfg[1] = 0x80, link 1 sublink
 *    0); the portcfg value of host sublinks 1..3 is not known, so frames
 *    hashed to members 1..3 have no host output;
 *  - the queue number field of the queue control word (bits 31:20, read
 *    0x00100001 on receive queue 1): whether the queue reset clears it and
 *    what sets it is not known (the start keeps what the reset leaves, and
 *    logs the word).
 */
#define NP6X_RXNQ_READY			1	/* both points established (see below) */
/*
 * Host receive queues of a board, one per CPU as the stock firmware opens
 * them: 4 on the 40F (trunk 255 base 0 num 4, tr2prt[0..3]), 8 on the 80F
 * (tr2prt[0..7] opid 0..7 and the second set 48..55, receive queues 0..7 started
 * with the same ring, threshold and timer words). NP6X_RXNQ_MAX bounds
 * the arrays. rx_nq 0 (default) = the queues of the board, at most one per
 * online CPU.
 */
#define NP6X_RXNQ_MAX			8
#define NP6X_RXNQ_40F			4
#define NP6X_RXNQ_80F			8
#define NP6X_RXNQ_BOARD			0	/* rx_nq: the queues of the board */

/* rx_nq asked (not 0): 1, or 2 .. the queues of the board */
static inline int fnp6x_rx_nq_ok(unsigned int n, unsigned int board)
{
	return n == 1 || (NP6X_RXNQ_READY && n >= 2 && n <= board && n <= NP6X_RXNQ_MAX);
}

/* rx_nq served: <param>, or for 0 the queues of the board, one per online CPU at most */
static inline unsigned int fnp6x_rx_nq_pick(unsigned int param, unsigned int board, unsigned int ncpu)
{
	if (param != NP6X_RXNQ_BOARD)
		return param;
	if (board > NP6X_RXNQ_MAX)
		board = NP6X_RXNQ_MAX;
	return ncpu && ncpu < board ? ncpu : board;
}

/* CPU of the NAPI and poll timer of host receive queue <q> */
static inline unsigned int fnp6x_rxq_cpu(unsigned int q, unsigned int ncpu)
{
	return ncpu ? q % ncpu : 0;
}

/* 
 * placement of the host receive queues (rx_map), a CPU mask,
 * queue q on the q-th bit set; by default (NP6X_RX_MAP_BOARD) CPUs
 * 0..rx_nq-1, queue q on CPU q, queue 0 pinned: 15 on the 40F, 255 on the
 * 80F. 0 = as before (queue 0 floating, queue q >= 1 on fnp6x_rxq_cpu).
 */
#define NP6X_RX_MAP_BOARD		(-1)	/* rx_map, any negative value */

static inline unsigned int fnp6x_rx_map_pick_def(int param, unsigned int nq)
{
	if (param >= 0)
		return (unsigned int)param;
	return nq >= 31 ? 0x7fffffffU : (1U << nq) - 1;
}
#define NP6X_RXQ_CPU_NONE		(~0U)	/* fewer bits set than queues */

static inline unsigned int fnp6x_rxq_cpu_map(unsigned int q, u32 map)
{
	unsigned int c;

	for (c = 0; c < 32; c++) {
		if (!(map & (1U << c)))
			continue;
		if (!q)
			return c;
		q--;
	}
	return NP6X_RXQ_CPU_NONE;
}

/* CPU of queue <q> >= 1: from <map> when set, else fnp6x_rxq_cpu; 0 when not below <ncpu> */
static inline unsigned int fnp6x_rxq_cpu_at(unsigned int q, u32 map, unsigned int ncpu)
{
	unsigned int c = map ? fnp6x_rxq_cpu_map(q, map) : fnp6x_rxq_cpu(q, ncpu);

	return c < ncpu ? c : 0;
}

/* registers of host receive queue <q> */
static inline u32 fnp6x_rxq_off(const struct fnp6x_layout *l, unsigned int q)
{
	return l->hrxq0 + q * l->q_step;
}


/*
 * Opening of the four host queues: two points established by observation
 * for interoperability.
 *  - The queue number field of the control word (bits 31:20) is set by the
 *    NP during the reset handshake (the value is the queue index), never
 *    by software: fnp6x_ring_start keeps it (read, OR enable).
 *  - A host output port of otrunk portcfg is link 1 (bit 23) with the
 *    sublink in bits 22:16, sublink q = host receive queue q; tr2prt opid
 *    names that port (member 0 of trunk 255 -> port 1).
 *
 * Under this boot ports 0 (wan) and 1 (host sublink 0, queue 0) and 2..5
 * (lan LIFs) are taken, so the sublinks 1..rx_nq-1 go on ports
 * rx_nq_lif + q (default 48 + q: the second set of host sublinks the HIF
 * init lays out, 48 + j = sublink j, unused under this boot), never on
 * ports 1..3 as the first set. For each queue q >= 1, after its ring is
 * started, in this order (fnp6x_rxq_plan), each entry read first and kept,
 * written, read back on its stored bits:
 *   portcfg[lif + q]  = 0, link 1 sublink q          (QWA 0x6500)
 *   trunkcfg[lif + q] = mtu_v4 / mtu_v6 0x3fe0, not valid (QWA 0x6480,
 *                       rx_nq_tbl bit 0: the entry of the HIF init for its
 *                       host sublinks; no trunk refers to it here)
 *   tr2prt[q]         = valid | (lif + q)            (QWA 0x6580)
 * Trunk 255 then gets num rx_nq at the VS creation (fnp6x_tr255_nq, put
 * back at its teardown as before). The MAC and source/target action of the
 * new ports are not written: frames only leave by them, toward the host.
 * At a stop: rings rx_nq-1..1 reset, then the entries put back in reverse
 * order, each read back.
 */
#define NP6X_RXNQ_LIF_DEF		48u	/* rx_nq_lif default */
#define NP6X_RXNQ_LIF_MIN		32u	/* above the LIFs of this driver (NP6X_MAX_LIF) */
#define NP6X_RXNQ_LIF_END		64u	/* below the port LIFs 64..68 */
#define NP6X_RXNQ_TBL_TRUNK		BIT(0)	/* rx_nq_tbl: trunkcfg[lif + q] */
#define NP6X_RXNQ_TBL_ALL		NP6X_RXNQ_TBL_TRUNK
#define NP6X_PORTCFG_HOST		BIT(23)		/* word 1: link 1 (host) */
#define NP6X_PORTCFG_SUBLINK		GENMASK(22, 16)	/* word 1: sublink = host receive queue */
#define NP6X_PORTCFG_D1_BITS		GENMASK(24, 0)	/* 57 bits stored: word 0, word 1 24:0 */
#define NP6X_RXNQ_OPS_Q			3	/* entries per queue */
#define NP6X_RXNQ_OPS			((NP6X_RXNQ_MAX - 1) * NP6X_RXNQ_OPS_Q)

struct fnp6x_rxq_op {
	u32 tbl, idx;
	unsigned int q;
	u32 d[4];
};

/* rx_nq_lif: 0 (no entry written: members 1.. without output) or ports lif+1..lif+nq-1 in [MIN, END) */
static inline int fnp6x_rxq_lif_ok(unsigned int lif, unsigned int nq)
{
	return !lif || (lif >= NP6X_RXNQ_LIF_MIN && lif + (nq > NP6X_RXNQ_40F ? nq : NP6X_RXNQ_40F) <= NP6X_RXNQ_LIF_END &&
			nq <= NP6X_RXNQ_MAX);
}

static inline void fnp6x_rxq_portcfg_entry(u32 *d, unsigned int q)
{
	d[0] = 0;
	d[1] = NP6X_PORTCFG_HOST | FIELD_PREP(NP6X_PORTCFG_SUBLINK, q);
	d[2] = 0;
	d[3] = 0;
}

static inline void fnp6x_rxq_trunk_entry(u32 *d)
{
	d[0] = 0;
	d[1] = 0;
	d[2] = 0;
	d[3] = 0;
	fnp6x_trunk_cfg_set_mtu4(d, NP6X_TRUNK_CFG_MTU_STOCK);
	fnp6x_trunk_cfg_set_mtu6(d, NP6X_TRUNK_CFG_MTU_STOCK);
}

/* the entries of queues 1..nq-1, in the order written; 0 when nq <= 1 or lif 0 */
static inline unsigned int fnp6x_rxq_plan(struct fnp6x_rxq_op *op, unsigned int nq,
					  unsigned int lif, unsigned int tbl)
{
	unsigned int q, n = 0;

	if (nq <= 1 || !lif || !fnp6x_rxq_lif_ok(lif, nq))
		return 0;
	for (q = 1; q < nq && q < NP6X_RXNQ_MAX; q++) {
		op[n].tbl = NP6X_SWDEV_T_PORTCFG;
		op[n].idx = lif + q;
		op[n].q = q;
		fnp6x_rxq_portcfg_entry(op[n++].d, q);
		if (tbl & NP6X_RXNQ_TBL_TRUNK) {
			op[n].tbl = NP6X_SWDEV_T_TRUNKCFG;
			op[n].idx = lif + q;
			op[n].q = q;
			fnp6x_rxq_trunk_entry(op[n++].d);
		}
		op[n].tbl = NP6X_TR2PRT;
		op[n].idx = q;
		op[n].q = q;
		fnp6x_tr2prt_entry(op[n++].d, lif + q);
	}
	return n;
}

/* an entry compared on the bits its table stores */
static inline int fnp6x_rxq_tbl_eq(u32 tbl, const u32 *a, const u32 *b)
{
	if (tbl == NP6X_TR2PRT)
		return fnp6x_tr2prt_eq(a, b);
	if (tbl == NP6X_SWDEV_T_TRUNKCFG)
		return fnp6x_tbl77_eq(a, b);
	return a[0] == b[0] && !((a[1] ^ b[1]) & NP6X_PORTCFG_D1_BITS);
}

/* num of trunk 255 at the VS creation: rx_nq once its members have an output, else swdev_tr255_num */
static inline unsigned int fnp6x_tr255_nq(unsigned int param, unsigned int rx_nq, unsigned int lif)
{
	return rx_nq > 1 && lif ? rx_nq : param;
}

/*
 * Host queue spread:
 * with rx_nq > 1 the host traffic of the board ports is spread over the
 * rx_nq host queues at probe, without a VS (swdev N), as the HIF init of
 * FortiOS does (hif_init_ihp_chkx):
 *  rx_nq_init bit 0: trunkcfg[255] = mask 0xf0007000, base 0, num rx_nq,
 *     valid, mtu 0x3fe0 (fnp6x_tr255_entry, form 1), once the members
 *     1..rx_nq-1 have their host output (fnp6x_rxq_up done);
 *  rx_nq_init bit 1 (needs bit 0): srctgtact of the port LIFs 64..64+n-1
 *     (n = ports of the board: 5 on the 40F, 10 on the 80F),
 *     fwd_tgtp 1 (step r of hwinit: host LIF 1 = queue 0 alone) -> 0xff
 *     (trunk 255, the FortiOS form X2 of the LIF set-up), every other bit
 *     as read; an entry read with another fwd_tgtp is left alone. Written
 *     once the lines after rx_enable have run (fnp6x_hwinit_tail).
 * Each entry read first and kept, written, read back on its stored bits;
 * put back in reverse order at a stop (fnp6x_rings_stop), before the
 * members. Nothing written with rx_nq 1 (single queue path).
 */
#define NP6X_RXNQ_INIT_TR255		BIT(0)
#define NP6X_RXNQ_INIT_TGTP		BIT(1)
#define NP6X_RXNQ_INIT_ALL		(NP6X_RXNQ_INIT_TR255 | NP6X_RXNQ_INIT_TGTP)
#define NP6X_RXNQ_PLIF0			64u	/* port LIF of board port i: 64 + i */
/*
 * (1): as many port LIFs as the board
 * has ports (40F: 64..68, wan, lan1..lan3, a; 80F: 64..73), no longer the 5
 * of the 40F, which left LIFs 69..73 of the 80F at fwd_tgtp 1 while 64..68
 * went to trunk 255
 */
#define NP6X_RXNQ_INIT_OPS		(1 + NP6X_NR_BOARD_PORTS_MAX)

/* rx_nq_init: bits 0..1, bit 1 only with bit 0 (the port LIFs never toward an empty trunk 255) */
static inline int fnp6x_rxq_init_ok(unsigned int v)
{
	return !(v & ~NP6X_RXNQ_INIT_ALL) && (!(v & NP6X_RXNQ_INIT_TGTP) || (v & NP6X_RXNQ_INIT_TR255));
}

/* fwd_tgtp of a srctgtact entry (d0 bits 29:20) */
static inline unsigned int fnp6x_srctgt_tgtp(const u32 *d)
{
	return (d[0] & NP6X_SWDEV_TGTP_MASK) >> NP6X_SWDEV_TGTP_SHIFT;
}

/*
 * srctgtact <w> of a port LIF from the entry read <was>: fwd_tgtp 1 -> 0xff,
 * every other bit kept; 1 when to write, 0 (w = was) when fwd_tgtp is not 1
 */
static inline int fnp6x_rxq_tgtp_entry(u32 *w, const u32 *was)
{
	unsigned int i;

	for (i = 0; i < 4; i++)
		w[i] = was[i];
	if (fnp6x_srctgt_tgtp(was) != NP6X_SWDEV_TGTP_HOST)
		return 0;
	w[0] = (was[0] & ~NP6X_SWDEV_TGTP_MASK) |
	       (NP6X_SWDEV_TGTP_TRUNK << NP6X_SWDEV_TGTP_SHIFT);
	return 1;
}

/*
 * Guard of the host
 * receive queues 1..rx_nq-1, sampled with the freeze guard (every
 * NP6X_WD_TICK_MS, process context). A queue whose poll count did not move
 * for @lim_ms (its NAPI and its timer both lost) is stalled: declared once
 * (NEW), then held (HELD) until a poll runs again (BACK). @lim_ms 0: off.
 */
enum { NP6X_RXQ_WD_OK, NP6X_RXQ_WD_NEW, NP6X_RXQ_WD_HELD, NP6X_RXQ_WD_BACK };

struct fnp6x_rxq_wd {
	u32 polls, ms;
	bool held;
};

static inline int fnp6x_rxq_wd_step(struct fnp6x_rxq_wd *s, u32 polls, u32 dt_ms, u32 lim_ms)
{
	bool moved = polls != s->polls;

	s->polls = polls;
	s->ms = moved ? 0 : fnp6x_wd_add(s->ms, dt_ms);
	if (s->held && (moved || !lim_ms)) {
		s->held = false;
		return NP6X_RXQ_WD_BACK;
	}
	if (!lim_ms || s->ms < lim_ms)
		return NP6X_RXQ_WD_OK;
	if (s->held)
		return NP6X_RXQ_WD_HELD;
	s->held = true;
	return NP6X_RXQ_WD_NEW;
}

/*
 * with rx_nq > 1, the 16-bit port queue counters (pq_ext) sampled
 * from the poll of queue 0 every NP6X_PQ_SAMPLE_NS at most, not at each
 * poll (about every poll_us): fewer NP reads in softirq. A 16-bit frame
 * counter of a 1 Gb/s port wraps in 44 ms at most (1.488 Mframes/s), far
 * above. rx_nq 1: at each poll, as before.
 */
#define NP6X_PQ_SAMPLE_NS		2000000ULL	/* ns, 2 ms */

static inline bool fnp6x_pq_due(unsigned int nq, u64 *last, u64 now)
{
	if (nq <= 1)
		return true;
	if (*last && now - *last < NP6X_PQ_SAMPLE_NS)
		return false;
	*last = now;
	return true;
}

/*
 * Output trunk of a bond of NP ports (802.3ad, balance-xor, active-backup).
 * LIF NP6X_LAG_LIF(b) stands for bond b: a session sends to it, the NP picks
 * a member by the hash the mask word of trunkcfg[LIF] leaves in, through
 * the zone of tr2prt that trunkcfg[LIF] points at (base, num, valid). Two
 * zones of as many entries as the bond has members, written in turn: a
 * change of the members that may send rewrites the zone not in use, then
 * trunkcfg[LIF] last, which moves the trunk to it in one table write; no
 * session is rewritten. The LIF is out of every range in use: host LIFs
 * 0..31, host sublinks of rx_nq 32..63, then the plan of the board
 * (NP6X_PLAN_*: ports, VS, SA ids, trunks at the top up to 246).
 * The zones of tr2prt are after the host queue members (0..15).
 */
static unsigned int fnp6x_lag_lif0 = NP6X_PLAN_LAG0(5u);	/* the board's, set with fnp6x_vs0 */
#define NP6X_LAG_LIF0			fnp6x_lag_lif0
/*
 * Bonds offloaded at once: one trunk LIF each, from NP6X_LAG_LIF0, as
 * many as the board has ports (a bond of a single port is a bond; a port
 * is in one bond only: 40F 5, LIFs 242..246; 80F 10, 237..246), set with
 * fnp6x_vs0; NP6X_LAG_N_ARR bounds the arrays.
 */
#define NP6X_LAG_N_ARR			NP6X_NR_BOARD_PORTS_MAX
static unsigned int fnp6x_lag_n = 1;
#define NP6X_LAG_LIF(b)			(NP6X_LAG_LIF0 + (b))
/* index of the bond whose trunk LIF is <lif>, -1 none */
static inline int fnp6x_lag_lif_bi(unsigned int lif)
{
	return lif >= NP6X_LAG_LIF0 && lif < NP6X_LAG_LIF0 + fnp6x_lag_n ? (int)(lif - NP6X_LAG_LIF0) : -1;
}
#define NP6X_LAG_MAX			NP6X_NR_BOARD_PORTS_MAX	/* members: every board port */
#define NP6X_TR2PRT_DEPTH		256u
#define NP6X_TRUNK_NUM_MAX		63u	/* trunkcfg num, bits 15:10 */
/*
 * Zones of tr2prt: a pool from NP6X_LAG_POOL0 to the end of the table
 * (96..255). trunkcfg holds a base of 10 bits and num of 6 bits, written
 * as they are (the stock firmware takes its blocks from a pool, num any
 * count of active members, 3 of a block of 4 included): no alignment is
 * asked of a base. A bond whose trunk is set takes its two zones of n
 * entries (n its members) from the first free runs of the pool, and gives
 * them back when its trunk goes; a change of the members takes the trunk
 * down and up again, so a zone never grows in place. A port is in one
 * bond only: the zones in use hold 2 x nports entries at most. A bond of s
 * members finds its two runs whatever the others hold when the pool has
 * NP6X_LAG_POOL_NEED(nports) entries (the others hold 2 (nports - s) in
 * 2 (nports - s) zones at most: a free run of s is left).
 */
#define NP6X_LAG_POOL0			96u
#define NP6X_LAG_POOL_LEN		(NP6X_TR2PRT_DEPTH - NP6X_LAG_POOL0)
#define NP6X_LAG_POOL_S(n, s)		((s) * (2 * (n) + 1 - 2 * (s)))
#define NP6X_LAG_POOL_SMAX(n)		(NP6X_LAG_POOL_S(n, (2 * (n) + 1) / 4) > NP6X_LAG_POOL_S(n, (2 * (n) + 1) / 4 + 1) ? \
					 NP6X_LAG_POOL_S(n, (2 * (n) + 1) / 4) : NP6X_LAG_POOL_S(n, (2 * (n) + 1) / 4 + 1))
#define NP6X_LAG_POOL_NEED(n)		(2 * (n) + NP6X_LAG_POOL_SMAX(n))

/* the two zones of tr2prt of a bond: n entries from each base, n 0 none */
struct fnp6x_lag_zone {
	u8 base[2];
	u8 n;
};

/* first free run of <n> entries of the pool <pool> (owner per entry, 0 free) of <len>, -1 none */
static inline int fnp6x_lag_zone_find(const u8 *pool, unsigned int len, unsigned int n)
{
	unsigned int i, run = 0;

	if (!n)
		return -1;
	for (i = 0; i < len; i++) {
		run = pool[i] ? 0 : run + 1;
		if (run == n)
			return (int)(i + 1 - n);
	}
	return -1;
}

/* the two zones of <n> entries of bond <bi>, owner bi + 1 in the pool; -ENOSPC, nothing taken */
static inline int fnp6x_lag_zone_get(u8 *pool, unsigned int len, struct fnp6x_lag_zone *z,
				     unsigned int bi, unsigned int n)
{
	int a, b;
	unsigned int i;

	if (!n || n > NP6X_LAG_MAX || n > NP6X_TRUNK_NUM_MAX || bi >= NP6X_LAG_N_ARR || z->n ||
	    len > NP6X_LAG_POOL_LEN)
		return -EINVAL;
	a = fnp6x_lag_zone_find(pool, len, n);
	if (a < 0)
		return -ENOSPC;
	for (i = 0; i < n; i++)
		pool[a + i] = bi + 1;
	b = fnp6x_lag_zone_find(pool, len, n);
	if (b < 0) {
		for (i = 0; i < n; i++)
			pool[a + i] = 0;
		return -ENOSPC;
	}
	for (i = 0; i < n; i++)
		pool[b + i] = bi + 1;
	z->base[0] = NP6X_LAG_POOL0 + a;
	z->base[1] = NP6X_LAG_POOL0 + b;
	z->n = n;
	return 0;
}

/* the zones of bond <bi> given back (the entries it owns only) */
static inline void fnp6x_lag_zone_put(u8 *pool, unsigned int len, struct fnp6x_lag_zone *z,
				      unsigned int bi)
{
	unsigned int k, i, o;

	for (k = 0; k < 2; k++)
		for (i = 0; i < z->n; i++) {
			o = z->base[k] + i - NP6X_LAG_POOL0;
			if (z->base[k] >= NP6X_LAG_POOL0 && o < len && pool[o] == bi + 1)
				pool[o] = 0;
		}
	z->n = 0;
}

/* <idx> of tr2prt is in a zone of <z> */
static inline int fnp6x_lag_zone_has(const struct fnp6x_lag_zone *z, u32 idx)
{
	unsigned int k;

	if (!z || !z->n || idx < NP6X_LAG_POOL0 || idx >= NP6X_TR2PRT_DEPTH)
		return 0;
	for (k = 0; k < 2; k++)
		if (idx >= z->base[k] && idx < (u32)z->base[k] + z->n)
			return 1;
	return 0;
}

/* tr2prt entry of a member: NP6X_TR2PRT_VALID | its LIF; trunkcfg: fields of trunk 255 */
#define NP6X_LAG_PRT2TR_BITS		GENMASK(9, 0)	/* prt2tr: trunk of the port */
/*
 * Hash masks (trunkcfg word 0): a set bit leaves a field of the frame out
 * of the hash; the three settings of the hardware, L2 keeping the fewest
 * fields. At the set-up, every field left out: member 0 only.
 */
#define NP6X_LAG_MASK_L2		0xcfffffc0u
#define NP6X_LAG_MASK_L3		0xcc3f7c00u
#define NP6X_LAG_MASK_L34		0xc03f7000u
#define NP6X_LAG_MASK_ONE		0xffffffffu
/*
 * srctgtact of the LIF of the trunk in the form of the stock firmware:
 * fwd_tgtp (bits 29:20) 0xff, the host trunk (the stock word 0
 * is 0x0ff00000, as NP6X_ACT_STOCK_W0, written under lag 3);
 * NP6X_LAG_TGTACT_W0_JO is what lag_tgtact 1 writes since
 * (fwd_tgtp 0x0f), kept as the default of the trunk set-up.
 */
#define NP6X_LAG_TGTACT_W0		0x0ff00000u
#define NP6X_LAG_TGTACT_W0_JO		0x00ff0000u
#define NP6X_LAG_TGTACT_W1		0x00020040u

/* lag: what a bond of NP ports gets (NP6X_LAG_OFF: as before, no table written) */
#define NP6X_LAG_OFF			0u	/* bond refused as a flow end */
#define NP6X_LAG_PIN			1u	/* flows pinned to a member, no trunk */
#define NP6X_LAG_TRUNK			2u	/* output through the trunk, a session per member on input */
#define NP6X_LAG_TRUNK_IN		3u	/* 2, and prt2tr of the members = the trunk: one session */
#define NP6X_LAG_MODE_MAX		NP6X_LAG_TRUNK_IN

/* xmit_hash_policy of the bonding driver (BOND_XMIT_POLICY_*) to the mask; 0: not representable */
static inline u32 fnp6x_lag_mask(unsigned int policy, u32 force)
{
	if (force)
		return force;
	switch (policy) {
	case 0:	return NP6X_LAG_MASK_L2;	/* layer2 */
	case 1:	return NP6X_LAG_MASK_L34;	/* layer3+4 */
	case 2:	return NP6X_LAG_MASK_L3;	/* layer2+3: L3, the closest */
	default: return 0;			/* encap2+3, encap3+4, vlan+srcmac */
	}
}

/* trunkcfg[LIF] of the trunk: <num> members from <base>, MTU kept in both fields */
static inline void fnp6x_lag_cfg(u32 *d, u32 mask, unsigned int base, unsigned int num,
				 unsigned int mtu)
{
	if (mtu > 0x3fff)
		mtu = 0x3fff;
	d[0] = mask;
	d[1] = FIELD_PREP(NP6X_TR255_BASE, base) | FIELD_PREP(NP6X_TR255_NUM, num) |
	       (num ? NP6X_TRUNK_CFG_VALID : 0) | FIELD_PREP(NP6X_TRUNK_CFG_MTU4, mtu);
	d[2] = 0;
	d[3] = 0;
	fnp6x_trunk_cfg_set_mtu6(d, mtu);
}

/*
 * The entries this code may write, and nothing else: trunkcfg and
 * srctgtact of the trunk LIF of bond <bi> only, tr2prt of its two zones <z>, prt2tr of a
 * port LIF of the board's <nports> (64.., 40F 64..68, 80F 64..73) or of the trunk LIF (lag3_fix bit 1), portcfg of
 * the trunk LIF (lag3_fix bit 2). trunkcfg[255], portcfg of a port
 * (lag_wmac has its own guard) and every other index refused.
 */
static inline int fnp6x_lag_idx_ok(u32 tbl, u32 idx, unsigned int nports, unsigned int bi,
				   const struct fnp6x_lag_zone *z)
{
	if (bi >= fnp6x_lag_n)
		return 0;
	switch (tbl) {
	case 0x6480:	/* trunkcfg */
	case 0x4000:	/* srctgtact */
	case 0x6500:	/* portcfg: */
		return idx == NP6X_LAG_LIF(bi);
	case 0x6580:	/* tr2prt: the two zones of bond <bi> */
		return fnp6x_lag_zone_has(z, idx);
	case 0x6600:	/* prt2tr */
		return (idx >= NP6X_PORT_LIF0 && idx < NP6X_PORT_LIF0 + nports) ||
		       idx == NP6X_LAG_LIF(bi);
	default:
		return 0;
	}
}

/* bits of an entry the table keeps, compared on the read back (trunkcfg, tr2prt: as the rxq code) */
static inline int fnp6x_lag_eq(u32 tbl, const u32 *a, const u32 *b)
{
	switch (tbl) {
	case 0x6600:	/* prt2tr */
		return !((a[0] ^ b[0]) & NP6X_LAG_PRT2TR_BITS);
	case 0x4000:	/* srctgtact: two words */
		return a[0] == b[0] && a[1] == b[1];
	case 0x6500:	/* portcfg: 57 bits, word 0 and word 1 24:0 */
		return a[0] == b[0] && !((a[1] ^ b[1]) & NP6X_PORTCFG_D1_BITS);
	default:
		return fnp6x_rxq_tbl_eq(tbl, a, b);
	}
}

/* member of a flow pinned to a member (lag 1): a hash of the 5-tuple over the <n> that may send */
static inline unsigned int fnp6x_lag_pick(u32 sip, u32 dip, u16 sport, u16 dport, u8 proto,
					  unsigned int n)
{
	u32 h = sip ^ dip ^ ((u32)(sport ^ dport) << 16 | (sport ^ dport)) ^ proto;

	h ^= h >> 16;
	h ^= h >> 8;
	return n ? h % n : 0;
}

/*
 * (lag_wmac, C2):
 * the MAC of the bond (or of the bridge above it) in the tables the NP may
 * take the source MAC on the wire from, src_mac of otrunk_portcfg[LIF of
 * each member] and iswa_mac[trunk LIF], each read before, read back,
 * put back to what was read when the trunk goes. The entries this may
 * write, and nothing else: portcfg of a port LIF whose bit is set in <lifs>
 * (bit n = LIF NP6X_LAG_WMAC_LIF0 + n: the members of the bond, or the
 * entries still held), iswa_mac of the trunk LIF. Any other table or index
 * refused; fnp6x_iswamac_wr_allowed is not widened.
 */
#define NP6X_LAG_WMAC_LIF0		64u
#define NP6X_LAG_WMAC_NLIF		16u	/* bits of <lifs>: LIFs 64..79 (80F ports 64..73) */
static inline int fnp6x_lag_wmac_idx_ok(u32 tbl, u32 idx, u32 lifs, unsigned int lif)
{
	switch (tbl) {
	case 0x6500:	/* otrunk_portcfg */
		return idx >= NP6X_LAG_WMAC_LIF0 && idx < NP6X_LAG_WMAC_LIF0 + NP6X_LAG_WMAC_NLIF &&
		       (lifs & BIT(idx - NP6X_LAG_WMAC_LIF0)) != 0;
	case 0x4400:	/* iswa_mac */
		return idx == lif && fnp6x_lag_lif_bi(lif) >= 0;
	default:
		return 0;
	}
}

/*
 * The window of iswa_mac[trunk LIF] (np->lagmac_arm), opened by
 * fnp6x_lag_wm_op around one table command only: RD, the read command of
 * that entry; WR, the four data words <w> (+8 .. +0x20) and the write
 * command of that entry. Nothing else of the table, never another LIF.
 */
#define NP6X_LAGMAC_OFF			0u
#define NP6X_LAGMAC_RD			1u
#define NP6X_LAGMAC_WR			2u
static inline int fnp6x_lagmac_wr_allowed(u32 off, u32 val, unsigned int arm, const u32 *w,
					  unsigned int lif)
{
	if (arm != NP6X_LAGMAC_RD && arm != NP6X_LAGMAC_WR)
		return 0;
	if (fnp6x_lag_lif_bi(lif) < 0)
		return 0;
	if (off == NP6X_ISWA_MAC)
		return val == (arm == NP6X_LAGMAC_WR ? (lif | NP6X_TBL_CMD_WRITE) : lif);
	if (arm == NP6X_LAGMAC_WR && w && off > NP6X_ISWA_MAC && off <= NP6X_ISWA_MAC + 0x20 && !(off & 7))
		return val == w[(off - NP6X_ISWA_MAC) / 8 - 1];
	return 0;
}

/* an entry of lag_wmac as written <w> against its read back <r>: the bits each table keeps */
static inline int fnp6x_lag_wmac_eq(u32 tbl, const u32 *w, const u32 *r)
{
	if (tbl == 0x6500)	/* portcfg: 57 bits (word 0, word 1 24:0) */
		return w[0] == r[0] && !((w[1] ^ r[1]) & NP6X_PORTCFG_D1_BITS);
	return fnp6x_iswamac_same(w, r);	/* iswa_mac: datal, datah */
}

/*
 * MAC lag_wmac writes (ether_addr_to_u64), 0 = none (the entries put
 * back): <mode> 1 the bond, 2 the bridge above the bond if any, else the
 * bond; only with the trunk up (<hw>) and a trunk mode (lag 2 or 3).
 */
static inline u64 fnp6x_lag_wmac_mac(unsigned int mode, unsigned int lag_mode, int hw, u64 bond,
				     u64 up)
{
	if (!mode || !hw || lag_mode < NP6X_LAG_TRUNK || lag_mode > NP6X_LAG_TRUNK_IN)
		return 0;
	if (mode == 2 && up)
		return up;
	return bond;
}

/*
 * (lag3_fix, and its proposal): the
 * entries of the trunk LIF the stock firmware writes for an aggregate and
 * we did not, under lag 3 only, one bit each: NP6X_LAG3_TGT srctgtact[trunk LIF]
 * = (NP6X_LAG_TGTACT_W0, NP6X_LAG_TGTACT_W1) (fwd_tgtp 0xff),
 * NP6X_LAG3_P2T prt2tr[trunk LIF] = 96 (identity), NP6X_LAG3_PCFG portcfg[trunk LIF]
 * bits 55:48 (word 1 23:16) = 0xbf and src_mac 0, the bits above kept.
 * fnp6x_lag3_want: entry <i> as wanted from what was read before <sv>.
 */
#define NP6X_LAG3_TGT			BIT(0)
#define NP6X_LAG3_P2T			BIT(1)
#define NP6X_LAG3_PCFG			BIT(2)
#define NP6X_LAG3_ALL			(NP6X_LAG3_TGT | NP6X_LAG3_P2T | NP6X_LAG3_PCFG)
#define NP6X_LAG3_N			3u
#define NP6X_LAG3_PCFG_LINK		0xbfu
/* 
 * the trunk LIF of lag 3
 * as a member of the VS, for the bond enslaved to its bridge.
 * swdev_lag: 0 never; 1 VLAN form of the VS only, as FortiOS (the
 * vlif path accepts a trunk LIF, the non VLAN path refuses it); 2 the non
 * VLAN form too (switched form of srctgtact[trunk LIF], beyond FortiOS; the default
 * now).
 */
#define NP6X_SWTR_OFF			0u
#define NP6X_SWTR_VLAN			1u
#define NP6X_SWTR_ANY			2u
/*
 * bit of the trunk of bond slot <b> in the member and tagged masks of a VS
 * of the VLAN form (board ports: bits 0..9, trunks: bits 15..24); one bit
 * per bond, every bond of the bridge a member of the VS at once
 */
#define NP6X_VL_TR_SHIFT		15u
#define NP6X_VL_TR_BIT(b)		BIT(NP6X_VL_TR_SHIFT + (b))
#define NP6X_VL_TR_MASK			GENMASK(NP6X_VL_TR_SHIFT + NP6X_LAG_N_ARR - 1, NP6X_VL_TR_SHIFT)
_Static_assert(NP6X_NR_BOARD_PORTS_MAX <= NP6X_VL_TR_SHIFT, "swtr: the trunk bits of fnp6x_vl_vs.mbr are above the board ports");
_Static_assert(NP6X_VL_TR_SHIFT + NP6X_LAG_N_ARR <= 32, "swtr: a trunk bit per bond slot in 32 bits");

/* the bond slot of a trunk bit of the VLAN masks, -1 a board port bit */
static inline int fnp6x_vl_tr_bi(u32 bit)
{
	return (bit & NP6X_VL_TR_MASK) ? (int)(__builtin_ctz(bit) - NP6X_VL_TR_SHIFT) : -1;
}

/*
 * one chain entry of a VS of the VLAN form (ivs_mb), member <oid> whose
 * bit in the masks is <bit> (0: none): kept if it forwards (<in>) and is a
 * member of the VS (<mbr>), svid = VID when tagged (<tag>), or always for a
 * trunk under swdev_lag_vlan 1 (<vtgt>); 1 written to <ent>, 0 skipped
 */
static inline unsigned int fnp6x_vl_chain_ent(u32 oid, u32 bit, u32 in, u32 mbr, u32 tag, bool vtgt,
					      u16 vid, u32 *ent, int *tagged)
{
	if (!bit || !(in & mbr & bit))
		return 0;
	*ent = oid;
	if ((tag & bit) || vtgt)
		*ent |= (u32)vid << 10;
	if (tag & bit)
		*tagged = 1;
	return 1;
}
/*
 * a VLAN of members <mbr>, of which <in> are in the VS: left whole to the
 * bridge when one of them is not. What the NP floods reaches the host by the
 * face of the VS, so as a frame for the bridge itself, never forwarded: such
 * a member would get no broadcast and no unknown unicast of the others.
 */
static inline int fnp6x_vl_host_want(u32 mbr, u32 in)
{
	return (mbr & in) && (mbr & ~in);
}

static inline bool fnp6x_swtr_path_ok(unsigned int param, bool vlan)
{
	return param >= NP6X_SWTR_ANY || (param == NP6X_SWTR_VLAN && vlan);
}

/*
 * the trunk for a VS: 1 member, 0 not a candidate (swdev_lag 0, swdev off,
 * no trunk of lag 3 whose bond is a port of that bridge), -1 refused by the
 * form of the VS (non VLAN form under swdev_lag 1)
 */
static inline int fnp6x_swtr_decide(unsigned int param, int swdev_on, int cand, int vlan)
{
	if (!param || !swdev_on || !cand)
		return 0;
	return fnp6x_swtr_path_ok(param, vlan) ? 1 : -1;
}

/*
 * ft_in_ports / ft_out_ports: bit n = board port n; the default takes every
 * port of the board whatever its size, a value set is kept within the board
 */
#define NP6X_FT_PORTS_ALL		0xffffffffu
static inline u32 fnp6x_ft_ports(u32 param, unsigned int nports)
{
	return nports >= 32 ? param : param & (u32)((1ULL << nports) - 1);
}

/* the VS serves a bridge with two members at least: lan ports of ours, and the trunks of its bonds */
static inline bool fnp6x_swdev_enough(unsigned int nports, unsigned int ntr)
{
	return nports + ntr >= 2;
}

/*
 * One owner of srctgtact[trunk LIF] at a time: lag3_fix (host form 0ff00000
 * 00020040) outside the VS and in the VLAN form of the VS (FortiOS R2: the
 * member keeps its host form, spvact carries the vsid); the join in the non
 * VLAN form (switched form, NP6X_SWDEV_W9_D0/D1). <tr_sw>: the trunk is in
 * the VS in the non VLAN form; lag3_fix then neither writes nor puts back
 * its TGT bit, whose held state is kept as it is.
 */
static inline u32 fnp6x_lag3_skip(bool tr_sw)
{
	return tr_sw ? NP6X_LAG3_TGT : 0;
}

static inline u32 fnp6x_lag3_eff(u32 want, u32 held, u32 skip)
{
	return (want & ~skip) | (held & skip);
}

static inline u32 fnp6x_lag3_tbl(unsigned int i)
{
	return i == 0 ? 0x4000 : i == 1 ? 0x6600 : 0x6500;
}

static inline void fnp6x_lag3_want(unsigned int i, const u32 *sv, u32 *d, unsigned int lif)
{
	d[0] = sv[0]; d[1] = sv[1]; d[2] = sv[2]; d[3] = sv[3];
	switch (i) {
	case 0:
		d[0] = NP6X_LAG_TGTACT_W0;
		d[1] = NP6X_LAG_TGTACT_W1;
		d[2] = 0;
		d[3] = 0;
		break;
	case 1:
		d[0] = (sv[0] & ~NP6X_LAG_PRT2TR_BITS) | lif;
		break;
	default:
		d[0] = 0;
		d[1] = (sv[1] & ~0x00ffffffu) | (NP6X_LAG3_PCFG_LINK << 16);
		break;
	}
}

/*
 * (lag_rx96): a
 * frame for the host on the trunk LIF with no port tag and no port found,
 * under lag 3: NP6X_RX96_BOND handed to the bond itself (lag_rx96 1),
 * NP6X_RX96_MEMBER to the first member (lag_rx96 2: through the rx
 * handler of the bonding driver, LACPDU included, all taken as that
 * member's), NP6X_RX96_NONE as before (rx_untag, fallback to lag 2).
 */
#define NP6X_RX96_NONE			0u
#define NP6X_RX96_BOND			1u
#define NP6X_RX96_MEMBER		2u
static inline unsigned int fnp6x_lag_rx96_act(unsigned int lif, int by_tag, int have_port,
					      unsigned int lag_mode, unsigned int rx96)
{
	if (fnp6x_lag_lif_bi(lif) < 0 || by_tag || have_port || lag_mode != NP6X_LAG_TRUNK_IN)
		return NP6X_RX96_NONE;
	if (rx96 == 1)
		return NP6X_RX96_BOND;
	if (rx96 == 2)
		return NP6X_RX96_MEMBER;
	return NP6X_RX96_NONE;
}

/*
 * (of plan-fwf40f-switchdev-2026-12, port mirror): checks of a
 * tc matchall filter offered to a port (clsact ingress or egress block),
 * in the order of dsa_user_add_cls_matchall{,_mirred} (net/dsa/user.c):
 * chain 0, protocol all, one action, mirred egress mirror, a target
 * netdev, a port of the same NP, not the port itself. A filter that passes
 * still needs the hardware step (NP6X_MIR_R_HW): the mirror of the NP is
 * known by its register names only (
 * source filters 0x4620+/0x6788+, mir_cam_en bit 19 of 0x4618/0x6780,
 * destination in an srctgtact entry, format not established), so nothing
 * is written and the filter stays in software (tc: not_in_hw; skip_sw
 * refused with the message of the reason). Pure: checked off-test
 */
#define NP6X_MIR_A_MIRROR		0	/* FLOW_ACTION_MIRRED: egress mirror */
#define NP6X_MIR_A_REDIRECT		1	/* FLOW_ACTION_REDIRECT */
#define NP6X_MIR_A_MIRROR_IN		2	/* FLOW_ACTION_MIRRED_INGRESS */
#define NP6X_MIR_A_OTHER		3
enum {
	NP6X_MIR_R_OK,		/* not returned: the hardware step comes next */
	NP6X_MIR_R_CHAIN,
	NP6X_MIR_R_PROTO,
	NP6X_MIR_R_NACT,
	NP6X_MIR_R_ACT,
	NP6X_MIR_R_NODEV,
	NP6X_MIR_R_FOREIGN,
	NP6X_MIR_R_SELF,
	NP6X_MIR_R_STATS,
	NP6X_MIR_R_HW,
	/* admission to the hardware mirror (fnp6x_mir_hw_check) */
	NP6X_MIR_R_HWOFF,
	NP6X_MIR_R_NOVS,
	NP6X_MIR_R_VLAN,
	NP6X_MIR_R_NOTMB,
	NP6X_MIR_R_DST,
	NP6X_MIR_R_LOOP,
	NP6X_MIR_R_BUSY,
	NP6X_MIR_R_FULL,
	NP6X_MIR_R_N
};
struct fnp6x_mir_req {
	unsigned int chain;	/* cls->common.chain_index */
	bool proto_all;		/* cls->common.protocol == htons(ETH_P_ALL) */
	unsigned int nact;	/* cls->rule->action.num_entries */
	unsigned int act;	/* NP6X_MIR_A_* of the first action */
	bool dev;		/* act->dev set */
	bool np_port;		/* act->dev is a port of this NP */
	int src, dst;		/* board port indexes (dst: when np_port) */
};
static inline unsigned int fnp6x_mir_check(const struct fnp6x_mir_req *r)
{
	if (r->chain)
		return NP6X_MIR_R_CHAIN;
	if (!r->proto_all)
		return NP6X_MIR_R_PROTO;
	if (r->nact != 1)
		return NP6X_MIR_R_NACT;
	if (r->act != NP6X_MIR_A_MIRROR)
		return NP6X_MIR_R_ACT;
	if (!r->dev)
		return NP6X_MIR_R_NODEV;
	if (!r->np_port)
		return NP6X_MIR_R_FOREIGN;
	if (r->dst == r->src)
		return NP6X_MIR_R_SELF;
	return NP6X_MIR_R_OK;
}
static const char *const fnp6x_mir_why[NP6X_MIR_R_N] = {
	[NP6X_MIR_R_OK]		= "ok",
	[NP6X_MIR_R_CHAIN]	= "only chain 0 is offloaded",
	[NP6X_MIR_R_PROTO]	= "can only offload \"protocol all\" matchall filter",
	[NP6X_MIR_R_NACT]	= "cannot offload matchall filter with more than one action",
	[NP6X_MIR_R_ACT]	= "only mirred egress mirror is offloaded",
	[NP6X_MIR_R_NODEV]	= "mirred without a target device",
	[NP6X_MIR_R_FOREIGN]	= "target is not a port of this NP: mirror kept in software",
	[NP6X_MIR_R_SELF]	= "cannot mirror a port to itself",
	[NP6X_MIR_R_STATS]	= "hardware stats type not supported",
	[NP6X_MIR_R_HW]		= "NP6XLite port mirror: hardware write failed (read back), all put back: mirror kept in software, it only sees frames that reach the host",
	[NP6X_MIR_R_HWOFF]	= "NP6XLite hardware mirror off (mirror_hw 0): mirror kept in software",
	[NP6X_MIR_R_NOVS]	= "no VS of the NP (swdev bridge): mirror kept in software",
	[NP6X_MIR_R_VLAN]	= "VS in the VLAN form (one VS per VID): mirror kept in software",
	[NP6X_MIR_R_NOTMB]	= "source and target must be lan ports, members of the VS: mirror kept in software",
	[NP6X_MIR_R_DST]	= "one mirror target per VS, another one is in use: mirror kept in software",
	[NP6X_MIR_R_LOOP]	= "the target is a mirrored port, or the source is the mirror target: mirror kept in software",
	[NP6X_MIR_R_BUSY]	= "this port and direction are mirrored by another filter: mirror kept in software",
	[NP6X_MIR_R_FULL]	= "no free slot for the hardware mirror: mirror kept in software",
};
/* tc counters of the debugfs line "mirror" (fnp6x_mir_show) */
struct fnp6x_mir_stat {
	u64 bind, unbind;		/* clsact blocks bound / unbound */
	u64 req, del, other;		/* matchall replace / destroy, other commands or classifiers */
	u64 why[NP6X_MIR_R_N];		/* replace refused, by reason */
};

/*
 * hardware step of the port mirror, after the RE of the FortiOS
 * module:
 *  - source: srctgtact[oid of the port] igr_mir_mod bits 57:56 (d1 25:24),
 *    egr_mir_mod 59:58 (d1 27:26) (as the vendor mirror enable on
 *    the vid 0 path), and the same 2-bit modes in bits 21:20 / 23:22 of
 *    word 2 of its spvact (port, 0) entry;
 *  - target: bits 39:30 of the context entry srctgtact[vsid + 1] (d0 31:30,
 *    d1 7:0), one per VS (as the vendor mirror target set-up does);
 *    the context W7 of FortiOS (cff00004 000e003f) holds 0xff there,
 *    so the field read before is put back, not 0;
 *  - mode: 1 (the dispatch forces a mode outside 1..3 to 1, and the 16
 *    byte block of the vendor mirror add does not carry it);
 *    2 and 3 not established (tunable mirror_mode);
 *  - mir_cam_en: bit 19 of 0x4618 and of 0x6780, tunable mirror_cam;
 *  - the source MAC filters 0x4620+/0x6788+ are not written (whole port:
 *    a priori not needed, their mask is not established).
 * Order: sources, target, mir_cam_en; removal: mir_cam_en, sources,
 * target (stock order). Pure: checked off-test
 */
#define NP6X_MIR_IGR_D1		24		/* srctgtact d1: igr_mir_mod 57:56 */
#define NP6X_MIR_EGR_D1		26		/* srctgtact d1: egr_mir_mod 59:58 */
#define NP6X_MIR_IGR_SPV	20		/* spvact w2: 85:84 */
#define NP6X_MIR_EGR_SPV	22		/* spvact w2: 87:86 */
#define NP6X_MIR_CAM_EN		BIT(19)		/* mir_cam_en of 0x4618 and 0x6780 */
#define NP6X_MIR_OID0		64		/* oid of board port 0: masks are by oid - 64 */
#define NP6X_MIR_ENT_MAX	8		/* 4 lan members x 2 directions */

/* both 2-bit mode fields at <ish>/<esh> of <v>: <mode> where mirrored, 0 elsewhere */
static inline u32 fnp6x_mir_mod_set(u32 v, unsigned int ish, unsigned int esh, bool ig, bool eg,
				    unsigned int mode)
{
	v &= ~(3u << ish | 3u << esh);
	return v | (ig ? (mode & 3) << ish : 0) | (eg ? (mode & 3) << esh : 0);
}

/* the target field (bits 39:30) of a context entry */
static inline unsigned int fnp6x_mir_ctx_dst(const u32 *w)
{
	return w[0] >> 30 | (w[1] & 0xff) << 2;
}

static inline void fnp6x_mir_ctx_dst_set(u32 *w, unsigned int dst)
{
	w[0] = (w[0] & 0x3fffffffu) | (dst & 3) << 30;
	w[1] = (w[1] & ~0xffu) | (dst >> 2 & 0xff);
}

struct fnp6x_mir_ent {
	unsigned long cookie;	/* tc filter */
	u8 oid;			/* source port */
	bool ig, used;		/* clsact ingress (else egress), slot taken */
};

/* ingress / egress source masks (bit = oid - 64) of the slots taken */
static inline void fnp6x_mir_masks(const struct fnp6x_mir_ent *e, unsigned int n, u16 *ig, u16 *eg)
{
	unsigned int i;

	*ig = *eg = 0;
	for (i = 0; i < n; i++)
		if (e[i].used && e[i].oid >= NP6X_MIR_OID0 && e[i].oid < NP6X_MIR_OID0 + 16)
			*(e[i].ig ? ig : eg) |= 1u << (e[i].oid - NP6X_MIR_OID0);
}

/* admission of a checked filter to the hardware mirror */
struct fnp6x_mir_hwq {
	bool on;		/* mirror_hw */
	bool vs_up, vlan;	/* VS exists, in the VLAN form */
	int src, dst;		/* oids of source and target, -1 not a lan port */
	bool src_in, dst_in;	/* members of the VS */
	unsigned int cur;	/* target in use (oid), 0 none */
	u16 srcm;		/* sources in use, any direction (bit = oid - 64) */
	bool busy;		/* source and direction taken by another filter */
	bool full;		/* no free slot */
};
static inline unsigned int fnp6x_mir_hw_check(const struct fnp6x_mir_hwq *q)
{
	if (!q->on)
		return NP6X_MIR_R_HWOFF;
	if (!q->vs_up)
		return NP6X_MIR_R_NOVS;
	if (q->vlan)
		return NP6X_MIR_R_VLAN;
	if (q->src < NP6X_MIR_OID0 || q->dst < NP6X_MIR_OID0 || q->src >= NP6X_MIR_OID0 + 16 ||
	    q->dst >= NP6X_MIR_OID0 + 16 || !q->src_in || !q->dst_in)
		return NP6X_MIR_R_NOTMB;
	if (q->cur && q->cur != (unsigned int)q->dst)
		return NP6X_MIR_R_DST;
	if ((unsigned int)q->src == q->cur || (q->srcm & 1u << (q->dst - NP6X_MIR_OID0)))
		return NP6X_MIR_R_LOOP;
	if (q->busy)
		return NP6X_MIR_R_BUSY;
	if (q->full)
		return NP6X_MIR_R_FULL;
	return NP6X_MIR_R_OK;
}

/* state of the hardware mirror (under swdev_lock) */
struct fnp6x_mir_hw {
	bool on;			/* entries written: the overlay of fnp6x_swdev_tbl_wr holds them */
	u8 dst;				/* oid of the target while on */
	unsigned int mode;		/* mirror_mode taken when turned on */
	u16 igm, egm;			/* sources (bit = oid - 64) */
	u16 touched;			/* sources written since on (put back when off) */
	struct fnp6x_mir_ent e[NP6X_MIR_ENT_MAX];
	bool ctx_wr;			/* target field written, ctx_sv to put back */
	u8 dst_wr;			/* target written in it */
	unsigned int ctx_sv;		/* target field read before (FortiOS form: 0xff) */
	bool cam_on;			/* mir_cam_en written */
	u16 txegm;			/* egm while on, read lock-free by the transmit path (tx_mirror_face) */
	u32 cam_sv[2];			/* bit 19 of 0x4618 / 0x6780 read before */
	u64 add, del, drop, fail;	/* filters in hardware, removed, dropped by the VS, write failures */
	int err;			/* last write error */
};

/*
 * swdev_tr_rx: a frame for the host
 * on the trunk LIF with no port tag, no port found and no lag_rx96 taker,
 * while the trunk is a member of the VS in the VLAN form (the caller holds
 * the bond, fnp6x_swtr_rx_give): a miss of spvact (trunk LIF, VID), the HW has not
 * switched it. swdev_tr_rx 1: to the bond, a bridge port, without
 * offload_fwd_mark (the bridge forwards it in software); 2: marked as the
 * frames of the members (A/B test); 0: dropped as before (rx_unknown).
 * LACPDU (slow protocols) left as before: the bond takes them from its
 * members only.
 */
#define NP6X_TRX_NONE			0u
#define NP6X_TRX_BOND			1u
#define NP6X_TRX_MARK			2u
static inline unsigned int fnp6x_swtr_rx_act(unsigned int lif, int by_tag, int have_port,
					     unsigned int rx96_act, unsigned int mode, int slow)
{
	if (fnp6x_lag_lif_bi(lif) < 0 || by_tag || have_port || rx96_act != NP6X_RX96_NONE || slow)
		return NP6X_TRX_NONE;
	if (mode == 1)
		return NP6X_TRX_BOND;
	if (mode == 2)
		return NP6X_TRX_MARK;
	return NP6X_TRX_NONE;
}

#endif
