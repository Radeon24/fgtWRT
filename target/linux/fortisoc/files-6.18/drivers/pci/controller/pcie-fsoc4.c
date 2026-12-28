// SPDX-License-Identifier: GPL-2.0-only
/*
 * PCIe root complex of the Fortinet FortiSOC4 (FortiWiFi 40F, FortiGate
 * 40F-3G4G), established by observation for interoperability.
 *
 * One root port, bus 0 device 0, and its link, bus 1 device 0; no other
 * bus or device answers. The configuration space is not memory mapped:
 * both sides are reached through an indexed engine in the register block
 * of the controller ("csr" in the device tree, 8 KiB at 0xf3000000; every
 * register below is an offset in it). The memory window of the bus
 * (0xf0000000, 16 MiB, "ranges") only decodes the BARs of the card: no
 * register is read there, a read of it before the link is up aborts:
 *
 *   root port (bus 0): index at +0xe0, write data at +0xe8, read data at
 *     +0xf0, control at +0xd8 (written as a word: 1 starts a read,
 *     0x21 | byte enables << 1 a write; its byte reads nonzero while busy)
 *   link (bus 1): arm byte at +0x00 (1) and +0x100 (0xff), index at +0x68
 *     (bus << 24 | devfn << 16 | register), write data at +0x70, read
 *     data at +0x78, command and status at +0x60 (0x8000 | byte enables
 *     for a read, 0xffff8010 | byte enables for a write; bit 31 busy,
 *     bit 30 set once a completion is received, bits 29:27 the
 *     completion status; a read that completed normally ends with
 *     0x4000000f, bit 30 and the byte enables)
 *   +0x88 controller enable (8 bits, 0x0f), +0x90 link status (bits 4:0
 *     the LTSSM state, 0x10 = L0; bit 16 PHY link up), +0x108 interrupt
 *     mask (0x3ff01ff unmasks every source)
 *
 * Link side reads are sampled, as some reads were seen to return stale
 * data: ten reads a round, a value is taken once it is seen at least
 * five times (the first of the most frequent ones) or when all of them
 * agree. The read protocol (arm bytes, index, 0x8000 | byte enables at
 * +0x60, busy bit 31 polled for some 15 us, data at +0x78) is that of
 * the FortiOS FWF-40F-3G4G driver. The command and status word is looked
 * at once, after the sampling, as the stock firmware does: bit 31 still
 * set (still pending), bit 30 clear (no completion received) or a
 * completion status other than successful is an anomaly, counted and
 * logged (the first one always), as the stock firmware only warns. The
 * value is kept, except all ones after an anomaly (an absent function
 * answers an unsupported request with all ones): that read is reported
 * as no device. A link side write fails only on a completion status
 * other than successful.
 *
 * The root port does not show a standard header: its vendor and device,
 * class, header type, prefetchable window type and capability pointer
 * read back wrong and are replaced here by those of a PCI to PCI bridge
 * (1a29:5334, as FortiOS shows it) with a 64-bit prefetchable window. Its
 * BARs and expansion ROM are hidden from the PCI core by default
 * (rc_bars=0): what they decode is not known. Root port writes are done as
 * whole dwords (read, merge, write).
 *
 * Its own capability list is not used either. By default (rc_exp=1) the
 * PCI core is shown a PCI Express capability of a root port at 0x40,
 * emulated here, and an empty extended configuration space (all zeros from
 * 0x100 on), as pci-bridge-emul does for the root ports it emulates
 * (pci_bridge_emul_init(), pci_bridge_emul_conf_read()). Without it the
 * PCI core takes the root port for a conventional PCI to PCI bridge and
 * gives the bus behind it no extended configuration space
 * (pci_bridge_child_ext_cfg_accessible()), so that the extended
 * capabilities of the link side (the vendor-specific one of a switch
 * among them) cannot be found. The emulated capability reports a
 * 128-byte payload, no link capability and no slot; it is read only:
 * writes to it, and any root port write from 0x100 on, are dropped and
 * never reach the root port engine, which is never read there either.
 * rc_exp=0 keeps the conventional bridge (no capability list).
 *
 * Root port engine, as the stock firmware drives it: the control
 * is written as a word (a byte store is never made there), and its byte
 * is polled at most three times 10 us apart, before and after the access,
 * then the access goes on anyway (the data word is read in any case).
 * Under (500 us of polling, then a failure) every access after the
 * first few dozens failed: the root port read all ones from the PCI core
 * on (bus numbers 0xff, bus 1 never scanned). A control byte still set is
 * counted and the first one logged. The first read and the first write
 * of the root port, and every write of its bus numbers (+0x18, read back),
 * are logged.
 *
 * Once the link is up, as the stock firmware: 5 ms, then the arm
 * byte and the controller enable, then (rc_setup=1, default) the root
 * port programmed with the stock firmware's values: command 0x6, bus
 * numbers 0/1/1, memory window 0xf0000000-0xf0ffffff, prefetchable window
 * 0xfc0000000-0xfcfffffff (each read back and logged), 10 ms, the
 * interrupt mask, 10 ms. The PCI core then finds a bridge to bus 1.
 *
 * Before the bus is scanned, the raw header dwords of the root port are
 * logged (a timed out read is told apart from an all ones one).
 *
 * System manager words come in pairs (the stock firmware and
 * the boot loaders, re-FWF40F-scu-pcie): a word reads the same at +reg
 * and at +reg + 0x40; a one written at +reg sets that bit (OR); a value
 * written at +reg + 0x40 clears the bits written as zero (AND), or, under
 * the other reading of the test setup records, replaces the word: the two only
 * differ on a bit written as one there while it reads zero. Only writes
 * meaning the same under both are made: a bit is set through +reg, a
 * value written to +reg + 0x40 holds every bit set in the word read
 * (+0x094/+0x0d4, +0x118/+0x158, +0x11c/+0x15c, +0x330/+0x370,
 * +0x400/+0x440), but the two constants of the bring-up below, written
 * as the stock firmware does under the AND reading: they
 * only clear bits. Bits 31:24 of +0x400 are the SERDES lane modes of the
 * network processor, set by the boot loader and never changed here.
 *
 * Order: the stock firmware brings the controller up from a built-in
 * initcall, before its network processor module; on the FortiWiFi 40F-3G4G
 * this module is loaded at boot with stage=1 (/etc/modules.d/29-pcie-fsoc4,
 * before 30-fortinet-np6xlite), so that the PHY reset is released before
 * the network processor driver starts.
 *
 * Bring-up (the stock firmware's writes and delays, in its order),
 * in the system manager (syscon): root complex mode and reference clock
 * (rc_mode=1, default: 0xffffc00f to +0x0d4, clearing the field 13:4 of
 * +0x094, then 0x15e8 to +0x094, always both, the field passing through
 * zero); the PCIe domain (+0x330 bit 28, a word shared with the PHY
 * resets of the network processor); PERST# (a GPIO line, left as found
 * until then: asserted perst_ms, 22, released, then perst_post_ms, 11);
 * the PHY reset ("Release PCIE#0 phy_l00_reset_n": 0xfffffffc to +0x440,
 * clearing bits 1:0 only, the lane modes 31:24 kept); the PHY enable
 * (0x100 to +0x11c, then up to ten reads while its bit 9 reads one, going
 * on anyway) and mode (3 to +0x118); settle_ms (10) before the first read
 * of the register block, mapped whole. Each write is logged at debug level
 * before it is made, with the word read before (then log_ms, 0 by default,
 * to let a slow console drain when those lines are shown), and the word
 * read back after; a value read back other than expected stops the bring-up
 * ("sysmgr guard: ... stopped") with no further write. Every write is
 * volatile.
 *
 * PHY power-up (serdes_stock=1, default; 0 skips it), first of the bring-up,
 * as the stock firmware does early at boot, before any driver: only +0x11c
 * (set view) and +0x15c (AND view) are written, +0x3a0 (strap) read, never
 * +0x400 nor +0x118: common macro power (bit 19 software control, bit 16
 * power, then up to eleven reads 10 us apart for its acknowledge, bit 17);
 * every lane power bit cleared (0xffffffaa: bits 0, 2, 4, 6), 10 us; lanes
 * 0 and 2 powered (bits 0 and 4), up to eleven reads 10 us apart for their
 * acknowledges (bits 1 and 5); PHY reset pulse (bit 18 cleared, 10 us, set
 * again), then up to a hundred reads 10 us apart for the acknowledges set
 * before the pulse (bits 1, 5, 17, 26: they follow the PHY reset).
 * Acknowledges that do not come are logged, not fatal. The guards on
 * +0x11c compare its writable bits only: a change of a status bit (1, 5,
 * 9, 17, 26) is logged, not a cause to stop.
 *
 * fixup_bios=1 (default 0) sizes and places the BARs of each function found
 * through the root port engine before the bus is scanned (32-bit BARs from
 * 0xf0000000, 64-bit ones from 0xfc0000000, byte +0x0c 0x10, interrupt
 * line 48), as the boot firmware would; the PCI core assigns them anyway.
 *
 * Interrupts: legacy INTx only, on SPI 16 (interrupt-map of the node); no
 * MSI controller is known. SPI 17 is not requested.
 *
 * stage=0 (default) only reads and logs the state of the controller and
 * binds nothing (with stage=1, the same is logged before and after the
 * bring-up, with the system manager words +0x0d0..+0x0dc and
 * +0x400..+0x44c): the system manager first, then the register block
 * (read only) only if the PCIe domain is powered and its clock set
 * (otherwise not read at all); stage=1 brings the controller up and scans its bus. An
 * absent card (link down) is not an error: the root port alone is
 * registered and no link side access is made. Unbinding asserts PERST#
 * again. verbose=1 logs every link side access (data, final command and
 * status word); the first one, and the first one with an anomaly, are
 * always logged.
 */

#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pci.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>

#define PORT_LINK_ARM		0x00	/* 8 bits */
#define PORT_LINK_CMD		0x60
#define  LINK_CMD_BUSY		BIT(31)
#define  LINK_CMD_CPL_DONE	BIT(30)
#define  LINK_CMD_CPL_STATUS	GENMASK(29, 27)
#define  LINK_CMD_READ		0x00008000
#define  LINK_CMD_WRITE		0xffff8010
#define PORT_LINK_INDEX		0x68
#define PORT_LINK_WDATA		0x70
#define PORT_LINK_RDATA		0x78
#define PORT_CTRL_ENABLE	0x88	/* 8 bits */
#define PORT_LINK_STATUS	0x90
#define  LINK_STATUS_LTSSM	GENMASK(4, 0)
#define  LINK_STATUS_PHY_UP	BIT(16)
#define  LINK_STATUS_READY	(LINK_STATUS_PHY_UP | 0x10)
#define PORT_RC_CTRL		0xd8	/* written as a word, polled as a byte */
#define  RC_CTRL_READ		0x01
#define  RC_CTRL_WRITE		0x21
#define PORT_RC_INDEX		0xe0
#define PORT_RC_WDATA		0xe8
#define PORT_RC_RDATA		0xf0
#define PORT_LINK_CLR		0x100	/* 8 bits */
#define PORT_INT_MASK		0x108
#define  INT_UNMASK_ALL		0x03ff01ff

#define SCU_WR_VIEW		0x40	/* AND (or assignment) view: +reg + 0x40 */
#define SCU_CLOCK		0x094
#define  SCU_CLOCK_VAL		0x000015e8
#define SCU_MODE		0x0d4	/* AND view of +0x094 */
#define  SCU_MODE_RC		0xffffc00f	/* stock firmware's constant */
#define  SCU_MODE_W997		(SCU_MODE_RC & ~SCU_CLOCK_VAL)	/* rc_mode=2 */
#define SCU_PHY_MODE		0x118
#define  SCU_PHY_MODE_VAL	0x00000003
#define SCU_PHY_CTRL		0x11c
#define  PHY_CTRL_ENABLE	BIT(8)
#define  PHY_CTRL_READY		BIT(9)
#define  PHY_CTRL_PLL_LOCK	BIT(17)
#define  PHY_CTRL_LANE_OK	BIT(5)
#define  PHY_CTRL_LANE0_PWR	BIT(0)
#define  PHY_CTRL_LANE0_ACK	BIT(1)
#define  PHY_CTRL_LANE2_PWR	BIT(4)
#define  PHY_CTRL_LANE2_ACK	BIT(5)
#define  PHY_CTRL_MACRO_PWR	BIT(16)
#define  PHY_CTRL_MACRO_ACK	BIT(17)
#define  PHY_CTRL_RESET_N	BIT(18)
#define  PHY_CTRL_SW_CTRL	BIT(19)
#define  PHY_CTRL_PHY_ACK	BIT(26)	/* follows the PHY reset (bit 18), observed */
/* bits of +0x11c that the controller changes by itself */
#define  PHY_CTRL_STATUS	(PHY_CTRL_LANE0_ACK | PHY_CTRL_LANE_OK | \
				 PHY_CTRL_READY | PHY_CTRL_PLL_LOCK | \
				 PHY_CTRL_PHY_ACK)
/* acknowledges that follow the PHY reset pulse */
#define  PHY_CTRL_ACKS		(PHY_CTRL_LANE0_ACK | PHY_CTRL_LANE2_ACK | \
				 PHY_CTRL_MACRO_ACK | PHY_CTRL_PHY_ACK)
#define SCU_SERDES_MASK		0x15c	/* AND view of +0x11c */
#define  SERDES_LANES_OFF	0xffffffaa	/* bits 0, 2, 4, 6 cleared */
#define  SERDES_RESET		0xfffbffff	/* bit 18 cleared */
#define  SERDES_TRIES		11
#define  SERDES_RESET_TRIES	100	/* after the reset pulse, 1 ms at most */
#define  SERDES_DELAY_US	10
#define SCU_DOMAIN		0x330
#define  SCU_DOMAIN_PCIE	BIT(28)
#define SCU_STRAP		0x3a0
#define  STRAP_PHY_MODE		GENMASK(5, 3)
#define SCU_PHY_RESET		0x440	/* AND view of +0x400 */
#define  SCU_PHY_RESET_REL	0xfffffffc	/* stock firmware's constant */
#define SCU_LANES		0x400
#define  SCU_LANES_NP		GENMASK(31, 24)	/* NP SERDES lane modes */

#define RC_POLL_TRIES		3	/* as the stock firmware: 3 x 10 us, then on */
#define RC_POLL_US		10
#define LINK_UP_DELAY_MS	5	/* stock firmware: after the link up, before the arm byte */
#define RC_SETUP_DELAY_MS	10	/* stock firmware: around the interrupt mask */

#define LINK_SAMPLES		10
#define LINK_ROUNDS		100
#define LINK_POLL_US		20

/* System manager words logged by the survey (read only) */
#define SCU_DUMP_MODE		0x0d0
#define SCU_DUMP_MODE_N		4
#define SCU_DUMP_PHY		0x400
#define SCU_DUMP_PHY_N		20

static int stage;
module_param(stage, int, 0444);
MODULE_PARM_DESC(stage, "0: read and log the controller only (default), 1: bring up and scan");

static bool serdes_stock = true;
module_param(serdes_stock, bool, 0444);
MODULE_PARM_DESC(serdes_stock, "power the PHY up first (+0x11c/+0x15c only, default Y); N: skip it");

static bool fixup_bios;
module_param(fixup_bios, bool, 0444);
MODULE_PARM_DESC(fixup_bios, "size and place the BARs found through the root port engine before the scan (default N)");

static bool rc_bars;
module_param(rc_bars, bool, 0444);
MODULE_PARM_DESC(rc_bars, "show the BARs and expansion ROM of the root port to the PCI core (default N: hidden)");

static bool rc_setup = true;
module_param(rc_setup, bool, 0444);
MODULE_PARM_DESC(rc_setup, "once the link is up, program the root port with the stock firmware's values: command, bus numbers 0/1/1, windows (default Y)");

static unsigned int perst_ms = 22;
module_param(perst_ms, uint, 0444);
MODULE_PARM_DESC(perst_ms, "PERST# assertion time, in ms (default 22, as the stock firmware)");

static unsigned int perst_post_ms = 11;
module_param(perst_post_ms, uint, 0444);
MODULE_PARM_DESC(perst_post_ms, "time after the PERST# release, before the PHY reset release, in ms (default 11, as the stock firmware)");

static unsigned int settle_ms = 10;
module_param(settle_ms, uint, 0444);
MODULE_PARM_DESC(settle_ms, "time after the PHY mode write, before the first read of the register block, in ms (default 10)");

static bool verbose;
module_param(verbose, bool, 0444);
MODULE_PARM_DESC(verbose, "log every link side access (default N: the first one only)");

static int rc_mode = 1;
module_param(rc_mode, int, 0444);
MODULE_PARM_DESC(rc_mode, "+0x094: 0 left as is, 1 (default) 0xffffc00f to +0x0d4 then 0x15e8 to +0x094, always (the stock firmware's writes), 2 (word & ~0xffffc007) | 0x15e8 reached with the fewest writes");

static bool phy_mode = true;
module_param(phy_mode, bool, 0444);
MODULE_PARM_DESC(phy_mode, "set the PHY mode, +0x118 bits 1:0 (default Y); N: stop the bring-up just before that write (diagnostic: the DUT went silent right after it under an earlier image, NP in service), nothing scanned");

static unsigned int log_ms;
module_param(log_ms, uint, 0444);
MODULE_PARM_DESC(log_ms, "pause after the debug line of each system manager write, before the write, in ms (default 0; 200 lets a 9600 baud console drain)");

static unsigned int link_ms = 1000;
module_param(link_ms, uint, 0444);
MODULE_PARM_DESC(link_ms, "time given to the link to reach L0, in ms (default 1000)");

static bool rc_exp = true;
module_param(rc_exp, bool, 0444);
MODULE_PARM_DESC(rc_exp, "show the root port as a PCI Express root port: emulated capability at 0x40, empty extended configuration space (default Y); N: a conventional PCI to PCI bridge, the bus behind it without extended configuration space");

struct fsoc4_pcie {
	struct device *dev;
	void __iomem *port;	/* register block ("csr") */
	struct regmap *scu;
	struct gpio_desc *perst;
	unsigned int link_errors;	/* link side accesses with an anomaly */
	const char *link_anomaly;	/* of the last access, NULL if none */
	bool link_anomaly_logged;
	u32 link_cmd;		/* last command and status word read back */
	u32 link_data;		/* last raw data word read */
	unsigned int link_rounds;
	bool link_logged;
	bool link_up;
	unsigned int rc_busy;	/* root port accesses with the control byte still set */
	bool rc_busy_logged;
	bool rc_rd_logged;
	bool rc_wr_logged;
};

/*
 * Header of the root port as seen by the PCI core: for each dword up to
 * 0x3c, the bits to replace (mask) and their value.
 */
struct fsoc4_hdr_fix {
	u8 where;
	u32 mask;
	u32 val;
};

static const struct fsoc4_hdr_fix fsoc4_rc_fix[] = {
	/* the raw vendor/device is logged at probe (fsoc4_rc_dump) */
	{ PCI_VENDOR_ID, 0xffffffff, 0x53341a29 },
	{ PCI_CLASS_REVISION, 0xffffff00, PCI_CLASS_BRIDGE_PCI_NORMAL << 8 },
	{ PCI_CACHE_LINE_SIZE, 0x00ff0000, PCI_HEADER_TYPE_BRIDGE << 16 },
	{ PCI_PREF_MEMORY_BASE, 0x000f000f, 0x00010001 },
	{ PCI_CAPABILITY_LIST, 0x000000ff, 0 },
};

/* Emulated PCI Express capability of the root port (rc_exp=1) */
#define RC_EXP_CAP		0x40
#define RC_EXP_CAP_SIZE		(PCI_EXP_SLTSTA2 + 2)	/* version 2, up to the slot status 2 */

/* Byte enables, shift and mask of an access of @size bytes at @where. */
static int fsoc4_lanes(int where, int size, u32 *be, u32 *shift, u32 *mask)
{
	switch (size) {
	case 4:
		*be = 0xf;
		*shift = 0;
		*mask = 0xffffffff;
		return 0;
	case 2:
		if (where & 1)
			return -EINVAL;
		*shift = (where & 2) * 8;
		*be = 0x3 << (where & 2);
		*mask = 0xffff;
		return 0;
	case 1:
		*shift = (where & 3) * 8;
		*be = BIT(where & 3);
		*mask = 0xff;
		return 0;
	}
	return -EINVAL;
}

static bool fsoc4_rc_hidden(int where)
{
	where &= 0xffc;
	return !rc_bars && (where == PCI_BASE_ADDRESS_0 ||
			    where == PCI_BASE_ADDRESS_1 ||
			    where == PCI_ROM_ADDRESS1);
}

static u32 fsoc4_rc_fixup(int where, u32 v)
{
	unsigned int i;

	where &= 0xffc;
	if (fsoc4_rc_hidden(where))
		return 0;
	for (i = 0; i < ARRAY_SIZE(fsoc4_rc_fix); i++)
		if (fsoc4_rc_fix[i].where == where)
			v = (v & ~fsoc4_rc_fix[i].mask) |
			    (fsoc4_rc_fix[i].val & fsoc4_rc_fix[i].mask);
	if (rc_exp && where == PCI_COMMAND)
		v |= (u32)PCI_STATUS_CAP_LIST << 16;
	if (rc_exp && where == PCI_CAPABILITY_LIST)
		v = (v & ~0xffU) | RC_EXP_CAP;
	return v;
}

/*
 * Root port registers answered here, never through the root port engine:
 * the extended configuration space (always) and the emulated PCI Express
 * capability (rc_exp=1).
 */
static bool fsoc4_rc_emulated(int where)
{
	where &= 0xffc;
	return where >= PCI_CFG_SPACE_SIZE ||
	       (rc_exp && where >= RC_EXP_CAP &&
		where < RC_EXP_CAP + RC_EXP_CAP_SIZE);
}

/* A dword of those: the capability header, every other one reads zero. */
static u32 fsoc4_rc_emul_read(int where)
{
	if ((where & 0xffc) != RC_EXP_CAP)
		return 0;
	return PCI_CAP_ID_EXP |
	       (u32)(FIELD_PREP(PCI_EXP_FLAGS_VERS, 2) |
		     FIELD_PREP(PCI_EXP_FLAGS_TYPE, PCI_EXP_TYPE_ROOT_PORT)) << 16;
}

/*
 * Control byte of the root port engine, polled as the stock firmware does:
 * at most RC_POLL_TRIES times RC_POLL_US apart while nonzero, then on
 * anyway; a byte still set is counted, the first one logged.
 */
static void fsoc4_rc_poll(struct fsoc4_pcie *p, const char *when, u32 index)
{
	unsigned int i;
	u8 v;

	for (i = 0; (v = readb(p->port + PORT_RC_CTRL)) && i < RC_POLL_TRIES; i++)
		udelay(RC_POLL_US);
	if (!v)
		return;
	p->rc_busy++;
	if (p->rc_busy_logged)
		return;
	p->rc_busy_logged = true;
	dev_warn(p->dev, "root port engine: control byte 0x%02x still set %s index 0x%06x after %u x %u us, going on (as the stock firmware)\n",
		 v, when, index, RC_POLL_TRIES, RC_POLL_US);
}

/* One dword of the root port engine: index (bus << 16 | register) */
static u32 fsoc4_rc_rd(struct fsoc4_pcie *p, u32 index)
{
	fsoc4_rc_poll(p, "before the read of", index);
	writel(index, p->port + PORT_RC_INDEX);
	writel(RC_CTRL_READ, p->port + PORT_RC_CTRL);
	fsoc4_rc_poll(p, "after the read of", index);
	return readl(p->port + PORT_RC_RDATA);
}

static void fsoc4_rc_wr(struct fsoc4_pcie *p, u32 index, u32 v)
{
	fsoc4_rc_poll(p, "before the write of", index);
	writel(index, p->port + PORT_RC_INDEX);
	writel(v, p->port + PORT_RC_WDATA);
	writel(RC_CTRL_WRITE | (0xf << 1), p->port + PORT_RC_CTRL);
	fsoc4_rc_poll(p, "after the write of", index);
}

static u32 fsoc4_rc_read32(struct fsoc4_pcie *p, int where)
{
	return fsoc4_rc_rd(p, where & 0xffc);
}

static void fsoc4_rc_write32(struct fsoc4_pcie *p, int where, u32 v)
{
	fsoc4_rc_wr(p, where & 0xffc, v);
}

static bool fsoc4_link_ready(struct fsoc4_pcie *p)
{
	return (readl(p->port + PORT_LINK_STATUS) &
		(LINK_STATUS_PHY_UP | LINK_STATUS_LTSSM)) == LINK_STATUS_READY;
}

static u32 fsoc4_link_index(struct pci_bus *bus, unsigned int devfn, int where)
{
	return (u32)bus->number << 24 | devfn << 16 | (where & 0xffc);
}

/*
 * Command and status word at the end of a link side transaction, read as
 * the stock firmware reads it: NULL for a normal end (bit 31 clear, bit
 * 30 set, completion status 0), else what is wrong. The anomaly is
 * counted.
 */
static const char *fsoc4_link_anomaly(struct fsoc4_pcie *p, u32 cmd)
{
	const char *a;

	if (cmd & LINK_CMD_BUSY)
		a = "still pending";
	else if (FIELD_GET(LINK_CMD_CPL_STATUS, cmd) == 1)
		a = "unsupported request";
	else if (cmd & LINK_CMD_CPL_STATUS)
		a = "completion status error";
	else if (!(cmd & LINK_CMD_CPL_DONE))
		a = "no completion received";
	else
		return NULL;
	p->link_errors++;
	return a;
}

static void fsoc4_link_read_once(struct fsoc4_pcie *p, u32 index, u32 be, u32 *data)
{
	u32 cmd;

	writeb(1, p->port + PORT_LINK_ARM);
	writeb(0xff, p->port + PORT_LINK_CLR);
	writel(index, p->port + PORT_LINK_INDEX);
	writel(LINK_CMD_READ | be, p->port + PORT_LINK_CMD);
	readl_poll_timeout_atomic(p->port + PORT_LINK_CMD, cmd,
				  !(cmd & LINK_CMD_BUSY), 1, LINK_POLL_US);
	*data = readl(p->port + PORT_LINK_RDATA);
	p->link_cmd = cmd;
	p->link_data = *data;
}

/*
 * A link side read: LINK_SAMPLES reads per round; a value is taken once
 * it is seen in at least half of them (the first of the most frequent
 * ones), or when all of them agree. The status word of the last read is
 * then looked at: an anomaly with all ones read is a failed read.
 */
static int fsoc4_link_read(struct fsoc4_pcie *p, u32 index, u32 be, u32 *data)
{
	u32 val[LINK_SAMPLES];
	unsigned int round, i, j, n, best;

	for (round = 0; round < LINK_ROUNDS; round++) {
		p->link_rounds = round + 1;
		for (i = 0; i < LINK_SAMPLES; i++)
			fsoc4_link_read_once(p, index, be, &val[i]);
		for (i = 0, best = 0; i < LINK_SAMPLES; i++) {
			for (j = 0, n = 0; j < LINK_SAMPLES; j++)
				n += val[j] == val[i];
			if (n > best) {
				best = n;
				*data = val[i];
			}
		}
		if (best >= LINK_SAMPLES / 2 || best == LINK_SAMPLES) {
			p->link_anomaly = fsoc4_link_anomaly(p, p->link_cmd);
			return p->link_anomaly && *data == ~0U ? -EIO : 0;
		}
	}
	p->link_errors++;
	p->link_anomaly = "no value agreed";
	return -EIO;
}

static int fsoc4_link_write(struct fsoc4_pcie *p, u32 index, u32 be, u32 data)
{
	u32 cmd;
	int ret;

	writeb(1, p->port + PORT_LINK_ARM);
	writeb(0xff, p->port + PORT_LINK_CLR);
	writel(index, p->port + PORT_LINK_INDEX);
	writel(data, p->port + PORT_LINK_WDATA);
	writel(LINK_CMD_WRITE | be, p->port + PORT_LINK_CMD);
	ret = readl_poll_timeout_atomic(p->port + PORT_LINK_CMD, cmd,
					!(cmd & LINK_CMD_BUSY), 40, 200);
	p->link_cmd = cmd;
	p->link_anomaly = fsoc4_link_anomaly(p, cmd);
	if (ret)	/* still busy: the write was not seen to complete */
		return -ETIMEDOUT;
	return cmd & LINK_CMD_CPL_STATUS ? -EIO : 0;
}

/* The first link side access, the first one with an anomaly, or every one with verbose=1 */
static void fsoc4_link_log(struct fsoc4_pcie *p, const char *op,
			   struct pci_bus *bus, unsigned int devfn, int where,
			   int size, u32 data, int ret)
{
	const char *a = p->link_anomaly;
	bool first_anomaly = a && !p->link_anomaly_logged;

	if (p->link_logged && !verbose && !first_anomaly)
		return;
	p->link_logged = true;
	if (a)
		p->link_anomaly_logged = true;
	dev_info(p->dev,
		 "link %s %02x:%02x.%u +0x%03x/%d: data 0x%08x ctlsts 0x%08x rounds %u %s%s%s%s\n",
		 op, bus->number, PCI_SLOT(devfn), PCI_FUNC(devfn), where, size,
		 data, p->link_cmd, p->link_rounds, ret ? "failed" : "ok",
		 a ? " (" : "", a ? a : "", a ? ")" : "");
}

/* Only bus 0 device 0 function 0 and the devices of bus 1 slot 0 exist. */
static bool fsoc4_valid(struct pci_bus *bus, unsigned int devfn)
{
	if (pci_is_root_bus(bus))
		return devfn == 0;
	return PCI_SLOT(devfn) == 0;
}

static int fsoc4_pcie_read(struct pci_bus *bus, unsigned int devfn, int where,
			   int size, u32 *val)
{
	struct fsoc4_pcie *p = bus->sysdata;
	u32 be, shift, mask, v;

	*val = ~0U;
	if (!fsoc4_valid(bus, devfn))
		return PCIBIOS_DEVICE_NOT_FOUND;
	if (fsoc4_lanes(where, size, &be, &shift, &mask))
		return PCIBIOS_BAD_REGISTER_NUMBER;

	if (pci_is_root_bus(bus) && fsoc4_rc_emulated(where)) {
		v = fsoc4_rc_emul_read(where);
	} else if (pci_is_root_bus(bus)) {
		u32 raw = fsoc4_rc_read32(p, where);

		v = fsoc4_rc_fixup(where, raw);
		if (!p->rc_rd_logged) {
			p->rc_rd_logged = true;
			dev_dbg(p->dev, "root port first read +0x%03x/%d: raw 0x%08x, seen 0x%08x, %u busy\n",
				 where, size, raw, v, p->rc_busy);
		}
	} else {
		int ret;

		/* no link side access without a link */
		if (!fsoc4_link_ready(p))
			return PCIBIOS_DEVICE_NOT_FOUND;
		p->link_rounds = 0;
		p->link_anomaly = NULL;
		ret = fsoc4_link_read(p, fsoc4_link_index(bus, devfn, where), be, &v);
		fsoc4_link_log(p, "read", bus, devfn, where, size,
			       ret ? p->link_data : v, ret);
		if (ret)
			return PCIBIOS_DEVICE_NOT_FOUND;
	}
	*val = (v >> shift) & mask;
	return PCIBIOS_SUCCESSFUL;
}

static int fsoc4_pcie_write(struct pci_bus *bus, unsigned int devfn, int where,
			    int size, u32 val)
{
	struct fsoc4_pcie *p = bus->sysdata;
	u32 be, shift, mask, v;

	if (!fsoc4_valid(bus, devfn))
		return PCIBIOS_DEVICE_NOT_FOUND;
	if (fsoc4_lanes(where, size, &be, &shift, &mask))
		return PCIBIOS_BAD_REGISTER_NUMBER;

	if (pci_is_root_bus(bus)) {
		if (fsoc4_rc_hidden(where) || fsoc4_rc_emulated(where))
			return PCIBIOS_SUCCESSFUL;
		v = (val & mask) << shift;
		if (size != 4)
			v |= fsoc4_rc_read32(p, where) & ~(mask << shift);
		fsoc4_rc_write32(p, where, v);
		if (!p->rc_wr_logged || (where & 0xffc) == PCI_PRIMARY_BUS) {
			p->rc_wr_logged = true;
			dev_dbg(p->dev, "root port write +0x%03x/%d: 0x%08x, dword 0x%08x, read back 0x%08x%s, %u busy\n",
				 where, size, val, v, fsoc4_rc_read32(p, where),
				 (where & 0xffc) == PCI_PRIMARY_BUS ? " (bus numbers)" : "",
				 p->rc_busy);
		}
		return PCIBIOS_SUCCESSFUL;
	}

	if (!fsoc4_link_ready(p))
		return PCIBIOS_DEVICE_NOT_FOUND;
	p->link_rounds = 0;
	p->link_anomaly = NULL;
	if (fsoc4_link_write(p, fsoc4_link_index(bus, devfn, where), be,
			     (val & mask) << shift)) {
		fsoc4_link_log(p, "write", bus, devfn, where, size, val, -EIO);
		return PCIBIOS_SET_FAILED;
	}
	fsoc4_link_log(p, "write", bus, devfn, where, size, val, 0);
	return PCIBIOS_SUCCESSFUL;
}

static struct pci_ops fsoc4_pcie_ops = {
	.read = fsoc4_pcie_read,
	.write = fsoc4_pcie_write,
};

static u32 fsoc4_scu_read(struct fsoc4_pcie *p, unsigned int reg)
{
	u32 v = 0;

	regmap_read(p->scu, reg, &v);
	return v;
}

static void fsoc4_scu_pre(struct fsoc4_pcie *p, const char *what,
			  unsigned int reg, const char *kind, u32 val, u32 old)
{
	dev_dbg(p->dev, "sysmgr %s +%#05x %s %#010x: word %#010x before\n",
		 what, reg, kind, val, old);
	if (log_ms)
		msleep(log_ms);
}

/* Both views of a pair read the same (but for @status bits), or nothing is written. */
static int fsoc4_scu_views_st(struct fsoc4_pcie *p, unsigned int reg, u32 status,
			      u32 *old)
{
	u32 mirror = fsoc4_scu_read(p, reg + SCU_WR_VIEW);

	*old = fsoc4_scu_read(p, reg);
	if (!((mirror ^ *old) & ~status))
		return 0;
	dev_err(p->dev, "sysmgr guard: +%#05x %#010x and +%#05x %#010x differ, nothing written, stopped\n",
		reg, *old, reg + SCU_WR_VIEW, mirror);
	return -ENODEV;
}

static int fsoc4_scu_views(struct fsoc4_pcie *p, unsigned int reg, u32 *old)
{
	return fsoc4_scu_views_st(p, reg, 0, old);
}

/*
 * Writes @val to the AND view of the word at @reg, @val holding every bit
 * of the word read (@old) but those to clear: the word must read back,
 * at both addresses, with every bit of @lo set and none outside @hi.
 */
static int fsoc4_scu_assign(struct fsoc4_pcie *p, unsigned int reg, u32 old,
			    u32 val, u32 lo, u32 hi, u32 *now)
{
	u32 mirror;

	fsoc4_scu_pre(p, "assign", reg + SCU_WR_VIEW, "value", val, old);
	regmap_write(p->scu, reg + SCU_WR_VIEW, val);
	*now = fsoc4_scu_read(p, reg);
	mirror = fsoc4_scu_read(p, reg + SCU_WR_VIEW);
	dev_dbg(p->dev, "sysmgr assign +%#05x: +%#05x %#010x -> %#010x\n",
		 reg + SCU_WR_VIEW, reg, old, *now);
	if (*now == mirror && (*now & lo) == lo && !(*now & ~hi))
		return 0;
	dev_err(p->dev, "sysmgr guard: +%#05x read back %#010x (+%#05x %#010x), %#010x..%#010x expected, stopped\n",
		reg, *now, reg + SCU_WR_VIEW, mirror, lo, hi);
	return -EIO;
}

/*
 * Sets those of @bits missing from the word at @reg by writing them, and
 * them only, to its set view (the stock firmware's form). With @pair, the
 * two views must read equal first; otherwise a difference is only logged.
 * The word must read back with those bits set and no other change, but
 * for the @status bits.
 */
static int fsoc4_scu_setbits(struct fsoc4_pcie *p, unsigned int reg, u32 bits,
			     u32 status, bool pair)
{
	u32 old, now, set, mirror;
	int ret;

	if (pair) {
		ret = fsoc4_scu_views(p, reg, &old);
		if (ret)
			return ret;
	} else {
		old = fsoc4_scu_read(p, reg);
		mirror = fsoc4_scu_read(p, reg + SCU_WR_VIEW);
		if (mirror != old)
			dev_info(p->dev, "sysmgr +%#05x %#010x and +%#05x %#010x differ: set view only\n",
				 reg, old, reg + SCU_WR_VIEW, mirror);
	}
	set = bits & ~old;
	if (!set)
		return 0;
	fsoc4_scu_pre(p, "set", reg, "bits", set, old);
	regmap_write(p->scu, reg, set);
	now = fsoc4_scu_read(p, reg);
	dev_dbg(p->dev, "sysmgr set +%#05x: %#010x -> %#010x\n", reg, old, now);
	if (!((now ^ (old | set)) & ~status))
		return 0;
	dev_err(p->dev, "sysmgr guard: +%#05x read back %#010x, %#010x expected, stopped\n",
		reg, now, old | set);
	return -EIO;
}

/*
 * Brings the word at @reg to @target: bits to clear by an assignment of
 * the word read without them (AND view), bits to set through the set view.
 */
static int fsoc4_scu_reach(struct fsoc4_pcie *p, unsigned int reg, u32 target)
{
	u32 old, now;
	int ret;

	ret = fsoc4_scu_views(p, reg, &old);
	if (ret)
		return ret;
	if (old == target) {
		dev_dbg(p->dev, "sysmgr +%#05x: %#010x already, not written\n", reg, old);
		return 0;
	}
	if (old & ~target) {
		ret = fsoc4_scu_assign(p, reg, old, old & target, old & target,
				       old & target, &now);
		if (ret)
			return ret;
	}
	return fsoc4_scu_setbits(p, reg, target, 0, true);
}

/*
 * Writes @val, a constant of the stock firmware, to the word at @reg
 * through its AND view (@and_view) or its OR view: the word must read
 * back @expect but for the @status bits (and, with @pair, the same at
 * both addresses), or nothing more is written.
 */
static int fsoc4_scu_put(struct fsoc4_pcie *p, unsigned int reg, bool and_view,
			 u32 val, u32 old, u32 expect, u32 status, bool pair)
{
	unsigned int wr = and_view ? reg + SCU_WR_VIEW : reg;
	u32 now, mirror;

	fsoc4_scu_pre(p, and_view ? "assign" : "set", wr,
		      and_view ? "value" : "bits", val, old);
	regmap_write(p->scu, wr, val);
	now = fsoc4_scu_read(p, reg);
	mirror = fsoc4_scu_read(p, reg + SCU_WR_VIEW);
	if (and_view)
		dev_dbg(p->dev, "sysmgr assign +%#05x: +%#05x %#010x -> %#010x\n",
			 wr, reg, old, now);
	else
		dev_dbg(p->dev, "sysmgr set +%#05x: %#010x -> %#010x\n", reg, old, now);
	if ((!pair || !((now ^ mirror) & ~status)) && !((now ^ expect) & ~status)) {
		if ((now ^ expect) & status)
			dev_warn(p->dev, "sysmgr +%#05x: status bits %#010x changed (%#010x read, %#010x expected), not checked\n",
				 reg, (now ^ expect) & status, now, expect);
		return 0;
	}
	dev_err(p->dev, "sysmgr guard: +%#05x read back %#010x (+%#05x %#010x), %#010x expected, stopped\n",
		reg, now, reg + SCU_WR_VIEW, mirror, expect);
	return -EIO;
}

/*
 * The register block is only read once the system manager shows the PCIe
 * domain powered and the clock field of +0x094 (bits the stock firmware
 * clears, 13:4) at its bring-up value with its other bits set: a read of
 * a block left unpowered or unclocked may hang the SoC.
 */
static bool fsoc4_pcie_clocked(u32 domain, u32 clock)
{
	return (domain & SCU_DOMAIN_PCIE) &&
	       !((clock ^ SCU_CLOCK_VAL) & ~SCU_MODE_RC) &&
	       (clock & SCU_CLOCK_VAL) == SCU_CLOCK_VAL;
}

/* Logs @n system manager words from @reg, eight a line (read only). */
static void fsoc4_scu_dump(struct fsoc4_pcie *p, const char *when,
			   unsigned int reg, unsigned int n)
{
	unsigned int i, k;
	u32 v[8];

	for (i = 0; i < n; i += k) {
		for (k = 0; k < 8 && i + k < n; k++)
			v[k] = fsoc4_scu_read(p, reg + 4 * (i + k));
		switch (k) {
		case 8:
			dev_info(p->dev, "%s: sysmgr +%#05x: %08x %08x %08x %08x %08x %08x %08x %08x\n",
				 when, reg + 4 * i, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
			break;
		case 4:
			dev_info(p->dev, "%s: sysmgr +%#05x: %08x %08x %08x %08x\n",
				 when, reg + 4 * i, v[0], v[1], v[2], v[3]);
			break;
		default:
			for (unsigned int j = 0; j < k; j++)
				dev_info(p->dev, "%s: sysmgr +%#05x: %08x\n", when,
					 reg + 4 * (i + j), v[j]);
		}
	}
}

static void fsoc4_pcie_survey(struct fsoc4_pcie *p, const char *when)
{
	u32 domain = fsoc4_scu_read(p, SCU_DOMAIN);
	u32 clock = fsoc4_scu_read(p, SCU_CLOCK);
	u32 st;

	dev_info(p->dev,
		 "%s: sysmgr mode %#010x clock %#010x domain %#010x phy reset %#010x phy ctrl %#010x phy mode %#010x strap %#010x\n",
		 when, fsoc4_scu_read(p, SCU_MODE), clock, domain,
		 fsoc4_scu_read(p, SCU_PHY_RESET),
		 fsoc4_scu_read(p, SCU_PHY_CTRL), fsoc4_scu_read(p, SCU_PHY_MODE),
		 fsoc4_scu_read(p, SCU_STRAP));
	fsoc4_scu_dump(p, when, SCU_DUMP_MODE, SCU_DUMP_MODE_N);
	fsoc4_scu_dump(p, when, SCU_DUMP_PHY, SCU_DUMP_PHY_N);
	if (!fsoc4_pcie_clocked(domain, clock)) {
		dev_info(p->dev,
			 "%s: PCIe domain off or clock not set, register block not read\n",
			 when);
		return;
	}
	st = readl(p->port + PORT_LINK_STATUS);
	dev_info(p->dev,
		 "%s: link status %#010x (LTSSM %#04lx, PHY %s), interrupt mask %#010x\n",
		 when, st, FIELD_GET(LINK_STATUS_LTSSM, st),
		 st & LINK_STATUS_PHY_UP ? "up" : "down",
		 readl(p->port + PORT_INT_MASK));
}

/* Up to @tries reads of +0x11c, SERDES_DELAY_US apart, until @bits are set. */
static u32 fsoc4_serdes_wait(struct fsoc4_pcie *p, u32 bits, unsigned int tries,
			     unsigned int *reads)
{
	u32 v = fsoc4_scu_read(p, SCU_PHY_CTRL);
	unsigned int n = tries;

	*reads = 1;
	while ((v & bits) != bits && --n) {
		v = fsoc4_scu_read(p, SCU_PHY_CTRL);
		(*reads)++;
		udelay(SERDES_DELAY_US);
	}
	return v;
}

/* @val to the set view (+0x11c) or the AND view (+0x15c) of +0x11c, guarded */
static int fsoc4_serdes_put(struct fsoc4_pcie *p, bool and_view, u32 val)
{
	u32 old;
	int ret;

	if (and_view) {
		ret = fsoc4_scu_views_st(p, SCU_PHY_CTRL, PHY_CTRL_STATUS, &old);
		if (ret)
			return ret;
		return fsoc4_scu_put(p, SCU_PHY_CTRL, true, val, old, old & val,
				     PHY_CTRL_STATUS, true);
	}
	old = fsoc4_scu_read(p, SCU_PHY_CTRL);
	return fsoc4_scu_put(p, SCU_PHY_CTRL, false, val, old, old | val,
			     PHY_CTRL_STATUS, false);
}

/*
 * PHY power-up (serdes_stock=1): +0x11c and +0x15c only, the stock values
 * and delays; each write logged, read back and checked.
 */
static int fsoc4_pcie_serdes(struct fsoc4_pcie *p)
{
	unsigned int reads;
	u32 v, acks;
	int ret;

	dev_dbg(p->dev, "PHY power-up: phy ctrl %#010x, strap %#010x\n",
		 fsoc4_scu_read(p, SCU_PHY_CTRL), fsoc4_scu_read(p, SCU_STRAP));
	ret = fsoc4_serdes_put(p, false, PHY_CTRL_SW_CTRL);
	if (!ret)
		ret = fsoc4_serdes_put(p, false, PHY_CTRL_MACRO_PWR);
	if (ret)
		return ret;
	v = fsoc4_serdes_wait(p, PHY_CTRL_MACRO_ACK, SERDES_TRIES, &reads);
	dev_dbg(p->dev, "PHY power-up: macro acknowledge %s after %u reads (%#010x)\n",
		 v & PHY_CTRL_MACRO_ACK ? "set" : "missing", reads, v);

	ret = fsoc4_serdes_put(p, true, SERDES_LANES_OFF);
	if (ret)
		return ret;
	udelay(SERDES_DELAY_US);
	ret = fsoc4_serdes_put(p, false, PHY_CTRL_LANE0_PWR | PHY_CTRL_LANE2_PWR);
	if (ret)
		return ret;
	v = fsoc4_serdes_wait(p, PHY_CTRL_LANE0_ACK | PHY_CTRL_LANE2_ACK, SERDES_TRIES, &reads);
	dev_dbg(p->dev, "PHY power-up: lane acknowledges %#04x after %u reads (%#010x)\n",
		 (u32)(v & (PHY_CTRL_LANE0_ACK | PHY_CTRL_LANE2_ACK)), reads, v);

	acks = v & PHY_CTRL_ACKS;
	ret = fsoc4_serdes_put(p, true, SERDES_RESET);
	if (ret)
		return ret;
	udelay(SERDES_DELAY_US);
	ret = fsoc4_serdes_put(p, false, PHY_CTRL_RESET_N);
	if (ret)
		return ret;
	/* the acknowledges set before the pulse drop with the PHY reset */
	v = fsoc4_serdes_wait(p, acks, SERDES_RESET_TRIES, &reads);
	if ((v & acks) == acks)
		dev_dbg(p->dev, "PHY power-up: acknowledges %#010x back after %u reads (%#010x)\n",
			 acks, reads, v);
	else
		dev_warn(p->dev, "PHY power-up: acknowledges %#010x missing after %u reads (%#010x), going on\n",
			 acks & ~v, reads, v);
	dev_dbg(p->dev, "PHY power-up done: phy ctrl %#010x\n",
		 fsoc4_scu_read(p, SCU_PHY_CTRL));
	return 0;
}

/*
 * fixup_bios=1: through the root port engine, index (bus << 16) | register,
 * buses 0, 1, 3 and 7 (as the boot firmware walks them): each function
 * found has its BARs sized (all ones written, read, restored) and placed,
 * 32-bit ones from 0xf0000000 one after the other, 64-bit ones from
 * 0xfc0000000; then byte +0x0c 0x10 and interrupt line 48.
 */
static int fsoc4_fix_rd(struct fsoc4_pcie *p, u32 bus, u32 where, u32 *v)
{
	*v = fsoc4_rc_rd(p, bus << 16 | (where & 0xffc));
	return 0;
}

static int fsoc4_fix_wr(struct fsoc4_pcie *p, u32 bus, u32 where, u32 v)
{
	fsoc4_rc_wr(p, bus << 16 | (where & 0xffc), v);
	return 0;
}

/* One byte, as a dword read, merged and written back */
static int fsoc4_fix_wrb(struct fsoc4_pcie *p, u32 bus, u32 where, u8 b)
{
	unsigned int sh = (where & 3) * 8;
	u32 v;
	int ret = fsoc4_fix_rd(p, bus, where, &v);

	if (ret)
		return ret;
	return fsoc4_fix_wr(p, bus, where, (v & ~(0xffu << sh)) | (u32)b << sh);
}

static int fsoc4_pcie_fixup_bios(struct fsoc4_pcie *p)
{
	u64 next32 = 0xf0000000, base64 = 0xfc0000000ULL, addr;
	u32 bus = 0, id, orig, sz, size;
	unsigned int i, bar;
	int ret;

	for (i = 0; i < 8; i++) {
		if ((bus | i) == bus && i)
			continue;
		bus |= i;
		ret = fsoc4_fix_rd(p, bus, PCI_VENDOR_ID, &id);
		if (ret)
			return ret;
		if (!id || id == ~0U || id == ~1U)
			return 0;
		dev_info(p->dev, "fixup: bus %u id %#010x, BARs and interrupt line\n", bus, id);
		for (bar = 0; bar < 5; bar++) {
			u32 where = PCI_BASE_ADDRESS_0 + 4 * bar;

			ret = fsoc4_fix_rd(p, bus, where, &orig);
			if (!ret)
				ret = fsoc4_fix_wr(p, bus, where, ~0U);
			if (!ret)
				ret = fsoc4_fix_rd(p, bus, where, &sz);
			if (!ret)
				ret = fsoc4_fix_wr(p, bus, where, orig);
			if (ret)
				return ret;
			if (!sz || sz == ~0U || sz == ~1U || (orig & 1))
				continue;
			sz &= ~0xfU;
			size = sz & -sz;
			if (orig & 4) {
				addr = ALIGN(base64, (u64)size);
				ret = fsoc4_fix_wr(p, bus, where, (u32)addr);
				if (!ret)
					ret = fsoc4_fix_wr(p, bus, where + 4, (u32)(addr >> 32));
				bar++;
			} else {
				addr = ALIGN(next32, (u64)size);
				next32 = addr + size;
				ret = fsoc4_fix_wr(p, bus, where, (u32)addr);
			}
			if (ret)
				return ret;
			dev_info(p->dev, "fixup: bus %u BAR %u at %#llx, size %#x\n",
				 bus, where == PCI_BASE_ADDRESS_0 + 4 * bar ? bar : bar - 1,
				 (unsigned long long)addr, size);
		}
		ret = fsoc4_fix_wrb(p, bus, PCI_CACHE_LINE_SIZE, 0x10);
		if (!ret)
			ret = fsoc4_fix_wrb(p, bus, PCI_INTERRUPT_LINE, 48);
		if (ret)
			return ret;
	}
	return 0;
}

static int fsoc4_pcie_bringup(struct fsoc4_pcie *p)
{
	u32 st, old, now;
	unsigned int i;
	int ret;

	if (FIELD_GET(STRAP_PHY_MODE, fsoc4_scu_read(p, SCU_STRAP)) == 7) {
		dev_err(p->dev, "PHY strapped off (mode 7), not brought up\n");
		return -ENODEV;
	}

	if (rc_mode < 0 || rc_mode > 2)
		return -EINVAL;

	if (serdes_stock) {
		ret = fsoc4_pcie_serdes(p);
		if (ret)
			return ret;
	}

	/*
	 * "Set PCIE#0 RC Mode": 0xffffc00f to +0x0d4 (the field 13:4 of
	 * +0x094 cleared, the word read back so), then 0x15e8 to +0x094,
	 * always both: the field goes through zero even when it holds its
	 * final value already (0x15ee -> 0x000e -> 0x15ee on the FWF-40F-3G4G).
	 */
	ret = fsoc4_scu_views(p, SCU_CLOCK, &old);
	if (ret)
		return ret;
	switch (rc_mode) {
	case 1:
		ret = fsoc4_scu_put(p, SCU_CLOCK, true, SCU_MODE_RC, old,
				    old & SCU_MODE_RC, 0, true);
		if (ret)
			return ret;
		ret = fsoc4_scu_put(p, SCU_CLOCK, false, SCU_CLOCK_VAL,
				    old & SCU_MODE_RC,
				    (old & SCU_MODE_RC) | SCU_CLOCK_VAL, 0, true);
		break;
	case 2:
		ret = fsoc4_scu_reach(p, SCU_CLOCK, (old & ~SCU_MODE_W997) | SCU_CLOCK_VAL);
		break;
	}
	if (ret)
		return ret;
	ret = fsoc4_scu_setbits(p, SCU_DOMAIN, SCU_DOMAIN_PCIE, 0, true);
	if (ret)
		return ret;

	/* PERST# pulse: asserted perst_ms, released, then perst_post_ms */
	dev_dbg(p->dev, "PERST# asserted %u ms, released, then %u ms\n",
		 perst_ms, perst_post_ms);
	ret = gpiod_direction_output(p->perst, 1);
	if (ret)
		return ret;
	msleep(perst_ms);
	gpiod_set_value_cansleep(p->perst, 0);
	msleep(perst_post_ms);

	/*
	 * "Release PCIE#0 phy_l00_reset_n": 0xfffffffc to +0x440, clearing
	 * bits 1:0 of +0x400 only; the lane modes 31:24 must read back as
	 * they were, with every other bit.
	 */
	ret = fsoc4_scu_views(p, SCU_LANES, &old);
	if (ret)
		return ret;
	ret = fsoc4_scu_put(p, SCU_LANES, true, SCU_PHY_RESET_REL, old,
			    old & SCU_PHY_RESET_REL, 0, true);
	if (ret)
		return ret;

	/* PHY enable, then up to ten reads while bit 9 reads one, on anyway */
	old = fsoc4_scu_read(p, SCU_PHY_CTRL);
	ret = fsoc4_scu_put(p, SCU_PHY_CTRL, false, PHY_CTRL_ENABLE, old,
			    old | PHY_CTRL_ENABLE,
			    PHY_CTRL_STATUS, false);
	if (ret)
		return ret;
	for (i = 0; i <= 9 && (fsoc4_scu_read(p, SCU_PHY_CTRL) & PHY_CTRL_READY); i++)
		;
	now = fsoc4_scu_read(p, SCU_PHY_CTRL);
	dev_dbg(p->dev, "phy ctrl %#010x after %u reads (bit 9 %s)\n", now, i,
		 now & PHY_CTRL_READY ? "set" : "clear");
	if (!phy_mode) {
		dev_warn(p->dev, "phy_mode=0: stopped before +0x118 (PHY mode %#010x), nothing scanned\n",
			 fsoc4_scu_read(p, SCU_PHY_MODE));
		return -ECANCELED;
	}
	old = fsoc4_scu_read(p, SCU_PHY_MODE);
	ret = fsoc4_scu_put(p, SCU_PHY_MODE, false, SCU_PHY_MODE_VAL, old,
			    old | SCU_PHY_MODE_VAL, 0, false);
	if (ret)
		return ret;

	/*
	 * The stock firmware maps the register block and allocates its
	 * state between the PHY mode write and its first read of it.
	 */
	dev_dbg(p->dev, "first read of the register block, +0x090, in %u ms\n", settle_ms);
	msleep(settle_ms);
	ret = readl_poll_timeout(p->port + PORT_LINK_STATUS, st,
				 (st & (LINK_STATUS_PHY_UP | LINK_STATUS_LTSSM)) ==
				 LINK_STATUS_READY, 1000, link_ms * 1000);
	p->link_up = !ret;
	if (ret) {
		dev_info(p->dev, "no card: link status %#010x, root port only\n", st);
	} else {
		dev_info(p->dev, "link up: link status %#010x\n", st);
		/* stock firmware: 5 ms after the link up, before the arm byte */
		msleep(LINK_UP_DELAY_MS);
	}

	writeb(1, p->port + PORT_LINK_ARM);
	writeb(0x0f, p->port + PORT_CTRL_ENABLE);
	return 0;
}

/*
 * The stock firmware's root port values, written once the link is up,
 * before the interrupt mask: command (memory, bus master), bus numbers
 * 0/1/1, memory window 0xf0000000-0xf0ffffff, prefetchable window
 * 0xfc0000000-0xfcfffffff. Each value is read back and compared under
 * the mask of the bits a bridge implements as writable: the status half
 * of the command dword, bits 3:0 of the memory base and limit (reserved,
 * read as 0) and of the prefetchable ones (read only, 1 = 64-bit) are
 * left out (seen on the FWF-40F-3G4G: 0xf0fff000 reads 0xf0f0f000 and
 * 0xcffcc00c reads 0xcff1c001, the same windows).
 */
static const struct {
	u8 where;
	u32 val;
	u32 mask;
} fsoc4_rc_setup_vals[] = {
	{ PCI_COMMAND, 0x00000006, 0x0000ffff },
	{ PCI_PRIMARY_BUS, 0x00010100, 0x00ffffff },
	{ PCI_MEMORY_BASE, 0xf0fff000, 0xfff0fff0 },
	{ PCI_PREF_MEMORY_BASE, 0xcffcc00c, 0xfff0fff0 },
	{ PCI_PREF_BASE_UPPER32, 0x0000000f, 0xffffffff },
	{ PCI_PREF_LIMIT_UPPER32, 0x0000000f, 0xffffffff },
};

static void fsoc4_rc_setup(struct fsoc4_pcie *p)
{
	char line[ARRAY_SIZE(fsoc4_rc_setup_vals) * 28 + 1];
	unsigned int i, n = 0, differ = 0;

	for (i = 0; i < ARRAY_SIZE(fsoc4_rc_setup_vals); i++) {
		u32 where = fsoc4_rc_setup_vals[i].where;
		u32 val = fsoc4_rc_setup_vals[i].val, back;

		fsoc4_rc_write32(p, where, val);
		back = fsoc4_rc_read32(p, where);
		if ((back ^ val) & fsoc4_rc_setup_vals[i].mask)
			differ++;
		n += scnprintf(line + n, sizeof(line) - n, " +0x%02x 0x%08x/0x%08x",
			       where, val, back);
	}
	dev_info(p->dev, "root port set up (written/read back, bus numbers at +0x18):%s, %u busy, %u differ%s\n",
		 line, p->rc_busy, differ,
		 differ ? "" : " (fixed bits aside)");
}

/*
 * Raw header dwords of the root port, before any fixup and any write; the
 * number of accesses that found the control byte still set is given.
 */
static void fsoc4_rc_dump(struct fsoc4_pcie *p)
{
	char line[16 * 9 + 1];
	unsigned int where, n = 0, busy = p->rc_busy;
	u32 v, id = ~0U;

	for (where = 0; where < 0x40; where += 4) {
		v = fsoc4_rc_read32(p, where);
		if (where == PCI_VENDOR_ID)
			id = v;
		n += scnprintf(line + n, sizeof(line) - n, " %08x", v);
	}
	dev_info(p->dev, "root port raw +0x00..+0x3c:%s\n", line);
	dev_info(p->dev, "root port raw vendor/device 0x%08x: %s, %u busy\n",
		 id, id == ~0U ? "all ones" :
		 id == 0x53341a29 ? "as expected" : "unexpected",
		 p->rc_busy - busy);
}

static int fsoc4_pcie_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pci_host_bridge *bridge;
	struct fsoc4_pcie *p;
	struct resource *res;
	int ret;

	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	p->dev = dev;

	/* Register block of the controller: mapped, not requested */
	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "csr");
	if (!res)
		return -EINVAL;
	p->port = devm_ioremap(dev, res->start, resource_size(res));
	if (!p->port)
		return -ENOMEM;

	p->scu = syscon_regmap_lookup_by_phandle(dev->of_node, "fortinet,sysmgr");
	if (IS_ERR(p->scu))
		return dev_err_probe(dev, PTR_ERR(p->scu), "no system manager\n");

	fsoc4_pcie_survey(p, "found");
	if (stage < 1) {
		dev_info(dev, "read-only survey, nothing brought up\n");
		return 0;
	}

	/* Left as found until the PERST# pulse of the bring-up */
	p->perst = devm_gpiod_get(dev, "reset", GPIOD_ASIS);
	if (IS_ERR(p->perst))
		return dev_err_probe(dev, PTR_ERR(p->perst), "no PERST# line\n");

	ret = fsoc4_pcie_bringup(p);
	fsoc4_pcie_survey(p, "brought up");
	if (ret)
		return ret;

	bridge = devm_pci_alloc_host_bridge(dev, 0);
	if (!bridge)
		return -ENOMEM;
	bridge->ops = &fsoc4_pcie_ops;
	bridge->sysdata = p;
	platform_set_drvdata(pdev, bridge);

	fsoc4_rc_dump(p);
	if (p->link_up) {
		/* stock firmware: root port values, 10 ms, mask, 10 ms */
		if (rc_setup)
			fsoc4_rc_setup(p);
		msleep(RC_SETUP_DELAY_MS);
		writel(INT_UNMASK_ALL, p->port + PORT_INT_MASK);
		msleep(RC_SETUP_DELAY_MS);
	} else {
		writel(INT_UNMASK_ALL, p->port + PORT_INT_MASK);
	}

	if (fixup_bios) {
		ret = fsoc4_pcie_fixup_bios(p);
		dev_info(dev, "fixup_bios: %d\n", ret);
		if (ret)
			return ret;
	}

	ret = pci_host_probe(bridge);
	if (ret)
		return ret;
	dev_info(dev, "bus scanned, %u link side errors, %u root port accesses busy\n",
		 p->link_errors, p->rc_busy);
	return 0;
}

static void fsoc4_pcie_remove(struct platform_device *pdev)
{
	struct pci_host_bridge *bridge = platform_get_drvdata(pdev);
	struct fsoc4_pcie *p;

	if (!bridge)
		return;
	p = bridge->sysdata;
	pci_lock_rescan_remove();
	pci_stop_root_bus(bridge->bus);
	pci_remove_root_bus(bridge->bus);
	pci_unlock_rescan_remove();
	/* card held in reset again (GPIO 8 low), no power cycle needed */
	if (p->perst) {
		gpiod_set_value_cansleep(p->perst, 1);
		dev_info(p->dev, "PERST# asserted\n");
	}
}

static const struct of_device_id fsoc4_pcie_of_match[] = {
	{ .compatible = "fortinet,fsoc4-pcie" },
	{ }
};
MODULE_DEVICE_TABLE(of, fsoc4_pcie_of_match);

static struct platform_driver fsoc4_pcie_driver = {
	.probe = fsoc4_pcie_probe,
	.remove = fsoc4_pcie_remove,
	.driver = {
		.name = "fsoc4-pcie",
		.of_match_table = fsoc4_pcie_of_match,
	},
};
module_platform_driver(fsoc4_pcie_driver);

MODULE_DESCRIPTION("Fortinet FortiSOC4 PCIe root complex");
MODULE_LICENSE("GPL");
