// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM53344 (Hurricane 2) of the FortiGate 100E
 *
 * On the Fortinet FortiGate 100E the BCM53344 sits behind the PCIe root
 * port of the FortiSOC3. Its front ports reach the NP6Lite of the SoC over
 * the QSGMII uplinks (ports 18-25); the CMIC (port 0) carries no traffic.
 * This driver brings the switch out of reset and sets it up: wan1 (port 8)
 * and wan2 (port 9) are bridged to an uplink each (ports 18, 19: NP6Lite
 * MAC 2, 3); the other front ports are DSA user ports of two instances
 * (child nodes of the PCI device) with tag_8021q over uplink 20 or 21.
 *
 * Access: the CMIC is in the BAR named by the vendor-specific capability
 * (+8 bit 8: BAR 2); the blocks of the switch are reached over the
 * S-Channel of CMC0, the PHYs over the MDIO master of CMC0.
 *
 * The egress masks keep zones and DSA instances apart; VLANs are a second
 * layer. The QGPHY, TSC and MAC speeds follow the PHYs (polled for the
 * zones, phylink for DSA ports). This version: tested on the 100F only.
 *
 * Family: the chips of the BCM5334x family are told apart by their PCI
 * device id (bcm5334x_ids, struct bcm5334x_chip). The BCM53344 of the
 * FortiGate 100E and the BCM53346 of the FortiGate 100F are set up (see
 * "FortiGate 100F" below) unless readonly=1, the default of the module,
 * which only reads a BCM53346 (see "Read-only mode" below); the OpenWrt
 * package loads the module at boot with readonly=0.
 */

#include <linux/bitfield.h>
#include <linux/debugfs.h>
#include <linux/uaccess.h>
#include <linux/delay.h>
#include <linux/etherdevice.h>
#include <linux/hwmon.h>
#include <linux/iopoll.h>
#include <linux/mii.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/dsa/8021q.h>
#include <linux/if_bridge.h>
#include <linux/if_vlan.h>
#include <linux/of_mdio.h>
#include <linux/of_net.h>
#include <linux/of_platform.h>
#include <linux/pci.h>
#include <linux/phylink.h>
#include <linux/platform_device.h>
#include <linux/platform_data/dsa.h>
#include <linux/rtnetlink.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <net/dsa.h>
#include <net/switchdev.h>
#include <linux/dsa/bcm5334x.h>
#include <linux/workqueue.h>


static bool led_chase = true;
module_param(led_chase, bool, 0444);
MODULE_PARM_DESC(led_chase, "run a chase light over the front LEDs once at probe");
static int mac_limit = 1024;
module_param(mac_limit, int, 0444);
MODULE_PARM_DESC(mac_limit, "learned MAC addresses per front port, frames with a new source beyond are dropped (0: no limit)");

static int led_chase_ms = 150;
module_param(led_chase_ms, int, 0444);
MODULE_PARM_DESC(led_chase_ms, "chase light: time per jack in ms");

/*
 * TSC of the 10G XL ports (xl_ports, BCM53346 only), as the stock
 * configuration of the board sets them: clause 74 FEC on lanes 2 and 3,
 * RX lanes crossed (LANE_SWAP 0x1be4: RX map 0x0123, TX map 0x3210),
 * RX polarity flipped on lanes 0, 1 and 3, TX polarity on lane 0. Each
 * one can be turned off on its own.
 */
static unsigned int xl_fec = 0xc;
module_param(xl_fec, uint, 0444);
MODULE_PARM_DESC(xl_fec, "xl_ports: TSC lanes (bit n = lane n, port 26 + n) with clause 74 FEC on (default 0xc: lanes 2 and 3; 0: none)");
static unsigned int xl_lane_swap = 0x1be4;
module_param(xl_lane_swap, uint, 0444);
MODULE_PARM_DESC(xl_lane_swap, "xl_ports: TSC LANE_SWAP word, RX map in bits 15:8, TX map in bits 7:0 (default 0x1be4: RX crossed; 0 or 0xe4e4: none)");
static unsigned int xl_pol = 0x1b;
module_param(xl_pol, uint, 0444);
MODULE_PARM_DESC(xl_pol, "xl_ports: polarity flips written on all four TSC lanes, bits 3:0 RX lanes 0-3, bits 7:4 TX lanes 0-3 (default 0x1b: RX 0, 1, 3, TX 0; 0: none)");
static unsigned int xl_lpbk;
module_param(xl_lpbk, uint, 0444);
MODULE_PARM_DESC(xl_lpbk, "xl_ports: loopbacks set after the XL bring-up, bits 3:0 XLMAC local of lanes 0-3, bits 7:4 TSC PCS local, bits 11:8 TSC PMD remote (default 0: none)");

/*
 * Front ports learn source addresses in hardware, also outside a bridge
 * (a SOHO set-up may use ha1/ha2 as plain ports). Ports named here never
 * learn; a bridged port also follows the "learning" flag of its bridge.
 */
#define NOLEARN_LEN	128
static char nolearn[NOLEARN_LEN];
static DEFINE_MUTEX(nolearn_lock);
static struct bcm5334x *bcm5334x_chip;
static void bcm5334x_dsa_learn_all(struct bcm5334x *sw);

static int bcm5334x_nolearn_set(const char *val, const struct kernel_param *kp)
{
	struct bcm5334x *sw;

	if (strlen(val) >= NOLEARN_LEN)
		return -ENOSPC;
	mutex_lock(&nolearn_lock);
	strscpy(nolearn, val, NOLEARN_LEN);
	strim(nolearn);
	sw = bcm5334x_chip;
	mutex_unlock(&nolearn_lock);
	if (sw)
		bcm5334x_dsa_learn_all(sw);
	return 0;
}

static int bcm5334x_nolearn_get(char *buf, const struct kernel_param *kp)
{
	int n;

	mutex_lock(&nolearn_lock);
	n = sysfs_emit(buf, "%s\n", nolearn);
	mutex_unlock(&nolearn_lock);
	return n;
}

static const struct kernel_param_ops bcm5334x_nolearn_ops = {
	.set = bcm5334x_nolearn_set,
	.get = bcm5334x_nolearn_get,
};
module_param_cb(nolearn, &bcm5334x_nolearn_ops, NULL, 0644);
MODULE_PARM_DESC(nolearn, "DSA user ports that never learn source addresses, by name, separated by spaces or commas (e.g. \"ha1 ha2\")");

/* Is the port named in nolearn? */
static bool bcm5334x_nolearn_has(const char *name)
{
	const char *p;
	size_t n = name ? strlen(name) : 0;
	bool hit = false;

	if (!n)
		return false;
	mutex_lock(&nolearn_lock);
	for (p = nolearn; *p && !hit; ) {
		size_t len;

		p += strspn(p, " ,\t\n");
		len = strcspn(p, " ,\t\n");
		hit = len == n && !strncmp(p, name, n);
		p += len;
	}
	mutex_unlock(&nolearn_lock);
	return hit;
}

/* CMIC (BAR) */
#define CMIC_SBUS_TIMEOUT	0x10094
#define CMIC_SBUS_RING_MAP(n)	(0x10098 + 4 * (n))
#define CMIC_DEV_REV_ID		0x10224
#define CMC0_SCHAN_CTRL		0x31000
#define  SCHAN_MSG_START	BIT(0)
#define  SCHAN_MSG_DONE		BIT(1)
#define  SCHAN_ABORT		BIT(2)
#define  SCHAN_NAK		BIT(21)
#define  SCHAN_TIMEOUT		BIT(22)	/* no answer within CMIC_SBUS_TIMEOUT */
#define CMC0_SCHAN_ERR		0x31008
#define CMC0_SCHAN_MESSAGE(n)	(0x3100c + 4 * (n))
#define CMC0_MIIM_PARAM		0x31080
#define  MIIM_INTERNAL		BIT(25)
#define  MIIM_BUS		GENMASK(24, 22)
#define  MIIM_PHY		GENMASK(20, 16)
#define  MIIM_DATA		GENMASK(15, 0)
#define CMC0_MIIM_READ_DATA	0x31084
#define CMC0_MIIM_ADDRESS	0x31088
#define CMC0_MIIM_CTRL		0x3108c
#define  MIIM_WR_START		BIT(0)
#define  MIIM_RD_START		BIT(1)
#define CMC0_MIIM_STAT		0x31090
#define  MIIM_OPN_DONE		BIT(0)

/* S-Channel opcodes and header (new SBUS format) */
#define SCHAN_READ_MEMORY	0x07
#define SCHAN_WRITE_MEMORY	0x09
#define SCHAN_READ_REGISTER	0x0b
#define SCHAN_WRITE_REGISTER	0x0d
#define SCHAN_HDR(op, blk, len)	((op) << 26 | (blk) << 20 | (len) << 7)
#define SCHAN_WORDS		22

/* S-Channel block numbers */
#define BLK_GPORT(n)		(2 + (n))
#define BLK_XLPORT(n)		(5 + (n))
#define BLK_IPIPE		10
#define BLK_EPIPE		11
#define BLK_MMU			12
#define BLK_TOP			16

/* TOP */
#define TOP_SOFT_RESET_REG	0x02030400
#define  TOP_IP_RST_L		BIT(0)
#define  TOP_EP_RST_L		BIT(1)
#define  TOP_MMU_RST_L		BIT(2)
#define  TOP_SPARE_RST_L	BIT(5)
#define  TOP_TS_RST_L		BIT(15)
/* XLP0/1, GP0-2, QSGMII2X0-2 and their FIFOs, QGPHY 3:0 */
#define  TOP_PORT_BLOCKS_RST_L	0x000f7fd8
#define TOP_SOFT_RESET_REG_2	0x02030800
#define  TOP_TS_PLL_RST_L	BIT(8)
#define  TOP_TS_PLL_POST_RST_L	BIT(9)
#define  TOP_TEMP_MON_PEAK_RST_L	BIT(16)

/* pvtmon: begin */
/*
 * Temperature monitor of the TOP block (register file of the BCM56150
 * family). RESULT_0 is read only; TEMP_DATA reads back the current value,
 * PEAK_TEMP_DATA the highest one since the peak was last reset. As in the
 * vendor SDK, temperature = (4180000 - 5556 * data) / 10000 degrees C,
 * so (4180000 - 5556 * data) / 10 millidegrees.
 */
#define TOP_PVTMON_CTRL_0	0x02050000
#define  PVTMON_BG_ADJ		GENMASK(2, 0)
#define  PVTMON_FUNC_MODE_SEL	GENMASK(10, 7)
#define  PVTMON_MEAS_CAL	GENMASK(18, 16)
#define TOP_PVTMON_CTRL_1	0x02050400
#define  PVTMON_SELECT		GENMASK(29, 27)
#define  PVTMON_RESET_N		BIT(31)
#define TOP_PVTMON_RESULT_0	0x02050800
#define  PVTMON_TEMP_DATA	GENMASK(9, 0)
#define  PVTMON_PEAK_DATA	GENMASK(31, 22)
/* values of the vendor reset sequence: temperature mode, calibration 5, band gap 3 */
#define  PVTMON_MEAS_CAL_INIT	(5u << 16)
#define  PVTMON_BG_ADJ_INIT	3u
/* a reading outside this range is not a temperature (monitor not running) */
#define PVTMON_MDEG_MIN		0
#define PVTMON_MDEG_MAX		150000
/* thresholds of the stock firmware for this sensor */
#define PVTMON_MDEG_HIGH	87500
#define PVTMON_MDEG_CRIT	100000

static inline long bcm5334x_pvtmon_mdeg(u32 data)
{
	return (4180000L - 5556L * (long)(data & 0x3ff)) / 10;
}

static inline bool bcm5334x_pvtmon_valid(long mdeg)
{
	return mdeg >= PVTMON_MDEG_MIN && mdeg <= PVTMON_MDEG_MAX;
}

/* CTRL_0 as the vendor reset sequence leaves it, other fields kept */
static inline u32 bcm5334x_pvtmon_ctrl0(u32 v)
{
	v &= ~(PVTMON_FUNC_MODE_SEL | PVTMON_MEAS_CAL | PVTMON_BG_ADJ);
	return v | PVTMON_MEAS_CAL_INIT | PVTMON_BG_ADJ_INIT;
}

/* CTRL_1: monitor 0 selected, held in reset (run false) or running */
static inline u32 bcm5334x_pvtmon_ctrl1(u32 v, bool run)
{
	v &= ~(PVTMON_SELECT | PVTMON_RESET_N);
	return run ? v | PVTMON_RESET_N : v;
}

/* The only switch registers pvtmon_init may write */
static inline bool bcm5334x_pvtmon_wr_ok(int blk, u32 addr)
{
	return blk == BLK_TOP &&
	       (addr == TOP_PVTMON_CTRL_0 || addr == TOP_PVTMON_CTRL_1);
}
/* pvtmon: end */

/* IPIPE / EPIPE */
#define ING_HW_RESET_CONTROL_1	0x02000200
#define ING_HW_RESET_CONTROL_2	0x02000300
#define EGR_HW_RESET_CONTROL_0	0x02000000
#define EGR_HW_RESET_CONTROL_1	0x02000100
#define  HW_RESET_COUNT		GENMASK(15, 0)
#define  HW_RESET_ALL		BIT(16)
#define  HW_RESET_VALID		BIT(17)
#define  HW_RESET_DONE		BIT(18)

/* IPIPE: port mapping, TDM, credits */
#define ING_PHYS_TO_LOGIC_MAP	0x000c0000	/* memory, by physical port */
#define  INVALID_LOGIC_PORT	0x1f
#define IARB_TDM_CONTROL	0x02000900
#define  IARB_TDM_DISABLE	BIT(0)
#define  IARB_TDM_WRAP_PTR	GENMASK(7, 1)
#define IARB_TDM_TABLE		0x00080000	/* memory */
#define IP_TO_CMICM_CREDIT_TRANSFER 0x02002300
#define  CREDIT_TRANSFER_ENABLE	BIT(6)
#define  CREDIT_NUM		GENMASK(5, 0)

/* EPIPE */
#define EGR_LOGIC_TO_PHYS_MAP	0x34001b00	/* port register */
#define  INVALID_PHYS_PORT	0x3f
#define EGR_ENABLE		0x345c0000	/* memory, by physical port */
#define  EGR_PRT_ENABLE		BIT(0)
#define EGR_VLAN_CONTROL_1	0x04000b00	/* port register */
#define  EGR_VT_ENABLE		BIT(0)
#define EGR_PORT		0x04000900	/* port register */
#define  EGR_PORT_VT_GROUP	GENMASK(29, 24)	/* VT_PORT_GROUP_ID */
#define ING_CONFIG_64		0x06000000	/* IPIPE, 64 bit */
#define  APPLY_EGR_MASK_ON_L2	BIT_ULL(12)
#define  APPLY_EGR_MASK_ON_L3	BIT_ULL(13)
#define EGR_MASK		0x44000000	/* IPIPE memory, by source port */
/* copy-to-CPU controls (IPIPE); the CMIC takes no frames: all must stay 0 */
#define CPU_CONTROL_0		0x1e000600
#define CPU_CONTROL_1		0x3a000300
#define CPU_CONTROL_M		0x3a000400
#define PROTOCOL_PKT_CONTROL	0x1c000400	/* port register */
/* ingress drop events (IPIPE), sticky: set by the pipeline, cleared by a write of 0 only */
#define ING_EVENT_DEBUG		0x46003100
#define IGMP_MLD_PKT_CONTROL	0x1c000500	/* port register */
/* learn limits (IPIPE): LIMIT 16:2, OVER_LIMIT_DROP 1, OVER_LIMIT_TOCPU 0 */
#define SYS_MAC_LIMIT_CONTROL	0x1e000300
#define  SYS_MAC_LIMIT_ENABLE	BIT(17)
#define PORT_OR_TRUNK_MAC_LIMIT	0x1c240000	/* 158: 128 trunks, then ports */
#define PORT_OR_TRUNK_MAC_COUNT	0x1c200000	/* same index, COUNT 14:0 */
#define  MAC_LIMIT_PORT(p)	(128 + (p))
#define VLAN_OR_VFI_MAC_LIMIT	0x1c2c0000	/* 4096 entries, index = VID */
#define  MAC_LIMIT		GENMASK(16, 2)
#define  MAC_LIMIT_DROP		BIT(1)
#define  MAC_LIMIT_MAX		16383		/* L2X entries - 1: no limit */
#define EGR_PORT_REQUESTS	0x34040000	/* memory, by physical port, RO */
#define  REMARK_OUTER_DOT1P	BIT(12)

/* GPORT */
#define GPORT_CONFIG		0x02020000
#define  GPORT_EN		BIT(0)
#define  GPORT_CLR_CNT		BIT(1)

/* GPORT UniMAC (port registers, index in block) */
#define UMAC_COMMAND_CONFIG	0x00010200
#define  UMAC_TX_ENA		BIT(0)
#define  UMAC_RX_ENA		BIT(1)
#define  UMAC_ETH_SPEED		GENMASK(3, 2)
#define  UMAC_SPEED_1000	2
#define  UMAC_SW_RESET		BIT(13)
#define  UMAC_SW_OVERRIDE_TX	BIT(17)
#define  UMAC_SW_OVERRIDE_RX	BIT(18)
#define UMAC_FRM_LENGTH		0x00010500
#define UMAC_MAX_FRAME		9220	/* jumbo frames */
#define UMAC_MAC_MODE		0x00011100	/* read only */
#define GPORT_GRPKT		0x00001b00
#define GPORT_GTPKT		0x00003800
/* GPORT MIB counters of the front ports (32 bits each, port index in bits 2:0) */
#define GPORT_GRBYT		0x00001c00
#define GPORT_GTBYT		0x00003900
#define GPORT_GRMCA		0x00000f00
#define GPORT_GRBCA		0x00001000
#define GPORT_GRFCS		0x00000000
#define GPORT_GRUND		0x00000c00
#define GPORT_GROVR		0x00000800
#define GPORT_GRJBR		0x00000900
#define GPORT_GTFCS		0x00002100

/* IPIPE VLAN/STG/port tables (memories) and link bitmap */
#define VLAN_TAB		0x14000000	/* 4 words */
#define STG_TAB			0x14040000	/* 2 words */
#define PORT_TAB		0x04000000	/* 8 words */
#define  CML_LEARN_FWD		8	/* CML_FLAGS: learn in hardware, forward */
#define  CML_FWD		0	/* CML_FLAGS: forward, no learning */
#define ING_VLAN_TAG_ACTION_PROFILE 0x102c0000	/* 1 word, 64 entries */
#define EGR_VLAN_TAG_ACTION_PROFILE 0x14340000	/* EPIPE, 1 word, 64 entries */
/* VLAN translation: hash tables, entries inserted and deleted by key */
#define VLAN_XLATE		0x10180000	/* IPIPE, 4 words */
#define EGR_VLAN_XLATE		0x14140000	/* EPIPE, 3 words */
#define SCHAN_TABLE_INSERT	0x24
#define SCHAN_TABLE_DELETE	0x26
#define SCHAN_TABLE_LOOKUP	0x28	/* reply: LOOKUP_DONE 0x29 */
#define XLT_PROFILE		1	/* tag action profile: replace the outer VID */
#define XLT_KEY_OVID		4	/* VLAN_XLATE key: port and outer VID */
#define XLT_IVID_TOP		3071	/* internal VIDs, taken from the top down */
#define XLT_IVID_N		1024
#define XLT_MAX			128	/* 802.1Q devices translated at a time */
#define  TAG_ACTION_ADD		1
#define  TAG_ACTION_REPLACE	2
#define L2X			0x1c000000	/* 4 words, 16384 entries */
#define L2X_ENTRIES		16384
#define L2_AGE_TIMER		0x02000400	/* IPIPE */
#define  L2_AGE_VAL		GENMASK(19, 0)	/* seconds */
#define  L2_AGE_ENA		BIT(20)
#define EPC_LINK_BMAP		0x46002700	/* 64 bit register */
#define EGR_VLAN		0x100c0000	/* EPIPE, 3 words */
#define L2MC			0x24000000	/* IPIPE, 2 words: flood groups */
#define  L2MC_ENTRIES		1024
#define  L2MC_ZONE		1020		/* + zone index */
#define  L2MC_DEAD		1023
/*
 * flood groups of VLAN-aware bridge VIDs: unused by the tag_8021q VIDs
 * (group = VID - 3072): standalone VIDs of ports 0-15 of switches 0-3
 * (0-15, 64-79, 128-143, 192-207) and of ports 16-31 (256-511), bridge
 * VIDs (16-48, 512-560)
 */
#define  L2MC_USER		576
#define  L2MC_USER_N		384
static_assert(L2MC_USER + L2MC_USER_N <= L2MC_ZONE);
/*
 * Internal VIDs stay in the tag_8021q range (3072-4095), which VLAN-aware
 * bridges cannot use, at a switch number DSA does not hand out here
 * (switch 3; the instances are switches 0 and 1).
 */
#define VID_ZONE_BASE		3520	/* + uplink port */
#define VID_DEAD		3583	/* valid, no member: PVID of unused ports */
#define EGR_VLAN_STG		0x10100000	/* EPIPE, 2 words */
#define STP_FORWARD		3
#define BCM5334X_STG		1
/*
 * Spanning tree group of the standalone VIDs (stg_ll): the path between
 * the host and each user port, on ingress (VLAN_TAB) and egress (EGR_VLAN).
 * A port stays forwarding in it whatever its bridge state, but disabled,
 * so that a port the bridge blocks still receives and sends its BPDUs: the
 * CPU port is a front port here (XL 28), not the CMIC to which the switch
 * copies the BPDUs of a blocked port. The bridge VIDs and the VLANs of a
 * VLAN-aware bridge stay in BCM5334X_STG both ways: their floods never
 * cross a blocked port.
 */
#define BCM5334X_STG_LL		2

static bool stg_ll = true;
module_param(stg_ll, bool, 0444);
MODULE_PARM_DESC(stg_ll, "standalone VIDs in their own spanning tree group, so that a port the bridge blocks keeps its BPDUs (default Y; N: one group for all VIDs)");

/* QSGMII2X_2 SerDes of the uplink ports 18-25: internal bus 1 address 0x11 */
#define SERDES_BUS		1
#define SERDES_PHY		0x11
#define SERDES_BLOCK		0x1f
#define SERDES_AER_BLOCK	0xffd0
#define SERDES_AER		0x1e

/* MMU (port registers indexed by MMU port = logical port here) */
#define MMU_ARB_TDM_TABLE	0x2c078000	/* memory */
#define  MMU_TDM_WRAP_EN	BIT(6)
#define MISCCONFIG		0x02025a00
#define  SKIDMARKER		GENMASK(3, 2)
#define  METERING_CLK_EN	BIT(5)
#define HOLCOSPKTSETLIMIT	0x00000800	/* + cos << 8 */
#define HOLCOSPKTRESETLIMIT	0x00002800
#define HOLCOSMINXQCNT		0x00004800
#define LWMCOSCELLSETLIMIT	0x0000cd00
#define HOLCOSCELLMAXLIMIT	0x0000ed00
#define DYNXQCNTPORT		0x0000ca00
#define MMU_DYNPKTCNTPORT	0x0000cc00	/* read only */
#define MMU_LOG_TO_PHY_PORT_MAPPING 0x00086000	/* port register, reset 0x3f */
#define XQEMPTY			0x00012f00	/* MMU port register, RO */
#define DYNRESETLIMPORT		0x0000cb00
#define IBPDISCARDSETLIMIT	0x00000300
#define DYNCELLLIMIT		0x00012d00
#define IBPPKTSETLIMIT		0x00000000
#define IBPCELLSETLIMIT		0x00000200
#define E2EFC_CNT_SET_LIMIT	0x02056000	/* + port << 8 */
#define E2EFC_CNT_RESET_LIMIT	0x02076000
#define E2EFC_CNT_DISC_LIMIT	0x02066000
#define  E2EFC_PARITY		((u32)BIT(29))	/* inverted as a u32 mask */
#define TOTALDYNCELLSETLIMIT	0x02025b00
#define TOTALDYNCELLRESETLIMIT	0x02030400
#define LIMIT2(lo, hi)		((lo) | (hi) << 14)

/*
 * MMU of the BCM53344: 1.5 MiB of 128 byte cells
 * (12288), 8 COS, minimum 8 XQs / 12 cells per COS, skid marker 3
 */
#define MMU_TOTAL_CELLS		12288
#define MMU_DYN_XQ_PER_PORT	(1536 - 8 * 8 - (3 + 4) - 9)	/* 1456 */
#define MMU_XQ_LIMIT		(MMU_DYN_XQ_PER_PORT + 8)
#define MMU_COS_MIN_XQS		8
#define MMU_COS_MIN_CELLS	12
#define MMU_CELL_MAX_PRI_0	5704
#define MMU_CELL_MAX_PRI_1_7	48
#define MMU_DYN_CELL_LIMIT	(MMU_CELL_MAX_PRI_0 + 7 * MMU_CELL_MAX_PRI_1_7)
#define MMU_XOFF_CELL_LIMIT	(9728 / 128 + 4)
#define MMU_TOTAL_DYN_CELLS	(MMU_TOTAL_CELLS - 29 * 8 * MMU_COS_MIN_CELLS)

#define NUM_PORTS		30	/* logical ports 0..29, 1 unused */
#define NUM_PHYS_PORTS		34

/* MMU arbiter TDM calendar of the BCM53344; 63 = idle slot */
static const u8 bcm5334x_tdm_8344[] = {
	2, 10, 18, 26, 63, 0,	3, 11, 19, 63, 63, 63,
	4, 12, 20, 27, 63, 63,	5, 13, 21, 63, 63, 63,
	6, 14, 22, 28, 63, 63,	7, 15, 23, 63, 63, 63,
	8, 16, 24, 29, 63, 63,	9, 17, 25, 63, 63, 63,
};

/* SBUS ring map of blocks 0..31 */
static const u32 bcm5334x_ring_map_8344[] = { 0x11122200, 0x00430000, 0x00005004, 0 };

/*
 * One chip of the family. The port layout of the vendor software is the
 * same for the BCM53344 and the BCM53346: CMIC port 0, GE ports 2-25 in
 * three GPORT blocks, XL ports 26-29 in XLPORT0, XLPORT1 unused, PCIe
 * functions 0 (CMIC) and 1. The rest is chip or board data; a chip without
 * a TDM calendar or an SBUS ring map has no known set-up: probe leaves it
 * as found.
 */
struct bcm5334x_chip {
	const char *name;
	const u8 *tdm;			/* MMU/IARB TDM calendar */
	unsigned int tdm_len;
	const u32 *ring_map;		/* CMIC_SBUS_RING_MAP of blocks 0..31 */
	unsigned int ring_map_len;
	bool ro_only;			/* no board set-up: read-only mode only */
	/*
	 * XL ports 26-29 as 10G XFI lanes of the TSC (core clock 135 MHz),
	 * the links to the NP: no zones, no LED program, one DSA instance on
	 * XL port 28 (bcm5334x_init_xfi())
	 */
	bool xl_xfi;
};

/* FortiGate 100E: the set-up of this driver */
static const struct bcm5334x_chip bcm5334x_chip_8344 = {
	.name		= "BCM53344",
	.tdm		= bcm5334x_tdm_8344,
	.tdm_len	= ARRAY_SIZE(bcm5334x_tdm_8344),
	.ring_map	= bcm5334x_ring_map_8344,
	.ring_map_len	= ARRAY_SIZE(bcm5334x_ring_map_8344),
};

/*
 * MMU/IARB TDM calendar of the BCM53346, XL ports at 10G, no cascade port
 * (the configuration 0 calendar of the vendor SDK for this chip): 75
 * slots, generated here by its rule instead of listed. A group serves the
 * GE ports p and p + 12, then the four XL ports 26-29; three runs of four
 * groups (p = 2-5, 6-9, 10-13) are closed by the CPU slot 0 after the
 * first run and by the idle slot 63 after the other two. The last slot is
 * the wrap of the calendar.
 */
#define BCM5334X_TDM_GROUP(p)	(p), (p) + 12, 26, 27, 28, 29
#define BCM5334X_TDM_RUN(p)	BCM5334X_TDM_GROUP(p), BCM5334X_TDM_GROUP((p) + 1), \
				BCM5334X_TDM_GROUP((p) + 2), BCM5334X_TDM_GROUP((p) + 3)
static const u8 bcm5334x_tdm_8346[] = {
	BCM5334X_TDM_RUN(2), 0,
	BCM5334X_TDM_RUN(6), 63,
	BCM5334X_TDM_RUN(10), 63,
};
static_assert(ARRAY_SIZE(bcm5334x_tdm_8346) == 75);

/*
 * FortiGate 100F: Hurricane 2 port layout as above and the TDM calendar;
 * the XL ports 28 and 29 are the links to the NP (two 10G XFI lanes of one
 * NP XAUI port) and 26, 27 the SFP+ cages x2 and x1, not front GE ports
 * linked to the NP as on the 100E (QSGMII GE ports 18-25). The SBUS ring
 * map is the one of the BCM53344 (same Hurricane 2 blocks), written at
 * probe when the boot loader left it at 0. Full set-up: the GE ports with
 * an internal QGPHY (2-17) and the SFP+ cages (XL ports 27 and 26, 10G
 * only) are DSA user ports, XL port 28 their CPU port
 * (bcm5334x_init_xfi()). Not handled yet: the GE ports 18-25 (external
 * PHYs), the I2C of the cages, the LED chain.
 */
static const struct bcm5334x_chip bcm5334x_chip_8346 = {
	.name		= "BCM53346",
	.tdm		= bcm5334x_tdm_8346,
	.tdm_len	= ARRAY_SIZE(bcm5334x_tdm_8346),
	.ring_map	= bcm5334x_ring_map_8344,
	.ring_map_len	= ARRAY_SIZE(bcm5334x_ring_map_8344),
	.xl_xfi		= true,
};

struct bcm5334x {
	struct pci_dev *pdev;
	const struct bcm5334x_chip *chip;
	void __iomem *cmic;
	struct mutex schan_lock;
	struct mutex miim_lock;
	struct mutex tsc_lock;		/* one TSC register access (bcm5334x_tsc) */
	struct dentry *debugfs;
	struct delayed_work led_work;
	struct delayed_work led_link_work;
	struct delayed_work b50220_led_work;
	int b50220_step;
	int led_step;
	u8 umac_speed[NUM_PORTS];	/* UMAC ETH_SPEED of the front ports */
	u8 tsc_speed[4];		/* ports 26-29: 2 1000, 1 100, 0 10 */
	/* xl_xfi: link of the SFP+ cages (XL ports 26, 27) from their lane */
	struct bcm5334x_cage_pcs {
		struct phylink_pcs pcs;
		struct bcm5334x *sw;
		int lane;		/* TSC lane = XL port - 26 */
	} cage_pcs[2];
	struct mii_bus *mii_int;	/* internal MDIO bus 0: QGPHYs */
	struct mii_bus *mii_ext;	/* external MDIO bus 1: B50220 */
	struct mii_bus *b50220_bus;	/* mii_ext once registered (its lock) */
	struct mutex cfg_lock;		/* VLANs, link bitmap, port table */
	u32 link_bmap;			/* EPC_LINK_BMAP */
	u32 dsa_ports;			/* ports owned by a DSA instance */
	struct bcm5334x_vlan {
		u32 members;
		u32 untagged;
		/* VLANs of user VIDs as bridges ask for them, applied to the
		 * ports of the VLAN-aware bridge only */
		u32 want, want_ut;
		u16 l2mc;
		bool ll;	/* standalone VID: in BCM5334X_STG_LL */
	} *vlan;			/* VLAN_TAB/EGR_VLAN of the DSA VIDs */
	u32 aware_ports;		/* VLAN-aware bridge ports and their CPU port */
	bool strict;			/* an SBUS timeout or error fails the op */
	u32 xl_rsv[4][3];		/* XLPORT_MAC_RSV_MASK by lane: before, wanted, read back */
	const char *xl_rsv_fail[4];	/* failed step by lane, NULL once set */
	int xl_rsv_err[4];		/* its error */
	u8 xl_rsv_set;			/* lanes whose mask was handled */
	struct net_device *aware_br;	/* the one VLAN-aware bridge */
	DECLARE_BITMAP(l2mc_user, L2MC_USER_N);
	u16 pvid[NUM_PORTS];		/* PORT_VID set by a DSA instance */
	u32 egr_mask[NUM_PORTS];	/* EGR_MASK as it must be in hardware */
	struct bcm5334x_dsa *dsa[2];	/* DSA instances, by switch index */
	u32 ll_ports;			/* ports given their VLAN_PROTOCOL_DATA profile */
	bool ll_vp, ll_l2u;		/* VLAN_PROTOCOL entries, L2_USER_ENTRY drops written */
	struct device *hwmon;		/* temperature of the switch (xl_xfi) */
	/* DSA instance described by platform data (no device tree node) */
	struct platform_device *dsa_pdev;
	struct net_device *conduit;	/* its conduit, held while it exists */
	/* MIB counters of the DSA user ports, summed every 2 s */
	struct delayed_work mib_work;
	spinlock_t mib_lock;
	struct bcm5334x_mib {
		u64 acc[11];	/* BCM5334X_MIB_* */
		u64 last[11];	/* last reading of each counter */
	} mib[NUM_PORTS];
	/* 802.1Q devices of the user ports, translated by the switch */
	struct bcm5334x_xlt {
		struct net_device *vdev;	/* the 802.1Q device, a key */
		struct bcm5334x_dsa *d;
		u8 port;		/* DSA port */
		u16 vid;		/* VID on the wire */
		u16 ivid;		/* internal VID, 0 while not translated */
		u16 l2mc;
	} xlt[XLT_MAX];
	DECLARE_BITMAP(xlt_ivid, VLAN_N_VID);	/* internal VIDs in use */
};

/*
 * Front ports with an internal QGPHY (internal MDIO bus 0) used here:
 * port and PHY address
 */
static const struct {
	const char *name;
	int port;
	int phy;
	int uplink;
} bcm5334x_front[] = {
	{ "wan1", 8, 8, 18 },	/* NP6Lite MAC 2 */
	{ "wan2", 9, 9, 19 },	/* NP6Lite MAC 3 */
};

/*
 * One S-Channel operation, polled: nwr words
 * (header, address, data) out, nrd words back (header, data)
 */
static int bcm5334x_schan_op(struct bcm5334x *sw, const u32 *wr, int nwr,
			     u32 *rd, int nrd)
{
	void __iomem *ctrl = sw->cmic + CMC0_SCHAN_CTRL;
	u32 v;
	int i, ret;

	mutex_lock(&sw->schan_lock);
	for (i = 0; i < nwr; i++)
		writel(wr[i], sw->cmic + CMC0_SCHAN_MESSAGE(i));
	writel(SCHAN_MSG_START, ctrl);
	ret = readl_poll_timeout(ctrl, v, v & SCHAN_MSG_DONE, 10, 100000);
	if (ret) {
		/* abort the operation */
		writel(v | SCHAN_ABORT, ctrl);
		writel(v, ctrl);
		dev_err(&sw->pdev->dev, "schan %#010x %#010x: timeout, ctrl %#x err %#x\n",
			wr[0], wr[1], v, readl(sw->cmic + CMC0_SCHAN_ERR));
	} else if (v & SCHAN_NAK) {
		dev_err(&sw->pdev->dev, "schan %#010x %#010x: NAK\n", wr[0], wr[1]);
		ret = -EIO;
	} else if (sw->strict && (v & (BIT(20) | SCHAN_TIMEOUT))) {
		dev_err(&sw->pdev->dev, "schan %#010x %#010x: %s, ctrl %#x err %#x\n",
			wr[0], wr[1], v & SCHAN_TIMEOUT ? "SBUS timeout" : "SBUS error",
			v, readl(sw->cmic + CMC0_SCHAN_ERR));
		ret = -EIO;
	} else {
		for (i = 0; i < nrd; i++)
			rd[i] = readl(sw->cmic + CMC0_SCHAN_MESSAGE(i));
	}
	writel(0, ctrl);	/* MSG_CLR */
	mutex_unlock(&sw->schan_lock);
	return ret;
}

static int bcm5334x_reg_read(struct bcm5334x *sw, int blk, u32 addr, u32 *val)
{
	u32 wr[2] = { SCHAN_HDR(SCHAN_READ_REGISTER, blk, 4), addr }, rd[2];
	int ret;

	ret = bcm5334x_schan_op(sw, wr, 2, rd, 2);
	if (!ret)
		*val = rd[1];
	return ret;
}

static int bcm5334x_reg_write(struct bcm5334x *sw, int blk, u32 addr, u32 val)
{
	u32 wr[3] = { SCHAN_HDR(SCHAN_WRITE_REGISTER, blk, 4), addr, val };

	return bcm5334x_schan_op(sw, wr, 3, NULL, 0);
}

static int bcm5334x_mem_read(struct bcm5334x *sw, int blk, u32 addr,
			     u32 *val, int nwords)
{
	u32 wr[2] = { SCHAN_HDR(SCHAN_READ_MEMORY, blk, 4), addr };
	u32 rd[SCHAN_WORDS];
	int ret;

	ret = bcm5334x_schan_op(sw, wr, 2, rd, nwords + 1);
	if (!ret)
		memcpy(val, &rd[1], nwords * 4);
	return ret;
}

static int bcm5334x_mem_write(struct bcm5334x *sw, int blk, u32 addr,
			      const u32 *val, int nwords)
{
	u32 wr[SCHAN_WORDS];

	wr[0] = SCHAN_HDR(SCHAN_WRITE_MEMORY, blk, nwords * 4);
	wr[1] = addr;
	memcpy(&wr[2], val, nwords * 4);
	return bcm5334x_schan_op(sw, wr, nwords + 2, NULL, 0);
}

/* Clause 22 access over the MDIO master of CMC0 */
static int bcm5334x_miim(struct bcm5334x *sw, bool internal, int bus, int phy,
			 int reg, bool write, u16 data)
{
	u32 param = FIELD_PREP(MIIM_BUS, bus) | FIELD_PREP(MIIM_PHY, phy);
	u32 v;
	int ret;

	if (internal)
		param |= MIIM_INTERNAL;
	if (write)
		param |= FIELD_PREP(MIIM_DATA, data);

	mutex_lock(&sw->miim_lock);
	writel(reg, sw->cmic + CMC0_MIIM_ADDRESS);
	writel(param, sw->cmic + CMC0_MIIM_PARAM);
	writel(write ? MIIM_WR_START : MIIM_RD_START, sw->cmic + CMC0_MIIM_CTRL);
	ret = readl_poll_timeout(sw->cmic + CMC0_MIIM_STAT, v, v & MIIM_OPN_DONE,
				 10, 10000);
	v = readl(sw->cmic + CMC0_MIIM_READ_DATA) & 0xffff;
	writel(0, sw->cmic + CMC0_MIIM_CTRL);
	mutex_unlock(&sw->miim_lock);
	return ret ? ret : (write ? 0 : v);
}

static int bcm5334x_qgphy_read(struct bcm5334x *sw, int phy, int reg)
{
	return bcm5334x_miim(sw, true, 0, phy, reg, false, 0);
}

static int bcm5334x_qgphy_write(struct bcm5334x *sw, int phy, int reg, u16 val)
{
	return bcm5334x_miim(sw, true, 0, phy, reg, true, val);
}

static int bcm5334x_reg64_read(struct bcm5334x *sw, int blk, u32 addr, u64 *val)
{
	u32 wr[2] = { SCHAN_HDR(SCHAN_READ_REGISTER, blk, 8), addr }, rd[3];
	int ret;

	ret = bcm5334x_schan_op(sw, wr, 2, rd, 3);
	if (!ret)
		*val = (u64)rd[2] << 32 | rd[1];
	return ret;
}

static int bcm5334x_reg64_write(struct bcm5334x *sw, int blk, u32 addr, u64 val)
{
	u32 wr[4] = { SCHAN_HDR(SCHAN_WRITE_REGISTER, blk, 8), addr,
		      lower_32_bits(val), upper_32_bits(val) };

	return bcm5334x_schan_op(sw, wr, 4, NULL, 0);
}

/* Set a field of a table entry given as little endian words */
static void bcm5334x_field_set(u32 *e, int lsb, int width, u32 val)
{
	int i;

	for (i = 0; i < width; i++) {
		int b = lsb + i;

		if (val & BIT(i))
			e[b / 32] |= BIT(b % 32);
		else
			e[b / 32] &= ~BIT(b % 32);
	}
}

static u32 bcm5334x_field_get(const u32 *e, int lsb, int width)
{
	u32 v = 0;
	int i;

	for (i = 0; i < width; i++) {
		int b = lsb + i;

		if (e[b / 32] & BIT(b % 32))
			v |= BIT(i);
	}
	return v;
}

/* Write a table entry; debug log with the read back value */
/* PORT_TAB (8 words): one field of one port, read-modify-write */
static int bcm5334x_port_tab_set(struct bcm5334x *sw, int port, int lsb,
				 int width, u32 val)
{
	u32 pt[8];
	int ret;

	ret = bcm5334x_mem_read(sw, BLK_IPIPE, PORT_TAB + port, pt, 8);
	if (ret)
		return ret;
	bcm5334x_field_set(pt, lsb, width, val);
	return bcm5334x_mem_write(sw, BLK_IPIPE, PORT_TAB + port, pt, 8);
}

static int bcm5334x_mem_set(struct bcm5334x *sw, int blk, u32 addr,
			    const u32 *e, int n)
{
	u32 now[8] = { };
	int ret;

	ret = bcm5334x_mem_write(sw, blk, addr, e, n);
	if (!ret)
		ret = bcm5334x_mem_read(sw, blk, addr, now, n);
	dev_dbg(&sw->pdev->dev, "blk %2d mem %#010x: wrote %*ph, read back %*ph%s\n",
		 blk, addr, n * 4, e, n * 4, now,
		 ret ? " (failed)" : (memcmp(e, now, n * 4) ? " (differs)" : ""));
	return ret;
}

/* Write a register; debug log with old value, new value and read back */
static int bcm5334x_reg_set(struct bcm5334x *sw, int blk, u32 addr, u32 val)
{
	u32 old = 0, now = 0;
	int ret;

	ret = bcm5334x_reg_read(sw, blk, addr, &old);
	if (!ret)
		ret = bcm5334x_reg_write(sw, blk, addr, val);
	if (!ret)
		ret = bcm5334x_reg_read(sw, blk, addr, &now);
	dev_dbg(&sw->pdev->dev, "blk %2d %#010x: %#010x -> %#010x, read back %#010x%s\n",
		 blk, addr, old, val, now, ret ? " (failed)" : "");
	return ret;
}

static int bcm5334x_reg_setbits(struct bcm5334x *sw, int blk, u32 addr, u32 bits)
{
	u32 v;
	int ret;

	ret = bcm5334x_reg_read(sw, blk, addr, &v);
	if (ret)
		return ret;
	return bcm5334x_reg_set(sw, blk, addr, v | bits);
}

/*
 * Bulk writes (many ports/COS): each one read back; only mismatches are
 * logged, plus a summary
 */
struct bcm5334x_bulk {
	int writes;
	int bad;
};

static void bcm5334x_bulk_reg_mask(struct bcm5334x *sw, struct bcm5334x_bulk *b,
				   int blk, u32 addr, u32 val, u32 mask)
{
	u32 now = 0;
	int ret;

	ret = bcm5334x_reg_write(sw, blk, addr, val);
	if (!ret)
		ret = bcm5334x_reg_read(sw, blk, addr, &now);
	b->writes++;
	if (ret || (now & mask) != val) {
		b->bad++;
		dev_dbg(&sw->pdev->dev, "blk %2d %#010x: wrote %#010x, read back %#010x%s\n",
			 blk, addr, val, now, ret ? " (failed)" : "");
	}
}

static void bcm5334x_bulk_reg(struct bcm5334x *sw, struct bcm5334x_bulk *b,
			      int blk, u32 addr, u32 val)
{
	bcm5334x_bulk_reg_mask(sw, b, blk, addr, val, ~0);
}

static void bcm5334x_bulk_mem(struct bcm5334x *sw, struct bcm5334x_bulk *b,
			      int blk, u32 addr, u32 val)
{
	u32 now = 0;
	int ret;

	ret = bcm5334x_mem_write(sw, blk, addr, &val, 1);
	if (!ret)
		ret = bcm5334x_mem_read(sw, blk, addr, &now, 1);
	b->writes++;
	if (ret || now != val) {
		b->bad++;
		dev_dbg(&sw->pdev->dev, "blk %2d mem %#010x: wrote %#010x, read back %#010x%s\n",
			 blk, addr, val, now, ret ? " (failed)" : "");
	}
}

static bool bcm5334x_port_valid(int port)
{
	return port == 0 || (port >= 2 && port < NUM_PORTS);
}

/* Wait up to 50 ms for a bit of a register to be set */
static int bcm5334x_reg_poll(struct bcm5334x *sw, int blk, u32 addr, u32 bit,
			     u32 *val)
{
	int i, ret;

	for (i = 0; i < 50; i++) {
		ret = bcm5334x_reg_read(sw, blk, addr, val);
		if (ret || (*val & bit))
			return ret;
		usleep_range(1000, 2000);
	}
	return -ETIMEDOUT;
}

/* SBUS ring map, port blocks and QGPHYs out of reset */
/* all blocks of the switch in reset (the power-on state): nothing forwards */
static int bcm5334x_quiesce(struct bcm5334x *sw)
{
	int ret;

	ret = bcm5334x_reg_write(sw, BLK_TOP, TOP_SOFT_RESET_REG, 0);
	if (!ret)
		ret = bcm5334x_reg_write(sw, BLK_TOP, TOP_SOFT_RESET_REG_2, 0);
	msleep(10);
	if (ret)
		dev_crit(&sw->pdev->dev, "switch not put into reset: %d\n", ret);
	return ret;
}

static int bcm5334x_reset_ports(struct bcm5334x *sw)
{
	int i, ret;

	for (i = 0; i < sw->chip->ring_map_len; i++)
		writel(sw->chip->ring_map[i], sw->cmic + CMIC_SBUS_RING_MAP(i));

	/*
	 * Whatever ran before (a driver reload without a reset of the chip),
	 * every block goes into reset first, as after power-on: no port
	 * forwards while the tables are rebuilt.
	 */
	ret = bcm5334x_quiesce(sw);
	if (ret)
		return ret;
	ret = bcm5334x_reg_setbits(sw, BLK_TOP, TOP_SOFT_RESET_REG,
				   TOP_PORT_BLOCKS_RST_L);
	msleep(10);
	return ret;
}

/* time sync, SBUS timeout, IP/EP/MMU out of reset */
static int bcm5334x_reset_core(struct bcm5334x *sw)
{
	int ret;

	ret = bcm5334x_reg_setbits(sw, BLK_TOP, TOP_SOFT_RESET_REG,
				   TOP_TS_RST_L | TOP_SPARE_RST_L);
	if (!ret)
		ret = bcm5334x_reg_setbits(sw, BLK_TOP, TOP_SOFT_RESET_REG_2,
					   TOP_TS_PLL_RST_L);
	if (!ret)
		ret = bcm5334x_reg_setbits(sw, BLK_TOP, TOP_SOFT_RESET_REG_2,
					   TOP_TS_PLL_POST_RST_L);
	msleep(10);
	if (ret)
		return ret;

	writel(0x7d0, sw->cmic + CMIC_SBUS_TIMEOUT);
	dev_dbg(&sw->pdev->dev, "CMIC_SBUS_TIMEOUT -> 0x7d0, read back %#x\n",
		 readl(sw->cmic + CMIC_SBUS_TIMEOUT));

	/*
	 * IP and MMU out of reset first; the MMU port mapping and the
	 * MMU arbiter TDM before the EP leaves reset, since the EP makes its
	 * first cell requests to the MMU then (with the reset mapping 0x3f
	 * they go unanswered and the MMU never grants)
	 */
	ret = bcm5334x_reg_setbits(sw, BLK_TOP, TOP_SOFT_RESET_REG,
				   TOP_IP_RST_L | TOP_MMU_RST_L);
	msleep(10);
	if (ret)
		return ret;
	{
		struct bcm5334x_bulk b = { };
		int port, i, n = sw->chip->tdm_len;

		for (port = 0; port < NUM_PORTS; port++)
			if (bcm5334x_port_valid(port))
				bcm5334x_bulk_reg(sw, &b, BLK_MMU,
						  MMU_LOG_TO_PHY_PORT_MAPPING | port, port);
		for (i = 0; i < n; i++)
			bcm5334x_bulk_mem(sw, &b, BLK_MMU, MMU_ARB_TDM_TABLE + i,
					  sw->chip->tdm[i] |
					  (i == n - 1 ? MMU_TDM_WRAP_EN : 0));
		dev_dbg(&sw->pdev->dev, "mmu before ep reset release: %d writes, %d bad\n",
			 b.writes, b.bad);
	}
	ret = bcm5334x_reg_setbits(sw, BLK_TOP, TOP_SOFT_RESET_REG, TOP_EP_RST_L);
	msleep(10);
	return ret;
}

/* hardware clear of the IPIPE and EPIPE memories */
static int bcm5334x_clear_pipes(struct bcm5334x *sw)
{
	u32 ing = 0, egr = 0;
	int ret;

	ret = bcm5334x_reg_set(sw, BLK_IPIPE, ING_HW_RESET_CONTROL_1, 0);
	if (!ret)
		ret = bcm5334x_reg_set(sw, BLK_IPIPE, ING_HW_RESET_CONTROL_2,
				       HW_RESET_ALL | HW_RESET_VALID |
				       FIELD_PREP(HW_RESET_COUNT, 0x8000));
	if (!ret)
		ret = bcm5334x_reg_set(sw, BLK_EPIPE, EGR_HW_RESET_CONTROL_0, 0);
	if (!ret)
		ret = bcm5334x_reg_set(sw, BLK_EPIPE, EGR_HW_RESET_CONTROL_1,
				       HW_RESET_ALL | HW_RESET_VALID |
				       FIELD_PREP(HW_RESET_COUNT, 0x4000));
	if (ret)
		return ret;

	ret = bcm5334x_reg_poll(sw, BLK_IPIPE, ING_HW_RESET_CONTROL_2,
				HW_RESET_DONE, &ing);
	if (!ret)
		ret = bcm5334x_reg_poll(sw, BLK_EPIPE, EGR_HW_RESET_CONTROL_1,
					HW_RESET_DONE, &egr);
	dev_dbg(&sw->pdev->dev, "pipe clear: ING %#x EGR %#x%s\n", ing, egr,
		 ret ? " (timeout)" : "");
	if (ret)
		return ret;

	ret = bcm5334x_reg_set(sw, BLK_IPIPE, ING_HW_RESET_CONTROL_2, 0);
	if (!ret)
		ret = bcm5334x_reg_set(sw, BLK_EPIPE, EGR_HW_RESET_CONTROL_1, 0);
	return ret;
}

/* XLPORT (ports 26-29, TSC4_0 SerDes to the B50220 PHYs) */
#define XLPORT_MODE_REG		0x02020a00
#define XLPORT_ENABLE_REG	0x02020b00
#define XLPORT_SOFT_RESET	0x02020c00
#define XLPORT_MIB_RESET	0x02022c00
#define XLPORT_MAC_CONTROL	0x02021000
#define  XMAC0_RESET		BIT(0)
#define XLPORT_XGXS0_CTRL_REG	0x02021400
#define  XGXS_RSTB_PLL		BIT(1)
#define  XGXS_RSTB_HW		BIT(2)
#define  XGXS_RSTB_REFCLK	BIT(3)
#define  XGXS_REFIN_EN		BIT(5)
#define  XGXS_PWRDWN		BIT(6)
#define  XGXS_IDDQ		BIT(8)
#define TSC_BUS			1	/* internal bus 1, address 1 (port 26) */

/*
 * XLPORT0 and its TSC out of reset (LCPLL reference), quad mode with all
 * four ports enabled. The MACs stay off until the zones are set up.
 */
static int bcm5334x_setup_xlport(struct bcm5334x *sw)
{
	int blk = BLK_XLPORT(0);
	u32 v = 0;
	int ret;

	ret = bcm5334x_reg_read(sw, blk, XLPORT_XGXS0_CTRL_REG, &v);
	if (ret)
		return ret;
	v = (v | XGXS_REFIN_EN) & ~(XGXS_PWRDWN | XGXS_IDDQ);
	ret = bcm5334x_reg_set(sw, blk, XLPORT_XGXS0_CTRL_REG, v);
	usleep_range(1100, 2000);
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, XLPORT_XGXS0_CTRL_REG, v & ~XGXS_RSTB_HW);
	usleep_range(11100, 12000);
	v |= XGXS_RSTB_HW;
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, XLPORT_XGXS0_CTRL_REG, v);
	usleep_range(1100, 2000);
	v |= XGXS_RSTB_REFCLK;
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, XLPORT_XGXS0_CTRL_REG, v);
	v |= XGXS_RSTB_PLL;
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, XLPORT_XGXS0_CTRL_REG, v);
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, XLPORT_MAC_CONTROL, XMAC0_RESET);
	udelay(10);
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, XLPORT_MAC_CONTROL, 0);
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, XLPORT_SOFT_RESET, 0xf);
	if (!ret)	/* XPORT0 core and PHY port mode quad (0) */
		ret = bcm5334x_reg_set(sw, blk, XLPORT_MODE_REG, 0);
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, XLPORT_SOFT_RESET, 0);
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, XLPORT_ENABLE_REG, 0xf);
	/* MIB counters live in memory: clear them */
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, XLPORT_MIB_RESET, 0xf);
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, XLPORT_MIB_RESET, 0);
	return ret;
}

/*
 * TSC4 SerDes of ports 26-29. A register is a 16-bit
 * address; it is reached over clause 22 at internal bus 1, address
 * 1 + lane: the AER (block 0xffd0, register 0x1e) selects the lane
 * (0-3, 6 = broadcast), register 0x1f the block (address & 0xfff0), and
 * registers 0x00-0x0f / 0x10-0x1f the low nibble (bit 15 of the address
 * selects the upper half).
 */
#define TSC_AER_BCST		6
#define TSC_PLL_STATUS		0x9010
#define  TSC_PLLSEQPASS		BIT(11)
#define TSC_PMD_LIVE		0xc150	/* per lane: bit 3 PMD lock, bit 0 signal ok */
#define TSC_PCS_LIVE		0xc154	/* per lane: bit 1 link, bit 0 sync */
#define  TSC_PCS_LINK		BIT(1)

static int __bcm5334x_tsc(struct bcm5334x *sw, int lane, int aer, u16 addr,
			  bool write, u16 val)
{
	int phy = 1 + lane;
	int reg = (addr & 0xf) | ((addr & 0x8000) ? 0x10 : 0);
	int ret;

	ret = bcm5334x_miim(sw, true, TSC_BUS, phy, SERDES_BLOCK, true,
			    SERDES_AER_BLOCK);
	if (!ret)
		ret = bcm5334x_miim(sw, true, TSC_BUS, phy, SERDES_AER, true, aer);
	if (!ret)
		ret = bcm5334x_miim(sw, true, TSC_BUS, phy, SERDES_BLOCK, true,
				    addr & 0xfff0);
	if (!ret)
		ret = bcm5334x_miim(sw, true, TSC_BUS, phy, reg, write, val);
	return ret;
}

/*
 * The three selections and the access of one TSC register in one go: the
 * link of the SFP+ cages is polled while the rest of the driver reaches
 * the TSC too.
 */
static int bcm5334x_tsc(struct bcm5334x *sw, int lane, int aer, u16 addr,
			bool write, u16 val)
{
	int ret;

	mutex_lock(&sw->tsc_lock);
	ret = __bcm5334x_tsc(sw, lane, aer, addr, write, val);
	mutex_unlock(&sw->tsc_lock);
	return ret;
}

/*
 * One step of the TSC set-up: read-modify-write of addr (mask 0xffff:
 * plain write). TSC_OP_BCST writes all four lanes; the old value is read
 * from the lane itself (lane 0 for broadcast).
 */
#define TSC_OP_BCST	BIT(0)
#define TSC_OP_SLEEP	BIT(1)	/* sleep val microseconds, no access */
#define TSC_OP_POLL	BIT(2)	/* wait until (addr & mask) == val */

struct bcm5334x_tsc_op {
	u8 flags;
	u16 addr, val, mask;
};

#define TB(a, v, m)	{ TSC_OP_BCST, a, v, m }
#define TL(a, v, m)	{ 0, a, v, m }
#define TSLEEP(us)	{ TSC_OP_SLEEP, 0, us, 0 }

/* SET_PORT_MODE (0x9000 15:8): refclk 156.25 MHz and PLL divider */
#define TSC_PLLDIV_40		0x7200
#define TSC_PLLDIV_66		0x7a00

/*
 * Core set-up of the TSC through lane 0: forced speed, no microcode,
 * reference clock 156.25 MHz, PLL divider 40 for 1G SGMII. Each entry
 * changes only the bits under its mask.
 */
static const struct bcm5334x_tsc_op bcm5334x_tsc_core[] = {
	TB(0x9003, 0xe4e4, 0xffff),	/* LANE_SWAP: none */
	TL(0xc017, 0x8000, 0x8000),	/* lane 0 TX electrical idle */
	TB(0x9001, 0x0000, 0x0080),	/* MISC_CONTROL: enable PLL */
	TB(0x9002, 0x0010, 0x0010),	/* enable power timer */
	TB(0x9002, 0x0000, 0xff00),	/* POWER_CONTROL: all lanes on */
	TSLEEP(1000),
	TB(0xc21e, 0x0800, 0x0800),	/* rxSeqStart_AN_disable */
	TB(0xf014, 0x22a6, 0xffff),	/* temperature default */
	TB(0x9001, 0xff00, 0xff00),	/* tx/rx analog reset, all lanes */
	TB(0xc21e, 0x8000, 0x8000),	/* DSC state machine hold */
	TSLEEP(1000),
	TL(0x9000, 0x0000, 0x0080),	/* PLL sequencer stop */
	TB(0x9000, 0x6000, 0xe000),	/* refclk 156.25 MHz */
	TSLEEP(2000),
	TB(0x909a, 0x0000, 0x0020),	/* LFCK bypass off */
	TB(0x9012, 0x0100, 0xff00),	/* CORE_RESET: SW defaults */
	TB(0x9253, 0x10ed, 0xffff),
	TB(0x9250, 0x0350, 0xffff),
	TB(0x9251, 0x0350, 0xffff),
	TB(0x9254, 0x1a10, 0xffff),
	TB(0x9255, 0x14d4, 0xffff),
	TB(0x925c, 0x07d0, 0xffff),
	TB(0x9257, 0x8236, 0xffff),
	TB(0x9258, 0x1a10, 0xffff),
	TB(0x9259, 0x029a, 0xffff),
	TB(0x9256, 0x0350, 0xffff),
	TB(0x925a, 0x8236, 0xffff),
	TB(0x925b, 0x01fe, 0xffff),
	TB(0xc031, 0x0808, 0x0808),
	TB(0x9248, 0x0ee0, 0xffff),	/* credit table address (HR2) */
	TB(0xc253, 0x3f00, 0x3f00),	/* TX taps KX/OS/BR/KR/2p5 */
	TB(0x9111, 0x03f0, 0x7fff),
	TB(0x9112, 0x5a54, 0x7fff),
	TB(0xc110, 0x5a54, 0x7fff),
	TB(0x9113, 0x03f0, 0x7fff),
	TB(0xc017, 0x0600, 0x0f00),	/* TX amplitude (idriver 6) */
	TB(0x9000, 0x0000, 0x0078),	/* port mode select: quad */
	TB(0x9000, TSC_PLLDIV_40, 0xff00),	/* SET_PORT_MODE: plldiv 40 */
	TSLEEP(1000),
	TB(0xc100, 0x0000, 0xffff),	/* PORT_CLEAN_UP: credits */
	TB(0xc104, 0x0000, 0xffff),
	TL(0x9000, 0x0080, 0x0080),	/* PLL sequencer start */
	{ TSC_OP_POLL, TSC_PLL_STATUS, TSC_PLLSEQPASS, TSC_PLLSEQPASS },
};

/*
 * Per-lane set-up for one 1G SGMII port, forced speed. The analog reset
 * release of 0x9001 is done separately (one bit pair per lane).
 */
static const struct bcm5334x_tsc_op bcm5334x_tsc_lane[] = {
	TL(0xc021, 0x0000, 0x8000),	/* RX polarity: no flip */
	TL(0xc011, 0x0000, 0x0020),	/* TX polarity: no flip */
	TL(0xc104, 0x0000, 0x4000),	/* CREDIT_CONTROL off */
	TL(0xc100, 0x0000, 0x4000),
	TL(0xc113, 0x0000, 0x0001),	/* TX_LANE_CONTROL */
	TL(0xc113, 0x0000, 0x0002),
	TL(0xc137, 0x0000, 0x0001),	/* RX path off */
	TL(0x9000, 0x0000, 0x0078),	/* SET_SPD_INTF 1G SGMII */
	TL(0xc254, 0x0200, 0x3f00),	/* actual speed 1000M */
	TL(0xc260, 0x0000, 0xffff),	/* firmware mode 0 */
	TL(0xc100, 0x0019, 0x3fff),	/* CREDIT_SET */
	TL(0xc101, 0x8200, 0xffff),
	TL(0xc102, 0x0040, 0x3fff),
	TL(0xc103, 0x0018, 0x1fff),
	TL(0xc104, 0x0000, 0xbfff),
	TL(0xc105, 0x0000, 0x1fff),
	TL(0xc100, 0x0000, 0x8000),
	TL(0xc111, 0x000c, 0x1e1c),	/* ENCODE_SET */
	TL(0xc113, 0x0000, 0xc000),
	TL(0xc114, 0x0004, 0x0004),
	TL(0xa003, 0x0002, 0x00ff),
	TL(0xc130, 0x2cb0, 0xfffa),	/* DECODE_SET */
	TL(0xc136, 0x0001, 0x0007),
	TL(0xc134, 0x0003, 0xbe07),
	TL(0xc137, 0x002a, 0x007a),
	TL(0xa023, 0x0400, 0x0400),
	TL(0xc253, 0x0080, 0x00f0),
	TL(0xc113, 0x01c0, 0x01c0),
	TL(0xc134, 0x0070, 0x0070),
	TL(0xa001, 0x0070, 0x0070),
	TL(0xa024, 0x010c, 0x010c),
	TL(0xa002, 0x0070, 0x0070),
	TL(0xa024, 0x0203, 0x0203),
};

/* Tail per lane: DSC start, RX path on, TX out of electrical idle */
static const struct bcm5334x_tsc_op bcm5334x_tsc_lane_up[] = {
	TL(0xc21e, 0x0000, 0x8000),	/* DSC state machine run */
	TSLEEP(1000),
	TL(0xc137, 0x0001, 0x0001),	/* RX path on */
	TL(0xc138, 0x0000, 0x0006),	/* RX signal detect: normal */
	TL(0xc01a, 0x0000, 0x0001),	/* ANATX input enabled */
	TL(0xc017, 0x0000, 0x8000),	/* TX electrical idle off */
	TSLEEP(1000),
	/* lane enabled: TX lane and credits on */
	TL(0xc113, 0x0002, 0x0002),	/* TX_LANE_CONTROL: lane out of reset */
	TL(0xc113, 0x0001, 0x0001),	/* TX lane enabled */
	TL(0xc100, 0x4000, 0x4000),	/* CREDIT_CONTROL: credits on */
};

static int bcm5334x_tsc_run(struct bcm5334x *sw, int lane,
			    const struct bcm5334x_tsc_op *op, int n)
{
	struct device *dev = &sw->pdev->dev;
	int i, old, now, ret;

	for (i = 0; i < n; i++, op++) {
		int aer = (op->flags & TSC_OP_BCST) ? TSC_AER_BCST : lane;
		int rd = (op->flags & TSC_OP_BCST) ? 0 : lane;
		u16 nv;

		if (op->flags & TSC_OP_SLEEP) {
			usleep_range(op->val, op->val + 500);
			continue;
		}
		if (op->flags & TSC_OP_POLL) {
			unsigned long end = jiffies + msecs_to_jiffies(500);

			do {
				now = bcm5334x_tsc(sw, lane, rd, op->addr, false, 0);
				if (now < 0 || (now & op->mask) == op->val)
					break;
				usleep_range(1000, 2000);
			} while (time_before(jiffies, end));
			dev_dbg(dev, "tsc lane %d poll %#06x: %#06x%s\n", lane,
				 op->addr, now,
				 now >= 0 && (now & op->mask) == op->val ? "" : " (timeout)");
			if (now < 0)
				return now;
			continue;
		}
		old = 0;
		if (op->mask != 0xffff) {
			old = bcm5334x_tsc(sw, lane, rd, op->addr, false, 0);
			if (old < 0)
				return old;
		}
		nv = (old & ~op->mask) | (op->val & op->mask);
		ret = bcm5334x_tsc(sw, lane, aer, op->addr, true, nv);
		now = bcm5334x_tsc(sw, lane, rd, op->addr, false, 0);
		dev_dbg(dev, "tsc aer %d %#06x: %#06x -> %#06x, read back %#06x%s\n",
			 aer, op->addr, old, nv, now, ret ? " (failed)" : "");
		if (ret)
			return ret;
	}
	return 0;
}

/*
 * TSC4_0 for ports 26-29 as 1G SGMII towards the B50220 PHYs, without
 * microcode. The MACs stay off until the zones are set up.
 */
static int bcm5334x_setup_tsc(struct bcm5334x *sw)
{
	int lane, ret;

	ret = bcm5334x_tsc_run(sw, 0, bcm5334x_tsc_core,
			       ARRAY_SIZE(bcm5334x_tsc_core));
	for (lane = 0; lane < 4 && !ret; lane++) {
		/* MAIN0_RESET: release tx/rx analog reset of this lane */
		const struct bcm5334x_tsc_op rel = TL(0x9001, 0x0000,
						      0x1100 << lane);

		ret = bcm5334x_tsc_run(sw, lane, bcm5334x_tsc_lane,
				       ARRAY_SIZE(bcm5334x_tsc_lane));
		if (!ret)
			ret = bcm5334x_tsc_run(sw, lane, &rel, 1);
		if (!ret)
			ret = bcm5334x_tsc_run(sw, lane, bcm5334x_tsc_lane_up,
					       ARRAY_SIZE(bcm5334x_tsc_lane_up));
	}
	msleep(100);
	return ret;
}

/*
 * Per-lane set-up for one 10G XFI port (64b/66b, forced speed, no
 * microcode), the vendor values of the 10G XFI interface: actual speed
 * 10G XFI (27), credits of the XFI branch, clause 49 encoder and
 * scrambler, clause 49 decoder with block sync, clause 36 off,
 * oversampling off. The 1000BASE-X digital block (0xa0xx) is left alone.
 */
static const struct bcm5334x_tsc_op bcm5334x_tsc_lane_xfi[] = {
	TL(0xc021, 0x0000, 0x8000),	/* RX polarity: no flip */
	TL(0xc011, 0x0000, 0x0020),	/* TX polarity: no flip */
	TL(0xc104, 0x0000, 0x4000),	/* CREDIT_CONTROL off */
	TL(0xc100, 0x0000, 0x4000),
	TL(0xc113, 0x0000, 0x0001),	/* TX_LANE_CONTROL */
	TL(0xc113, 0x0000, 0x0002),
	TL(0xc137, 0x0000, 0x0001),	/* RX path off */
	TL(0x9000, 0x0000, 0x0078),	/* port mode: quad */
	TL(0xc254, 0x1b00, 0x3f00),	/* actual speed 10G XFI */
	TL(0xc260, 0x0000, 0xffff),	/* firmware mode 0 */
	TL(0xc100, 0x0021, 0x3fff),	/* CREDIT_SET: clockcnt0 */
	TL(0xc101, 0x8400, 0xffff),	/* clockcnt1 */
	TL(0xc102, 0x0040, 0x3fff),	/* loopcnt0 1 */
	TL(0xc103, 0x0004, 0x1fff),	/* MAC credit 4 */
	TL(0xc104, 0x0000, 0xbfff),
	TL(0xc105, 0x0000, 0x1fff),
	TL(0xc100, 0x0000, 0x8000),
	TL(0xc111, 0x0014, 0x1e1c),	/* ENCODE: clause 49 64b/66b */
	TL(0xc113, 0xc000, 0xc000),	/* scrambler 64b/66b */
	TL(0xc114, 0x0000, 0x0004),	/* packet misalign check on */
	TL(0xc130, 0x0820, 0xfffa),	/* DECODE: clause 49 */
	TL(0xc136, 0x0000, 0x0007),	/* clause 36 off */
	TL(0xc134, 0x2001, 0xbe07),	/* block sync 64b/66b */
	TL(0xc137, 0x0002, 0x007a),	/* oversampling off */
	TL(0xc253, 0x0080, 0x00f0),
	TL(0xc113, 0x01c0, 0x01c0),
	TL(0xc134, 0x0070, 0x0070),	/* clause 49 LI/LF/RF on */
};

/* clause 74 FEC of a lane (xl_fec): FEC_ENABLE, then block sync mode 4 */
static const struct bcm5334x_tsc_op bcm5334x_tsc_lane_fec[] = {
	TL(0xc113, 0x0400, 0x0400),	/* TX_LANE_CONTROL: FEC_ENABLE */
	TL(0xc134, 0x0004, 0x0007),	/* BLOCK_SYNC_MODE 4: FEC */
};

/*
 * Change the value of the one entry of <op> (<n> entries) at <addr> with
 * <mask>: 0 when found once, -EINVAL otherwise
 */
static int bcm5334x_tsc_patch(struct bcm5334x_tsc_op *op, int n, u16 addr,
			      u16 mask, u16 val)
{
	int i, found = 0;

	for (i = 0; i < n; i++)
		if (op[i].addr == addr && op[i].mask == mask &&
		    !(op[i].flags & (TSC_OP_SLEEP | TSC_OP_POLL))) {
			op[i].val = val;
			found++;
		}
	return found == 1 ? 0 : -EINVAL;
}

/* xl_lane_swap as written: 0 is the identity */
static u16 bcm5334x_xl_swap(void)
{
	return xl_lane_swap & 0xffff ? xl_lane_swap & 0xffff : 0xe4e4;
}

/* RX and TX polarity words of lane <lane> (xl_pol) */
static u16 bcm5334x_xl_rxpol(int lane)
{
	return xl_pol & BIT(lane) ? 0x8000 : 0;
}

static u16 bcm5334x_xl_txpol(int lane)
{
	return xl_pol & BIT(4 + lane) ? 0x0020 : 0;
}

/*
 * TSC4_0 for the XL ports of <lanes> (bit n = port 26 + n) as 10G XFI:
 * the core table with PLL divider 66 (10.3125 GBd, shared by the four
 * lanes) and the LANE_SWAP word of xl_lane_swap, then each chosen lane as
 * in bcm5334x_setup_tsc(), with the polarity of xl_pol and, on the lanes
 * of xl_fec, the clause 74 FEC; the polarity of xl_pol is also written on
 * the lanes not chosen. Volatile.
 */
static int bcm5334x_setup_tsc_xfi(struct bcm5334x *sw, unsigned int lanes)
{
	struct bcm5334x_tsc_op *core, *lt;
	int lane, i, ret, n = 0;

	core = kmemdup(bcm5334x_tsc_core, sizeof(bcm5334x_tsc_core), GFP_KERNEL);
	if (!core)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(bcm5334x_tsc_core); i++)
		if (core[i].addr == 0x9000 && core[i].mask == 0xff00 &&
		    core[i].val == TSC_PLLDIV_40) {
			core[i].val = TSC_PLLDIV_66;
			n++;
		}
	ret = n == 1 ? bcm5334x_tsc_patch(core, ARRAY_SIZE(bcm5334x_tsc_core),
					  0x9003, 0xffff, bcm5334x_xl_swap()) : -EINVAL;
	if (!ret)
		ret = bcm5334x_tsc_run(sw, 0, core, ARRAY_SIZE(bcm5334x_tsc_core));
	kfree(core);
	if (ret)
		return ret;
	lt = kmemdup(bcm5334x_tsc_lane_xfi, sizeof(bcm5334x_tsc_lane_xfi), GFP_KERNEL);
	if (!lt)
		return -ENOMEM;
	for (lane = 0; lane < 4 && !ret; lane++) {
		const struct bcm5334x_tsc_op rel = TL(0x9001, 0x0000,
						      0x1100 << lane);
		const struct bcm5334x_tsc_op pol[] = {
			TL(0xc021, bcm5334x_xl_rxpol(lane), 0x8000),
			TL(0xc011, bcm5334x_xl_txpol(lane), 0x0020),
		};

		if (!(lanes & BIT(lane))) {
			ret = bcm5334x_tsc_run(sw, lane, pol, ARRAY_SIZE(pol));
			continue;
		}
		ret = bcm5334x_tsc_patch(lt, ARRAY_SIZE(bcm5334x_tsc_lane_xfi),
					 0xc021, 0x8000, bcm5334x_xl_rxpol(lane));
		if (!ret)
			ret = bcm5334x_tsc_patch(lt, ARRAY_SIZE(bcm5334x_tsc_lane_xfi),
						 0xc011, 0x0020, bcm5334x_xl_txpol(lane));
		if (!ret)
			ret = bcm5334x_tsc_run(sw, lane, lt,
					       ARRAY_SIZE(bcm5334x_tsc_lane_xfi));
		if (!ret && (xl_fec & BIT(lane)))
			ret = bcm5334x_tsc_run(sw, lane, bcm5334x_tsc_lane_fec,
					       ARRAY_SIZE(bcm5334x_tsc_lane_fec));
		if (!ret)
			ret = bcm5334x_tsc_run(sw, lane, &rel, 1);
		if (!ret)
			ret = bcm5334x_tsc_run(sw, lane, bcm5334x_tsc_lane_up,
					       ARRAY_SIZE(bcm5334x_tsc_lane_up));
	}
	kfree(lt);
	msleep(100);
	return ret;
}

/*
 * B50220 of ports 26-29 (external bus 1, addresses 31, 0, 15, 16), board
 * setting: expansion register 0x7e = 0 (RDB access), then RDB
 * read-modify-writes (value/mask). The first one only on ports 26/27;
 * the LED set-up (spare control 0x012: link speed LED mode; LED control
 * 0x019) on all four, else the link LED of the automedium ports 28/29
 * stays dark at 1000 Mb/s.
 */
static int bcm5334x_setup_b50220(struct bcm5334x *sw)
{
	static const u8 addr[] = { 31, 0, 15, 16 };
	static const struct { u16 reg, val, mask; } rdb[] = {
		{ 0x000, 0x0000, 0x0020 },
		{ 0x012, 0x0004, 0x0005 },
		{ 0x019, 0x0008, 0x011b },
	};
	struct device *dev = &sw->pdev->dev;
	int i, j, ret;

	for (i = 0; i < ARRAY_SIZE(addr); i++) {
		int a = addr[i];

		ret = bcm5334x_miim(sw, false, 1, a, 0x17, true, 0x0f7e);
		if (!ret)
			ret = bcm5334x_miim(sw, false, 1, a, 0x15, true, 0x0000);
		if (ret)
			return ret;
		for (j = a == 15 || a == 16 ? 1 : 0; j < ARRAY_SIZE(rdb); j++) {
			int old, now;
			u16 nv;

			ret = bcm5334x_miim(sw, false, 1, a, 0x1e, true, rdb[j].reg);
			old = ret ? ret : bcm5334x_miim(sw, false, 1, a, 0x1f, false, 0);
			if (old < 0)
				return old;
			nv = (old & ~rdb[j].mask) | rdb[j].val;
			ret = bcm5334x_miim(sw, false, 1, a, 0x1f, true, nv);
			bcm5334x_miim(sw, false, 1, a, 0x1e, true, rdb[j].reg);
			now = bcm5334x_miim(sw, false, 1, a, 0x1f, false, 0);
			dev_dbg(dev, "b50220 ext addr %d rdb %#05x: %#06x -> %#06x, read back %#06x%s\n",
				 a, rdb[j].reg, old, nv, now, ret ? " (failed)" : "");
			if (ret)
				return ret;
		}
	}
	return 0;
}

/* 1:1 port mapping, egress enable, GPORT blocks */
static int bcm5334x_setup_ports(struct bcm5334x *sw)
{
	struct bcm5334x_bulk b = { };
	int port, i, ret;

	for (port = 0; port < NUM_PHYS_PORTS; port++)
		bcm5334x_bulk_mem(sw, &b, BLK_IPIPE, ING_PHYS_TO_LOGIC_MAP + port,
				  bcm5334x_port_valid(port) ? port : INVALID_LOGIC_PORT);
	for (port = 0; port < NUM_PORTS; port++) {
		bcm5334x_bulk_reg(sw, &b, BLK_EPIPE, EGR_LOGIC_TO_PHYS_MAP | port,
				  bcm5334x_port_valid(port) ? port : INVALID_PHYS_PORT);
		if (!bcm5334x_port_valid(port))
			continue;
		bcm5334x_bulk_mem(sw, &b, BLK_EPIPE, EGR_ENABLE + port,
				  EGR_PRT_ENABLE);
		bcm5334x_bulk_reg(sw, &b, BLK_EPIPE, EGR_VLAN_CONTROL_1 | port,
				  REMARK_OUTER_DOT1P);
		/*
		 * MMU logical to physical port: the
		 * reset value 0x3f is no port, and the MMU never hands a
		 * queued frame to the egress pipeline
		 */
		bcm5334x_bulk_reg(sw, &b, BLK_MMU, MMU_LOG_TO_PHY_PORT_MAPPING | port,
				  port);
	}
	dev_dbg(&sw->pdev->dev, "port mapping: %d writes, %d bad\n", b.writes, b.bad);
	if (b.bad)
		return -EIO;

	for (i = 0; i < 3; i++) {
		ret = bcm5334x_reg_set(sw, BLK_GPORT(i), GPORT_CONFIG,
				       GPORT_EN | GPORT_CLR_CNT);
		if (!ret)
			ret = bcm5334x_reg_set(sw, BLK_GPORT(i), GPORT_CONFIG, GPORT_EN);
		if (ret)
			return ret;
	}
	return 0;
}

/* TDM calendar of the ingress arbiter and of the MMU arbiter */
static int bcm5334x_setup_tdm(struct bcm5334x *sw, struct bcm5334x_bulk *b)
{
	int n = sw->chip->tdm_len;
	int i, ret;
	u32 v;

	ret = bcm5334x_reg_read(sw, BLK_IPIPE, IARB_TDM_CONTROL, &v);
	if (ret)
		return ret;
	v |= IARB_TDM_DISABLE;
	v = (v & ~IARB_TDM_WRAP_PTR) | FIELD_PREP(IARB_TDM_WRAP_PTR, 83);
	ret = bcm5334x_reg_set(sw, BLK_IPIPE, IARB_TDM_CONTROL, v);
	if (ret)
		return ret;
	for (i = 0; i < n; i++) {
		bcm5334x_bulk_mem(sw, b, BLK_IPIPE, IARB_TDM_TABLE + i,
				  sw->chip->tdm[i]);
		bcm5334x_bulk_mem(sw, b, BLK_MMU, MMU_ARB_TDM_TABLE + i,
				  sw->chip->tdm[i] |
				  (i == n - 1 ? MMU_TDM_WRAP_EN : 0));
	}
	return bcm5334x_reg_set(sw, BLK_IPIPE, IARB_TDM_CONTROL,
				FIELD_PREP(IARB_TDM_WRAP_PTR, n - 1));
}

/* TDM calendar and MMU thresholds */
static int bcm5334x_setup_mmu(struct bcm5334x *sw)
{
	struct bcm5334x_bulk b = { };
	int port, cos, ret;
	u32 v;

	ret = bcm5334x_setup_tdm(sw, &b);
	if (ret)
		return ret;

	ret = bcm5334x_reg_read(sw, BLK_MMU, MISCCONFIG, &v);
	if (!ret)
		ret = bcm5334x_reg_set(sw, BLK_MMU, MISCCONFIG,
				       (v & ~SKIDMARKER) | FIELD_PREP(SKIDMARKER, 3) |
				       METERING_CLK_EN);
	if (!ret)
		ret = bcm5334x_reg_set(sw, BLK_IPIPE, IP_TO_CMICM_CREDIT_TRANSFER,
				       CREDIT_TRANSFER_ENABLE |
				       FIELD_PREP(CREDIT_NUM, 32));
	if (ret)
		return ret;

	for (port = 0; port < NUM_PORTS; port++) {
		if (!bcm5334x_port_valid(port))
			continue;
		for (cos = 0; cos < 8; cos++) {
			u32 c = cos << 8 | port;
			u32 max = cos ? MMU_CELL_MAX_PRI_1_7 : MMU_CELL_MAX_PRI_0;

			bcm5334x_bulk_reg(sw, &b, BLK_MMU, HOLCOSPKTSETLIMIT + c,
					  MMU_XQ_LIMIT);
			bcm5334x_bulk_reg(sw, &b, BLK_MMU, HOLCOSPKTRESETLIMIT + c,
					  MMU_XQ_LIMIT - 4);
			bcm5334x_bulk_reg(sw, &b, BLK_MMU, HOLCOSMINXQCNT + c,
					  MMU_COS_MIN_XQS);
			bcm5334x_bulk_reg(sw, &b, BLK_MMU, LWMCOSCELLSETLIMIT + c,
					  LIMIT2(MMU_COS_MIN_CELLS, MMU_COS_MIN_CELLS));
			bcm5334x_bulk_reg(sw, &b, BLK_MMU, HOLCOSCELLMAXLIMIT + c,
					  LIMIT2(max, max - 12));
		}
		bcm5334x_bulk_reg(sw, &b, BLK_MMU, DYNXQCNTPORT | port,
				  MMU_DYN_XQ_PER_PORT);
		bcm5334x_bulk_reg(sw, &b, BLK_MMU, DYNRESETLIMPORT | port,
				  MMU_DYN_XQ_PER_PORT - 4);
		bcm5334x_bulk_reg(sw, &b, BLK_MMU, IBPDISCARDSETLIMIT | port,
				  MMU_TOTAL_CELLS - 1);
		bcm5334x_bulk_reg(sw, &b, BLK_MMU, DYNCELLLIMIT | port,
				  LIMIT2(MMU_DYN_CELL_LIMIT, MMU_DYN_CELL_LIMIT - 24));
		bcm5334x_bulk_reg(sw, &b, BLK_MMU, IBPPKTSETLIMIT | port,
				  MMU_COS_MIN_CELLS);
		bcm5334x_bulk_reg(sw, &b, BLK_MMU, IBPCELLSETLIMIT | port,
				  MMU_XOFF_CELL_LIMIT);
		/* not HiGig: E2EFC limits; PARITY (bit 29) is kept by hardware */
		bcm5334x_bulk_reg_mask(sw, &b, BLK_MMU, E2EFC_CNT_SET_LIMIT + (port << 8),
				       LIMIT2(80, 12), ~E2EFC_PARITY);
		bcm5334x_bulk_reg_mask(sw, &b, BLK_MMU, E2EFC_CNT_RESET_LIMIT + (port << 8),
				       LIMIT2(60, 9), ~E2EFC_PARITY);
		bcm5334x_bulk_reg_mask(sw, &b, BLK_MMU, E2EFC_CNT_DISC_LIMIT + (port << 8),
				       LIMIT2(9504, 1456), ~E2EFC_PARITY);
	}
	dev_dbg(&sw->pdev->dev, "TDM + MMU: %d writes, %d bad\n", b.writes, b.bad);

	ret = bcm5334x_reg_set(sw, BLK_MMU, TOTALDYNCELLSETLIMIT, MMU_TOTAL_DYN_CELLS);
	if (!ret)
		ret = bcm5334x_reg_set(sw, BLK_MMU, TOTALDYNCELLRESETLIMIT,
				       MMU_TOTAL_DYN_CELLS - 24);
	return ret ? ret : (b.bad ? -EIO : 0);
}

/*
 * The QGPHYs of the front ports: powered up with autonegotiation
 * on (all abilities left at their reset values), then the link state
 */
static int bcm5334x_setup_phys(struct bcm5334x *sw)
{
	struct device *dev = &sw->pdev->dev;
	int i, t, bmcr, bmsr, ret;

	for (i = 0; i < ARRAY_SIZE(bcm5334x_front); i++) {
		int phy = bcm5334x_front[i].phy;
		int id1 = bcm5334x_qgphy_read(sw, phy, MII_PHYSID1);
		int id2 = bcm5334x_qgphy_read(sw, phy, MII_PHYSID2);

		bmcr = bcm5334x_qgphy_read(sw, phy, MII_BMCR);
		bmsr = bcm5334x_qgphy_read(sw, phy, MII_BMSR);
		dev_dbg(dev, "%s: port %d phy %d id %04x:%04x bmcr %#06x bmsr %#06x adv %#06x ctrl1000 %#06x\n",
			 bcm5334x_front[i].name, bcm5334x_front[i].port, phy,
			 id1, id2, bmcr, bmsr,
			 bcm5334x_qgphy_read(sw, phy, MII_ADVERTISE),
			 bcm5334x_qgphy_read(sw, phy, MII_CTRL1000));
		if (bmcr < 0)
			return bmcr;
		if ((bmcr & (BMCR_PDOWN | BMCR_ISOLATE)) || !(bmcr & BMCR_ANENABLE)) {
			u16 val = (bmcr & ~(BMCR_PDOWN | BMCR_ISOLATE)) |
				  BMCR_ANENABLE | BMCR_ANRESTART;

			ret = bcm5334x_qgphy_write(sw, phy, MII_BMCR, val);
			dev_dbg(dev, "%s: bmcr %#06x -> %#06x, read back %#06x%s\n",
				 bcm5334x_front[i].name, bmcr, val,
				 bcm5334x_qgphy_read(sw, phy, MII_BMCR),
				 ret ? " (failed)" : "");
			if (ret)
				return ret;
		}
	}

	/* autonegotiation takes a few seconds */
	for (t = 0; t < 50; t++) {
		msleep(100);
		bmsr = bcm5334x_qgphy_read(sw, bcm5334x_front[0].phy, MII_BMSR);
		bmsr = bcm5334x_qgphy_read(sw, bcm5334x_front[0].phy, MII_BMSR);
		if (bmsr >= 0 && (bmsr & BMSR_LSTATUS))
			break;
	}
	for (i = 0; i < ARRAY_SIZE(bcm5334x_front); i++) {
		int phy = bcm5334x_front[i].phy;

		bcm5334x_qgphy_read(sw, phy, MII_BMSR);	/* latched */
		dev_dbg(dev, "%s: after %d ms bmsr %#06x lpa %#06x stat1000 %#06x\n",
			 bcm5334x_front[i].name, (t + 1) * 100,
			 bcm5334x_qgphy_read(sw, phy, MII_BMSR),
			 bcm5334x_qgphy_read(sw, phy, MII_LPA),
			 bcm5334x_qgphy_read(sw, phy, MII_STAT1000));
	}
	return 0;
}

/* GPORT block and index of a GE port (2-25) */
#define GPORT_BLK(port)		BLK_GPORT(((port) - 2) / 8)
#define GPORT_IDX(port)		(((port) - 2) % 8)

/*
 * Clause 22 access to one lane of the uplink SerDes, through its AER block,
 * in register block blk (registers 0x10-0x1f of a block; block 0 for the
 * IEEE registers 0-0xf)
 */
static int bcm5334x_serdes_blk(struct bcm5334x *sw, int lane, u16 blk, int reg,
			       bool write, u16 val)
{
	int ret;

	ret = bcm5334x_miim(sw, true, SERDES_BUS, SERDES_PHY, SERDES_BLOCK, true,
			    SERDES_AER_BLOCK);
	if (!ret)
		ret = bcm5334x_miim(sw, true, SERDES_BUS, SERDES_PHY, SERDES_AER,
				    true, lane);
	if (!ret)
		ret = bcm5334x_miim(sw, true, SERDES_BUS, SERDES_PHY, SERDES_BLOCK,
				    true, blk);
	if (!ret)
		ret = bcm5334x_miim(sw, true, SERDES_BUS, SERDES_PHY, reg, write,
				    val);
	return ret;
}

static int bcm5334x_serdes(struct bcm5334x *sw, int lane, int reg, bool write,
			   u16 val)
{
	return bcm5334x_serdes_blk(sw, lane, 0, reg, write, val);
}


/* Digital block: 1000X control 1 / status 1 (xgxs register map) */
#define SERDES_DIG_BLOCK	0x8300
#define SERDES_1000X_CTRL1	0x10
#define  SERDES_FIBER_MODE	0x0001

/* TX driver of the two QSGMII lanes (AER 0 and 4), board setting */
#define SERDES_TX0_BLOCK	0x8060
#define SERDES_TX_DRIVER	0x17
#define SERDES_TX_DRIVER_VAL	0x0b92

/*
 * UniMAC of a GE port: reset, 1000 Mb/s, frame length, then enabled. The
 * MACs of the QGPHY ports see no link from their PHY: TX/RX are enabled
 * by software override there, and the speed follows the PHY.
 */
/* XLMAC of ports 26-29 (64-bit port registers of XLPORT0, index = lane) */
#define XLMAC_CTRL		0x00060000
#define  XLMAC_TX_EN		BIT_ULL(0)
#define  XLMAC_RX_EN		BIT_ULL(1)
#define  XLMAC_LOCAL_LPBK	BIT_ULL(2)
#define  XLMAC_SOFT_RESET	BIT_ULL(6)
#define  XLMAC_IPG_CHECK_DIS	BIT_ULL(11)
#define  XLMAC_SW_LINK_STATUS	BIT_ULL(12)
#define XLMAC_MODE		0x00060100
#define  XLMAC_SPEED_1000	(2 << 4)	/* SPEED_MODE */
#define  XLMAC_SPEED_10000	(4 << 4)
#define XLMAC_TX_CTRL		0x00060400
#define  XLMAC_CRC_MODE		GENMASK_ULL(1, 0)
#define  XLMAC_CRC_PER_PKT	3
#define  XLMAC_AVERAGE_IPG	GENMASK_ULL(18, 12)
#define XLMAC_RX_CTRL		0x00060600
#define  XLMAC_STRIP_CRC	BIT_ULL(2)
#define  XLMAC_STRICT_PREAMBLE	BIT_ULL(3)
#define  XLMAC_RUNT_THRESHOLD	GENMASK_ULL(10, 4)
#define XLMAC_RX_MAX_SIZE	0x00060800
#define  XLMAC_MAX_FRAME_XFI	0x3fe8	/* vendor jumbo size of the 10G ports */
#define XLMAC_RX_LSS_CTRL	0x00060a00
#define XLMAC_RX_LSS_STATUS	0x00060b00	/* 0 local fault, 1 remote fault, 2 link int. */
#define  XLMAC_DROP_TX_ON_FAULT	GENMASK_ULL(6, 4)	/* local, remote, link int. */
#define XLPORT_RPKT		0x00000b00	/* counters, 64 bits */
#define XLPORT_TPKT		0x00004c00
#define XLPORT_RBYT		0x00003d00
#define XLPORT_TBYT		0x00006f00
#define XLPORT_RMCA		0x00000d00
#define XLPORT_RBCA		0x00000e00
#define XLPORT_RUND		0x00003400
#define XLPORT_ROVR		0x00001a00
#define XLPORT_RJBR		0x00001b00
#define XLPORT_TERR		0x00005d00
#define XLPORT_RFCS		0x00000f00
#define XLPORT_RERPKT		0x00001800
#define XLMAC_TXFIFO_CELL_CNT	0x00062b00
/* RX status vector events that purge a frame (32-bit port register, index = lane) */
#define XLPORT_MAC_RSV_MASK	0x00020800
#define  XL_RSV_LEN_CHECK	BIT(5)	/* 802.3 length field not matching the payload */

/*
 * The XLMACs come out of reset purging any 802.3 frame whose length field
 * does not cover exactly its payload: every padded LLC frame (a BPDU is
 * padded to 60 bytes while its length field, LLC header included, is 38 for
 * a configuration BPDU, 39 for an RST BPDU, 7 for a TCN BPDU), while the GE
 * ports never check it. Measured on XL 28: padded LLC frames from the host
 * all dropped, the same frames with an exact length all forwarded.
 */
static bool xl_len_check;
module_param(xl_len_check, bool, 0444);
MODULE_PARM_DESC(xl_len_check, "XL ports 26-29: drop 802.3 frames whose length field does not match their payload, as the XLMAC does out of reset (default N: the check off, as on the GE ports, so that padded LLC frames such as BPDUs pass)");

/*
 * The length check of XL port <port>: read-modify-write, read back. A
 * failure only warns (and shows in debugfs ing_event): the MAC keeps
 * running, with the check as the failed step left it.
 */
static void bcm5334x_xl_rsv(struct bcm5334x *sw, int port)
{
	int blk = BLK_XLPORT(0), idx = port - 26;
	const char *fail = NULL;
	u32 v = 0, w = 0, r = 0;
	int ret;

	ret = bcm5334x_reg_read(sw, blk, XLPORT_MAC_RSV_MASK | idx, &v);
	if (ret) {
		fail = "read";
	} else {
		w = xl_len_check ? v | XL_RSV_LEN_CHECK : v & ~XL_RSV_LEN_CHECK;
		if (w != v)
			ret = bcm5334x_reg_write(sw, blk, XLPORT_MAC_RSV_MASK | idx, w);
		if (ret)
			fail = "write";
	}
	if (!fail) {
		ret = bcm5334x_reg_read(sw, blk, XLPORT_MAC_RSV_MASK | idx, &r);
		if (ret)
			fail = "read back";
		else if (r != w) {
			fail = "mismatch";
			ret = -EIO;
		}
	}
	sw->xl_rsv[idx][0] = v;
	sw->xl_rsv[idx][1] = w;
	sw->xl_rsv[idx][2] = r;
	sw->xl_rsv_fail[idx] = fail;
	sw->xl_rsv_err[idx] = ret;
	sw->xl_rsv_set |= BIT(idx);
	if (fail)
		dev_warn(&sw->pdev->dev, "xl port %d: rsv mask %s failed (%d): before %#x wanted %#x read back %#x; length check left as is, port kept up\n",
			 port, fail, ret, v, w, r);
}

/*
 * XLMAC of a GE port: 1000 Mb/s, IEEE, CRC per packet, average IPG 96
 * bits, runt threshold 64, then TX/RX enabled. No EP credit reset: the EP
 * leaves reset after the MMU mapping, and pulses on running ports lose
 * the credits.
 */
static int bcm5334x_xlmac_enable(struct bcm5334x *sw, int port, bool xfi)
{
	int blk = BLK_XLPORT(0), idx = port - 26;
	u64 ctrl, v;
	int ret;

	ret = bcm5334x_reg64_read(sw, blk, XLMAC_CTRL | idx, &ctrl);
	if (ret)
		return ret;
	v = ctrl & ~(XLMAC_SOFT_RESET | XLMAC_RX_EN | XLMAC_TX_EN |
		     XLMAC_IPG_CHECK_DIS | XLMAC_LOCAL_LPBK);
	ret = bcm5334x_reg64_write(sw, blk, XLMAC_CTRL | idx, v);
	if (!ret)
		ret = bcm5334x_reg64_write(sw, blk, XLMAC_RX_MAX_SIZE | idx,
					   xfi ? XLMAC_MAX_FRAME_XFI : UMAC_MAX_FRAME);
	if (!ret)
		ret = bcm5334x_reg64_write(sw, blk, XLMAC_MODE | idx,
					   xfi ? XLMAC_SPEED_10000 : XLMAC_SPEED_1000);
	if (!ret)
		ret = bcm5334x_reg64_read(sw, blk, XLMAC_TX_CTRL | idx, &v);
	if (!ret) {
		v &= ~(XLMAC_CRC_MODE | XLMAC_AVERAGE_IPG);
		v |= FIELD_PREP(XLMAC_CRC_MODE, XLMAC_CRC_PER_PKT) |
		     FIELD_PREP(XLMAC_AVERAGE_IPG, 96 / 8);
		ret = bcm5334x_reg64_write(sw, blk, XLMAC_TX_CTRL | idx, v);
	}
	if (!ret)
		ret = bcm5334x_reg64_read(sw, blk, XLMAC_RX_CTRL | idx, &v);
	if (!ret) {
		v &= ~(XLMAC_STRIP_CRC | XLMAC_STRICT_PREAMBLE |
		       XLMAC_RUNT_THRESHOLD);
		v |= FIELD_PREP(XLMAC_RUNT_THRESHOLD, 64);
		if (xfi)	/* 10G: strict preamble, as the vendor init */
			v |= XLMAC_STRICT_PREAMBLE;
		ret = bcm5334x_reg64_write(sw, blk, XLMAC_RX_CTRL | idx, v);
	}
	if (!ret)
		ret = bcm5334x_reg64_read(sw, blk, XLMAC_RX_LSS_CTRL | idx, &v);
	if (!ret)
		ret = bcm5334x_reg64_write(sw, blk, XLMAC_RX_LSS_CTRL | idx,
					   v | XLMAC_DROP_TX_ON_FAULT);
	if (!ret) {
		v = (ctrl & ~(XLMAC_SOFT_RESET | XLMAC_IPG_CHECK_DIS |
			      XLMAC_LOCAL_LPBK)) | XLMAC_RX_EN | XLMAC_TX_EN;
		if (xfi)	/* 10G: link status by software, as the vendor init */
			v |= XLMAC_SW_LINK_STATUS;
		ret = bcm5334x_reg64_write(sw, blk, XLMAC_CTRL | idx, v);
	}
	/* at each MAC enable: after any reset of XLPORT0 (setup_xlport); a
	 * failure warns only, the port stays up */
	if (!ret)
		bcm5334x_xl_rsv(sw, port);
	{
		u64 c = 0, m = 0, t = 0, r = 0;

		bcm5334x_reg64_read(sw, blk, XLMAC_CTRL | idx, &c);
		bcm5334x_reg64_read(sw, blk, XLMAC_MODE | idx, &m);
		bcm5334x_reg64_read(sw, blk, XLMAC_TX_CTRL | idx, &t);
		bcm5334x_reg64_read(sw, blk, XLMAC_RX_CTRL | idx, &r);
		dev_dbg(&sw->pdev->dev, "xlmac port %d: ctrl %#llx -> %#llx mode %#llx tx_ctrl %#llx rx_ctrl %#llx%s\n",
			 port, ctrl, c, m, t, r, ret ? " (failed)" : "");
	}
	return ret;
}

static int bcm5334x_mac_enable(struct bcm5334x *sw, int port)
{
	int blk = GPORT_BLK(port), idx = GPORT_IDX(port);
	u32 cfg;
	int ret;

	if (port >= 26)
		return bcm5334x_xlmac_enable(sw, port, sw->chip->xl_xfi);

	ret = bcm5334x_reg_read(sw, blk, UMAC_COMMAND_CONFIG | idx, &cfg);
	if (ret)
		return ret;
	cfg &= ~(UMAC_TX_ENA | UMAC_RX_ENA | UMAC_ETH_SPEED);
	cfg |= FIELD_PREP(UMAC_ETH_SPEED, UMAC_SPEED_1000);
	if (port < 18)
		cfg |= UMAC_SW_OVERRIDE_TX | UMAC_SW_OVERRIDE_RX;
	ret = bcm5334x_reg_set(sw, blk, UMAC_COMMAND_CONFIG | idx,
			       cfg | UMAC_SW_RESET);
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, UMAC_FRM_LENGTH | idx,
				       UMAC_MAX_FRAME);
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, UMAC_COMMAND_CONFIG | idx, cfg);
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, UMAC_COMMAND_CONFIG | idx,
				       cfg | UMAC_TX_ENA | UMAC_RX_ENA);
	return ret;
}


/*
 * Zones: a set of front ports and the one uplink port (QSGMII to an NP6Lite
 * MAC) they share. Frames of a zone never reach another zone: EGR_MASK
 * blocks every other egress port, independent of the VLAN lookup (which
 * floods to the whole VLAN). Front ports by jack: port1 4, port2 5, port3 2, port4 3, port5 11, port6 10,
 * port7 13, port8 12, port9 15, port10 14, port11 17, port12 16; ha1 6,
 * ha2 7; wan1 8, wan2 9; port13 27, port14 26, port15 29, port16 28
 * (B50220 behind the TSC).
 */
static const struct bcm5334x_zone {
	const char *name;
	int uplink;		/* 18-21: NP6Lite MAC 2-5 */
	u32 members;
} bcm5334x_zones[] = {
	{ "wan1", 18, BIT(8) },
	{ "wan2", 19, BIT(9) },
};

/*
 * VLAN_TAB, EGR_VLAN and its L2MC flood group (members, untagged); the
 * spanning tree group of a standalone VID is BCM5334X_STG_LL (stg_ll)
 */
static int bcm5334x_vlan_write(struct bcm5334x *sw, u16 vid, u32 pbm, u32 ut,
			       int l2mc, bool valid)
{
	u32 vlan[4] = { }, egr[3] = { }, mc[2] = { };
	u32 stg = stg_ll && sw->vlan[vid].ll ? BCM5334X_STG_LL : BCM5334X_STG;
	int ret;

	if (valid) {
		bcm5334x_field_set(vlan, 0, 30, pbm);			/* PORT_BITMAP */
		bcm5334x_field_set(vlan, 38, 1, 1);			/* VALID */
		bcm5334x_field_set(vlan, 39, 9, stg);			/* STG */
		bcm5334x_field_set(vlan, 89, 12, l2mc);			/* BC_IDX */
		bcm5334x_field_set(vlan, 101, 12, l2mc);		/* UUC_IDX */
		bcm5334x_field_set(vlan, 113, 12, l2mc);		/* UMC_IDX */
		bcm5334x_field_set(egr, 0, 30, ut);			/* UT_BITMAP */
		bcm5334x_field_set(egr, 30, 30, pbm);			/* PORT_BITMAP */
		bcm5334x_field_set(egr, 60, 8, stg);			/* STG */
		bcm5334x_field_set(egr, 68, 1, 1);			/* VALID */
		bcm5334x_field_set(mc, 8, 30, pbm);			/* PORT_BITMAP */
		bcm5334x_field_set(mc, 38, 1, 1);			/* VALID */
	}
	ret = bcm5334x_mem_write(sw, BLK_IPIPE, L2MC + l2mc, mc, 2);
	if (!ret)
		ret = bcm5334x_mem_write(sw, BLK_IPIPE, VLAN_TAB + vid, vlan, 4);
	if (!ret)
		ret = bcm5334x_mem_write(sw, BLK_EPIPE, EGR_VLAN + vid, egr, 3);
	return ret;
}

/* stg_ll: the group of the standalone VIDs as @stg, ingress and egress */
static int bcm5334x_stg_ll_open(struct bcm5334x *sw, const u32 *stg)
{
	int ret;

	if (!stg_ll)
		return 0;
	ret = bcm5334x_mem_set(sw, BLK_IPIPE, STG_TAB + BCM5334X_STG_LL, stg, 2);
	if (!ret)
		ret = bcm5334x_mem_set(sw, BLK_EPIPE,
				       EGR_VLAN_STG + BCM5334X_STG_LL, stg, 2);
	return ret;
}

/*
 * Egress masks are the hard border between zones and DSA instances: every
 * write goes through the soft copy, and bcm5334x_masks_verify reads all of
 * them back. A mismatch closes every mask (fail-closed).
 */
static void bcm5334x_mask_set(struct bcm5334x *sw, struct bcm5334x_bulk *b,
			      int port, u32 val)
{
	sw->egr_mask[port] = val;
	bcm5334x_bulk_mem(sw, b, BLK_IPIPE, EGR_MASK + port, val);
}

static int bcm5334x_masks_verify(struct bcm5334x *sw)
{
	u32 all = GENMASK(NUM_PORTS - 1, 0);
	struct bcm5334x_bulk b = { };
	int port, bad = 0;

	for (port = 0; port < NUM_PORTS; port++) {
		u32 v = 0;

		if (bcm5334x_mem_read(sw, BLK_IPIPE, EGR_MASK + port, &v, 1) ||
		    (v & all) != sw->egr_mask[port] || !(v & BIT(0))) {
			dev_crit(&sw->pdev->dev, "egr_mask %d: %#x, expected %#x\n",
				 port, v, sw->egr_mask[port]);
			bad++;
		}
	}
	if (!bad)
		return 0;
	for (port = 0; port < NUM_PORTS; port++)
		bcm5334x_mask_set(sw, &b, port, all);
	return -EIO;
}

/*
 * Port table baseline of every port, read back: the VLAN of a frame is the
 * port VID, whatever tag it carries. No outer or inner tag is parsed (a tag
 * stays payload; DSA CPU ports parse theirs later), no VLAN translation, no
 * MAC, subnet or protocol based VLAN, no VFP; ingress filtering on (a port
 * that is not a member of its frame's VLAN drops it); PVID VID_DEAD.
 */
static const struct { u8 lsb, width; u16 val; } bcm5334x_port_base[] = {
	{ 2, 1, 0 },		/* VT_ENABLE */
	{ 5, 1, 1 },		/* EN_IFILTER */
	{ 22, 1, 0 },		/* SUBNET_BASED_VID_ENABLE */
	{ 23, 1, 0 },		/* MAC_BASED_VID_ENABLE */
	{ 24, 12, VID_DEAD },	/* PORT_VID */
	{ 48, 1, 0 },		/* PORT_BRIDGE */
	{ 68, 1, 0 },		/* VFP_ENABLE */
	{ 85, 4, 0 },		/* OUTER_TPID_ENABLE */
	{ 92, 6, 0 },		/* TAG_ACTION_PROFILE_PTR */
	{ 110, 1, 0 },		/* TRUST_INCOMING_VID */
	{ 190, 5, 0 },		/* VLAN_PROTOCOL_DATA_INDEX */
	{ 215, 1, 0 },		/* INNER_TPID_ENABLE */
};

static int bcm5334x_port_baseline(struct bcm5334x *sw)
{
	int port, i, ret;

	for (port = 0; port < NUM_PORTS; port++) {
		u32 pt[8];

		if (!bcm5334x_port_valid(port))
			continue;
		ret = bcm5334x_mem_read(sw, BLK_IPIPE, PORT_TAB + port, pt, 8);
		if (ret)
			return ret;
		for (i = 0; i < ARRAY_SIZE(bcm5334x_port_base); i++)
			bcm5334x_field_set(pt, bcm5334x_port_base[i].lsb,
					   bcm5334x_port_base[i].width,
					   bcm5334x_port_base[i].val);
		ret = bcm5334x_mem_write(sw, BLK_IPIPE, PORT_TAB + port, pt, 8);
		if (!ret)
			ret = bcm5334x_mem_read(sw, BLK_IPIPE, PORT_TAB + port, pt, 8);
		if (ret)
			return ret;
		for (i = 0; i < ARRAY_SIZE(bcm5334x_port_base); i++)
			if (bcm5334x_field_get(pt, bcm5334x_port_base[i].lsb,
					       bcm5334x_port_base[i].width) !=
			    bcm5334x_port_base[i].val) {
				dev_crit(&sw->pdev->dev, "port %d: port table bit %u not set\n",
					 port, bcm5334x_port_base[i].lsb);
				return -EIO;
			}
		sw->pvid[port] = VID_DEAD;
	}
	return 0;
}

/*
 * No frame may be copied to the CMIC: without its packet DMA nobody takes
 * it, and it stalls the egress of every port. The reset values are 0;
 * written and read back anyway.
 */
static int bcm5334x_cpu_paths_off(struct bcm5334x *sw)
{
	static const u32 regs[] = { CPU_CONTROL_0, CPU_CONTROL_1, CPU_CONTROL_M };
	int i, port, ret = 0;
	u32 v;

	for (i = 0; i < ARRAY_SIZE(regs) && !ret; i++) {
		ret = bcm5334x_reg_write(sw, BLK_IPIPE, regs[i], 0);
		if (!ret)
			ret = bcm5334x_reg_read(sw, BLK_IPIPE, regs[i], &v);
		if (!ret && v)
			ret = -EIO;
	}
	for (port = 0; port < NUM_PORTS && !ret; port++) {
		ret = bcm5334x_reg_write(sw, BLK_IPIPE, PROTOCOL_PKT_CONTROL | port, 0);
		if (!ret)
			ret = bcm5334x_reg_write(sw, BLK_IPIPE, IGMP_MLD_PKT_CONTROL | port, 0);
		if (!ret)
			ret = bcm5334x_reg_read(sw, BLK_IPIPE, PROTOCOL_PKT_CONTROL | port, &v);
		if (!ret && v)
			ret = -EIO;
	}
	if (ret)
		dev_crit(&sw->pdev->dev, "copy-to-CPU controls not cleared: %d\n", ret);
	return ret;
}

/*
 * Learn limit per front port: a port may fill its share of the shared L2
 * table, no more; a frame with a new source address beyond the limit is
 * dropped (never copied to the CPU). System, VLAN and other ports without
 * limit (the maximum).
 */
static int bcm5334x_mac_limits(struct bcm5334x *sw)
{
	u32 nolimit = FIELD_PREP(MAC_LIMIT, MAC_LIMIT_MAX), v = 0;
	int i, ret = 0;

	if (mac_limit <= 0)
		return bcm5334x_reg_write(sw, BLK_IPIPE, SYS_MAC_LIMIT_CONTROL,
					  FIELD_PREP(MAC_LIMIT, MAC_LIMIT_MAX));
	for (i = 0; i < 4096 && !ret; i++)
		ret = bcm5334x_mem_write(sw, BLK_IPIPE, VLAN_OR_VFI_MAC_LIMIT + i,
					 &nolimit, 1);
	for (i = 0; i < 158 && !ret; i++) {
		int port = i - MAC_LIMIT_PORT(0);
		/*
		 * xl_xfi: XL 28 is the CPU port, its sources are not limited
		 * (nor those of XL 29, unused); XL 26 and 27 are the SFP+ cages
		 */
		bool front = (port >= 2 && port <= 17) ||
			     (port >= 26 && port <= (sw->chip->xl_xfi ? 27 : 29));

		v = front ? FIELD_PREP(MAC_LIMIT, min(mac_limit, MAC_LIMIT_MAX)) |
			    MAC_LIMIT_DROP : nolimit;
		ret = bcm5334x_mem_write(sw, BLK_IPIPE, PORT_OR_TRUNK_MAC_LIMIT + i,
					 &v, 1);
	}
	if (!ret)
		ret = bcm5334x_reg_write(sw, BLK_IPIPE, SYS_MAC_LIMIT_CONTROL,
					 SYS_MAC_LIMIT_ENABLE | nolimit);
	if (!ret)
		ret = bcm5334x_reg_read(sw, BLK_IPIPE, SYS_MAC_LIMIT_CONTROL, &v);
	dev_dbg(&sw->pdev->dev, "mac limit %d per front port, sys %#x: %d\n",
		mac_limit, v, ret);
	return ret;
}

/*
 * VLAN 1: valid without members, the PVID of every port no zone or DSA
 * instance uses (and of the CPU ports: untagged frames from the host are
 * dropped). A valid VLAN, so nothing is sent to the unconnected CMIC.
 */
static int bcm5334x_vlan_dead(struct bcm5334x *sw)
{
	return bcm5334x_vlan_write(sw, VID_DEAD, 0, 0, L2MC_DEAD, true);
}

/*
 * Zones. Order: uplink SerDes, then all masks and tables, the MACs
 * last, so that no front port forwards before its zone is closed.
 */
static int bcm5334x_setup_passthrough(struct bcm5334x *sw)
{
	struct device *dev = &sw->pdev->dev;
	/*
	 * Not the CPU port: nothing takes frames from the CMIC without its
	 * packet DMA, and a frame for it blocks the egress of all ports
	 */
	u32 stg[2] = { }, link = 0, all = GENMASK(NUM_PORTS - 1, 0);
	u32 mask[NUM_PORTS];
	int i, port, ret;
	u64 bmap;

	/*
	 * Uplink SerDes: TX driver of both QSGMII lanes (board setting), and
	 * the uplink ports forced to 1000/full without autonegotiation
	 */
	for (i = 0; i <= 4; i += 4) {
		int old = bcm5334x_serdes_blk(sw, i, SERDES_TX0_BLOCK,
					      SERDES_TX_DRIVER, false, 0);

		ret = bcm5334x_serdes_blk(sw, i, SERDES_TX0_BLOCK, SERDES_TX_DRIVER,
					  true, SERDES_TX_DRIVER_VAL);
		dev_dbg(dev, "serdes aer %d tx driver %#06x -> %#06x, read back %#06x%s\n",
			 i, old, SERDES_TX_DRIVER_VAL,
			 bcm5334x_serdes_blk(sw, i, SERDES_TX0_BLOCK,
					     SERDES_TX_DRIVER, false, 0),
			 ret ? " (failed)" : "");
		if (ret)
			return ret;
	}
	for (i = 18; i <= 21; i++) {
		int lane = i - 18;
		int old = bcm5334x_serdes_blk(sw, lane, SERDES_DIG_BLOCK,
					      SERDES_1000X_CTRL1, false, 0);

		/* no PHY behind the uplink: fiber (1000BASE-X) mode */
		ret = bcm5334x_serdes_blk(sw, lane, SERDES_DIG_BLOCK, SERDES_1000X_CTRL1,
					  true, old | SERDES_FIBER_MODE);
		if (!ret)
			ret = bcm5334x_serdes(sw, lane, MII_BMCR, true,
					      BMCR_SPEED1000 | BMCR_FULLDPLX);
		dev_dbg(dev, "uplink %d: serdes lane %d 1000x_ctrl1 %#06x, bmcr %#06x%s\n",
			 i, lane,
			 bcm5334x_serdes_blk(sw, lane, SERDES_DIG_BLOCK,
					     SERDES_1000X_CTRL1, false, 0),
			 bcm5334x_serdes(sw, lane, MII_BMCR, false, 0),
			 ret ? " (failed)" : "");
		if (ret || old < 0)
			return ret ? ret : old;
	}

	ret = bcm5334x_port_baseline(sw);
	if (!ret)
		ret = bcm5334x_cpu_paths_off(sw);
	if (!ret)
		ret = bcm5334x_mac_limits(sw);
	if (ret)
		return ret;

	/*
	 * Egress masks of every port first (index = source port with module
	 * id 0, set bits = blocked egress ports), applied to L2 and L3 in
	 * ING_CONFIG_64. A port outside the zones may send nowhere until a
	 * DSA instance takes it.
	 */
	for (port = 0; port < NUM_PORTS; port++)
		mask[port] = all;
	for (i = 0; i < ARRAY_SIZE(bcm5334x_zones); i++) {
		u32 mem = bcm5334x_zones[i].members;
		int up = bcm5334x_zones[i].uplink;

		for (port = 0; port < NUM_PORTS; port++)
			if (mem & BIT(port))
				mask[port] = all & ~(mem | BIT(up));
		mask[up] = all & ~mem;
		link |= mem | BIT(up);
	}
	{
		struct bcm5334x_bulk b = { };
		u64 cfg = 0;

		for (port = 0; port < NUM_PORTS; port++)
			bcm5334x_mask_set(sw, &b, port, mask[port]);
		dev_dbg(dev, "egr_mask: %d writes, %d bad\n", b.writes, b.bad);
		if (b.bad)
			return -EIO;
		ret = bcm5334x_masks_verify(sw);
		if (ret)
			return ret;
		ret = bcm5334x_reg64_read(sw, BLK_IPIPE, ING_CONFIG_64, &cfg);
		if (!ret)
			ret = bcm5334x_reg64_write(sw, BLK_IPIPE, ING_CONFIG_64,
						   cfg | APPLY_EGR_MASK_ON_L2 |
						   APPLY_EGR_MASK_ON_L3);
		if (ret)
			return ret;
		bcm5334x_reg64_read(sw, BLK_IPIPE, ING_CONFIG_64, &bmap);
		dev_dbg(dev, "ING_CONFIG_64 %#llx -> %#llx\n", cfg, bmap);
	}

	for (port = 0; port < NUM_PORTS; port++)
		if (bcm5334x_port_valid(port))
			bcm5334x_field_set(stg, 2 * port, 2, STP_FORWARD);
	ret = bcm5334x_mem_set(sw, BLK_IPIPE, STG_TAB + BCM5334X_STG, stg, 2);
	if (!ret)
		ret = bcm5334x_mem_set(sw, BLK_EPIPE, EGR_VLAN_STG + BCM5334X_STG,
				       stg, 2);
	if (!ret)
		ret = bcm5334x_stg_ll_open(sw, stg);
	if (ret)
		return ret;

	/*
	 * Ingress VLAN tag action profile 0:
	 * untagged and inner-tagged frames get an outer tag with the port VID,
	 * outer-tagged ones keep it. Empty (the reset value) the frames get no
	 * VID and the flood ignores the VLAN.
	 */
	{
		u32 prof[1] = { };

		bcm5334x_field_set(prof, 2, 2, TAG_ACTION_ADD);		/* UT_OTAG */
		bcm5334x_field_set(prof, 8, 2, TAG_ACTION_ADD);		/* SIT_OTAG */
		bcm5334x_field_set(prof, 12, 2, TAG_ACTION_REPLACE);	/* SOT_POTAG */
		bcm5334x_field_set(prof, 20, 2, TAG_ACTION_REPLACE);	/* DT_POTAG */
		ret = bcm5334x_mem_set(sw, BLK_IPIPE, ING_VLAN_TAG_ACTION_PROFILE,
				       prof, 1);
		if (ret)
			return ret;
		/*
		 * Profile XLT_PROFILE, of the VLAN translation entries: as 0,
		 * and the outer tag of a tagged frame takes the new VID, on
		 * ingress and on egress (with profile 0 the entries hit, but
		 * the VID stays).
		 */
		bcm5334x_field_set(prof, 14, 2, TAG_ACTION_REPLACE);	/* SOT_OTAG */
		bcm5334x_field_set(prof, 22, 2, TAG_ACTION_REPLACE);	/* DT_OTAG */
		ret = bcm5334x_mem_set(sw, BLK_IPIPE,
				       ING_VLAN_TAG_ACTION_PROFILE + XLT_PROFILE,
				       prof, 1);
		if (ret)
			return ret;
		prof[0] = 0;
		bcm5334x_field_set(prof, 0, 2, TAG_ACTION_REPLACE);	/* DT_OTAG */
		bcm5334x_field_set(prof, 8, 2, TAG_ACTION_REPLACE);	/* SOT_OTAG */
		ret = bcm5334x_mem_set(sw, BLK_EPIPE,
				       EGR_VLAN_TAG_ACTION_PROFILE + XLT_PROFILE,
				       prof, 1);
		if (ret)
			return ret;
	}

	ret = bcm5334x_vlan_dead(sw);
	if (ret)
		return ret;

	/* one VLAN per zone (VID = uplink port), all untagged, PVID of all */
	for (i = 0; i < ARRAY_SIZE(bcm5334x_zones); i++) {
		int up = bcm5334x_zones[i].uplink;
		u32 pbm = bcm5334x_zones[i].members | BIT(up);
		u32 vid = VID_ZONE_BASE + up;
		u32 vlan[4] = { }, egr[3] = { }, mc[2] = { };

		bcm5334x_field_set(vlan, 0, 30, pbm);			/* PORT_BITMAP */
		bcm5334x_field_set(vlan, 38, 1, 1);			/* VALID */
		bcm5334x_field_set(vlan, 39, 9, BCM5334X_STG);		/* STG */
		/* broadcast, unknown multicast/unicast flood to L2MC[idx] */
		bcm5334x_field_set(vlan, 89, 12, L2MC_ZONE + i);	/* BC_IDX */
		bcm5334x_field_set(vlan, 101, 12, L2MC_ZONE + i);	/* UUC_IDX */
		bcm5334x_field_set(vlan, 113, 12, L2MC_ZONE + i);	/* UMC_IDX */
		bcm5334x_field_set(egr, 0, 30, pbm);			/* UT_BITMAP */
		bcm5334x_field_set(egr, 30, 30, pbm);			/* PORT_BITMAP */
		bcm5334x_field_set(egr, 60, 8, BCM5334X_STG);		/* STG */
		bcm5334x_field_set(egr, 68, 1, 1);			/* VALID */
		bcm5334x_field_set(mc, 8, 30, pbm);			/* PORT_BITMAP */
		bcm5334x_field_set(mc, 38, 1, 1);			/* VALID */
		ret = bcm5334x_mem_set(sw, BLK_IPIPE, L2MC + L2MC_ZONE + i, mc, 2);
		if (!ret)
			ret = bcm5334x_mem_set(sw, BLK_IPIPE, VLAN_TAB + vid, vlan, 4);
		if (!ret)
			ret = bcm5334x_mem_set(sw, BLK_EPIPE, EGR_VLAN + vid, egr, 3);
		if (ret)
			return ret;

		for (port = 0; port < NUM_PORTS; port++) {
			u32 pt[8] = { };

			if (!(pbm & BIT(port)))
				continue;
			ret = bcm5334x_mem_read(sw, BLK_IPIPE, PORT_TAB + port, pt, 8);
			if (ret)
				return ret;
			bcm5334x_field_set(pt, 24, 12, vid);		/* PORT_VID */
			bcm5334x_field_set(pt, 92, 6, 0);		/* TAG_ACTION_PROFILE_PTR */
			/* hardware learning, forward (CML 8 = ARL | FWD) */
			bcm5334x_field_set(pt, 121, 4, CML_LEARN_FWD);	/* CML_FLAGS_NEW */
			bcm5334x_field_set(pt, 125, 4, CML_LEARN_FWD);	/* CML_FLAGS_MOVE */
			ret = bcm5334x_mem_write(sw, BLK_IPIPE, PORT_TAB + port, pt, 8);
			if (ret)
				return ret;
		}
	}

	/* L2 aging of the learned entries */
	ret = bcm5334x_reg_set(sw, BLK_IPIPE, L2_AGE_TIMER,
			       L2_AGE_ENA | FIELD_PREP(L2_AGE_VAL, 300));
	if (ret)
		return ret;

	ret = bcm5334x_reg64_read(sw, BLK_IPIPE, EPC_LINK_BMAP, &bmap);
	if (!ret)
		ret = bcm5334x_reg64_write(sw, BLK_IPIPE, EPC_LINK_BMAP, link);
	dev_dbg(dev, "EPC_LINK_BMAP %#llx -> %#x%s\n", bmap, link,
		 ret ? " (failed)" : "");
	if (ret)
		return ret;

	/* the MACs last: zones closed, masks as they must be */
	ret = bcm5334x_masks_verify(sw);
	if (ret)
		return ret;
	for (port = 0; port < NUM_PORTS; port++) {
		if (!(link & BIT(port)))
			continue;
		ret = bcm5334x_mac_enable(sw, port);
		if (ret)
			return ret;
	}
	dev_dbg(dev, "MACs enabled: %#x\n", link);
	sw->link_bmap = link;
	return 0;
}


/* debugfs: MAC state and counters of the front and uplink ports, read only */
static int bcm5334x_ports_show(struct seq_file *m, void *unused)
{
	struct bcm5334x *sw = m->private;
	int port;

	for (port = 2; port <= 25; port++) {
		int blk = GPORT_BLK(port), idx = GPORT_IDX(port);
		u32 cfg = 0, mode = 0, rx = 0, tx = 0, q = 0, e = 0;

		bcm5334x_reg_read(sw, blk, UMAC_COMMAND_CONFIG | idx, &cfg);
		bcm5334x_reg_read(sw, blk, UMAC_MAC_MODE | idx, &mode);
		bcm5334x_reg_read(sw, blk, GPORT_GRPKT | idx, &rx);
		bcm5334x_reg_read(sw, blk, GPORT_GTPKT | idx, &tx);
		bcm5334x_reg_read(sw, BLK_MMU, MMU_DYNPKTCNTPORT | port, &q);
		bcm5334x_reg_read(sw, BLK_MMU, XQEMPTY | port, &e);
		seq_printf(m, "port %2d: command_config %#010x mac_mode %#06x rx %u tx %u mmu_pkts %u xqempty %#x\n",
			   port, cfg, mode, rx, tx, q, e);
	}
	for (port = 26; port <= 29; port++) {
		int blk = BLK_XLPORT(0), idx = port - 26, lane = idx;
		u64 ctrl = 0, rx = 0, tx = 0, fcs = 0, err = 0, cells = 0;
		u32 q = 0, e = 0, req = 0;

		bcm5334x_reg64_read(sw, blk, XLMAC_CTRL | idx, &ctrl);
		bcm5334x_reg64_read(sw, blk, XLPORT_RPKT | idx, &rx);
		bcm5334x_reg64_read(sw, blk, XLPORT_TPKT | idx, &tx);
		bcm5334x_reg64_read(sw, blk, XLPORT_RFCS | idx, &fcs);
		bcm5334x_reg64_read(sw, blk, XLPORT_RERPKT | idx, &err);
		bcm5334x_reg64_read(sw, blk, XLMAC_TXFIFO_CELL_CNT | idx, &cells);
		bcm5334x_reg_read(sw, BLK_MMU, MMU_DYNPKTCNTPORT | port, &q);
		bcm5334x_reg_read(sw, BLK_MMU, XQEMPTY | port, &e);
		bcm5334x_mem_read(sw, BLK_EPIPE, EGR_PORT_REQUESTS + port, &req, 1);
		seq_printf(m, "port %2d: xlmac_ctrl %#llx rx %llu tx %llu rfcs %llu rerpkt %llu txfifo_cells %llu egr_req %u mmu_pkts %u xqempty %#x tsc pmd %#06x pcs %#06x\n",
			   port, ctrl, rx, tx, fcs, err, cells, req, q, e,
			   bcm5334x_tsc(sw, lane, lane, TSC_PMD_LIVE, false, 0),
			   bcm5334x_tsc(sw, lane, lane, TSC_PCS_LIVE, false, 0));
	}
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(bcm5334x_ports);

/*
 * Netdev statistics of the DSA user ports from the MIB counters of the
 * switch, so that they count what the switch forwards in hardware (bridged
 * frames, flows the NP6Lite offloads), not only what reaches the CPU. The
 * GPORT counters are 32 bits wide: read every 2 s and summed (a port at
 * 1 Gbit/s wraps its byte counter in 34 s); the XLPORT counters are 64
 * bits wide and summed the same way.
 */
enum {
	BCM5334X_MIB_RPKT, BCM5334X_MIB_RBYT, BCM5334X_MIB_TPKT, BCM5334X_MIB_TBYT,
	BCM5334X_MIB_RMCA, BCM5334X_MIB_RBCA, BCM5334X_MIB_RFCS, BCM5334X_MIB_RUND,
	BCM5334X_MIB_ROVR, BCM5334X_MIB_RJBR, BCM5334X_MIB_TERR, BCM5334X_MIB_N
};

static const u32 bcm5334x_gport_mib[BCM5334X_MIB_N] = {
	GPORT_GRPKT, GPORT_GRBYT, GPORT_GTPKT, GPORT_GTBYT, GPORT_GRMCA,
	GPORT_GRBCA, GPORT_GRFCS, GPORT_GRUND, GPORT_GROVR, GPORT_GRJBR,
	GPORT_GTFCS,
};

static const u32 bcm5334x_xlport_mib[BCM5334X_MIB_N] = {
	XLPORT_RPKT, XLPORT_RBYT, XLPORT_TPKT, XLPORT_TBYT, XLPORT_RMCA,
	XLPORT_RBCA, XLPORT_RFCS, XLPORT_RUND, XLPORT_ROVR, XLPORT_RJBR,
	XLPORT_TERR,
};

static void bcm5334x_mib_work(struct work_struct *work)
{
	struct bcm5334x *sw = container_of(to_delayed_work(work),
					   struct bcm5334x, mib_work);
	u32 ports = READ_ONCE(sw->dsa_ports);
	int port, i;

	for (port = 2; port < NUM_PORTS; port++) {
		u64 cur[BCM5334X_MIB_N];
		bool ok = true;

		if (!(ports & BIT(port)) || !bcm5334x_port_valid(port))
			continue;
		for (i = 0; i < BCM5334X_MIB_N && ok; i++) {
			if (port >= 26) {
				ok = !bcm5334x_reg64_read(sw, BLK_XLPORT(0),
							  bcm5334x_xlport_mib[i] | (port - 26),
							  &cur[i]);
			} else {
				u32 v = 0;

				ok = !bcm5334x_reg_read(sw, GPORT_BLK(port),
							bcm5334x_gport_mib[i] | GPORT_IDX(port),
							&v);
				cur[i] = v;
			}
		}
		if (!ok)
			continue;
		spin_lock(&sw->mib_lock);
		for (i = 0; i < BCM5334X_MIB_N; i++) {
			struct bcm5334x_mib *m = &sw->mib[port];
			u64 d = cur[i] - m->last[i];

			if (port < 26)
				d &= U32_MAX;
			m->acc[i] += d;
			m->last[i] = cur[i];
		}
		spin_unlock(&sw->mib_lock);
	}
	schedule_delayed_work(&sw->mib_work, msecs_to_jiffies(2000));
}

/* QGPHY addresses of ports 2-17 */
static const u8 bcm5334x_gphy_addr[] = { 1, 2, 3, 4, 6, 7, 8, 9,
					 11, 12, 13, 14, 16, 17, 18, 19 };

/* debugfs: all PHYs on the switch MDIO, read only */
static int bcm5334x_phys_show(struct seq_file *m, void *unused)
{
	static const u8 ext[] = { 31, 0, 15, 16 };	/* B50220, ports 26-29 */
	const int ng = ARRAY_SIZE(bcm5334x_gphy_addr);
	struct bcm5334x *sw = m->private;
	int i;

	for (i = 0; i < ng + ARRAY_SIZE(ext); i++) {
		bool in = i < ng;
		int bus = in ? 0 : 1;
		int a = in ? bcm5334x_gphy_addr[i] : ext[i - ng];

		bcm5334x_miim(sw, in, bus, a, MII_BMSR, false, 0);	/* latched */
		seq_printf(m, "port %2d %s bus %d addr %2d: id %04x:%04x bmcr %#06x bmsr %#06x lpa %#06x stat1000 %#06x aux %#06x\n",
			   in ? i + 2 : 26 + i - ng,
			   in ? "int" : "ext", bus, a,
			   bcm5334x_miim(sw, in, bus, a, MII_PHYSID1, false, 0),
			   bcm5334x_miim(sw, in, bus, a, MII_PHYSID2, false, 0),
			   bcm5334x_miim(sw, in, bus, a, MII_BMCR, false, 0),
			   bcm5334x_miim(sw, in, bus, a, MII_BMSR, false, 0),
			   bcm5334x_miim(sw, in, bus, a, MII_LPA, false, 0),
			   bcm5334x_miim(sw, in, bus, a, MII_STAT1000, false, 0),
			   bcm5334x_miim(sw, in, bus, a, 0x19 /* aux status */, false, 0));
	}
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(bcm5334x_phys);


static int bcm5334x_init(struct bcm5334x *sw)
{
	int ret;

	dev_info(&sw->pdev->dev, "%s switch, device id %#06x rev %#x\n",
		 sw->chip->name, readl(sw->cmic + CMIC_DEV_REV_ID) & 0xffff,
		 readl(sw->cmic + CMIC_DEV_REV_ID) >> 16 & 0xff);

	ret = bcm5334x_reset_ports(sw);
	if (ret)
		return ret;
	ret = bcm5334x_reset_core(sw);
	if (!ret)
		ret = bcm5334x_clear_pipes(sw);
	if (ret)
		return ret;
	ret = bcm5334x_setup_ports(sw);
	if (!ret)
		ret = bcm5334x_setup_xlport(sw);
	if (!ret) {
		/* ports 26-29 only; a failure must not stop the other ports */
		int err = bcm5334x_setup_tsc(sw);

		if (err)
			dev_warn(&sw->pdev->dev, "tsc setup failed: %d\n", err);
		err = bcm5334x_setup_b50220(sw);
		if (err)
			dev_warn(&sw->pdev->dev, "b50220 setup failed: %d\n", err);
	}
	if (!ret)
		ret = bcm5334x_setup_mmu(sw);
	if (ret)
		return ret;
	ret = bcm5334x_setup_phys(sw);
	if (ret)
		return ret;
	return bcm5334x_setup_passthrough(sw);
}

/*
 * Front port LEDs: CMIC LED processor 0 (CMICm LEDUP0), the serial chain
 * converted to parallel outputs in TOP. Program: tools/led/fg100e.asm.
 */
#define CMIC_LEDUP0_CTRL	0x20000
#define  LEDUP_EN		BIT(0)
#define  LEDUP_INTRA_PORT_DELAY	GENMASK(3, 1)
#define  LEDUP_START_DELAY	GENMASK(9, 4)
#define CMIC_LEDUP0_STATUS	0x20004
#define CMIC_LEDUP0_REMAP(i)	(0x20010 + 4 * (i))	/* ports 4i..4i+3 */
#define CMIC_LEDUP0_DATA_RAM(i)	(0x20400 + 4 * (i))
#define CMIC_LEDUP0_PROG_RAM(i)	(0x20800 + 4 * (i))
#define XLPORT_LED_CHAIN_CONFIG	0x02022b00
#define TOP_PARALLEL_LED_CTRL	0x02035000
#define  LED_FAULTDET_PDWN_L	GENMASK(16, 11)
#define  LED_SER2PAR_SEL	BIT(17)
#define LED_MODE		0xf0	/* data RAM, see fg100e.asm */
#define LED_CHASE		0xf1
#define LED_LINK(port)		(0xc0 + (port))
#define  LED_LINK_UP		BIT(0)
#define  LED_LINK_1000		BIT(1)	/* link LED colour */
#define  LED_LINK_100		BIT(2)
#define QGPHY_AUX_STATUS	0x19	/* bits 10:8 resolved speed/duplex */
#define  QGPHY_HCD		GENMASK(10, 8)

/* tools/led/fg100e.asm, assembled */
static const u8 bcm5334x_led_prog[] = {
	0x02, 0x0A, 0x67, 0x18, 0x06, 0xE0, 0x80, 0xD2, 0x12, 0x74, 0x02, 0x02, 0x09, 0x67, 0x18, 0x06,
	0xE0, 0x90, 0xD2, 0x01, 0x74, 0x0D, 0x3A, 0x40, 0x60, 0xE0, 0x28, 0x16, 0xF0, 0xDA, 0x00, 0x70,
	0x3F, 0xD6, 0xF1, 0x70, 0x32, 0x22, 0x01, 0x87, 0x22, 0x01, 0x87, 0x22, 0x01, 0x87, 0x22, 0x01,
	0x87, 0x57, 0x22, 0x01, 0x87, 0x22, 0x00, 0x87, 0x22, 0x00, 0x87, 0x22, 0x00, 0x87, 0x57, 0x12,
	0xC0, 0xFE, 0xE0, 0x5A, 0x00, 0x75, 0x25, 0x5A, 0x01, 0x27, 0x87, 0x5A, 0x02, 0x27, 0x87, 0x12,
	0xA0, 0xFE, 0xE0, 0x32, 0x00, 0x32, 0x01, 0xB7, 0x97, 0x75, 0x61, 0x05, 0xA2, 0x01, 0x50, 0x77,
	0x63, 0x52, 0x01, 0x5A, 0x00, 0x27, 0x87, 0x22, 0x00, 0x87, 0x57,
};

/* chase order: front labels wan1 wan2 ha1 ha2 port1..port12 (switch ports) */
static const u8 bcm5334x_led_chase_order[] = {
	8, 9, 6, 7, 4, 5, 2, 3, 11, 10, 13, 12, 15, 14, 17, 16,
};

static void bcm5334x_led_work(struct work_struct *work)
{
	struct bcm5334x *sw = container_of(to_delayed_work(work),
					   struct bcm5334x, led_work);
	int n = ARRAY_SIZE(bcm5334x_led_chase_order);

	if (sw->led_step < n) {
		writel(bcm5334x_led_chase_order[sw->led_step],
		       sw->cmic + CMIC_LEDUP0_DATA_RAM(LED_CHASE));
		writel(1, sw->cmic + CMIC_LEDUP0_DATA_RAM(LED_MODE));
		sw->led_step++;
		schedule_delayed_work(&sw->led_work, msecs_to_jiffies(led_chase_ms));
	} else {
		/* the QGPHY jacks back to status, go on with port13-16 */
		writel(0, sw->cmic + CMIC_LEDUP0_DATA_RAM(LED_MODE));
		sw->b50220_step = 0;
		schedule_delayed_work(&sw->b50220_led_work, 0);
	}
}

/*
 * The UniMACs of the front ports run with a forced link (SW override), so
 * the LED processor sees every port up: the link LEDs follow the PHYs,
 * polled here, and written to the LED data RAM.
 */
/*
 * The UniMAC of a QGPHY port runs with a forced link (SW override): its
 * speed must follow the PHY. Changed under SW_RESET, TX/RX enables kept.
 */
static void bcm5334x_umac_speed(struct bcm5334x *sw, int port, int speed)
{
	int blk = GPORT_BLK(port), idx = GPORT_IDX(port);
	u32 cfg = 0, now = 0;
	int ret;

	ret = bcm5334x_reg_read(sw, blk, UMAC_COMMAND_CONFIG | idx, &cfg);
	if (ret)
		return;
	cfg = (cfg & ~UMAC_ETH_SPEED) | FIELD_PREP(UMAC_ETH_SPEED, speed);
	ret = bcm5334x_reg_set(sw, blk, UMAC_COMMAND_CONFIG | idx, cfg | UMAC_SW_RESET);
	udelay(10);
	if (!ret)
		ret = bcm5334x_reg_set(sw, blk, UMAC_COMMAND_CONFIG | idx, cfg);
	bcm5334x_reg_read(sw, blk, UMAC_COMMAND_CONFIG | idx, &now);
	dev_info(&sw->pdev->dev, "port %d: umac speed %s, command_config %#x%s\n",
		 port, speed == 2 ? "1000" : speed == 1 ? "100" : "10", now,
		 ret ? " (failed)" : "");
	if (!ret)
		sw->umac_speed[port] = speed;
}

/*
 * TSC lane speed for 1G/100M/10M SGMII (ports 26-29): actual speed 0xc254, credits 0xc100-0xc105, decoder
 * 0xc130; 10/100 also enable the PCS credits (0xc104 bit 14) and the
 * SGMII speed switch (0xc100 bit 15). TX/RX/credits off around it.
 */
static const struct {
	u16 aspd, c100, c101, c103, c104, c105, c130;
} bcm5334x_tsc_spd[3] = {
	[0] = { 0x0000, 0x09c4, 0x8000, 0x09c3, 0x4019 | 0x8000, 0x0018, 0x2ca8 },
	[1] = { 0x0100, 0x00fa, 0x8100, 0x00f9, 0x4019, 0x0018, 0x2ca0 },
	[2] = { 0x0200, 0x0019, 0x8200, 0x0018, 0x0000, 0x0000, 0x2cb0 },
};

static int bcm5334x_tsc_speed(struct bcm5334x *sw, int lane, int speed)
{
	const typeof(bcm5334x_tsc_spd[0]) *v = &bcm5334x_tsc_spd[speed];
	u16 sgmii_sw = speed < 2 ? 0x8000 : 0;
	const struct bcm5334x_tsc_op op[] = {
		TL(0xc100, 0x0000, 0x4000),	/* credits off */
		TL(0xc104, 0x0000, 0x4000),
		TL(0xc113, 0x0000, 0x0001),	/* TX lane off, reset */
		TL(0xc113, 0x0000, 0x0002),
		TL(0xc137, 0x0000, 0x0001),	/* RX path off */
		TL(0xc254, v->aspd, 0x3f00),
		TL(0xc100, v->c100 | sgmii_sw, 0xbfff),
		TL(0xc101, v->c101, 0xffff),
		TL(0xc102, 0x0040, 0x3fff),
		TL(0xc103, v->c103, 0x1fff),
		TL(0xc104, v->c104, 0xffff),
		TL(0xc105, v->c105, 0x1fff),
		TL(0xc130, v->c130, 0xfffa),
		TL(0xc137, 0x0001, 0x0001),	/* RX path on */
		TL(0xc113, 0x0002, 0x0002),	/* TX lane out of reset, on */
		TL(0xc113, 0x0001, 0x0001),
		TL(0xc100, 0x4000, 0x4000),	/* credits on */
	};
	int ret = bcm5334x_tsc_run(sw, lane, op, ARRAY_SIZE(op));

	if (!ret)	/* XLMAC SPEED_MODE: 0 10, 1 100, 2 1000 */
		ret = bcm5334x_reg64_write(sw, BLK_XLPORT(0), XLMAC_MODE | lane,
					   speed << 4);
	dev_info(&sw->pdev->dev, "port %d: tsc/xlmac speed %s%s\n", 26 + lane,
		 speed == 2 ? "1000" : speed == 1 ? "100" : "10",
		 ret ? " (failed)" : "");
	if (!ret)
		sw->tsc_speed[lane] = speed;
	return ret;
}

/*
 * Resolved speed of a copper PHY with link: 2 = 1000, 1 = 100, 0 = 10.
 * Aux status HCD only when it says autonegotiation is complete (bit 15),
 * else (parallel detection, downshift) from the standard registers as
 * genphy_read_lpa: own abilities and partner abilities intersected
 * (the HCD bits are stale without AN complete, e.g. after a 100 FD
 * partner without autonegotiation).
 */
static int bcm5334x_phy_speed(struct bcm5334x *sw, bool internal, int bus,
			      int a)
{
	int aux = bcm5334x_miim(sw, internal, bus, a, QGPHY_AUX_STATUS, false, 0);
	int adv, lpa, c1000, s1000;

	if (aux >= 0 && (aux & BIT(15))) {
		int hcd = FIELD_GET(QGPHY_HCD, aux);

		if (hcd)
			return hcd >= 6 ? 2 : hcd >= 3 ? 1 : 0;
	}
	adv = bcm5334x_miim(sw, internal, bus, a, MII_ADVERTISE, false, 0);
	lpa = bcm5334x_miim(sw, internal, bus, a, MII_LPA, false, 0);
	c1000 = bcm5334x_miim(sw, internal, bus, a, MII_CTRL1000, false, 0);
	s1000 = bcm5334x_miim(sw, internal, bus, a, MII_STAT1000, false, 0);
	if (adv < 0 || lpa < 0 || c1000 < 0 || s1000 < 0)
		return 2;
	if ((c1000 & (ADVERTISE_1000FULL | ADVERTISE_1000HALF)) &
	    (s1000 >> 2) & (ADVERTISE_1000FULL | ADVERTISE_1000HALF))
		return 2;
	if (adv & lpa & (ADVERTISE_100FULL | ADVERTISE_100HALF))
		return 1;
	if (adv & lpa & (ADVERTISE_10FULL | ADVERTISE_10HALF))
		return 0;
	return 1;	/* no common mode reported: parallel detection, 100 */
}

static void bcm5334x_led_link_work(struct work_struct *work)
{
	struct bcm5334x *sw = container_of(to_delayed_work(work),
					   struct bcm5334x, led_link_work);
	int i;

	for (i = 0; i < ARRAY_SIZE(bcm5334x_gphy_addr); i++) {
		int a = bcm5334x_gphy_addr[i], bmsr;
		u32 v = 0;

		/* DSA ports: phylink reports the link (bcm5334x_dsa_link) */
		if (READ_ONCE(sw->dsa_ports) & BIT(i + 2))
			continue;
		bcm5334x_qgphy_read(sw, a, MII_BMSR);	/* latched low */
		bmsr = bcm5334x_qgphy_read(sw, a, MII_BMSR);
		if (bmsr >= 0 && (bmsr & BMSR_LSTATUS)) {
			int speed = bcm5334x_phy_speed(sw, true, 0, a);

			v = LED_LINK_UP | (speed == 2 ? LED_LINK_1000 : LED_LINK_100);
			if (speed != sw->umac_speed[i + 2])
				bcm5334x_umac_speed(sw, i + 2, speed);
		}
		writel(v, sw->cmic + CMIC_LEDUP0_DATA_RAM(LED_LINK(i + 2)));
	}
	/* B50220 copper ports 26-29 (ext. bus 1): TSC lane and XLMAC follow */
	for (i = 0; i < 4; i++) {
		static const u8 ext[4] = { 31, 0, 15, 16 };
		int a = ext[i], bmsr, speed;

		if (READ_ONCE(sw->dsa_ports) & BIT(26 + i))
			continue;
		bcm5334x_miim(sw, false, 1, a, MII_BMSR, false, 0);
		bmsr = bcm5334x_miim(sw, false, 1, a, MII_BMSR, false, 0);
		if (bmsr < 0 || !(bmsr & BMSR_LSTATUS))
			continue;
		speed = bcm5334x_phy_speed(sw, false, 1, a);
		if (speed != sw->tsc_speed[i])
			bcm5334x_tsc_speed(sw, i, speed);
	}
	schedule_delayed_work(&sw->led_link_work, msecs_to_jiffies(500));
}

/*
 * B50220 of ports 26-29 (front port14, port13, port16, port15): four LED
 * pins per port, mode per pin in RDB 0x01d (LED1/LED2) and 0x01e
 * (LED3/LED4), 4 bits each.
 */
#define B50220_RDB_LED_SEL1	0x01d
#define B50220_RDB_LED_SEL2	0x01e
#define B50220_LED_OFF		0xe
#define B50220_LED_ON		0xf

/* front order port13, port14, port15, port16: ext. bus 1 addresses */
static const struct { const char *name; u8 addr; } bcm5334x_b50220_front[] = {
	{ "port13", 0 }, { "port14", 31 }, { "port15", 16 }, { "port16", 15 },
};

static int bcm5334x_b50220_rdb(struct bcm5334x *sw, int addr, u16 reg,
			       bool write, u16 val)
{
	int ret;

	ret = bcm5334x_miim(sw, false, 1, addr, 0x1e, true, reg);
	if (ret)
		return ret;
	return bcm5334x_miim(sw, false, 1, addr, 0x1f, write, val);
}

/*
 * LED1..LED4 modes (4 bits each); bits 15:8 of the selectors kept. Under
 * the lock of the registered bus: the PHY driver reaches the same RDB
 * registers through it (LED and SFP set-up), and the two steps of an RDB
 * access must not interleave with its own.
 */
static void bcm5334x_b50220_led_modes(struct bcm5334x *sw, int addr,
				      const u8 *m)
{
	static const u16 reg[2] = { B50220_RDB_LED_SEL1, B50220_RDB_LED_SEL2 };
	struct mii_bus *bus = smp_load_acquire(&sw->b50220_bus);
	int i, v;

	if (bus)
		mutex_lock(&bus->mdio_lock);
	for (i = 0; i < 2; i++) {
		v = bcm5334x_b50220_rdb(sw, addr, reg[i], false, 0);
		if (v < 0)
			continue;
		bcm5334x_b50220_rdb(sw, addr, reg[i], true,
				    (v & 0xff00) | m[2 * i + 1] << 4 | m[2 * i]);
	}
	if (bus)
		mutex_unlock(&bus->mdio_lock);
}

/*
 * Pins: LED1 link green (1000, mode 0), LED2 link red (10/100, mode 1),
 * LED3 activity green (mode 3), LED4 unused (mode 6).
 */
static const u8 bcm5334x_b50220_led_dark[4] = {
	B50220_LED_OFF, B50220_LED_OFF, B50220_LED_OFF, B50220_LED_OFF };
static const u8 bcm5334x_b50220_led_lit[4] = {
	B50220_LED_ON, B50220_LED_OFF, B50220_LED_ON, B50220_LED_OFF };
static const u8 bcm5334x_b50220_led_status[4] = { 0, 1, 3, 6 };

/* chase light part 2: port13-16 after the jacks of the LED processor */
static void bcm5334x_b50220_led_work(struct work_struct *work)
{
	struct bcm5334x *sw = container_of(to_delayed_work(work),
					   struct bcm5334x, b50220_led_work);
	int n = ARRAY_SIZE(bcm5334x_b50220_front), i, step = sw->b50220_step;

	for (i = 0; i < n; i++)
		bcm5334x_b50220_led_modes(sw, bcm5334x_b50220_front[i].addr,
					  i == step ? bcm5334x_b50220_led_lit :
					  step < n ? bcm5334x_b50220_led_dark :
					  bcm5334x_b50220_led_status);
	if (step < n) {
		sw->b50220_step++;
		schedule_delayed_work(&sw->b50220_led_work,
				      msecs_to_jiffies(led_chase_ms));
	} else {
		dev_dbg(&sw->pdev->dev, "leds: chase done, status display\n");
	}
}

static int bcm5334x_setup_leds(struct bcm5334x *sw)
{
	struct device *dev = &sw->pdev->dev;
	u32 top = 0, v;
	int i, ret;

	writel(0, sw->cmic + CMIC_LEDUP0_CTRL);
	/* LED port i scans physical port i; the XLPORT block reversed */
	for (i = 0; i < 8; i++) {
		int p[4], j;

		for (j = 0; j < 4; j++)
			p[j] = 4 * i + 2 + j;
		if (p[0] == 26 || p[0] == 30)
			for (j = 0; j < 4; j++)
				p[j] = 4 * i + 2 + 3 - j;
		writel(p[0] | p[1] << 6 | p[2] << 12 | p[3] << 18,
		       sw->cmic + CMIC_LEDUP0_REMAP(i));
	}
	ret = bcm5334x_reg_set(sw, BLK_XLPORT(0), XLPORT_LED_CHAIN_CONFIG, 6);
	if (ret)
		return ret;
	/* XLPORT1 too; its ports are not bonded out on the BCM53344 */
	if (bcm5334x_reg_set(sw, BLK_XLPORT(1), XLPORT_LED_CHAIN_CONFIG, 6))
		dev_dbg(dev, "leds: xlport1 led chain config not written\n");
	for (i = 0; i < 256; i++) {
		writel(0, sw->cmic + CMIC_LEDUP0_DATA_RAM(i));
		writel(i < ARRAY_SIZE(bcm5334x_led_prog) ? bcm5334x_led_prog[i] : 0,
		       sw->cmic + CMIC_LEDUP0_PROG_RAM(i));
	}
	ret = bcm5334x_reg_read(sw, BLK_TOP, TOP_PARALLEL_LED_CTRL, &top);
	if (!ret)
		ret = bcm5334x_reg_set(sw, BLK_TOP, TOP_PARALLEL_LED_CTRL,
				       LED_SER2PAR_SEL | LED_FAULTDET_PDWN_L);
	bcm5334x_reg_read(sw, BLK_TOP, TOP_PARALLEL_LED_CTRL, &v);
	dev_dbg(dev, "leds: top_parallel_led_ctrl %#x -> %#lx, read back %#x%s\n",
		 top, LED_SER2PAR_SEL | LED_FAULTDET_PDWN_L, v, ret ? " (failed)" : "");
	if (ret)
		return ret;
	if (led_chase) {
		writel(bcm5334x_led_chase_order[0],
		       sw->cmic + CMIC_LEDUP0_DATA_RAM(LED_CHASE));
		writel(1, sw->cmic + CMIC_LEDUP0_DATA_RAM(LED_MODE));
	}
	writel(FIELD_PREP(LEDUP_START_DELAY, 6) |
	       FIELD_PREP(LEDUP_INTRA_PORT_DELAY, 5) | LEDUP_EN,
	       sw->cmic + CMIC_LEDUP0_CTRL);
	msleep(20);
	dev_dbg(dev, "leds: program %zu bytes, ctrl %#x status %#x\n",
		 ARRAY_SIZE(bcm5334x_led_prog), readl(sw->cmic + CMIC_LEDUP0_CTRL),
		 readl(sw->cmic + CMIC_LEDUP0_STATUS));
	if (led_chase) {
		sw->led_step = 0;
		schedule_delayed_work(&sw->led_work, 0);
	}
	schedule_delayed_work(&sw->led_link_work, 0);
	schedule_delayed_work(&sw->mib_work, msecs_to_jiffies(2000));
	{
		int i;

		for (i = 0; i < ARRAY_SIZE(bcm5334x_b50220_front); i++) {
			int a = bcm5334x_b50220_front[i].addr;

			/* expansion 0x7e = 0: RDB access */
			bcm5334x_miim(sw, false, 1, a, 0x17, true, 0x0f7e);
			bcm5334x_miim(sw, false, 1, a, 0x15, true, 0x0000);
			dev_dbg(dev, "leds: b50220 %s addr %d led_sel %#06x %#06x led_ctrl %#06x\n",
				 bcm5334x_b50220_front[i].name, a,
				 bcm5334x_b50220_rdb(sw, a, B50220_RDB_LED_SEL1, false, 0),
				 bcm5334x_b50220_rdb(sw, a, B50220_RDB_LED_SEL2, false, 0),
				 bcm5334x_b50220_rdb(sw, a, 0x019, false, 0));
		}
		/* dark until the chase light reaches them, else status */
		for (i = 0; i < ARRAY_SIZE(bcm5334x_b50220_front); i++)
			bcm5334x_b50220_led_modes(sw, bcm5334x_b50220_front[i].addr,
						  led_chase ? bcm5334x_b50220_led_dark :
						  bcm5334x_b50220_led_status);
	}
	return 0;
}


/*
 * debugfs: valid L2 entries (VLAN, port, flags); the MAC is shown with
 * its last two bytes only.
 */
/* debugfs: learn limits and counters, read only */
static int bcm5334x_limits_show(struct seq_file *m, void *unused)
{
	struct bcm5334x *sw = m->private;
	u32 v = 0;
	int i;

	bcm5334x_reg_read(sw, BLK_IPIPE, SYS_MAC_LIMIT_CONTROL, &v);
	seq_printf(m, "sys %#x (limit param %d)\n", v, mac_limit);
	for (i = 0; i < 158; i++) {
		u32 c = 0, l = 0;

		bcm5334x_mem_read(sw, BLK_IPIPE, PORT_OR_TRUNK_MAC_COUNT + i, &c, 1);
		bcm5334x_mem_read(sw, BLK_IPIPE, PORT_OR_TRUNK_MAC_LIMIT + i, &l, 1);
		if ((c & 0x7fff) || (l & MAC_LIMIT_DROP))
			seq_printf(m, "index %3d: count %u limit %lu drop %u\n", i,
				   c & 0x7fff, FIELD_GET(MAC_LIMIT, l),
				   !!(l & MAC_LIMIT_DROP));
	}
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(bcm5334x_limits);

static int bcm5334x_l2_show(struct seq_file *m, void *unused)
{
	struct bcm5334x *sw = m->private;
	int i, n = 0;

	for (i = 0; i < L2X_ENTRIES; i++) {
		u32 e[4] = { };

		if (bcm5334x_mem_read(sw, BLK_IPIPE, L2X + i, e, 4))
			break;
		if (!bcm5334x_field_get(e, 99, 1))		/* VALID */
			continue;
		n++;
		seq_printf(m, "%5d: key %u vlan %u mac ..:%02x:%02x port %u static %u hit da/sa %u/%u counted %u\n",
			   i, bcm5334x_field_get(e, 0, 2), bcm5334x_field_get(e, 2, 12),
			   bcm5334x_field_get(e, 22, 8), bcm5334x_field_get(e, 14, 8),
			   bcm5334x_field_get(e, 62, 6), bcm5334x_field_get(e, 97, 1),
			   bcm5334x_field_get(e, 101, 1), bcm5334x_field_get(e, 102, 1),
			   bcm5334x_field_get(e, 95, 1));
	}
	seq_printf(m, "%d valid entries\n", n);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(bcm5334x_l2);


/* ------------------------------------------------------------ MDIO buses */

static int bcm5334x_mdio_read(struct mii_bus *bus, int addr, int reg)
{
	struct bcm5334x *sw = bus->priv;
	bool in = bus == sw->mii_int;

	return bcm5334x_miim(sw, in, in ? 0 : 1, addr, reg, false, 0);
}

static int bcm5334x_mdio_write(struct mii_bus *bus, int addr, int reg,
			       u16 val)
{
	struct bcm5334x *sw = bus->priv;
	bool in = bus == sw->mii_int;

	return bcm5334x_miim(sw, in, in ? 0 : 1, addr, reg, true, val);
}

/* the internal (QGPHY) or external (B50220) bus, if the device tree has it */
static int bcm5334x_mdio_register(struct bcm5334x *sw, struct mii_bus **busp,
				  const char *node)
{
	struct device *dev = &sw->pdev->dev;
	struct device_node *np;
	struct mii_bus *bus;
	int ret;

	np = of_get_child_by_name(dev->of_node, node);
	if (!np)
		return 0;
	bus = devm_mdiobus_alloc(dev);
	if (!bus) {
		of_node_put(np);
		return -ENOMEM;
	}
	bus->name = node;
	snprintf(bus->id, MII_BUS_ID_SIZE, "%s-%s", dev_name(dev), node);
	bus->priv = sw;
	bus->parent = dev;
	bus->read = bcm5334x_mdio_read;
	bus->write = bcm5334x_mdio_write;
	*busp = bus;	/* the read callback tells the buses apart by it */
	ret = devm_of_mdiobus_register(dev, bus, np);
	of_node_put(np);
	if (ret)
		*busp = NULL;
	return ret;
}

/* ------------------------------------------------------------ DSA instances */

/*
 * Two DSA instances on one chip, each with its own uplink as the CPU port
 * and its own NP6Lite MAC as the conduit: tag_8021q encodes 32 ports per
 * switch (BCM5334X_AW_PORTS, the CPU port included). User port i is DSA
 * port i, the CPU port follows.
 * The instance is the switch index of "dsa,member" (each in a tree of its
 * own, so that their standalone VIDs differ in the switch ID bits).
 */
static const struct bcm5334x_dsa_layout {
	int n;		/* user ports */
	u8 hw[BCM5334X_AW_PORTS - 1];	/* switch port of each */
	u8 cpu;		/* uplink port */
} bcm5334x_dsa_layouts[] = {
	/* port1 .. port16 */
	{ 16, { 4, 5, 2, 3, 11, 10, 13, 12, 15, 14, 17, 16, 27, 26, 29, 28 }, 20 },
	/* ha1, ha2 */
	{ 2, { 6, 7 }, 21 },
};

/*
 * BCM53346 (FortiGate 100F): one instance, the 16 GE ports with an
 * internal QGPHY and the two SFP+ cages (XL ports 27 and 26, 10G XFI
 * lanes 1 and 0 of the TSC, no PHY) as its user ports, XL port 28 (10G
 * link to the NP) as its CPU port. Switch port of the jacks, found on the
 * board by link and MAC counters: port1 4, port2 5, wan1 8, x1 27, x2 26;
 * the others deduced from the port map of the stock switch SDK (physical
 * ports 2-9 reversed in its logical numbering, 10-29 unchanged; this
 * driver numbers the physical ports) and the stock names of the jacks,
 * then checked on the board. This table is the one place
 * that maps the jacks to switch ports: user port i in this order, the
 * labels come from the device tree (same order).
 */
static const struct bcm5334x_dsa_layout bcm5334x_dsa_layouts_xfi[] = {
	/* port1 port2 wan1 wan2 ha1 ha2 port3 .. port12, x1 x2 */
	{ 18, { 4, 5, 8, 9, 6, 7, 2, 3, 11, 10, 13, 12, 15, 14, 17, 16,
		27, 26 }, 28 },
};

/*
 * Without a device tree node the instance comes from platform data, which
 * holds 12 ports (DSA_MAX_PORTS): the first 11 user ports of the layout
 * and the CPU port, named here, the conduit given by the conduit parameter.
 */
static const char *const bcm5334x_pdata_names_xfi[] = {
	"port1", "port2", "wan1", "wan2", "ha1", "ha2",
	"port3", "port4", "port5", "port6", "port7",
};

struct bcm5334x_dsa {
	struct dsa_switch ds;
	struct bcm5334x *sw;
	const struct bcm5334x_dsa_layout *lay;
	u32 users;	/* switch ports of the used user ports */
	/* by user port (DSA port index), bitmaps too */
	struct net_device *br[BCM5334X_AW_PORTS];	/* bridge of each user port */
	u16 upvid[BCM5334X_AW_PORTS];	/* PVID the VLAN-aware bridge asks for */
	u16 aware_vid[BCM5334X_AW_PORTS];	/* bridge VLAN left by a VLAN-aware port */
	u32 br_nolearn;			/* bridged ports with "learning" off */
	u32 nolearn;			/* user ports not learning now */
	u32 xlt_on;			/* user ports translating 802.1Q tags */
	struct notifier_block xlt_nb;	/* 802.1Q devices, port uppers */
	/* BCM53346, cpu port XL 28: lock of XL 28/29 seen from the conduit carrier */
	struct delayed_work xl_work;
	u8 xl_bad_n;			/* reads in a row not locked */
	u8 xl_left;			/* link restarts still allowed since the conduit came up */
	u8 xl_told;			/* 1: locked told, 2: given up told */
	u16 xl_pcs[2];			/* last TSC 0xc154 of XL 28 and 29 */
	u32 xl_asked;			/* link restarts asked since the set-up */
	bool xl_off;			/* shut down: no check any more (rtnl) */
	bool xl_wait;			/* a link restart asked, its result not read yet */
	unsigned long xl_t_ask;		/* jiffies of the last link restart asked */
	unsigned long xl_t_good;	/* jiffies of the last lock told */
	u32 xl_back, xl_refused, xl_drops, xl_gave_up, xl_refills;	/* since the set-up */
	struct dentry *xl_dbg;		/* debugfs xl_link */
};

static int bcm5334x_dsa_hw(struct bcm5334x_dsa *d, int port)
{
	return port == d->lay->n ? d->lay->cpu : d->lay->hw[port];
}

static enum dsa_tag_protocol
bcm5334x_dsa_get_tag_protocol(struct dsa_switch *ds, int port,
			      enum dsa_tag_protocol mprot)
{
	return DSA_TAG_PROTO_BCM5334X_8021Q;
}

/* the flood group of a tag_8021q VID: VIDs 3072-4095 -> 0-1023 */
static int bcm5334x_dsa_l2mc(u16 vid)
{
	if (vid < 3072 || vid - 3072 >= L2MC_ZONE)
		return -EINVAL;
	return vid - 3072;
}

/* @vid is the standalone VID of a user port of @ds */
static bool bcm5334x_dsa_standalone(struct dsa_switch *ds, u16 vid)
{
	int i;

	for (i = 0; i < ds->num_ports; i++)
		if (dsa_is_user_port(ds, i) &&
		    vid == dsa_tag_8021q_standalone_vid(dsa_to_port(ds, i)))
			return true;
	return false;
}

static int bcm5334x_dsa_vlan_add(struct dsa_switch *ds, int port, u16 vid,
				 u16 flags)
{
	struct bcm5334x_dsa *d = ds->priv;
	struct bcm5334x *sw = d->sw;
	int hw = bcm5334x_dsa_hw(d, port), l2mc = bcm5334x_dsa_l2mc(vid);
	struct bcm5334x_vlan *v = &sw->vlan[vid];
	int ret;

	if (l2mc < 0)
		return l2mc;
	mutex_lock(&sw->cfg_lock);
	v->ll = bcm5334x_dsa_standalone(ds, vid);
	v->members |= BIT(hw);
	if (flags & BRIDGE_VLAN_INFO_UNTAGGED)
		v->untagged |= BIT(hw);
	else
		v->untagged &= ~BIT(hw);
	ret = bcm5334x_vlan_write(sw, vid, v->members, v->untagged, l2mc, true);
	if (!ret && (flags & BRIDGE_VLAN_INFO_PVID)) {
		ret = bcm5334x_port_tab_set(sw, hw, 24, 12, vid);	/* PORT_VID */
		if (!ret)
			sw->pvid[hw] = vid;
	}
	mutex_unlock(&sw->cfg_lock);
	dev_dbg(ds->dev, "vlan %u add port %d (switch port %d) flags %#x: members %#x untagged %#x: %d\n",
		vid, port, hw, flags, v->members, v->untagged, ret);
	return ret;
}

static int bcm5334x_dsa_vlan_del(struct dsa_switch *ds, int port, u16 vid)
{
	struct bcm5334x_dsa *d = ds->priv;
	struct bcm5334x *sw = d->sw;
	int hw = bcm5334x_dsa_hw(d, port), l2mc = bcm5334x_dsa_l2mc(vid);
	struct bcm5334x_vlan *v = &sw->vlan[vid];
	int ret = 0;

	if (l2mc < 0)
		return l2mc;
	mutex_lock(&sw->cfg_lock);
	/*
	 * A port joining a bridge leaves its standalone VLAN, yet the host
	 * still sends to that one port (not forwarded by the bridge: the
	 * software flow table, BPDUs), and only this VLAN reaches a single
	 * port. It stays a member: its PVID is a bridge VLAN, and only the
	 * link-local protocols (llproto) or, on a VLAN-aware port, a tag of
	 * this VID from the wire put a frame in it; the VLAN floods to the CPU
	 * port alone, and the tagger drops from a bridged port all but the
	 * link-local frames. In the stg_ll group, it stays open on a port the
	 * bridge blocks.
	 */
	if (bcm5334x_dsa_standalone(ds, vid)) {
		mutex_unlock(&sw->cfg_lock);
		return 0;
	}
	if (sw->pvid[hw] == vid) {
		ret = bcm5334x_port_tab_set(sw, hw, 24, 12, VID_DEAD);
		if (!ret)
			sw->pvid[hw] = VID_DEAD;
	}
	v->members &= ~BIT(hw);
	v->untagged &= ~BIT(hw);
	if (!ret)
		ret = bcm5334x_vlan_write(sw, vid, v->members, v->untagged,
					  l2mc, v->members);
	if (!v->members)
		v->ll = false;
	mutex_unlock(&sw->cfg_lock);
	return ret;
}

/*
 * VLANs of a VLAN-aware bridge. Only its ports parse tags and only they (and
 * their CPU port) enter these VLANs: the VLAN table is shared, and a port
 * outside would get the floods of a VID it merely asked for. cfg_lock held.
 */
static int bcm5334x_user_vlan_sync(struct bcm5334x *sw, u16 vid)
{
	struct bcm5334x_vlan *v = &sw->vlan[vid];
	u32 mem = v->want & sw->aware_ports;
	int bit, ret;

	if (!mem) {
		if (!v->l2mc)
			return 0;
		ret = bcm5334x_vlan_write(sw, vid, 0, 0, v->l2mc, false);
		clear_bit(v->l2mc - L2MC_USER, sw->l2mc_user);
		v->l2mc = 0;
		v->members = 0;
		v->untagged = 0;
		return ret;
	}
	if (!v->l2mc) {
		bit = find_first_zero_bit(sw->l2mc_user, L2MC_USER_N);
		if (bit >= L2MC_USER_N)
			return -ENOSPC;
		set_bit(bit, sw->l2mc_user);
		v->l2mc = L2MC_USER + bit;
	}
	v->members = mem;
	v->untagged = v->want_ut & mem;
	return bcm5334x_vlan_write(sw, vid, v->members, v->untagged, v->l2mc,
				   true);
}

/*
 * The VLAN-aware bridge as the hardware has it, for the flow offload of the
 * NP6Lite (bcm5334x_aware_vid): in the tagger data of each instance, the
 * user ports in each VLAN and those leaving it untagged, the PVID of each
 * port and how many VLANs it leaves untagged. cfg_lock held.
 */
static void bcm5334x_aware_publish(struct bcm5334x *sw)
{
	u16 nut[BCM5334X_AW_PORTS];
	unsigned int k, vid;
	int p;

	for (k = 0; k < ARRAY_SIZE(sw->dsa); k++) {
		struct bcm5334x_dsa *d = sw->dsa[k];
		struct bcm5334x_tagger_data *td;
		const struct bcm5334x_dsa_layout *l;
		u32 ports = 0;

		if (!d)
			continue;
		td = bcm5334x_tagger_data(&d->ds);
		if (!td)
			continue;
		l = d->lay;
		for (p = 0; p < l->n && p < BCM5334X_AW_PORTS; p++)
			if (dsa_is_user_port(&d->ds, p) &&
			    (sw->aware_ports & BIT(l->hw[p])))
				ports |= BIT(p);
		memset(nut, 0, sizeof(nut));
		WRITE_ONCE(td->aw_seq, td->aw_seq + 1);
		smp_wmb();
		WRITE_ONCE(td->aw_ports, ports);
		for (vid = 1; vid < 3072; vid++) {
			const struct bcm5334x_vlan *v = &sw->vlan[vid];
			u32 mem = 0, ut = 0;

			for (p = 0; ports && p < l->n && p < BCM5334X_AW_PORTS; p++) {
				if (!(ports & BIT(p)))
					continue;
				if (v->members & BIT(l->hw[p]))
					mem |= BIT(p);
				if (v->members & v->untagged & BIT(l->hw[p])) {
					ut |= BIT(p);
					nut[p]++;
				}
			}
			WRITE_ONCE(td->aw_mem[vid], mem);
			WRITE_ONCE(td->aw_ut[vid], ut);
		}
		for (p = 0; p < BCM5334X_AW_PORTS; p++) {
			WRITE_ONCE(td->aw_pvid[p], ports & BIT(p) ? d->upvid[p] : 0);
			WRITE_ONCE(td->aw_nut[p], nut[p]);
		}
		smp_wmb();
		WRITE_ONCE(td->aw_seq, td->aw_seq + 1);
	}
	atomic_inc(&bcm5334x_aware_gen);
}

static int bcm5334x_dsa_port_vlan_add(struct dsa_switch *ds, int port,
				      const struct switchdev_obj_port_vlan *vlan,
				      struct netlink_ext_ack *extack)
{
	struct bcm5334x_dsa *d = ds->priv;
	struct bcm5334x *sw = d->sw;
	int hw = bcm5334x_dsa_hw(d, port), ret;
	struct bcm5334x_vlan *v;
	u16 vid = vlan->vid;

	if (vid_is_dsa_8021q(vid)) {
		NL_SET_ERR_MSG_MOD(extack, "VIDs 3072-4095 are reserved");
		return -EBUSY;
	}
	v = &sw->vlan[vid];
	mutex_lock(&sw->cfg_lock);
	if (test_bit(vid, sw->xlt_ivid)) {
		mutex_unlock(&sw->cfg_lock);
		NL_SET_ERR_MSG_MOD(extack, "VID used internally to translate an 802.1Q device");
		return -EBUSY;
	}
	v->want |= BIT(hw);
	/* the CPU port always sees the tag: it tells the VLAN to the host */
	if ((vlan->flags & BRIDGE_VLAN_INFO_UNTAGGED) && !dsa_is_cpu_port(ds, port))
		v->want_ut |= BIT(hw);
	else
		v->want_ut &= ~BIT(hw);
	ret = bcm5334x_user_vlan_sync(sw, vid);
	if (!ret && !dsa_is_cpu_port(ds, port)) {
		if (vlan->flags & BRIDGE_VLAN_INFO_PVID)
			d->upvid[port] = vid;
		else if (d->upvid[port] == vid)
			d->upvid[port] = 0;
		if (sw->aware_ports & BIT(hw))
			ret = bcm5334x_port_tab_set(sw, hw, 24, 12,
						    d->upvid[port] ?: VID_DEAD);
	}
	bcm5334x_aware_publish(sw);
	mutex_unlock(&sw->cfg_lock);
	return ret;
}

static int bcm5334x_dsa_port_vlan_del(struct dsa_switch *ds, int port,
				      const struct switchdev_obj_port_vlan *vlan)
{
	struct bcm5334x_dsa *d = ds->priv;
	struct bcm5334x *sw = d->sw;
	int hw = bcm5334x_dsa_hw(d, port), ret = 0;
	struct bcm5334x_vlan *v;
	u16 vid = vlan->vid;

	if (vid_is_dsa_8021q(vid))
		return 0;
	v = &sw->vlan[vid];
	mutex_lock(&sw->cfg_lock);
	if (!dsa_is_cpu_port(ds, port) && d->upvid[port] == vid) {
		d->upvid[port] = 0;
		if (sw->aware_ports & BIT(hw))
			ret = bcm5334x_port_tab_set(sw, hw, 24, 12, VID_DEAD);
	}
	v->want &= ~BIT(hw);
	v->want_ut &= ~BIT(hw);
	if (!ret)
		ret = bcm5334x_user_vlan_sync(sw, vid);
	bcm5334x_aware_publish(sw);
	mutex_unlock(&sw->cfg_lock);
	return ret;
}

static int bcm5334x_xlt_event(struct notifier_block *nb, unsigned long event,
			      void *ptr);
static void bcm5334x_xl_link_work(struct work_struct *w);
static bool bcm5334x_xl_watch(struct bcm5334x_dsa *d);
static const struct file_operations bcm5334x_xl_link_fops;
static void bcm5334x_xlt_sync(struct bcm5334x_dsa *d, int port);

/*
 * Link-local frames of the user ports (01:80:c2:00:00:0x: STP, LACP,
 * 802.1X, LLDP). The Linux bridge never forwards them (but STP with STP
 * off): the switch must not either, and the host must see each one on
 * its port, as with an upstream DSA switch that traps them to its CPU
 * port. A user port in a bridge classifies its frames in the bridge VLAN,
 * which floods them to the other members in hardware: a neighbour then
 * receives its own BPDUs back and blocks its port.
 *
 * llproto (mask: 1 STP, LLC 0x42/0x42; 2 LLDP, 0x88cc; 4 EAPOL, 0x888e;
 * 8 slow protocols, 0x8809: LACP, marker; default 15): protocol based
 * VLANs (VLAN_PROTOCOL entries 12-15, matched on untagged frames) classify
 * these frames in the standalone VLAN of their user port, whatever its
 * port VID: the switch sends them to the CPU port only, tagged with that
 * VID, so the tagger gives them to their port (and leaves offload_fwd_mark
 * clear). Each port of the switch gets its own VLAN_PROTOCOL_DATA profile
 * (PORT_TAB.VLAN_PROTOCOL_DATA_INDEX = port number, 30 profiles of 16):
 * the standalone VID for a user port, the port VID read at set-up for any
 * other (no change for them, as the OpenBCM SDK fills the entries a port
 * does not use, trx/vlan.c). Profile data first, then the index, the
 * VLAN_PROTOCOL entries last. LLC entry: the ETHERTYPE field holds DSAP
 * and SSAP (OpenBCM bcm_port_protocol_vlan_add, frame type LLC).
 *
 * ll_drop (default Y): L2_USER_ENTRY 125-127 (the table is matched from
 * its lowest index) drop (DST_DISCARD) any frame to 01:80:c2:00:00:0x
 * classified in a tag_8021q bridge VLAN (VID 3072-4095 with a non-zero
 * VBID: bit 4, bit 5 or bit 9 set), i.e. a link-local frame that no
 * protocol entry took: none is flooded between bridged ports any more.
 * The 128 entries are read first: valid entries below 125 (boot firmware)
 * are logged, entries 125-127 must be empty or ours, else nothing is
 * written. Removed with the last DSA instance.
 *
 * A port blocked by STP keeps these frames with stg_ll (the standalone
 * VIDs in their own spanning tree group); with stg_ll=0 it drops what it
 * receives, BPDUs included.
 * Layouts: OpenMDK bcm56150_a0_defs.h (BCM53346 = BCM56150 family).
 */
#define VLAN_PROTOCOL		0x10000000	/* IPIPE memory, 16 x 1 word */
#define  VP_LLC			BIT(16)
#define  VP_ETHERII		BIT(18)
#define  VP_MATCH		(BIT(19) | BIT(20))	/* MATCHLOWER, MATCHUPPER */
#define VLAN_PROTOCOL_DATA	0x10040000	/* IPIPE memory, 30 profiles x 16, 2 words */
#define  VPD_VID		GENMASK(14, 3)	/* VLAN_ID (OVID); PRI, IVID, action 0 */
#define VPD_NUM			16
#define VPD_PROFILES		30
#define PT_VPD_INDEX		190		/* PORT_TAB VLAN_PROTOCOL_DATA_INDEX, 5 bits */
#define LL_VP_FIRST		12		/* entries 12-15 */
#define L2U			0x1c100000	/* IPIPE L2_USER_ENTRY, 128 x 6 words */
#define L2U_NUM			128
#define L2U_WORDS		6
#define L2U_OWN			125		/* entries 125-127 */

static const u32 bcm5334x_ll_vp[] = {
	0x4242 | VP_LLC | VP_MATCH,	/* llproto bit 0: STP */
	0x88cc | VP_ETHERII | VP_MATCH,	/* 1: LLDP */
	0x888e | VP_ETHERII | VP_MATCH,	/* 2: EAPOL */
	0x8809 | VP_ETHERII | VP_MATCH,	/* 3: slow protocols */
};

static const u16 bcm5334x_ll_brvid[][2] = {	/* VID, VID mask of entries 125-127 */
	{ 0xc10, 0xc10 }, { 0xc20, 0xc20 }, { 0xe00, 0xe00 },
};

static unsigned int llproto = 15;
module_param(llproto, uint, 0444);
MODULE_PARM_DESC(llproto, "link-local protocols of the user ports sent to the CPU port alone on the standalone VLAN of the port, mask: 1 STP, 2 LLDP, 4 EAPOL, 8 slow protocols (LACP); 0 = none, as before (default 15)");

static bool ll_drop = true;
module_param(ll_drop, bool, 0444);
MODULE_PARM_DESC(ll_drop, "Y = frames to 01:80:c2:00:00:0x classified in a bridge VLAN dropped by the switch, never flooded to the other bridged ports (L2_USER_ENTRY 125-127); N = as before (default Y)");

/* VLAN_PROTOCOL_DATA entries 12-15 of the profile of <port>: <vid> */
static int bcm5334x_ll_data(struct bcm5334x *sw, int port, u16 vid)
{
	int e, ret = 0;

	for (e = LL_VP_FIRST; e < VPD_NUM && !ret; e++) {
		u32 v[2] = { FIELD_PREP(VPD_VID, vid), 0 }, rb[2];
		u32 a = VLAN_PROTOCOL_DATA + VPD_NUM * port + e;

		ret = bcm5334x_mem_write(sw, BLK_IPIPE, a, v, 2);
		if (!ret)
			ret = bcm5334x_mem_read(sw, BLK_IPIPE, a, rb, 2);
		if (!ret && rb[0] != v[0])
			ret = -EIO;
	}
	return ret;
}

/* L2_USER_ENTRY dropping 01:80:c2:00:00:0x in the VLANs <vid>/<vmask> */
static void bcm5334x_ll_l2u(u32 *e, u16 vid, u16 vmask)
{
	memset(e, 0, L2U_WORDS * 4);
	bcm5334x_field_set(e, 0, 1, 1);			/* VALID */
	bcm5334x_field_set(e, 1, 32, 0xc2000000);	/* MAC_ADDR 01:80:c2:00:00:00 */
	bcm5334x_field_set(e, 33, 16, 0x0180);
	bcm5334x_field_set(e, 49, 12, vid);		/* VLAN_ID; KEY_TYPE 0 */
	bcm5334x_field_set(e, 70, 32, 0xfffffff0);	/* MASK: MAC_ADDR/44 */
	bcm5334x_field_set(e, 102, 16, 0xffff);
	bcm5334x_field_set(e, 118, 12, vmask);		/* VLAN_ID */
	bcm5334x_field_set(e, 130, 1, 1);		/* KEY_TYPE */
	bcm5334x_field_set(e, 147, 1, 1);		/* DST_DISCARD */
}

static int bcm5334x_ll_drop_set(struct bcm5334x *sw, bool on)
{
	u32 e[L2U_WORDS], want[L2U_WORDS], z[L2U_WORDS] = { };
	int i, n = 0, ret = 0;

	if (on) {
		for (i = 0; i < L2U_NUM && !ret; i++) {
			ret = bcm5334x_mem_read(sw, BLK_IPIPE, L2U + i, e, L2U_WORDS);
			if (ret || !(e[0] & 1))
				continue;
			if (i < L2U_OWN) {
				n++;
				dev_info(&sw->pdev->dev, "ll: L2_USER_ENTRY %d valid: %*ph\n",
					 i, L2U_WORDS * 4, e);
				continue;
			}
			bcm5334x_ll_l2u(want, bcm5334x_ll_brvid[i - L2U_OWN][0],
					bcm5334x_ll_brvid[i - L2U_OWN][1]);
			if (memcmp(e, want, sizeof(want))) {
				dev_warn(&sw->pdev->dev, "ll: L2_USER_ENTRY %d in use: %*ph, ll_drop not applied\n",
					 i, L2U_WORDS * 4, e);
				return -EBUSY;
			}
		}
	}
	for (i = L2U_OWN; i < L2U_NUM && !ret; i++) {
		bcm5334x_ll_l2u(want, bcm5334x_ll_brvid[i - L2U_OWN][0],
				bcm5334x_ll_brvid[i - L2U_OWN][1]);
		ret = bcm5334x_mem_write(sw, BLK_IPIPE, L2U + i, on ? want : z, L2U_WORDS);
		if (!ret)
			ret = bcm5334x_mem_read(sw, BLK_IPIPE, L2U + i, e, L2U_WORDS);
		if (!ret && (e[0] & 1) != on)
			ret = -EIO;
	}
	dev_info(&sw->pdev->dev, "ll: link-local drop in bridge VLANs %s (%d entries of the boot firmware): %d\n",
		 on ? "on" : "off", n, ret);
	return ret;
}

/*
 * Instance <d> set up (cfg_lock held): profiles of the ports not given one
 * yet, its user ports on their standalone VID, then the VLAN_PROTOCOL
 * entries and the drops (once). A failure leaves the frames as before.
 */
static int bcm5334x_ll_setup(struct bcm5334x_dsa *d)
{
	struct dsa_switch *ds = &d->ds;
	struct bcm5334x *sw = d->sw;
	int i, p, ret = 0;
	u32 pt[8];

	if (!(llproto & GENMASK(ARRAY_SIZE(bcm5334x_ll_vp) - 1, 0)))
		goto drop;
	for (p = 0; p < NUM_PORTS && p < VPD_PROFILES && !ret; p++) {
		u16 vid;

		if (d->users & BIT(p))
			continue;
		if (sw->ll_ports & BIT(p))
			continue;
		ret = bcm5334x_mem_read(sw, BLK_IPIPE, PORT_TAB + p, pt, 8);
		if (ret)
			break;
		vid = bcm5334x_field_get(pt, 24, 12);		/* PORT_VID */
		ret = bcm5334x_ll_data(sw, p, vid);
		if (!ret)
			ret = bcm5334x_port_tab_set(sw, p, PT_VPD_INDEX, 5, p);
		if (!ret)
			sw->ll_ports |= BIT(p);
	}
	for (i = 0; i < d->lay->n && !ret; i++) {
		if (!dsa_is_user_port(ds, i))
			continue;
		p = d->lay->hw[i];
		ret = bcm5334x_ll_data(sw, p, dsa_tag_8021q_standalone_vid(dsa_to_port(ds, i)));
		if (!ret)
			ret = bcm5334x_port_tab_set(sw, p, PT_VPD_INDEX, 5, p);
		if (!ret)
			sw->ll_ports |= BIT(p);
	}
	for (i = 0; i < ARRAY_SIZE(bcm5334x_ll_vp) && !ret && !sw->ll_vp; i++) {
		u32 v = llproto & BIT(i) ? bcm5334x_ll_vp[i] : 0, rb;

		ret = bcm5334x_mem_write(sw, BLK_IPIPE, VLAN_PROTOCOL + LL_VP_FIRST + i, &v, 1);
		if (!ret)
			ret = bcm5334x_mem_read(sw, BLK_IPIPE, VLAN_PROTOCOL + LL_VP_FIRST + i, &rb, 1);
		if (!ret && (rb & 0x1fffff) != v)
			ret = -EIO;
	}
	if (!ret)
		sw->ll_vp = true;
	dev_info(ds->dev, "ll: link-local protocols %#x of user ports %#x to the CPU port: %d\n",
		 llproto, d->users, ret);
	if (ret)
		return ret;
drop:
	if (ll_drop && !sw->ll_l2u && !bcm5334x_ll_drop_set(sw, true))
		sw->ll_l2u = true;
	return 0;
}

/*
 * Instance <d> torn down (cfg_lock held): its user ports back to VID_DEAD
 * (their port VID once out of DSA); with the last instance, the drops and
 * VLAN_PROTOCOL entries removed and every profile index back to 0.
 */
static void bcm5334x_ll_teardown(struct bcm5334x_dsa *d)
{
	struct bcm5334x *sw = d->sw;
	u32 z = 0;
	int i, p;

	for (i = 0; i < d->lay->n; i++) {
		p = d->lay->hw[i];
		if ((d->users & BIT(p)) && (sw->ll_ports & BIT(p)))
			bcm5334x_ll_data(sw, p, VID_DEAD);
	}
	if (sw->dsa[!d->ds.index])
		return;
	if (sw->ll_l2u && !bcm5334x_ll_drop_set(sw, false))
		sw->ll_l2u = false;
	for (i = 0; i < ARRAY_SIZE(bcm5334x_ll_vp) && sw->ll_vp; i++)
		bcm5334x_mem_write(sw, BLK_IPIPE, VLAN_PROTOCOL + LL_VP_FIRST + i, &z, 1);
	sw->ll_vp = false;
	for (p = 0; p < NUM_PORTS; p++)
		if (sw->ll_ports & BIT(p))
			bcm5334x_port_tab_set(sw, p, PT_VPD_INDEX, 5, 0);
	sw->ll_ports = 0;
}

static int bcm5334x_dsa_setup(struct dsa_switch *ds)
{
	struct bcm5334x_dsa *d = ds->priv;
	const struct bcm5334x_dsa_layout *l = d->lay;
	struct bcm5334x *sw = d->sw;
	u32 all = GENMASK(NUM_PORTS - 1, 0);
	struct bcm5334x_bulk b = { };
	u32 link = sw->link_bmap;
	int i, ret;

	if (!dsa_is_cpu_port(ds, l->n)) {
		dev_err(ds->dev, "port %d must be the CPU port\n", l->n);
		return -EINVAL;
	}
	for (i = 0; i < l->n; i++)
		if (dsa_is_user_port(ds, i))
			d->users |= BIT(l->hw[i]);
	if (d->users & (sw->link_bmap | READ_ONCE(sw->dsa_ports)) ||
	    sw->dsa[ds->index]) {
		dev_err(ds->dev, "ports %#x already in use\n", d->users);
		return -EBUSY;
	}
	sw->dsa[ds->index] = d;

	mutex_lock(&sw->cfg_lock);
	/* a user port reaches its CPU port only, the CPU port its user ports */
	for (i = 0; i < NUM_PORTS; i++)
		if (d->users & BIT(i))
			bcm5334x_mask_set(sw, &b, i, all & ~BIT(l->cpu));
	bcm5334x_mask_set(sw, &b, l->cpu, all & ~d->users);
	ret = b.bad ? -EIO : bcm5334x_masks_verify(sw);
	/*
	 * User ports take every frame as untagged (a tag stays payload) and
	 * add their PVID; the CPU port parses the tag_8021q tag (outer TPID
	 * 0, 0x8100). Hardware learning on all of them, but on the user ports
	 * named in the nolearn parameter.
	 */
	for (i = 0; i < NUM_PORTS && !ret; i++) {
		u32 cml = CML_LEARN_FWD;
		int p;

		if (!(d->users & BIT(i)) && i != l->cpu)
			continue;
		for (p = 0; p < l->n; p++)
			if (l->hw[p] == i && dsa_is_user_port(ds, p) &&
			    bcm5334x_nolearn_has(dsa_to_port(ds, p)->name)) {
				d->nolearn |= BIT(p);
				cml = CML_FWD;
			}
		ret = bcm5334x_port_tab_set(sw, i, 85, 4, i == l->cpu);	/* OUTER_TPID_ENABLE */
		if (!ret)
			ret = bcm5334x_port_tab_set(sw, i, 121, 4, cml);	/* CML_FLAGS_NEW */
		if (!ret)
			ret = bcm5334x_port_tab_set(sw, i, 125, 4, cml);	/* CML_FLAGS_MOVE */
	}
	if (!ret) {
		sw->link_bmap |= d->users | BIT(l->cpu);
		ret = bcm5334x_reg64_write(sw, BLK_IPIPE, EPC_LINK_BMAP,
					   sw->link_bmap);
	}
	if (!ret)
		WRITE_ONCE(sw->dsa_ports, sw->dsa_ports | d->users);
	mutex_unlock(&sw->cfg_lock);
	if (ret)
		goto undo;

	rtnl_lock();
	ret = dsa_tag_8021q_register(ds, htons(ETH_P_8021Q));
	rtnl_unlock();
	if (ret) {
		/* its context is freed but the pointer left: nothing to unregister */
		ds->tag_8021q_ctx = NULL;
		goto undo;
	}

	/* link-local frames to the CPU port, before the MACs receive */
	mutex_lock(&sw->cfg_lock);
	if (bcm5334x_ll_setup(d))
		dev_warn(ds->dev, "link-local frames left as they were\n");
	mutex_unlock(&sw->cfg_lock);

	/* the MACs last: masks and VLANs are in place */
	for (i = 0; i < NUM_PORTS && !ret; i++)
		if ((d->users & BIT(i)) || i == l->cpu)
			ret = bcm5334x_mac_enable(sw, i);
	dev_info(ds->dev, "switch %d: user ports %#x, cpu port %d: %d\n",
		 ds->index, d->users, l->cpu, ret);
	/* 802.1Q devices of the user ports (replayed for existing ones) */
	if (!ret) {
		d->xlt_nb.notifier_call = bcm5334x_xlt_event;
		ret = register_netdevice_notifier(&d->xlt_nb);
		if (ret)
			d->xlt_nb.notifier_call = NULL;
	}
	if (!ret && bcm5334x_xl_watch(d) && sw->debugfs)
		d->xl_dbg = debugfs_create_file("xl_link", 0400, sw->debugfs, d,
						&bcm5334x_xl_link_fops);
	if (!ret)
		return 0;

	/*
	 * The DSA core calls no teardown after a failed setup: undo what this
	 * instance set, in the order of teardown, so that a later probe of the
	 * same ports is not refused as busy. MACs already enabled stay so,
	 * behind closed masks, as after teardown.
	 */
	rtnl_lock();
	dsa_tag_8021q_unregister(ds);
	rtnl_unlock();
	mutex_lock(&sw->cfg_lock);
	bcm5334x_ll_teardown(d);
	mutex_unlock(&sw->cfg_lock);
undo:
	mutex_lock(&sw->cfg_lock);
	for (i = 0; i < NUM_PORTS; i++)
		if ((d->users & BIT(i)) || i == l->cpu)
			bcm5334x_mask_set(sw, &b, i, all);
	bcm5334x_masks_verify(sw);
	if (sw->link_bmap != link) {
		sw->link_bmap = link;
		bcm5334x_reg64_write(sw, BLK_IPIPE, EPC_LINK_BMAP, link);
	}
	WRITE_ONCE(sw->dsa_ports, sw->dsa_ports & ~d->users);
	sw->dsa[ds->index] = NULL;
	mutex_unlock(&sw->cfg_lock);
	return ret;
}

static int bcm5334x_dsa_aware_set(struct bcm5334x_dsa *d, int port, bool on);

/*
 * Egress masks of the user ports: the CPU port, and the other user ports
 * of the same bridge (same instance; between instances the CPU forwards)
 */
static int bcm5334x_dsa_masks(struct bcm5334x_dsa *d)
{
	const struct bcm5334x_dsa_layout *l = d->lay;
	struct bcm5334x *sw = d->sw;
	u32 all = GENMASK(NUM_PORTS - 1, 0);
	struct bcm5334x_bulk b = { };
	int i, j, ret;

	mutex_lock(&sw->cfg_lock);
	for (i = 0; i < l->n; i++) {
		u32 m = all & ~BIT(l->cpu);

		if (!(d->users & BIT(l->hw[i])))
			continue;
		for (j = 0; j < l->n && d->br[i]; j++)
			if (j != i && d->br[j] == d->br[i])
				m &= ~BIT(l->hw[j]);
		bcm5334x_mask_set(sw, &b, l->hw[i], m);
	}
	ret = b.bad ? -EIO : bcm5334x_masks_verify(sw);
	mutex_unlock(&sw->cfg_lock);
	return ret;
}

static int bcm5334x_dsa_bridge_join(struct dsa_switch *ds, int port,
				    struct dsa_bridge bridge,
				    bool *tx_fwd_offload,
				    struct netlink_ext_ack *extack)
{
	struct bcm5334x_dsa *d = ds->priv, *o = d->sw->dsa[!ds->index];
	int j, ret;

	/*
	 * A bridge over both instances: each would learn the host on its own
	 * CPU port and its mask drops the other's frames. Bridged in software
	 * (through the CPU) instead.
	 */
	for (j = 0; o && j < o->lay->n; j++)
		if (o->br[j] == bridge.dev) {
			NL_SET_ERR_MSG_MOD(extack,
					   "bridge spans both switch instances: bridged in software");
			return -EOPNOTSUPP;
		}

	/* the bridge VLAN first, then the masks open */
	ret = dsa_tag_8021q_bridge_join(ds, port, bridge, tx_fwd_offload,
					extack);
	if (ret)
		return ret;
	d->br[port] = bridge.dev;
	ret = bcm5334x_dsa_masks(d);
	if (ret) {
		d->br[port] = NULL;
		bcm5334x_dsa_masks(d);
		dsa_tag_8021q_bridge_leave(ds, port, bridge);
	}
	return ret;
}

static void bcm5334x_dsa_bridge_leave(struct dsa_switch *ds, int port,
				      struct dsa_bridge bridge)
{
	struct bcm5334x_dsa *d = ds->priv;

	/* the masks close first, then the standalone VLAN comes back */
	bcm5334x_dsa_aware_set(d, port, false);
	d->br[port] = NULL;
	bcm5334x_dsa_masks(d);
	dsa_tag_8021q_bridge_leave(ds, port, bridge);
}

/* state @v of switch port @hw in spanning tree group @stg, ingress and egress */
static int bcm5334x_stg_port(struct bcm5334x *sw, int stg, int hw, u32 v)
{
	u32 e[2];
	int ret;

	ret = bcm5334x_mem_read(sw, BLK_IPIPE, STG_TAB + stg, e, 2);
	if (!ret) {
		bcm5334x_field_set(e, 2 * hw, 2, v);
		ret = bcm5334x_mem_write(sw, BLK_IPIPE, STG_TAB + stg, e, 2);
	}
	if (!ret)
		ret = bcm5334x_mem_read(sw, BLK_EPIPE, EGR_VLAN_STG + stg, e, 2);
	if (!ret) {
		bcm5334x_field_set(e, 2 * hw, 2, v);
		ret = bcm5334x_mem_write(sw, BLK_EPIPE, EGR_VLAN_STG + stg, e, 2);
	}
	return ret;
}

/*
 * Spanning tree state of a user port, ingress and egress (0 disabled,
 * 1 blocking, 2 learning, 3 forwarding), in the group of the bridge VIDs
 * and VLANs. With stg_ll, the group of the standalone VIDs follows only
 * the disabled state (all frames dropped, BPDUs too): forwarding
 * otherwise, so that the BPDUs of a blocked port reach the host and those
 * of the host leave by it (the tagger keeps any other frame from leaving
 * a bridged port that does not forward). DSA also needs the state for the
 * receive path: a bridge VLAN frame goes to a port in learning or
 * forwarding state.
 */
static void bcm5334x_dsa_stp_state(struct dsa_switch *ds, int port, u8 state)
{
	struct bcm5334x_dsa *d = ds->priv;
	struct bcm5334x *sw = d->sw;
	int hw = bcm5334x_dsa_hw(d, port), ret;
	u32 v;

	switch (state) {
	case BR_STATE_DISABLED:
		v = 0;
		break;
	case BR_STATE_LEARNING:
		v = 2;
		break;
	case BR_STATE_FORWARDING:
		v = STP_FORWARD;
		break;
	default:	/* blocking, listening */
		v = 1;
		break;
	}
	mutex_lock(&sw->cfg_lock);
	ret = bcm5334x_stg_port(sw, BCM5334X_STG, hw, v);
	if (!ret && stg_ll)
		ret = bcm5334x_stg_port(sw, BCM5334X_STG_LL, hw,
					v ? STP_FORWARD : 0);
	mutex_unlock(&sw->cfg_lock);
	if (ret)
		dev_err(ds->dev, "port %d: stp state %u: %d\n", port, state, ret);
}

/*
 * Fast ageing: the learned (not static) L2 entries of a user port go, e.g.
 * when it leaves a bridge or stops forwarding. A walk over the whole hash
 * table (16384 entries); entries are cleared by index.
 */
static void bcm5334x_dsa_fast_age(struct dsa_switch *ds, int port)
{
	struct bcm5334x_dsa *d = ds->priv;
	struct bcm5334x *sw = d->sw;
	int hw = bcm5334x_dsa_hw(d, port), i, n = 0, ret = 0;
	static const u32 zero[4];

	mutex_lock(&sw->cfg_lock);
	for (i = 0; i < L2X_ENTRIES && !ret; i++) {
		u32 e[4];

		ret = bcm5334x_mem_read(sw, BLK_IPIPE, L2X + i, e, 4);
		if (ret || !bcm5334x_field_get(e, 99, 1) ||	/* VALID */
		    bcm5334x_field_get(e, 0, 2) ||		/* KEY_TYPE: bridge */
		    bcm5334x_field_get(e, 97, 1) ||		/* STATIC_BIT */
		    bcm5334x_field_get(e, 62, 6) != hw)		/* PORT_NUM */
			continue;
		ret = bcm5334x_mem_write(sw, BLK_IPIPE, L2X + i, zero, 4);
		n++;
	}
	mutex_unlock(&sw->cfg_lock);
	dev_dbg(ds->dev, "port %d: fast age, %d entries cleared: %d\n", port, n, ret);
}

/*
 * Learning of a user port: off when the nolearn parameter names it, or
 * while it is bridged with the "learning" flag of its bridge off; on
 * otherwise (also outside a bridge). Turned off, the addresses it learned
 * go. Called under RTNL.
 */
static int bcm5334x_dsa_learn_apply(struct bcm5334x_dsa *d, int port)
{
	struct bcm5334x *sw = d->sw;
	int hw = bcm5334x_dsa_hw(d, port), ret;
	bool off;
	u32 cml;

	off = bcm5334x_nolearn_has(dsa_to_port(&d->ds, port)->name) ||
	      (d->br[port] && (d->br_nolearn & BIT(port)));
	if (off == !!(d->nolearn & BIT(port)))
		return 0;
	cml = off ? CML_FWD : CML_LEARN_FWD;
	mutex_lock(&sw->cfg_lock);
	ret = bcm5334x_port_tab_set(sw, hw, 121, 4, cml);	/* CML_FLAGS_NEW */
	if (!ret)
		ret = bcm5334x_port_tab_set(sw, hw, 125, 4, cml);	/* CML_FLAGS_MOVE */
	mutex_unlock(&sw->cfg_lock);
	if (ret) {
		dev_err(d->ds.dev, "port %d: learning %s: %d\n", port,
			off ? "off" : "on", ret);
		return ret;
	}
	if (off) {
		d->nolearn |= BIT(port);
		bcm5334x_dsa_fast_age(&d->ds, port);
	} else {
		d->nolearn &= ~BIT(port);
	}
	dev_info(d->ds.dev, "port %d (%s): learning %s\n", port,
		 dsa_to_port(&d->ds, port)->name, off ? "off" : "on");
	return 0;
}

/* After a change of the nolearn parameter: all user ports of both instances */
static void bcm5334x_dsa_learn_all(struct bcm5334x *sw)
{
	int i, port;

	rtnl_lock();
	for (i = 0; i < ARRAY_SIZE(sw->dsa); i++) {
		struct bcm5334x_dsa *d;

		mutex_lock(&sw->cfg_lock);
		d = sw->dsa[i];
		mutex_unlock(&sw->cfg_lock);
		for (port = 0; d && port < d->lay->n; port++)
			if (dsa_is_user_port(&d->ds, port))
				bcm5334x_dsa_learn_apply(d, port);
	}
	rtnl_unlock();
}

/* Of the flags of a bridge port, only "learning" is offloaded */
static int bcm5334x_dsa_pre_bridge_flags(struct dsa_switch *ds, int port,
					 struct switchdev_brport_flags flags,
					 struct netlink_ext_ack *extack)
{
	return flags.mask & ~BR_LEARNING ? -EINVAL : 0;
}

/*
 * DSA turns "learning" off when a port leaves its bridge (standalone
 * ports do not learn in its model) and copies the flag of the bridge when
 * it joins. Here the flag only counts while the port is bridged: outside
 * a bridge the port learns unless the nolearn parameter names it.
 */
static int bcm5334x_dsa_bridge_flags(struct dsa_switch *ds, int port,
				     struct switchdev_brport_flags flags,
				     struct netlink_ext_ack *extack)
{
	struct bcm5334x_dsa *d = ds->priv;

	if (!(flags.mask & BR_LEARNING))
		return -EOPNOTSUPP;
	if (flags.val & BR_LEARNING)
		d->br_nolearn &= ~BIT(port);
	else
		d->br_nolearn |= BIT(port);
	return bcm5334x_dsa_learn_apply(d, port);
}

/*
 * Port in or out of VLAN-aware operation. In: it leaves the bridge VLAN (a
 * tag with that VID would pass the VLAN filter otherwise), takes the PVID of
 * the bridge, then starts to parse tags; out in the reverse order. Its
 * standalone VLAN stays for what the host sends, and the tagger ignores it on
 * receive. The filter of the port (EN_IFILTER) stays on.
 */
static int bcm5334x_dsa_aware_set(struct bcm5334x_dsa *d, int port, bool on)
{
	struct bcm5334x *sw = d->sw;
	int hw = bcm5334x_dsa_hw(d, port), cpu = d->lay->cpu, ret, i;
	u16 bvid = d->aware_vid[port];
	struct bcm5334x_vlan *v;
	bool was = sw->aware_ports & BIT(hw);
	u32 ports;

	if (was == on)
		return 0;
	if (on)
		bvid = dsa_tag_8021q_bridge_vid(dsa_port_bridge_num_get(dsa_to_port(&d->ds, port)));
	v = &sw->vlan[bvid];

	mutex_lock(&sw->cfg_lock);
	ports = sw->aware_ports;
	if (on) {
		ports |= BIT(hw) | BIT(cpu);
		v->members &= ~BIT(hw);
		v->untagged &= ~BIT(hw);
		ret = bcm5334x_vlan_write(sw, bvid, v->members, v->untagged,
					  bcm5334x_dsa_l2mc(bvid), true);
		if (!ret)
			ret = bcm5334x_port_tab_set(sw, hw, 24, 12,
						    d->upvid[port] ?: VID_DEAD);
		if (!ret)
			ret = bcm5334x_port_tab_set(sw, hw, 85, 4, 1);	/* OUTER_TPID_ENABLE */
		d->aware_vid[port] = bvid;
	} else {
		ports &= ~BIT(hw);
		if (!(ports & d->users))
			ports &= ~BIT(cpu);
		ret = bcm5334x_port_tab_set(sw, hw, 85, 4, 0);
		if (!ret)
			ret = bcm5334x_port_tab_set(sw, hw, 24, 12, sw->pvid[hw]);
		v->members |= BIT(hw);
		v->untagged |= BIT(hw);
		if (!ret)
			ret = bcm5334x_vlan_write(sw, bvid, v->members, v->untagged,
						  bcm5334x_dsa_l2mc(bvid), true);
		d->aware_vid[port] = 0;
	}
	sw->aware_ports = ports;
	if (!ports)
		sw->aware_br = NULL;
	/* user VLANs follow the membership */
	for (i = 1; i < 3072 && !ret; i++)
		if (sw->vlan[i].want & (BIT(hw) | BIT(cpu)))
			ret = bcm5334x_user_vlan_sync(sw, i);
	bcm5334x_aware_publish(sw);
	mutex_unlock(&sw->cfg_lock);
	return ret;
}

static int bcm5334x_dsa_vlan_filtering(struct dsa_switch *ds, int port,
				       bool filtering,
				       struct netlink_ext_ack *extack)
{
	struct bcm5334x_dsa *d = ds->priv;
	struct bcm5334x *sw = d->sw;
	struct net_device *br = dsa_port_bridge_dev_get(dsa_to_port(ds, port));
	int ret;

	if (dsa_is_cpu_port(ds, port))
		return 0;
	if (filtering) {
		if (!br) {
			NL_SET_ERR_MSG_MOD(extack, "VLAN filtering needs a bridge");
			return -EOPNOTSUPP;
		}
		/* one VLAN table: a second bridge would share its VIDs */
		mutex_lock(&sw->cfg_lock);
		if (sw->aware_br && sw->aware_br != br) {
			mutex_unlock(&sw->cfg_lock);
			NL_SET_ERR_MSG_MOD(extack, "only one VLAN-aware bridge is supported");
			return -EBUSY;
		}
		sw->aware_br = br;
		mutex_unlock(&sw->cfg_lock);
	}
	ret = bcm5334x_dsa_aware_set(d, port, filtering);
	if (!ret)
		bcm5334x_dsa_fast_age(ds, port);
	return ret;
}

static void bcm5334x_dsa_teardown(struct dsa_switch *ds)
{
	struct bcm5334x_dsa *d = ds->priv;
	struct bcm5334x *sw = d->sw;
	struct bcm5334x_bulk b = { };
	int i;

	if (d->xlt_nb.notifier_call)
		unregister_netdevice_notifier(&d->xlt_nb);
	debugfs_remove(d->xl_dbg);
	d->xl_dbg = NULL;
	cancel_delayed_work_sync(&d->xl_work);
	rtnl_lock();
	mutex_lock(&sw->cfg_lock);
	for (i = 0; i < XLT_MAX; i++)
		if (sw->xlt[i].d == d)
			sw->xlt[i].vdev = NULL;
	mutex_unlock(&sw->cfg_lock);
	for (i = 0; i < d->lay->n; i++)
		if (d->xlt_on & BIT(i) || dsa_is_user_port(ds, i))
			bcm5334x_xlt_sync(d, i);
	dsa_tag_8021q_unregister(ds);
	rtnl_unlock();
	mutex_lock(&sw->cfg_lock);
	for (i = 0; i < NUM_PORTS; i++)
		if ((d->users & BIT(i)) || i == d->lay->cpu)
			bcm5334x_mask_set(sw, &b, i, GENMASK(NUM_PORTS - 1, 0));
	bcm5334x_masks_verify(sw);
	bcm5334x_ll_teardown(d);
	WRITE_ONCE(sw->dsa_ports, sw->dsa_ports & ~d->users);
	sw->dsa[ds->index] = NULL;
	mutex_unlock(&sw->cfg_lock);
}

static void bcm5334x_dsa_get_caps(struct dsa_switch *ds, int port,
				  struct phylink_config *config)
{
	struct bcm5334x_dsa *d = ds->priv;
	int hw = bcm5334x_dsa_hw(d, port);

	if (d->sw->chip->xl_xfi) {
		if (hw >= 26) {
			/* 10G XFI lane of the TSC, fixed link */
			__set_bit(PHY_INTERFACE_MODE_10GBASER,
				  config->supported_interfaces);
			config->mac_capabilities = MAC_10000FD;
			return;
		}
		/* UniMAC with an internal QGPHY */
		__set_bit(PHY_INTERFACE_MODE_INTERNAL, config->supported_interfaces);
		__set_bit(PHY_INTERFACE_MODE_GMII, config->supported_interfaces);
		config->mac_capabilities = MAC_10 | MAC_100 | MAC_1000FD;
		return;
	}
	if (hw >= 18 && hw <= 25) {
		/* uplink to the NP6Lite: QSGMII lane forced to 1000/full */
		__set_bit(PHY_INTERFACE_MODE_INTERNAL, config->supported_interfaces);
		config->mac_capabilities = MAC_1000FD;
		return;
	}
	if (hw >= 26) {
		/* TSC lane, SGMII to a B50220 */
		__set_bit(PHY_INTERFACE_MODE_SGMII, config->supported_interfaces);
	} else {
		/* UniMAC with an internal QGPHY */
		__set_bit(PHY_INTERFACE_MODE_INTERNAL, config->supported_interfaces);
		__set_bit(PHY_INTERFACE_MODE_GMII, config->supported_interfaces);
	}
	config->mac_capabilities = MAC_10 | MAC_100 | MAC_1000FD;
}

/* link of a DSA port from phylink: MAC/TSC speed and the LED data */
static void bcm5334x_dsa_link(struct phylink_config *config, bool up,
			      int speed)
{
	struct dsa_port *dp = dsa_phylink_to_port(config);
	struct bcm5334x_dsa *d = dp->ds->priv;
	struct bcm5334x *sw = d->sw;
	int hw = bcm5334x_dsa_hw(d, dp->index);
	int code = speed == SPEED_1000 ? 2 : speed == SPEED_100 ? 1 : 0;

	if (sw->chip->xl_xfi) {
		/* the XL ports stay at 10G; no LED program on this board */
		if (hw < 26 && up && code != sw->umac_speed[hw])
			bcm5334x_umac_speed(sw, hw, code);
		return;
	}
	if (hw >= 18 && hw <= 25)
		return;
	if (hw >= 26) {
		if (up && code != sw->tsc_speed[hw - 26])
			bcm5334x_tsc_speed(sw, hw - 26, code);
		return;	/* the B50220 drives its LEDs itself */
	}
	if (up && code != sw->umac_speed[hw])
		bcm5334x_umac_speed(sw, hw, code);
	writel(up ? LED_LINK_UP | (code == 2 ? LED_LINK_1000 : LED_LINK_100) : 0,
	       sw->cmic + CMIC_LEDUP0_DATA_RAM(LED_LINK(hw)));
}

static void bcm5334x_dsa_mac_config(struct phylink_config *config,
				    unsigned int mode,
				    const struct phylink_link_state *state)
{
}

static void bcm5334x_dsa_mac_link_down(struct phylink_config *config,
				       unsigned int mode,
				       phy_interface_t interface)
{
	bcm5334x_dsa_link(config, false, 0);
}

static void bcm5334x_dsa_mac_link_up(struct phylink_config *config,
				     struct phy_device *phy, unsigned int mode,
				     phy_interface_t interface, int speed,
				     int duplex, bool tx_pause, bool rx_pause)
{
	bcm5334x_dsa_link(config, true, speed);
}

/*
 * xl_xfi: an SFP+ cage (XL port 26 or 27, a user port) has no PHY: its
 * link is the one of its TSC lane, 10G XFI only. TSC_PCS_LIVE bit 1 (the
 * PCS of the lane has block lock and no fault) is polled by phylink; an
 * empty cage or a module without signal reads as no link. The type of the
 * module is not read (no access to the I2C of the cages): a 1G module is
 * not supported.
 */
static struct bcm5334x_cage_pcs *bcm5334x_pcs_to_cage(struct phylink_pcs *pcs)
{
	return container_of(pcs, struct bcm5334x_cage_pcs, pcs);
}

static unsigned int bcm5334x_cage_pcs_inband_caps(struct phylink_pcs *pcs,
						phy_interface_t interface)
{
	return LINK_INBAND_DISABLE;
}

static void bcm5334x_cage_pcs_get_state(struct phylink_pcs *pcs,
				      unsigned int neg_mode,
				      struct phylink_link_state *state)
{
	struct bcm5334x_cage_pcs *x = bcm5334x_pcs_to_cage(pcs);
	int v = bcm5334x_tsc(x->sw, x->lane, x->lane, TSC_PCS_LIVE, false, 0);

	state->link = v >= 0 && (v & TSC_PCS_LINK);
	state->an_complete = state->link;
	state->speed = state->link ? SPEED_10000 : SPEED_UNKNOWN;
	state->duplex = state->link ? DUPLEX_FULL : DUPLEX_UNKNOWN;
	state->pause = 0;
}

static int bcm5334x_cage_pcs_config(struct phylink_pcs *pcs,
				  unsigned int neg_mode,
				  phy_interface_t interface,
				  const unsigned long *advertising,
				  bool permit_pause_to_mac)
{
	return 0;	/* the lane stays as bcm5334x_init_xfi() set it */
}

static void bcm5334x_cage_pcs_an_restart(struct phylink_pcs *pcs)
{
}

static const struct phylink_pcs_ops bcm5334x_cage_pcs_ops = {
	.pcs_inband_caps	= bcm5334x_cage_pcs_inband_caps,
	.pcs_get_state		= bcm5334x_cage_pcs_get_state,
	.pcs_config		= bcm5334x_cage_pcs_config,
	.pcs_an_restart		= bcm5334x_cage_pcs_an_restart,
};

static struct phylink_pcs *
bcm5334x_dsa_mac_select_pcs(struct phylink_config *config,
			    phy_interface_t interface)
{
	struct dsa_port *dp = dsa_phylink_to_port(config);
	struct bcm5334x_dsa *d = dp->ds->priv;
	struct bcm5334x *sw = d->sw;
	int hw = bcm5334x_dsa_hw(d, dp->index);

	if (!sw->chip->xl_xfi || !dsa_port_is_user(dp) || hw < 26 || hw > 27 ||
	    interface != PHY_INTERFACE_MODE_10GBASER)
		return NULL;
	return &sw->cage_pcs[hw - 26].pcs;
}

static void bcm5334x_cage_pcs_init(struct bcm5334x *sw)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(sw->cage_pcs); i++) {
		struct bcm5334x_cage_pcs *x = &sw->cage_pcs[i];

		x->sw = sw;
		x->lane = i;
		x->pcs.ops = &bcm5334x_cage_pcs_ops;
		x->pcs.poll = true;
		__set_bit(PHY_INTERFACE_MODE_10GBASER,
			  x->pcs.supported_interfaces);
	}
}

static const struct phylink_mac_ops bcm5334x_phylink_mac_ops = {
	.mac_select_pcs	= bcm5334x_dsa_mac_select_pcs,
	.mac_config	= bcm5334x_dsa_mac_config,
	.mac_link_down	= bcm5334x_dsa_mac_link_down,
	.mac_link_up	= bcm5334x_dsa_mac_link_up,
};

/* ---------------------------------------------- 802.1Q devices on user ports */

/*
 * An 802.1Q device on a standalone user port (port1.10). Without help, a
 * frame tagged 10 entering port1 reaches the CPU port with two tags, the
 * standalone tag_8021q VID of port1 and 10: the NP6Lite keys a flow on one
 * VLAN only. The switch translates instead: VLAN_XLATE puts a frame from
 * port1 tagged 10 on an internal VLAN (port1 and the CPU port, both
 * tagged), so it reaches the CPU port with one tag; EGR_VLAN_XLATE gives a
 * frame of the internal VLAN leaving port1 the tag 10 back. The tag driver
 * maps the internal VID to port1 and 10 (tagger_data), the NP6Lite keys
 * and pushes it like a standalone VID.
 *
 * Such a port parses tags (OUTER_TPID_ENABLE) and drops a tagged frame
 * that misses VLAN_XLATE (VT_MISS_DROP): a VID it has no 802.1Q device
 * for, or an internal VID sent from outside, never enters a VLAN. VID 0
 * (priority tag) is mapped to its standalone VID. Untagged frames take the
 * standalone VID as before. On egress, a frame of any other VLAN misses
 * EGR_VLAN_XLATE and leaves as before (no drop, no untag on a miss).
 *
 * Translated only while the port has no master (no bridge, no bond): a
 * bridged port takes the VLANs of its bridge. The host sends to port1.10
 * as before, on the standalone VLAN with the 802.1Q tag inside.
 */
static int bcm5334x_table_op(struct bcm5334x *sw, int op, int blk, u32 base,
			     const u32 *e, int n)
{
	u32 wr[SCHAN_WORDS], rd[2] = { };
	int ret;

	wr[0] = SCHAN_HDR(op, blk, n * 4);
	wr[1] = base;
	memcpy(&wr[2], e, n * 4);
	ret = bcm5334x_schan_op(sw, wr, n + 2, rd, 2);
	dev_dbg(&sw->pdev->dev, "table op %#x %#010x %*ph: reply %#010x %#010x: %d\n",
		op, base, n * 4, e, rd[0], rd[1], ret);
	return ret;
}

/*
 * Insert an entry and look it up: in place only if the lookup answers
 * LOOKUP_DONE with the very entry (the insert reply tells a new entry from
 * a replaced one, but how it tells a full bucket is not established). A
 * missing egress entry would let a frame of an internal VLAN leave the
 * port with the internal VID: never taken for inserted unless found.
 */
static int bcm5334x_table_insert(struct bcm5334x *sw, int blk, u32 base,
				 const u32 *e, int n)
{
	u32 wr[SCHAN_WORDS], rd[6] = { };
	int ret;

	ret = bcm5334x_table_op(sw, SCHAN_TABLE_INSERT, blk, base, e, n);
	if (ret)
		return ret;
	wr[0] = SCHAN_HDR(SCHAN_TABLE_LOOKUP, blk, n * 4);
	wr[1] = base;
	memcpy(&wr[2], e, n * 4);
	ret = bcm5334x_schan_op(sw, wr, n + 2, rd, n + 2);
	/* EVEN_PARITY (VLAN_XLATE bit 114, EGR_VLAN_XLATE bit 86) is no key */
	bcm5334x_field_set(&rd[2], n == 4 ? 114 : 86, 1, 0);
	if (!ret && (rd[0] >> 26 != SCHAN_TABLE_LOOKUP + 1 ||
		     memcmp(&rd[2], e, n * 4)))
		ret = -EIO;
	if (ret)
		dev_err(&sw->pdev->dev, "table %#010x: entry %*ph not in place after insert (reply %#010x %#010x): %d\n",
			base, n * 4, e, rd[0], rd[1], ret);
	return ret;
}

static void bcm5334x_xlt_ing_entry(u32 *e, int hw, u16 ovid, u16 nvid)
{
	memset(e, 0, 4 * sizeof(*e));
	bcm5334x_field_set(e, 0, 1, 1);			/* VALID */
	bcm5334x_field_set(e, 1, 3, XLT_KEY_OVID);	/* KEY_TYPE */
	bcm5334x_field_set(e, 4, 6, hw);		/* PORT_NUM (MODULE_ID 0, T 0) */
	bcm5334x_field_set(e, 18, 12, ovid);		/* OVID */
	bcm5334x_field_set(e, 46, 12, nvid);		/* NEW_OVID */
	bcm5334x_field_set(e, 83, 6, XLT_PROFILE);	/* TAG_ACTION_PROFILE_PTR */
}

static void bcm5334x_xlt_egr_entry(u32 *e, int hw, u16 ivid, u16 vid)
{
	memset(e, 0, 3 * sizeof(*e));
	bcm5334x_field_set(e, 0, 1, 1);			/* VALID (ENTRY_TYPE 0) */
	bcm5334x_field_set(e, 4, 12, ivid);		/* OVID */
	bcm5334x_field_set(e, 16, 6, hw);		/* PORT_GROUP_ID */
	bcm5334x_field_set(e, 41, 12, vid);		/* NEW_OVID */
	bcm5334x_field_set(e, 74, 6, XLT_PROFILE);	/* TAG_ACTION_PROFILE_PTR */
}

/*
 * Translation of switch port @hw on or off; cfg_lock held. On: the key and
 * the miss drop first, the tag parsing last; off in the reverse order.
 * The egress port group is the switch port number (unique).
 */
static int bcm5334x_xlt_port(struct bcm5334x *sw, int hw, u16 svid, bool on)
{
	u32 e[4], v = 0;
	int ret;

	if (on) {
		bcm5334x_xlt_ing_entry(e, hw, 0, svid);
		ret = bcm5334x_table_insert(sw, BLK_IPIPE, VLAN_XLATE, e, 4);
		if (!ret)
			ret = bcm5334x_reg_read(sw, BLK_EPIPE, EGR_PORT | hw, &v);
		if (!ret)
			ret = bcm5334x_reg_write(sw, BLK_EPIPE, EGR_PORT | hw,
						 (v & ~EGR_PORT_VT_GROUP) |
						 FIELD_PREP(EGR_PORT_VT_GROUP, hw));
		if (!ret)
			ret = bcm5334x_reg_write(sw, BLK_EPIPE, EGR_VLAN_CONTROL_1 | hw,
						 REMARK_OUTER_DOT1P | EGR_VT_ENABLE);
		if (!ret)
			ret = bcm5334x_port_tab_set(sw, hw, 111, 3, XLT_KEY_OVID); /* VT_KEY_TYPE */
		if (!ret)
			ret = bcm5334x_port_tab_set(sw, hw, 114, 1, 1);	/* VT_KEY_TYPE_USE_GLP */
		if (!ret)
			ret = bcm5334x_port_tab_set(sw, hw, 1, 1, 1);	/* VT_MISS_DROP */
		if (!ret)
			ret = bcm5334x_port_tab_set(sw, hw, 2, 1, 1);	/* VT_ENABLE */
		if (!ret)
			ret = bcm5334x_port_tab_set(sw, hw, 85, 4, 1);	/* OUTER_TPID_ENABLE */
		return ret;
	}
	ret = bcm5334x_port_tab_set(sw, hw, 85, 4, 0);
	if (!ret)
		ret = bcm5334x_port_tab_set(sw, hw, 2, 1, 0);
	if (!ret)
		ret = bcm5334x_port_tab_set(sw, hw, 1, 1, 0);
	if (!ret)
		ret = bcm5334x_reg_write(sw, BLK_EPIPE, EGR_VLAN_CONTROL_1 | hw,
					 REMARK_OUTER_DOT1P);
	bcm5334x_xlt_ing_entry(e, hw, 0, svid);
	bcm5334x_table_op(sw, SCHAN_TABLE_DELETE, BLK_IPIPE, VLAN_XLATE, e, 4);
	return ret;
}

/* one translation on (an internal VID, its VLAN, both entries) or off */
static int bcm5334x_xlt_set(struct bcm5334x *sw, struct bcm5334x_xlt *x,
			    bool on)
{
	struct bcm5334x_dsa *d = x->d;
	struct bcm5334x_tagger_data *td = bcm5334x_tagger_data(&d->ds);
	int hw = bcm5334x_dsa_hw(d, x->port), cpu = d->lay->cpu, ret, bit, i;
	u32 e[4];

	if (on) {
		for (i = XLT_IVID_TOP; i > XLT_IVID_TOP - XLT_IVID_N; i--)
			if (!test_bit(i, sw->xlt_ivid) && !sw->vlan[i].want &&
			    !sw->vlan[i].members)
				break;
		if (i == XLT_IVID_TOP - XLT_IVID_N)
			return -ENOSPC;
		bit = find_first_zero_bit(sw->l2mc_user, L2MC_USER_N);
		if (bit >= L2MC_USER_N)
			return -ENOSPC;
		set_bit(bit, sw->l2mc_user);
		set_bit(i, sw->xlt_ivid);
		x->ivid = i;
		x->l2mc = L2MC_USER + bit;
		/*
		 * The egress entry in place before the VLAN exists: a frame
		 * of the internal VLAN never leaves the port untranslated.
		 * The ingress entry last: nothing enters the VLAN before.
		 */
		bcm5334x_xlt_egr_entry(e, hw, x->ivid, x->vid);
		ret = bcm5334x_table_insert(sw, BLK_EPIPE, EGR_VLAN_XLATE, e, 3);
		if (!ret)
			ret = bcm5334x_vlan_write(sw, x->ivid, BIT(hw) | BIT(cpu),
						  0, x->l2mc, true);
		bcm5334x_xlt_ing_entry(e, hw, x->vid, x->ivid);
		if (!ret)
			ret = bcm5334x_table_insert(sw, BLK_IPIPE, VLAN_XLATE, e, 4);
		if (!ret && td)
			WRITE_ONCE(td->xlt[x->ivid], BCM5334X_XLT_VALID |
				   FIELD_PREP(BCM5334X_XLT_PORT, x->port) |
				   FIELD_PREP(BCM5334X_XLT_VID, x->vid));
		if (!ret)
			return 0;
		/* undone below */
	}
	if (!x->ivid)
		return 0;
	/*
	 * Off in the reverse order: nothing enters the VLAN any more, then
	 * the VLAN goes (a frame the NP6Lite still sends with the internal
	 * VID is dropped), the egress entry last.
	 */
	if (td)
		WRITE_ONCE(td->xlt[x->ivid], 0);
	bcm5334x_xlt_ing_entry(e, hw, x->vid, x->ivid);
	bcm5334x_table_op(sw, SCHAN_TABLE_DELETE, BLK_IPIPE, VLAN_XLATE, e, 4);
	ret = bcm5334x_vlan_write(sw, x->ivid, 0, 0, x->l2mc, false);
	bcm5334x_xlt_egr_entry(e, hw, x->ivid, x->vid);
	bcm5334x_table_op(sw, SCHAN_TABLE_DELETE, BLK_EPIPE, EGR_VLAN_XLATE, e, 3);
	clear_bit(x->l2mc - L2MC_USER, sw->l2mc_user);
	clear_bit(x->ivid, sw->xlt_ivid);
	x->ivid = 0;
	x->l2mc = 0;
	return on ? -EIO : ret;
}

/*
 * Bring the translations of user port @port of @d to what they should be:
 * on while the port has no master, off otherwise. RTNL held.
 */
static void bcm5334x_xlt_sync(struct bcm5334x_dsa *d, int port)
{
	struct bcm5334x *sw = d->sw;
	struct dsa_port *dp = dsa_to_port(&d->ds, port);
	int hw = bcm5334x_dsa_hw(d, port), i, n = 0, ret = 0;
	bool want, aged = false;

	want = dp && dp->user && !netdev_master_upper_dev_get(dp->user);
	mutex_lock(&sw->cfg_lock);
	for (i = 0; i < XLT_MAX; i++)
		n += sw->xlt[i].vdev && sw->xlt[i].d == d &&
		     sw->xlt[i].port == port;
	want = want && n;
	if (!want && (d->xlt_on & BIT(port))) {
		/* parsing off first, then the entries */
		ret = bcm5334x_xlt_port(sw, hw, dsa_tag_8021q_standalone_vid(dp),
					false);
		d->xlt_on &= ~BIT(port);
		aged = true;
	}
	for (i = 0; i < XLT_MAX; i++) {
		struct bcm5334x_xlt *x = &sw->xlt[i];

		if (!x->d || x->d != d || x->port != port)
			continue;
		if (!x->vdev || !want) {
			if (x->ivid)
				bcm5334x_xlt_set(sw, x, false);
			if (!x->vdev)
				x->d = NULL;
		} else if (!x->ivid) {
			ret = bcm5334x_xlt_set(sw, x, true);
			if (ret)
				dev_err(d->ds.dev, "port %d: VID %u not translated: %d\n",
					port, x->vid, ret);
		}
	}
	if (want && !(d->xlt_on & BIT(port))) {
		ret = bcm5334x_xlt_port(sw, hw, dsa_tag_8021q_standalone_vid(dp),
					true);
		if (ret)
			bcm5334x_xlt_port(sw, hw, dsa_tag_8021q_standalone_vid(dp),
					  false);
		else
			d->xlt_on |= BIT(port);
	}
	mutex_unlock(&sw->cfg_lock);
	if (aged)
		bcm5334x_dsa_fast_age(&d->ds, port);
	if (ret)
		dev_err(d->ds.dev, "port %d: VLAN translation: %d\n", port, ret);
}

/* the user port of @dev on instance @d, or -1 */
static int bcm5334x_xlt_user(struct bcm5334x_dsa *d, struct net_device *dev)
{
	struct dsa_port *dp;

	if (!dev)
		return -1;
	dp = dsa_port_from_netdev(dev);
	if (IS_ERR_OR_NULL(dp))
		return -1;
	return dp->ds == &d->ds && dsa_port_is_user(dp) ? dp->index : -1;
}

/*
 * BCM53346, cpu port XL 28: the watch of the PCS of the two lanes of the
 * 10G link to the NP (XL 28 and 29). The link is good only when both PCS
 * are locked (TSC 0xc154 bits 1:0). First read 1 s after the conduit gets
 * a carrier (the NP side of the link set up), then one read every
 * BCM5334X_XL_POLL_MS while it is up; not locked on BCM5334X_XL_BAD_N
 * reads BCM5334X_XL_BAD_MS apart (at boot or later in service): a link
 * restart asked to the conduit (ethtool -r: the NP cycles its SERDES
 * block and sets its side up again, within its own budget), read again
 * BCM5334X_XL_SETTLE_MS after it, at most xl_restarts times; the budget is
 * back once both PCS stay locked BCM5334X_XL_REFILL_MS, or when the
 * conduit comes up again. Past it: told once, the reads go on, nothing
 * asked. A link found locked is never touched; nothing is written here
 * but the TSC block selects of a read, as the ports file does.
 */
static unsigned int xl_restarts = 3;
module_param(xl_restarts, uint, 0644);
MODULE_PARM_DESC(xl_restarts, "BCM53346 with a DSA instance, cpu port XL 28: link restarts (ethtool -r of the conduit: a SERDES cycle of the NP) asked when the PCS of XL port 28 or 29 (TSC 0xc154 bits 1:0) is not locked on 3 reads 500 ms apart, read once a second while the conduit has a carrier; one at a time, read again 2 s after it, at most this many in a row, the budget back after 60 s locked or when the conduit comes up again; all the words of XL ports 26-29 are logged first (default 3; 0: never asked, only told)");

#define BCM5334X_XL_BAD_N	3
#define BCM5334X_XL_BAD_MS	500	/* not locked for 1 s at least before a link restart */
#define BCM5334X_XL_FIRST_MS	1000	/* first read after the carrier: the lanes were just set up */
#define BCM5334X_XL_POLL_MS	1000	/* reads while the link is up */
#define BCM5334X_XL_SETTLE_MS	2000	/* first read after a link restart */
#define BCM5334X_XL_REFILL_MS	60000	/* locked this long: the budget is back */

/*
 * every word of XL ports 26-29, read only (the words of the xl file of
 * the read-only mode and the XLPORT packet counters): to the log before
 * a link restart is asked, as the failure is rare, or to <m>
 */
static void bcm5334x_xl_dump(struct bcm5334x_dsa *d, struct seq_file *m)
{
	static const u16 lw[] = { 0x9000, TSC_PMD_LIVE, TSC_PCS_LIVE, 0xc254, 0xc100, 0xc111, 0xc130,
				  0x9003, 0x9009, 0xc011, 0xc021, 0xc113, 0xc131, 0xc134, 0xc146,
				  0xc142, 0xc143, 0xc153, 0xc152, 0xc14e, 0xc148 };
	struct bcm5334x *sw = d->sw;
	char line[ARRAY_SIZE(lw) * 10 + 1];
	int lane, i, v, n;
	u64 rx, tx, fcs, ctrl;

	for (lane = 0; lane < 4; lane++) {
		for (i = 0, n = 0; i < ARRAY_SIZE(lw); i++) {
			v = bcm5334x_tsc(sw, lane, lane, lw[i], false, 0);
			n += scnprintf(line + n, sizeof(line) - n, " %04x=%04x", lw[i],
				       v < 0 ? 0xffff : v);
		}
		rx = tx = fcs = ctrl = 0;
		bcm5334x_reg64_read(sw, BLK_XLPORT(0), XLMAC_CTRL | lane, &ctrl);
		bcm5334x_reg64_read(sw, BLK_XLPORT(0), XLPORT_RPKT | lane, &rx);
		bcm5334x_reg64_read(sw, BLK_XLPORT(0), XLPORT_TPKT | lane, &tx);
		bcm5334x_reg64_read(sw, BLK_XLPORT(0), XLPORT_RFCS | lane, &fcs);
		if (m)
			seq_printf(m, "xldump port %d:%s xlmac_ctrl %llx rpkt %llu tpkt %llu rfcs %llu\n",
				   26 + lane, line, ctrl, rx, tx, fcs);
		else
			dev_info(d->ds.dev, "xldump port %d:%s xlmac_ctrl %llx rpkt %llu tpkt %llu rfcs %llu\n",
				 26 + lane, line, ctrl, rx, tx, fcs);
	}
}

static bool bcm5334x_xl_watch(struct bcm5334x_dsa *d)
{
	return d->sw->chip->xl_xfi && d->lay->cpu == 28;
}

static struct net_device *bcm5334x_xl_conduit(struct bcm5334x_dsa *d)
{
	return dsa_to_port(&d->ds, d->lay->n)->conduit;
}

static void bcm5334x_xl_link_work(struct work_struct *w)
{
	struct bcm5334x_dsa *d = container_of(to_delayed_work(w), struct bcm5334x_dsa, xl_work);
	struct net_device *c = bcm5334x_xl_conduit(d);
	unsigned int budget = min_t(unsigned int, READ_ONCE(xl_restarts), U8_MAX);
	unsigned long due;
	bool bad = false;
	int i, v, ret;

	if (READ_ONCE(d->xl_off) || !c || !netif_running(c) || !netif_carrier_ok(c))
		return;
	/* a link restart asked: its first read not before the settle time */
	due = d->xl_t_ask + msecs_to_jiffies(BCM5334X_XL_SETTLE_MS);
	if (d->xl_wait && time_before(jiffies, due)) {
		mod_delayed_work(system_wq, &d->xl_work, due - jiffies);
		return;
	}
	for (i = 0; i < 2; i++) {
		v = bcm5334x_tsc(d->sw, 2 + i, 2 + i, TSC_PCS_LIVE, false, 0);
		d->xl_pcs[i] = v < 0 ? 0xffff : v;
		bad |= v < 0 || (v & 3) != 3;
	}
	if (!bad) {
		if (d->xl_wait) {
			d->xl_wait = false;
			d->xl_back++;
			dev_warn(d->ds.dev, "XL ports 28/29: PCS locked again (%#06x %#06x) %u ms after link restart %u, link back (%u restarts left)\n",
				 d->xl_pcs[0], d->xl_pcs[1], jiffies_to_msecs(jiffies - d->xl_t_ask),
				 d->xl_asked, d->xl_left);
		}
		if (d->xl_told != 1) {
			dev_info(d->ds.dev, "XL ports 28/29: PCS locked (%#06x %#06x) with %s up\n",
				 d->xl_pcs[0], d->xl_pcs[1], c->name);
			d->xl_t_good = jiffies;
		}
		d->xl_told = 1;
		d->xl_bad_n = 0;
		if (d->xl_left < budget &&
		    time_after_eq(jiffies, d->xl_t_good + msecs_to_jiffies(BCM5334X_XL_REFILL_MS))) {
			d->xl_left = budget;
			d->xl_refills++;
			dev_info(d->ds.dev, "XL ports 28/29: PCS locked for %u s: %u link restarts allowed again\n",
				 BCM5334X_XL_REFILL_MS / 1000, budget);
		}
		mod_delayed_work(system_wq, &d->xl_work, msecs_to_jiffies(BCM5334X_XL_POLL_MS));
		return;
	}
	if (++d->xl_bad_n < BCM5334X_XL_BAD_N) {
		mod_delayed_work(system_wq, &d->xl_work, msecs_to_jiffies(BCM5334X_XL_BAD_MS));
		return;
	}
	if (d->xl_told == 1) {
		d->xl_drops++;
		d->xl_told = 0;
		dev_warn(d->ds.dev, "XL ports 28/29: PCS %#06x %#06x, lock lost with %s up after %u s locked\n",
			 d->xl_pcs[0], d->xl_pcs[1], c->name,
			 jiffies_to_msecs(jiffies - d->xl_t_good) / 1000);
	}
	if (d->xl_wait) {
		d->xl_wait = false;
		dev_warn(d->ds.dev, "XL ports 28/29: PCS %#06x %#06x, still not locked %u ms after link restart %u\n",
			 d->xl_pcs[0], d->xl_pcs[1], jiffies_to_msecs(jiffies - d->xl_t_ask),
			 d->xl_asked);
	}
	/* never wait for the rtnl here (the teardown cancels this work) */
	if (!rtnl_trylock()) {
		mod_delayed_work(system_wq, &d->xl_work, msecs_to_jiffies(100));
		return;
	}
	d->xl_bad_n = 0;
	if (d->xl_off || !netif_running(c) || !netif_carrier_ok(c)) {
		rtnl_unlock();
		return;
	}
	if (!d->xl_left || !budget) {
		rtnl_unlock();
		if (d->xl_told != 2) {
			d->xl_gave_up++;
			dev_err(d->ds.dev, "XL ports 28/29: PCS %#06x %#06x, not locked with %s up: no link restart left (xl_restarts %u, asked %u), link left down; read on, the budget back after %u s locked or when %s comes up again\n",
				d->xl_pcs[0], d->xl_pcs[1], c->name, READ_ONCE(xl_restarts),
				d->xl_asked, BCM5334X_XL_REFILL_MS / 1000, c->name);
		}
		d->xl_told = 2;
		mod_delayed_work(system_wq, &d->xl_work, msecs_to_jiffies(BCM5334X_XL_POLL_MS));
		return;
	}
	d->xl_left--;
	d->xl_asked++;
	d->xl_told = 0;
	dev_warn(d->ds.dev, "XL ports 28/29: PCS %#06x %#06x, not locked with %s up, words before the link restart:\n",
		 d->xl_pcs[0], d->xl_pcs[1], c->name);
	bcm5334x_xl_dump(d, NULL);
	ret = c->ethtool_ops && c->ethtool_ops->nway_reset ?
	      c->ethtool_ops->nway_reset(c) : -EOPNOTSUPP;
	if (!ret) {
		d->xl_wait = true;
		d->xl_t_ask = jiffies;
	} else {
		d->xl_refused++;
	}
	rtnl_unlock();
	dev_warn(d->ds.dev, "XL ports 28/29: link restart asked to %s (%u in all, %u left): %d\n",
		 c->name, d->xl_asked, d->xl_left, ret);
	/* read again after it, whatever the carrier events; after a refused one too */
	mod_delayed_work(system_wq, &d->xl_work,
			 msecs_to_jiffies(ret ? BCM5334X_XL_POLL_MS : BCM5334X_XL_SETTLE_MS));
}

/* debugfs "xl_link": the watch of XL 28/29 and every word of XL ports 26-29, read only */
static int bcm5334x_xl_link_show(struct seq_file *m, void *unused)
{
	struct bcm5334x_dsa *d = m->private;
	static const char *const told[] = { "not locked", "locked", "given up" };
	unsigned int t = READ_ONCE(d->xl_told);

	seq_printf(m, "watch: %s%s, PCS %#06x %#06x at the last read, link restarts left %u of %u, asked %u, link back after one %u, refused %u, locks lost %u, given up %u, budget back %u\n",
		   t < ARRAY_SIZE(told) ? told[t] : "?", READ_ONCE(d->xl_wait) ? " (link restart asked)" : "",
		   READ_ONCE(d->xl_pcs[0]), READ_ONCE(d->xl_pcs[1]), READ_ONCE(d->xl_left),
		   min_t(unsigned int, READ_ONCE(xl_restarts), U8_MAX), READ_ONCE(d->xl_asked),
		   READ_ONCE(d->xl_back), READ_ONCE(d->xl_refused), READ_ONCE(d->xl_drops),
		   READ_ONCE(d->xl_gave_up), READ_ONCE(d->xl_refills));
	bcm5334x_xl_dump(d, m);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(bcm5334x_xl_link);

/* the conduit up: a new budget; with a carrier: a check of XL 28/29 */
static void bcm5334x_xl_event(struct bcm5334x_dsa *d, struct net_device *dev,
			      unsigned long event)
{
	if (d->xl_off || !bcm5334x_xl_watch(d) || dev != bcm5334x_xl_conduit(d))
		return;
	if (event == NETDEV_UP) {
		d->xl_left = min_t(unsigned int, READ_ONCE(xl_restarts), U8_MAX);
		d->xl_wait = false;
		d->xl_told = 0;
	}
	if (netif_running(dev) && netif_carrier_ok(dev)) {
		d->xl_bad_n = 0;
		mod_delayed_work(system_wq, &d->xl_work, msecs_to_jiffies(BCM5334X_XL_FIRST_MS));
	}
}

static int bcm5334x_xlt_event(struct notifier_block *nb, unsigned long event,
			      void *ptr)
{
	struct bcm5334x_dsa *d = container_of(nb, struct bcm5334x_dsa, xlt_nb);
	struct net_device *dev = netdev_notifier_info_to_dev(ptr);
	struct bcm5334x *sw = d->sw;
	struct bcm5334x_xlt *x = NULL;
	int port, i;
	u16 vid;

	switch (event) {
	case NETDEV_UP:
	case NETDEV_CHANGE:
		bcm5334x_xl_event(d, dev, event);
		return NOTIFY_DONE;
	case NETDEV_CHANGEUPPER:
		/* a bridge or a bond above the port, or none any more */
		port = bcm5334x_xlt_user(d, dev);
		if (port >= 0)
			bcm5334x_xlt_sync(d, port);
		return NOTIFY_DONE;
	case NETDEV_REGISTER:
	case NETDEV_UNREGISTER:
		break;
	default:
		return NOTIFY_DONE;
	}
	if (!is_vlan_dev(dev) || vlan_dev_vlan_proto(dev) != htons(ETH_P_8021Q))
		return NOTIFY_DONE;
	port = bcm5334x_xlt_user(d, vlan_dev_real_dev(dev));
	vid = vlan_dev_vlan_id(dev);
	if (port < 0 || !vid)
		return NOTIFY_DONE;
	mutex_lock(&sw->cfg_lock);
	for (i = 0; i < XLT_MAX; i++) {
		if (event == NETDEV_UNREGISTER && sw->xlt[i].vdev == dev) {
			sw->xlt[i].vdev = NULL;	/* undone by bcm5334x_xlt_sync */
			x = &sw->xlt[i];
			break;
		}
		if (event == NETDEV_REGISTER && !sw->xlt[i].d) {
			x = &sw->xlt[i];
			x->vdev = dev;
			x->d = d;
			x->port = port;
			x->vid = vid;
			x->ivid = 0;
			break;
		}
	}
	mutex_unlock(&sw->cfg_lock);
	if (!x && event == NETDEV_REGISTER)
		dev_warn(d->ds.dev, "%s: more than %d translated VLANs: in software\n",
			 dev->name, XLT_MAX);
	if (x)
		bcm5334x_xlt_sync(d, port);
	return NOTIFY_DONE;
}

/* debugfs xlt: the 802.1Q devices of the user ports and their translation */
static int bcm5334x_xlt_show(struct seq_file *m, void *unused)
{
	struct bcm5334x *sw = m->private;
	int i;

	mutex_lock(&sw->cfg_lock);
	for (i = 0; i < XLT_MAX; i++) {
		struct bcm5334x_xlt *x = &sw->xlt[i];

		if (!x->d)
			continue;
		seq_printf(m, "switch %d port %u vid %u ivid %u l2mc %u port_on %d%s\n",
			   x->d->ds.index, x->port, x->vid, x->ivid, x->l2mc,
			   !!(x->d->xlt_on & BIT(x->port)),
			   x->vdev ? "" : " (going)");
	}
	mutex_unlock(&sw->cfg_lock);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(bcm5334x_xlt);

/* bits of ING_EVENT_DEBUG, by position (17, 24, 25, 29, 30: reserved) */
static const char * const bcm5334x_ing_events[32] = {
	[0] = "vxlt_miss", [1] = "bpdu", [2] = "protocol_pkt", [3] = "cml",
	[4] = "src_route", [5] = "l2src_discard", [6] = "l2src_static_move",
	[7] = "l2dst_discard", [8] = "cfi_or_l3disable", [9] = "higig_mh_type1",
	[10] = "disc_stage", [11] = "invalid_vlan", [12] = "pdisc", [13] = "rfildr",
	[14] = "rimdr", [15] = "rdrop_pbm_zero", [16] = "vfp", [18] = "dsl2he",
	[19] = "dsl3he", [20] = "dsl4he", [21] = "dsicmp", [22] = "dsfrag",
	[23] = "mtuerr", [26] = "hg_failover_port_down", [27] = "hghdre",
	[28] = "mcidxe", [31] = "parityd",
};

/*
 * debugfs ing_event: ING_EVENT_DEBUG, the drop events of the ingress
 * pipeline seen since it was last cleared (any port, no count). A read has
 * no side effect; writing 0 clears it (volatile, as at a reset).
 */
static int bcm5334x_ing_event_show(struct seq_file *m, void *unused)
{
	struct bcm5334x *sw = m->private;
	u32 v;
	int i, ret;

	ret = bcm5334x_reg_read(sw, BLK_IPIPE, ING_EVENT_DEBUG, &v);
	if (ret) {
		seq_printf(m, "ing_event_debug: read failed (%d)\n", ret);
		return 0;
	}
	seq_printf(m, "ing_event_debug %#010x", v);
	for (i = 0; i < 32; i++)
		if (v & BIT(i))
			seq_printf(m, " %s", bcm5334x_ing_events[i] ?: "reserved");
	seq_putc(m, '\n');
	seq_printf(m, "xl_len_check %d\n", xl_len_check);
	for (i = 0; i < 4; i++) {
		if (!(sw->xl_rsv_set & BIT(i)))
			continue;
		ret = bcm5334x_reg_read(sw, BLK_XLPORT(0), XLPORT_MAC_RSV_MASK | i, &v);
		if (sw->xl_rsv_fail[i])
			seq_printf(m, "xl port %d rsv_mask %s failed (%d) before %#010x wanted %#010x read back %#010x",
				   26 + i, sw->xl_rsv_fail[i], sw->xl_rsv_err[i],
				   sw->xl_rsv[i][0], sw->xl_rsv[i][1], sw->xl_rsv[i][2]);
		else
			seq_printf(m, "xl port %d rsv_mask before %#010x set %#010x", 26 + i,
				   sw->xl_rsv[i][0], sw->xl_rsv[i][2]);
		if (ret)
			seq_puts(m, " now (read failed)\n");
		else
			seq_printf(m, " now %#010x\n", v);
	}
	return 0;
}

static int bcm5334x_ing_event_open(struct inode *inode, struct file *file)
{
	return single_open(file, bcm5334x_ing_event_show, inode->i_private);
}

static ssize_t bcm5334x_ing_event_write(struct file *file, const char __user *ubuf,
					size_t len, loff_t *ppos)
{
	struct bcm5334x *sw = ((struct seq_file *)file->private_data)->private;
	u32 v;
	int ret;

	ret = kstrtou32_from_user(ubuf, len, 0, &v);
	if (ret)
		return ret;
	if (v)
		return -EINVAL;
	ret = bcm5334x_reg_write(sw, BLK_IPIPE, ING_EVENT_DEBUG, 0);
	return ret ? ret : len;
}

static const struct file_operations bcm5334x_ing_event_fops = {
	.owner = THIS_MODULE,
	.open = bcm5334x_ing_event_open,
	.read = seq_read,
	.write = bcm5334x_ing_event_write,
	.llseek = seq_lseek,
	.release = single_release,
};

/*
 * debugfs stg: the spanning tree groups of the bridge (1) and of the
 * standalone VIDs (2), read back, then the group of each tag_8021q VID in
 * use, from VLAN_TAB and EGR_VLAN
 */
static int bcm5334x_stg_show(struct seq_file *m, void *unused)
{
	struct bcm5334x *sw = m->private;
	u32 in[4] = { }, out[3] = { };
	int stg, vid, ret;

	mutex_lock(&sw->cfg_lock);
	seq_printf(m, "stg_ll %d\n", stg_ll);
	for (stg = BCM5334X_STG; stg <= BCM5334X_STG_LL; stg++) {
		ret = bcm5334x_mem_read(sw, BLK_IPIPE, STG_TAB + stg, in, 2);
		if (!ret)
			ret = bcm5334x_mem_read(sw, BLK_EPIPE, EGR_VLAN_STG + stg,
						out, 2);
		seq_printf(m, "stg %d ingress %08x%08x egress %08x%08x%s\n", stg,
			   in[1], in[0], out[1], out[0], ret ? " (read failed)" : "");
	}
	for (vid = 3072; vid < VLAN_N_VID; vid++) {
		const struct bcm5334x_vlan *v = &sw->vlan[vid];

		if (!v->members)
			continue;
		ret = bcm5334x_mem_read(sw, BLK_IPIPE, VLAN_TAB + vid, in, 4);
		if (!ret)
			ret = bcm5334x_mem_read(sw, BLK_EPIPE, EGR_VLAN + vid, out, 3);
		if (ret) {
			seq_printf(m, "vid %d (read failed)\n", vid);
			continue;
		}
		seq_printf(m, "vid %d members %#x standalone %d stg ingress %u egress %u\n",
			   vid, v->members, v->ll, bcm5334x_field_get(in, 39, 9),
			   bcm5334x_field_get(out, 60, 8));
	}
	mutex_unlock(&sw->cfg_lock);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(bcm5334x_stg);

static void bcm5334x_dsa_get_stats64(struct dsa_switch *ds, int port,
				     struct rtnl_link_stats64 *st)
{
	struct bcm5334x_dsa *d = ds->priv;
	struct bcm5334x *sw = d->sw;
	struct bcm5334x_mib *m = &sw->mib[bcm5334x_dsa_hw(d, port)];

	spin_lock(&sw->mib_lock);
	st->rx_packets = m->acc[BCM5334X_MIB_RPKT];
	st->rx_bytes = m->acc[BCM5334X_MIB_RBYT];
	st->tx_packets = m->acc[BCM5334X_MIB_TPKT];
	st->tx_bytes = m->acc[BCM5334X_MIB_TBYT];
	st->multicast = m->acc[BCM5334X_MIB_RMCA];
	st->rx_crc_errors = m->acc[BCM5334X_MIB_RFCS];
	st->rx_length_errors = m->acc[BCM5334X_MIB_RUND] +
			       m->acc[BCM5334X_MIB_ROVR] +
			       m->acc[BCM5334X_MIB_RJBR];
	st->rx_errors = st->rx_crc_errors + st->rx_length_errors;
	st->tx_errors = m->acc[BCM5334X_MIB_TERR];
	spin_unlock(&sw->mib_lock);
}

static int bcm5334x_dsa_connect_tag_protocol(struct dsa_switch *ds,
					     enum dsa_tag_protocol proto)
{
	return proto == DSA_TAG_PROTO_BCM5334X_8021Q ? 0 : -EPROTONOSUPPORT;
}

static const struct dsa_switch_ops bcm5334x_dsa_ops = {
	.get_tag_protocol	= bcm5334x_dsa_get_tag_protocol,
	.setup			= bcm5334x_dsa_setup,
	.teardown		= bcm5334x_dsa_teardown,
	.phylink_get_caps	= bcm5334x_dsa_get_caps,
	.tag_8021q_vlan_add	= bcm5334x_dsa_vlan_add,
	.tag_8021q_vlan_del	= bcm5334x_dsa_vlan_del,
	.port_bridge_join	= bcm5334x_dsa_bridge_join,
	.port_bridge_leave	= bcm5334x_dsa_bridge_leave,
	.port_vlan_filtering	= bcm5334x_dsa_vlan_filtering,
	.port_vlan_add		= bcm5334x_dsa_port_vlan_add,
	.port_vlan_del		= bcm5334x_dsa_port_vlan_del,
	.port_stp_state_set	= bcm5334x_dsa_stp_state,
	.port_fast_age		= bcm5334x_dsa_fast_age,
	.port_pre_bridge_flags	= bcm5334x_dsa_pre_bridge_flags,
	.port_bridge_flags	= bcm5334x_dsa_bridge_flags,
	.connect_tag_protocol	= bcm5334x_dsa_connect_tag_protocol,
	.get_stats64		= bcm5334x_dsa_get_stats64,
};

/*
 * xl_xfi: the PHYs of the user ports, through the MDIO bus DSA creates for
 * the switch: the address of user port i is i, translated here to the
 * internal QGPHY of its switch port (bcm5334x_gphy_addr). Nothing else on
 * that bus.
 */
static int bcm5334x_dsa_phy_addr(struct dsa_switch *ds, int port)
{
	struct bcm5334x_dsa *d = ds->priv;
	int hw;

	if (port < 0 || port >= d->lay->n)
		return -ENODEV;
	hw = d->lay->hw[port];
	if (hw < 2 || hw >= 2 + ARRAY_SIZE(bcm5334x_gphy_addr))
		return -ENODEV;
	return bcm5334x_gphy_addr[hw - 2];
}

static int bcm5334x_dsa_phy_read(struct dsa_switch *ds, int port, int reg)
{
	struct bcm5334x_dsa *d = ds->priv;
	int addr = bcm5334x_dsa_phy_addr(ds, port);

	return addr < 0 ? 0xffff : bcm5334x_qgphy_read(d->sw, addr, reg);
}

static int bcm5334x_dsa_phy_write(struct dsa_switch *ds, int port, int reg,
				  u16 val)
{
	struct bcm5334x_dsa *d = ds->priv;
	int addr = bcm5334x_dsa_phy_addr(ds, port);

	return addr < 0 ? -ENODEV : bcm5334x_qgphy_write(d->sw, addr, reg, val);
}

/* xl_xfi: the same operations, and the PHYs of the user ports */
static const struct dsa_switch_ops bcm5334x_dsa_ops_xfi = {
	.get_tag_protocol	= bcm5334x_dsa_get_tag_protocol,
	.setup			= bcm5334x_dsa_setup,
	.teardown		= bcm5334x_dsa_teardown,
	.phy_read		= bcm5334x_dsa_phy_read,
	.phy_write		= bcm5334x_dsa_phy_write,
	.phylink_get_caps	= bcm5334x_dsa_get_caps,
	.tag_8021q_vlan_add	= bcm5334x_dsa_vlan_add,
	.tag_8021q_vlan_del	= bcm5334x_dsa_vlan_del,
	.port_bridge_join	= bcm5334x_dsa_bridge_join,
	.port_bridge_leave	= bcm5334x_dsa_bridge_leave,
	.port_vlan_filtering	= bcm5334x_dsa_vlan_filtering,
	.port_vlan_add		= bcm5334x_dsa_port_vlan_add,
	.port_vlan_del		= bcm5334x_dsa_port_vlan_del,
	.port_stp_state_set	= bcm5334x_dsa_stp_state,
	.port_fast_age		= bcm5334x_dsa_fast_age,
	.port_pre_bridge_flags	= bcm5334x_dsa_pre_bridge_flags,
	.port_bridge_flags	= bcm5334x_dsa_bridge_flags,
	.connect_tag_protocol	= bcm5334x_dsa_connect_tag_protocol,
	.get_stats64		= bcm5334x_dsa_get_stats64,
};

/*
 * The address of user port <pn> once its factory one could not be read: a
 * random one, given to the port node as "mac-address" (the property that
 * of_get_mac_address() reads first, as it keeps the addresses it finds), so
 * that DSA takes it for the port and the port keeps it across reloads of
 * this driver. Allocated for the life of the node, never freed: the name
 * too, not in the memory of this module.
 */
static int bcm5334x_dsa_mac_prop(struct device_node *pn, const u8 *mac)
{
	struct property *prop;
	int ret = -ENOMEM;

	prop = kzalloc(sizeof(*prop), GFP_KERNEL);
	if (!prop)
		return ret;
	prop->name = kstrdup("mac-address", GFP_KERNEL);
	prop->value = kmemdup(mac, ETH_ALEN, GFP_KERNEL);
	prop->length = ETH_ALEN;
	if (prop->name && prop->value)
		ret = of_add_property(pn, prop);
	if (ret) {
		kfree(prop->value);
		kfree(prop->name);
		kfree(prop);
	}
	return ret;
}

/*
 * User ports whose node names a factory address (nvmem-cells, the base
 * MAC address of the board plus the offset of the jack): read it before
 * DSA does. Its provider not there yet: wait for it (-EPROBE_DEFER) until
 * the driver core gives up waiting (boot flash refused, not described).
 * Then, as for a base that is not a valid unicast address, the port gets
 * a random address of its own rather than the address of its conduit
 * shared with every other port, and DSA no longer waits for the cell.
 */
static int bcm5334x_dsa_port_macs(struct device *dev)
{
	struct device_node *ports, *pn;
	int ret = 0;

	ports = of_get_child_by_name(dev->of_node, "ethernet-ports");
	if (!ports)
		ports = of_get_child_by_name(dev->of_node, "ports");
	if (!ports)
		return 0;
	for_each_available_child_of_node(ports, pn) {
		const char *name = pn->full_name;
		u8 mac[ETH_ALEN];
		int err, set;

		if (!of_property_present(pn, "nvmem-cells") ||
		    of_property_present(pn, "ethernet") ||
		    of_property_present(pn, "link"))
			continue;
		err = of_get_mac_address(pn, mac);
		if (!err)
			continue;
		if (err == -EPROBE_DEFER &&
		    driver_deferred_probe_check_state(dev) == -EPROBE_DEFER) {
			of_node_put(pn);
			ret = -EPROBE_DEFER;
			break;
		}
		eth_random_addr(mac);
		set = bcm5334x_dsa_mac_prop(pn, mac);
		of_property_read_string(pn, "label", &name);
		dev_warn(dev, "%s: no factory address (%d): %s\n", name, err,
			 set ? "the address of the conduit" : "a random address");
	}
	of_node_put(ports);
	return ret;
}

static int bcm5334x_dsa_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct bcm5334x *sw = dev_get_drvdata(dev->parent);
	const struct bcm5334x_dsa_layout *lays = bcm5334x_dsa_layouts;
	unsigned int nlays = ARRAY_SIZE(bcm5334x_dsa_layouts);
	struct bcm5334x_dsa *d;
	u32 idx = 0;

	if (!sw)
		return -EPROBE_DEFER;
	if (sw->chip->xl_xfi) {
		lays = bcm5334x_dsa_layouts_xfi;
		nlays = ARRAY_SIZE(bcm5334x_dsa_layouts_xfi);
	}
	if (dev->of_node ?
	    of_property_read_u32_index(dev->of_node, "dsa,member", 1, &idx) ||
	    idx >= nlays : !sw->chip->xl_xfi || !dev_get_platdata(dev)) {
		dev_err(dev, "bad dsa,member\n");
		return -EINVAL;
	}
	if (dev->of_node) {
		int ret = bcm5334x_dsa_port_macs(dev);

		if (ret)
			return ret;
	}
	d = devm_kzalloc(dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->sw = sw;
	d->lay = &lays[idx];
	if (!dev->of_node) {
		/* platform data: the first user ports only, CPU port last */
		struct bcm5334x_dsa_layout *l;

		l = devm_kmemdup(dev, d->lay, sizeof(*l), GFP_KERNEL);
		if (!l)
			return -ENOMEM;
		l->n = min_t(int, l->n, ARRAY_SIZE(bcm5334x_pdata_names_xfi));
		d->lay = l;
	}
	d->ds.dev = dev;
	d->ds.num_ports = d->lay->n + 1;
	d->ds.ops = &bcm5334x_dsa_ops;
	if (sw->chip->xl_xfi) {
		int i;

		d->ds.ops = &bcm5334x_dsa_ops_xfi;
		/* the GE ports have a QGPHY; the SFP+ cages none */
		for (i = 0; i < d->lay->n; i++)
			if (d->lay->hw[i] < 26)
				d->ds.phys_mii_mask |= BIT(i);
	}
	d->ds.phylink_mac_ops = &bcm5334x_phylink_mac_ops;
	d->ds.priv = d;
	d->ds.max_num_bridges = DSA_TAG_8021Q_MAX_NUM_BRIDGES;
	/* here, not at the set-up: the shutdown may come without a set-up */
	INIT_DELAYED_WORK(&d->xl_work, bcm5334x_xl_link_work);
	platform_set_drvdata(pdev, d);
	return dsa_register_switch(&d->ds);
}

static void bcm5334x_dsa_remove(struct platform_device *pdev)
{
	struct bcm5334x_dsa *d = platform_get_drvdata(pdev);

	if (d)
		dsa_unregister_switch(&d->ds);
}

static void bcm5334x_dsa_shutdown(struct platform_device *pdev)
{
	struct bcm5334x_dsa *d = platform_get_drvdata(pdev);

	if (d) {
		/*
		 * no check of XL 28/29 and no link restart asked to the conduit
		 * while the system goes down (the teardown does not run)
		 */
		rtnl_lock();
		d->xl_off = true;
		rtnl_unlock();
		cancel_delayed_work_sync(&d->xl_work);
		dsa_switch_shutdown(&d->ds);
	}
	platform_set_drvdata(pdev, NULL);
}

static const struct of_device_id bcm5334x_dsa_of_match[] = {
	{ .compatible = "brcm,bcm5334x-dsa" },
	{ }
};
MODULE_DEVICE_TABLE(of, bcm5334x_dsa_of_match);

static struct platform_driver bcm5334x_dsa_driver = {
	.driver = {
		.name = "bcm5334x-dsa",
		.of_match_table = bcm5334x_dsa_of_match,
	},
	.probe = bcm5334x_dsa_probe,
	.remove = bcm5334x_dsa_remove,
	.shutdown = bcm5334x_dsa_shutdown,
};

/* ---- read-only mode: begin ---- */
/*
 * Read-only mode (readonly=1, the default)
 *
 * Reads the state the boot loader left in a BCM53346 (FortiGate 100F)
 * without changing it. At probe: memory decoding of function 0 is turned
 * on (PCI_COMMAND_MEMORY through pci_enable_device_mem(); bus mastering
 * stays off: the polled S-Channel is a host access to the CMIC, with no
 * DMA and no MSI), the CMIC revision is read and must name the BCM53346,
 * the SBUS ring map and the S-Channel control are read. Nothing else is
 * done at probe: no reset, no port set-up, no DSA switch, no MDIO bus.
 *
 * The tables are read through the S-Channel of CMC0 when a debugfs file
 * of bcm5334x-ro/ is read (all files 0400, no write handler); "top" reads
 * the soft resets of the TOP block, which say which blocks the boot loader
 * left in reset (a block in reset answers with an SBUS timeout). Every MMIO
 * write of this mode goes through bcm5334x_ro_write(), which admits only
 * this sequence: message word 0 = a read request (READ_MEMORY or
 * READ_REGISTER, a block of the switch, 4 or 8 bytes, no other bit),
 * then message word 1 (the address), then START in SCHAN_CTRL, then 0
 * (clear) in SCHAN_CTRL once the operation is done. Any other write is
 * refused and logged, and the S-Channel is then closed until the module
 * is reloaded. A timeout closes it without abort nor clear; a NAK, an
 * SBUS timeout or an unexpected reply closes it after the clear: a reboot
 * resets the switch (the boot loader sets it up again). The PHYs (MIIM)
 * are not read: their registers are outside the writes this mode admits.
 *
 * Three exceptions, off by default: with set_ring_map=1, an SBUS ring map
 * left all at 0 is written at probe, before the first S-Channel request
 * (bcm5334x_ro_ring_map(): 4 writes, nothing else); with core_init=1 or 2,
 * the core of the switch is then brought out of reset at probe
 * (bcm5334x_ro_core_init(), volatile, no MAC enabled), before the guard
 * above takes over for the reads; with pvtmon_init=1, the temperature
 * monitor is then started as the vendor reset does (bcm5334x_ro_pvtmon(),
 * TOP_PVTMON_CTRL_0 once and TOP_PVTMON_CTRL_1 twice, nothing else).
 *
 * The temperature of the switch is a hwmon device (temp1, label "switch"):
 * each read of temp1_input is one S-Channel read of TOP_PVTMON_RESULT_0
 * through the guard; a value out of 0-150 degrees C (monitor not running)
 * or a closed S-Channel reads as no data. temp1_max and temp1_crit are the
 * thresholds of the stock firmware, constants.
 */
static bool readonly = true;
module_param(readonly, bool, 0444);
MODULE_PARM_DESC(readonly, "read the BCM53346 only, S-Channel reads in debugfs (default); 0: full set-up of a known chip");

/* ro-guard: begin */
enum { RO_IDLE, RO_HDR, RO_ARMED, RO_BUSY, RO_CLOSED };

struct bcm5334x_ro_guard {
	unsigned int state;
	unsigned int refused;
};

/* Blocks the read-only mode reads: GPORT0-2, XLPORT0-1, IPIPE, EPIPE, MMU, TOP */
static bool bcm5334x_ro_blk_ok(u32 blk)
{
	return (blk >= BLK_GPORT(0) && blk <= BLK_GPORT(2)) ||
	       blk == BLK_XLPORT(0) || blk == BLK_XLPORT(1) ||
	       blk == BLK_IPIPE || blk == BLK_EPIPE || blk == BLK_MMU ||
	       blk == BLK_TOP;
}

/* A read request, nothing else: opcode, block and length, other bits 0 */
static bool bcm5334x_ro_hdr_ok(u32 hdr)
{
	u32 op = hdr >> 26, blk = (hdr >> 20) & 0x3f, len = (hdr >> 7) & 0x7f;

	if (hdr != SCHAN_HDR(op, blk, len))
		return false;
	if (!bcm5334x_ro_blk_ok(blk))
		return false;
	if (op == SCHAN_READ_MEMORY)
		return len == 4;
	if (op == SCHAN_READ_REGISTER)
		return len == 4 || len == 8;
	return false;
}

/*
 * The only writes admitted in read-only mode: NULL if the write of val
 * at off (CMIC offset) is admitted (state advanced), else the reason
 * (the guard is then closed for good)
 */
static const char *bcm5334x_ro_admit(struct bcm5334x_ro_guard *g, u32 off,
				     u32 val)
{
	const char *why;

	switch (g->state) {
	case RO_IDLE:
		if (off == CMC0_SCHAN_MESSAGE(0) && bcm5334x_ro_hdr_ok(val)) {
			g->state = RO_HDR;
			return NULL;
		}
		why = off == CMC0_SCHAN_MESSAGE(0) ? "not a read request" :
		      "out of sequence (expected message word 0)";
		break;
	case RO_HDR:
		if (off == CMC0_SCHAN_MESSAGE(1)) {
			g->state = RO_ARMED;
			return NULL;
		}
		why = "out of sequence (expected message word 1)";
		break;
	case RO_ARMED:
		if (off == CMC0_SCHAN_CTRL && val == SCHAN_MSG_START) {
			g->state = RO_BUSY;
			return NULL;
		}
		why = "out of sequence (expected START)";
		break;
	case RO_BUSY:
		if (off == CMC0_SCHAN_CTRL && val == 0) {
			g->state = RO_IDLE;
			return NULL;
		}
		why = "out of sequence (expected clear)";
		break;
	default:
		why = "S-Channel closed";
		break;
	}
	g->state = RO_CLOSED;
	g->refused++;
	return why;
}
/* ro-guard: end */

struct bcm5334x_ro {
	struct pci_dev *pdev;
	void __iomem *cmic;
	struct dentry *debugfs;
	struct mutex lock;		/* S-Channel, guard */
	struct bcm5334x_ro_guard g;
	int bar;
	u32 vsec, rev, ctrl, sbus_timeout;
	u32 ring[8];
	bool ring_written;		/* ring map written at probe */
	int core_done;			/* core bring-up level done at probe */
	const char *closed;		/* why the S-Channel is closed */
	struct device *hwmon;		/* temp1: the switch */
	int pvtmon_done;		/* pvtmon_init: 1 done, < 0 failed */
	struct bcm5334x_ro_file {
		struct bcm5334x_ro *ro;
		int f;
	} files[13];
	struct bcm5334x *sw;		/* core brought up at probe: MIIM */
};

/* The one MMIO write of the read-only mode */
static int bcm5334x_ro_write(struct bcm5334x_ro *ro, u32 off, u32 val)
{
	const char *why = bcm5334x_ro_admit(&ro->g, off, val);

	if (why) {
		dev_err(&ro->pdev->dev,
			"read-only: write %#07x <- %#010x refused: %s\n",
			off, val, why);
		ro->closed = why;
		return -EPERM;
	}
	writel(val, ro->cmic + off);
	return 0;
}

static void bcm5334x_ro_close(struct bcm5334x_ro *ro, const char *why)
{
	ro->g.state = RO_CLOSED;
	ro->closed = why;
}

/*
 * One read over the S-Channel: header and address out, nrd words back
 * (reply header, then the data). Caller holds ro->lock.
 */
static int bcm5334x_ro_schan(struct bcm5334x_ro *ro, int op, int blk,
			     u32 addr, int len, u32 *rd, int nrd)
{
	void __iomem *ctrl = ro->cmic + CMC0_SCHAN_CTRL;
	u32 hdr = SCHAN_HDR(op, blk, len), v;
	int i, ret;

	if (ro->g.state != RO_IDLE)
		return -EPERM;
	ret = bcm5334x_ro_write(ro, CMC0_SCHAN_MESSAGE(0), hdr);
	if (!ret)
		ret = bcm5334x_ro_write(ro, CMC0_SCHAN_MESSAGE(1), addr);
	if (!ret)
		ret = bcm5334x_ro_write(ro, CMC0_SCHAN_CTRL, SCHAN_MSG_START);
	if (ret)
		return ret;
	ret = readl_poll_timeout(ctrl, v, v & SCHAN_MSG_DONE, 10, 100000);
	if (ret) {
		/* no abort, no clear: left as is until the next boot */
		dev_err(&ro->pdev->dev,
			"read-only: schan %#010x %#010x timeout, ctrl %#x err %#x\n",
			hdr, addr, v, readl(ro->cmic + CMC0_SCHAN_ERR));
		bcm5334x_ro_close(ro, "timeout");
		return -ETIMEDOUT;
	}
	for (i = 0; i < nrd; i++)
		rd[i] = readl(ro->cmic + CMC0_SCHAN_MESSAGE(i));
	if (v & (SCHAN_NAK | BIT(20) | SCHAN_TIMEOUT)) {
		const char *why = v & SCHAN_TIMEOUT ? "SBUS timeout" : "NAK";

		dev_err(&ro->pdev->dev,
			"read-only: schan %#010x %#010x %s, ctrl %#x err %#x\n",
			hdr, addr, why, v, readl(ro->cmic + CMC0_SCHAN_ERR));
		bcm5334x_ro_write(ro, CMC0_SCHAN_CTRL, 0);
		bcm5334x_ro_close(ro, why);
		return -EIO;
	}
	ret = bcm5334x_ro_write(ro, CMC0_SCHAN_CTRL, 0);
	if (ret)
		return ret;
	/* reply: the opcode of the request plus one (READ_*_ACK) */
	if (rd[0] >> 26 != op + 1) {
		dev_err(&ro->pdev->dev,
			"read-only: schan %#010x %#010x reply %#010x\n",
			hdr, addr, rd[0]);
		bcm5334x_ro_close(ro, "unexpected reply");
		return -EIO;
	}
	return 0;
}

static int bcm5334x_ro_reg(struct bcm5334x_ro *ro, int blk, u32 addr, u32 *val)
{
	u32 rd[2];
	int ret = bcm5334x_ro_schan(ro, SCHAN_READ_REGISTER, blk, addr, 4, rd, 2);

	if (!ret)
		*val = rd[1];
	return ret;
}

static int bcm5334x_ro_reg64(struct bcm5334x_ro *ro, int blk, u32 addr,
			     u64 *val)
{
	u32 rd[3];
	int ret = bcm5334x_ro_schan(ro, SCHAN_READ_REGISTER, blk, addr, 8, rd, 3);

	if (!ret)
		*val = (u64)rd[2] << 32 | rd[1];
	return ret;
}

static int bcm5334x_ro_mem(struct bcm5334x_ro *ro, int blk, u32 addr,
			   u32 *val, int nwords)
{
	u32 rd[9];
	int ret;

	if (nwords > 8)
		return -EINVAL;
	ret = bcm5334x_ro_schan(ro, SCHAN_READ_MEMORY, blk, addr, 4, rd,
				nwords + 1);
	if (!ret)
		memcpy(val, &rd[1], nwords * 4);
	return ret;
}

/* Print one entry; with skip_zero, entries of zeroes are counted only */
static int bcm5334x_ro_show_mem(struct seq_file *s, struct bcm5334x_ro *ro,
				const char *name, int blk, u32 base, int n,
				int nwords, bool skip_zero)
{
	u32 e[8];
	int i, j, zero = 0, ret;

	for (i = 0; i < n; i++) {
		ret = bcm5334x_ro_mem(ro, blk, base + i, e, nwords);
		if (ret) {
			seq_printf(s, "%s %d: error %d\n", name, i, ret);
			return ret;
		}
		if (skip_zero && !memchr_inv(e, 0, nwords * 4)) {
			zero++;
			continue;
		}
		seq_printf(s, "%s %d:", name, i);
		for (j = nwords - 1; j >= 0; j--)	/* most significant first */
			seq_printf(s, " %08x", e[j]);
		seq_putc(s, '\n');
	}
	if (skip_zero)
		seq_printf(s, "%s: %d entries of zeroes not shown\n", name, zero);
	return 0;
}

static int bcm5334x_ro_show_reg(struct seq_file *s, struct bcm5334x_ro *ro,
				const char *name, int blk, u32 addr, bool wide)
{
	u64 v64;
	u32 v;
	int ret;

	if (wide) {
		ret = bcm5334x_ro_reg64(ro, blk, addr, &v64);
		if (!ret)
			seq_printf(s, "%s %#010x: %016llx\n", name, addr, v64);
	} else {
		ret = bcm5334x_ro_reg(ro, blk, addr, &v);
		if (!ret)
			seq_printf(s, "%s %#010x: %08x\n", name, addr, v);
	}
	if (ret)
		seq_printf(s, "%s %#010x: error %d\n", name, addr, ret);
	return ret;
}

enum { RO_F_ID, RO_F_TDM, RO_F_PORT_TAB, RO_F_VLAN, RO_F_EGR_MASK,
       RO_F_LINK, RO_F_PORTMAP, RO_F_XLPORT0, RO_F_XLPORT1, RO_F_TOP,
       RO_F_PHYS, RO_F_MIB, RO_F_XL, RO_F_N };

static const char *const bcm5334x_ro_files[RO_F_N] = {
	"id", "tdm", "port_tab", "vlan", "egr_mask", "link", "portmap",
	"xlport0", "xlport1", "top", "phys", "mib", "xl",
};

/* ro-pvtmon: begin */
static bool pvtmon_init;
module_param(pvtmon_init, bool, 0444);
MODULE_PARM_DESC(pvtmon_init, "read-only mode: start the temperature monitor of the switch at probe, as the vendor reset does (default N: read only)");

/*
 * One register write over the S-Channel, outside the guard of the
 * read-only mode: the two control registers of the temperature monitor
 * only (bcm5334x_pvtmon_wr_ok()), with the S-Channel open and idle. An
 * error closes the S-Channel as for a read. Caller holds ro->lock.
 */
static int bcm5334x_ro_pvtmon_write(struct bcm5334x_ro *ro, int blk, u32 addr,
				    u32 val)
{
	void __iomem *ctrl = ro->cmic + CMC0_SCHAN_CTRL;
	u32 v;
	int ret;

	if (!pvtmon_init || !bcm5334x_pvtmon_wr_ok(blk, addr) ||
	    ro->g.state != RO_IDLE)
		return -EPERM;
	writel(SCHAN_HDR(SCHAN_WRITE_REGISTER, blk, 4),
	       ro->cmic + CMC0_SCHAN_MESSAGE(0));
	writel(addr, ro->cmic + CMC0_SCHAN_MESSAGE(1));
	writel(val, ro->cmic + CMC0_SCHAN_MESSAGE(2));
	writel(SCHAN_MSG_START, ctrl);
	ret = readl_poll_timeout(ctrl, v, v & SCHAN_MSG_DONE, 10, 100000);
	if (ret) {
		dev_err(&ro->pdev->dev,
			"read-only: pvtmon write %#010x timeout, ctrl %#x err %#x\n",
			addr, v, readl(ro->cmic + CMC0_SCHAN_ERR));
		bcm5334x_ro_close(ro, "timeout");
		return -ETIMEDOUT;
	}
	writel(0, ctrl);
	if (v & (SCHAN_NAK | BIT(20) | SCHAN_TIMEOUT)) {
		dev_err(&ro->pdev->dev,
			"read-only: pvtmon write %#010x %s, ctrl %#x err %#x\n",
			addr, v & SCHAN_TIMEOUT ? "SBUS timeout" : "NAK", v,
			readl(ro->cmic + CMC0_SCHAN_ERR));
		bcm5334x_ro_close(ro, v & SCHAN_TIMEOUT ? "SBUS timeout" : "NAK");
		return -EIO;
	}
	return 0;
}

/*
 * pvtmon_init=1: the temperature monitor reset of the vendor SDK, at
 * probe: CTRL_0 to temperature mode (read-modify-write), then monitor 0
 * selected and held in reset, then released. The peak is not reset (its
 * reset bit is in TOP_SOFT_RESET_REG_2, not written here). Volatile.
 */
static void bcm5334x_ro_pvtmon(struct bcm5334x_ro *ro)
{
	struct device *dev = &ro->pdev->dev;
	u32 c0 = 0, c1 = 0, r = 0;
	int ret;

	mutex_lock(&ro->lock);
	ret = bcm5334x_ro_reg(ro, BLK_TOP, TOP_PVTMON_CTRL_0, &c0);
	if (!ret)
		ret = bcm5334x_ro_pvtmon_write(ro, BLK_TOP, TOP_PVTMON_CTRL_0,
					       bcm5334x_pvtmon_ctrl0(c0));
	if (!ret)
		ret = bcm5334x_ro_reg(ro, BLK_TOP, TOP_PVTMON_CTRL_1, &c1);
	if (!ret)
		ret = bcm5334x_ro_pvtmon_write(ro, BLK_TOP, TOP_PVTMON_CTRL_1,
					       bcm5334x_pvtmon_ctrl1(c1, false));
	if (!ret)
		ret = bcm5334x_ro_pvtmon_write(ro, BLK_TOP, TOP_PVTMON_CTRL_1,
					       bcm5334x_pvtmon_ctrl1(c1, true));
	if (!ret) {
		msleep(10);
		ret = bcm5334x_ro_reg(ro, BLK_TOP, TOP_PVTMON_RESULT_0, &r);
	}
	ro->pvtmon_done = ret ? ret : 1;
	mutex_unlock(&ro->lock);
	if (ret)
		dev_err(dev, "read-only: temperature monitor not started: %d\n",
			ret);
	else
		dev_info(dev, "read-only: temperature monitor started: TOP_PVTMON_CTRL_0 was %08x, TOP_PVTMON_CTRL_1 was %08x, TOP_PVTMON_RESULT_0 %08x\n",
			 c0, c1, r);
}

#if IS_REACHABLE(CONFIG_HWMON)
static umode_t bcm5334x_ro_hwmon_visible(const void *data,
					 enum hwmon_sensor_types type,
					 u32 attr, int channel)
{
	return 0444;
}

static int bcm5334x_ro_hwmon_read(struct device *dev,
				  enum hwmon_sensor_types type, u32 attr,
				  int channel, long *val)
{
	struct bcm5334x_ro *ro = dev_get_drvdata(dev);
	u32 v;
	long t;
	int ret;

	if (type != hwmon_temp)
		return -EOPNOTSUPP;
	switch (attr) {
	case hwmon_temp_max:
		*val = PVTMON_MDEG_HIGH;
		return 0;
	case hwmon_temp_crit:
		*val = PVTMON_MDEG_CRIT;
		return 0;
	case hwmon_temp_input:
		break;
	default:
		return -EOPNOTSUPP;
	}
	mutex_lock(&ro->lock);
	ret = ro->g.state == RO_IDLE ?
	      bcm5334x_ro_reg(ro, BLK_TOP, TOP_PVTMON_RESULT_0, &v) : -ENODATA;
	mutex_unlock(&ro->lock);
	if (ret)
		return ret;
	t = bcm5334x_pvtmon_mdeg(v & PVTMON_TEMP_DATA);
	if (!bcm5334x_pvtmon_valid(t))
		return -ENODATA;
	*val = t;
	return 0;
}

static int bcm5334x_ro_hwmon_label(struct device *dev,
				   enum hwmon_sensor_types type, u32 attr,
				   int channel, const char **str)
{
	*str = "switch";
	return 0;
}

static const struct hwmon_channel_info *const bcm5334x_ro_hwmon_info[] = {
	HWMON_CHANNEL_INFO(temp, HWMON_T_INPUT | HWMON_T_MAX | HWMON_T_CRIT |
				 HWMON_T_LABEL),
	NULL
};

static const struct hwmon_ops bcm5334x_ro_hwmon_ops = {
	.is_visible = bcm5334x_ro_hwmon_visible,
	.read = bcm5334x_ro_hwmon_read,
	.read_string = bcm5334x_ro_hwmon_label,
};

static const struct hwmon_chip_info bcm5334x_ro_hwmon_chip = {
	.ops = &bcm5334x_ro_hwmon_ops,
	.info = bcm5334x_ro_hwmon_info,
};

static void bcm5334x_ro_hwmon_add(struct bcm5334x_ro *ro)
{
	struct device *hw;

	hw = hwmon_device_register_with_info(&ro->pdev->dev, "bcm5334x", ro,
					     &bcm5334x_ro_hwmon_chip, NULL);
	if (IS_ERR(hw)) {
		dev_warn(&ro->pdev->dev, "read-only: no hwmon device: %ld\n",
			 PTR_ERR(hw));
		return;
	}
	ro->hwmon = hw;
}

static void bcm5334x_ro_hwmon_del(struct bcm5334x_ro *ro)
{
	if (ro->hwmon)
		hwmon_device_unregister(ro->hwmon);
	ro->hwmon = NULL;
}
#else
static void bcm5334x_ro_hwmon_add(struct bcm5334x_ro *ro) { }
static void bcm5334x_ro_hwmon_del(struct bcm5334x_ro *ro) { }
#endif
/* ro-pvtmon: end */

/* ro-top: begin */
/*
 * The soft resets of the TOP block, read only: a field ending in _RST_L
 * holds its block (or PLL) in reset while 0. Fields as in the register
 * file of the BCM56150 family (TOP_SOFT_RESET_REG, TOP_SOFT_RESET_REG_2).
 */
struct bcm5334x_ro_field {
	const char *name;
	u8 shift, width;
	bool rst_l;		/* 0: held in reset */
};

static const struct bcm5334x_ro_field bcm5334x_ro_top_rst[] = {
	{ "TOP_IP_RST_L", 0, 1, true },
	{ "TOP_EP_RST_L", 1, 1, true },
	{ "TOP_MMU_RST_L", 2, 1, true },
	{ "TOP_XLP0_RST_L", 3, 1, true },
	{ "TOP_XLP1_RST_L", 4, 1, true },
	{ "TOP_SPARE_RST_L", 5, 1, true },
	{ "TOP_GP0_RST_L", 6, 1, true },
	{ "TOP_GP1_RST_L", 7, 1, true },
	{ "TOP_GP2_RST_L", 8, 1, true },
	{ "TOP_QSGMII2X0_RST_L", 9, 1, true },
	{ "TOP_QSGMII2X1_RST_L", 10, 1, true },
	{ "TOP_QSGMII2X2_RST_L", 11, 1, true },
	{ "TOP_QSGMII2X0_FIFO_RST_L", 12, 1, true },
	{ "TOP_QSGMII2X1_FIFO_RST_L", 13, 1, true },
	{ "TOP_QSGMII2X2_FIFO_RST_L", 14, 1, true },
	{ "TOP_TS_RST_L", 15, 1, true },
	{ "TOP_QGPHY_RST_L", 16, 4, true },	/* one bit per QGPHY */
	{ "TOP_LCPLL_SOFT_RESET", 20, 1 },		/* active high */
	{ "RSVD", 21, 11 },
};

static const struct bcm5334x_ro_field bcm5334x_ro_top_rst2[] = {
	{ "TOP_XG_PLL0_RST_L", 0, 1, true },
	{ "TOP_XG_PLL0_POST_RST_L", 1, 1, true },
	{ "TOP_XG_PLL1_RST_L", 2, 1, true },
	{ "TOP_XG_PLL1_POST_RST_L", 3, 1, true },
	{ "TOP_TS_PLL_RST_L", 8, 1, true },
	{ "TOP_TS_PLL_POST_RST_L", 9, 1, true },
	{ "TOP_BS_PLL0_RST_L", 10, 1, true },
	{ "TOP_BS_PLL0_POST_RST_L", 11, 1, true },
	{ "TOP_BS_PLL1_RST_L", 12, 1, true },
	{ "TOP_BS_PLL1_POST_RST_L", 13, 1, true },
	{ "RSVD_1", 14, 2 },
	{ "TOP_TEMP_MON_PEAK_RST_L", 16, 1, true },
	{ "RSVD_0", 17, 15 },
};

static void bcm5334x_ro_decode(struct seq_file *s,
			       const struct bcm5334x_ro_field *f, int n, u32 v)
{
	int i;

	for (i = 0; i < n; i++) {
		u32 mask = GENMASK(f[i].shift + f[i].width - 1, f[i].shift);
		u32 x = (v & mask) >> f[i].shift;
		const char *what = "";

		if (f[i].rst_l)
			what = !x ? " (in reset)" :
			       x == mask >> f[i].shift ? " (out of reset)" :
			       " (partly in reset)";
		seq_printf(s, "  %s %#x%s\n", f[i].name, x, what);
	}
}

/*
 * TOP_SOFT_RESET_REG, then TOP_SOFT_RESET_REG_2 if the first read
 * succeeded: two S-Channel reads, nothing written to the switch
 */
static void bcm5334x_ro_show_top(struct seq_file *s, struct bcm5334x_ro *ro)
{
	u32 v;
	int ret;

	ret = bcm5334x_ro_reg(ro, BLK_TOP, TOP_SOFT_RESET_REG, &v);
	if (ret) {
		seq_printf(s, "TOP_SOFT_RESET_REG %#010x: error %d\n",
			   TOP_SOFT_RESET_REG, ret);
		return;
	}
	seq_printf(s, "TOP_SOFT_RESET_REG %#010x: %08x\n", TOP_SOFT_RESET_REG, v);
	bcm5334x_ro_decode(s, bcm5334x_ro_top_rst,
			   ARRAY_SIZE(bcm5334x_ro_top_rst), v);
	ret = bcm5334x_ro_reg(ro, BLK_TOP, TOP_SOFT_RESET_REG_2, &v);
	if (ret) {
		seq_printf(s, "TOP_SOFT_RESET_REG_2 %#010x: error %d\n",
			   TOP_SOFT_RESET_REG_2, ret);
		return;
	}
	seq_printf(s, "TOP_SOFT_RESET_REG_2 %#010x: %08x\n",
		   TOP_SOFT_RESET_REG_2, v);
	bcm5334x_ro_decode(s, bcm5334x_ro_top_rst2,
			   ARRAY_SIZE(bcm5334x_ro_top_rst2), v);
	if (bcm5334x_ro_show_reg(s, ro, "TOP_PVTMON_CTRL_0", BLK_TOP,
				 TOP_PVTMON_CTRL_0, false) ||
	    bcm5334x_ro_show_reg(s, ro, "TOP_PVTMON_CTRL_1", BLK_TOP,
				 TOP_PVTMON_CTRL_1, false))
		return;
	ret = bcm5334x_ro_reg(ro, BLK_TOP, TOP_PVTMON_RESULT_0, &v);
	if (ret) {
		seq_printf(s, "TOP_PVTMON_RESULT_0 %#010x: error %d\n",
			   TOP_PVTMON_RESULT_0, ret);
		return;
	}
	seq_printf(s, "TOP_PVTMON_RESULT_0 %#010x: %08x\n",
		   TOP_PVTMON_RESULT_0, v);
	seq_printf(s, "  TEMP_DATA %#x (%ld mC)\n  PEAK_TEMP_DATA %#x (%ld mC)\n",
		   (u32)FIELD_GET(PVTMON_TEMP_DATA, v),
		   bcm5334x_pvtmon_mdeg(FIELD_GET(PVTMON_TEMP_DATA, v)),
		   (u32)FIELD_GET(PVTMON_PEAK_DATA, v),
		   bcm5334x_pvtmon_mdeg(FIELD_GET(PVTMON_PEAK_DATA, v)));
	seq_printf(s, "pvtmon_init at probe: %s\n",
		   !pvtmon_init ? "off" : ro->pvtmon_done == 1 ? "done" :
		   ro->pvtmon_done ? "failed" : "not run");
}
/* ro-top: end */

static void bcm5334x_ro_show_xlport(struct seq_file *s, struct bcm5334x_ro *ro,
				    int blk)
{
	static const struct { const char *name; u32 addr; } regs[] = {
		{ "XLPORT_MODE_REG", XLPORT_MODE_REG },
		{ "XLPORT_ENABLE_REG", XLPORT_ENABLE_REG },
		{ "XLPORT_SOFT_RESET", XLPORT_SOFT_RESET },
		{ "XLPORT_MAC_CONTROL", XLPORT_MAC_CONTROL },
		{ "XLPORT_XGXS0_CTRL_REG", XLPORT_XGXS0_CTRL_REG },
	}, macs[] = {
		{ "XLMAC_CTRL", XLMAC_CTRL },
		{ "XLMAC_MODE", XLMAC_MODE },
		{ "XLMAC_RX_LSS_CTRL", XLMAC_RX_LSS_CTRL },
	};
	int i, lane;

	for (i = 0; i < ARRAY_SIZE(regs); i++)
		if (bcm5334x_ro_show_reg(s, ro, regs[i].name, blk, regs[i].addr,
					 false))
			return;
	for (lane = 0; lane < 4; lane++)
		for (i = 0; i < ARRAY_SIZE(macs); i++)
			if (bcm5334x_ro_show_reg(s, ro, macs[i].name, blk,
						 macs[i].addr | lane, true))
				return;
}

static void bcm5334x_ro_show_phys(struct seq_file *s, struct bcm5334x_ro *ro);
static void bcm5334x_ro_show_mib(struct seq_file *s, struct bcm5334x_ro *ro);
static void bcm5334x_ro_show_xl(struct seq_file *s, struct bcm5334x_ro *ro);

static int bcm5334x_ro_show(struct seq_file *s, void *unused)
{
	const struct bcm5334x_ro_file *rf = s->private;
	struct bcm5334x_ro *ro = rf->ro;
	int f = rf->f, i, port;
	u32 v;

	mutex_lock(&ro->lock);
	if (f == RO_F_ID) {
		seq_printf(s, "pci %04x:%04x bar %d vsec+8 %08x\n",
			   ro->pdev->vendor, ro->pdev->device, ro->bar, ro->vsec);
		seq_printf(s, "CMIC_DEV_REV_ID %08x\n", ro->rev);
		seq_printf(s, "CMIC_SBUS_TIMEOUT %08x\n", ro->sbus_timeout);
		for (i = 0; i < ARRAY_SIZE(ro->ring); i++)
			seq_printf(s, "CMIC_SBUS_RING_MAP_%d %08x\n", i, ro->ring[i]);
		seq_printf(s, "SBUS ring map %s\n", ro->ring_written ?
			   "written at probe" : "as found");
		seq_printf(s, "core bring-up at probe: level %d\n", ro->core_done);
		seq_printf(s, "CMC0_SCHAN_CTRL at probe %08x, now %08x\n",
			   ro->ctrl, readl(ro->cmic + CMC0_SCHAN_CTRL));
		seq_printf(s, "s-channel %s%s, refused writes %u\n",
			   ro->g.state == RO_CLOSED ? "closed: " : "open",
			   ro->g.state == RO_CLOSED ? ro->closed : "",
			   ro->g.refused);
	} else if (ro->g.state == RO_CLOSED) {
		seq_printf(s, "s-channel closed: %s\n", ro->closed);
	} else if (f == RO_F_TDM) {
		if (!bcm5334x_ro_show_reg(s, ro, "IARB_TDM_CONTROL", BLK_IPIPE,
					  IARB_TDM_CONTROL, false) &&
		    !bcm5334x_ro_show_mem(s, ro, "IARB_TDM_TABLE", BLK_IPIPE,
					  IARB_TDM_TABLE, 128, 1, false))
			bcm5334x_ro_show_mem(s, ro, "MMU_ARB_TDM_TABLE", BLK_MMU,
					     MMU_ARB_TDM_TABLE, 128, 1, false);
	} else if (f == RO_F_PORT_TAB) {
		bcm5334x_ro_show_mem(s, ro, "PORT_TAB", BLK_IPIPE, PORT_TAB,
				     30, 8, false);
	} else if (f == RO_F_VLAN) {
		if (!bcm5334x_ro_show_mem(s, ro, "VLAN_TAB", BLK_IPIPE, VLAN_TAB,
					  VLAN_N_VID, 4, true))
			bcm5334x_ro_show_mem(s, ro, "EGR_VLAN", BLK_EPIPE, EGR_VLAN,
					     VLAN_N_VID, 3, true);
	} else if (f == RO_F_EGR_MASK) {
		bcm5334x_ro_show_mem(s, ro, "EGR_MASK", BLK_IPIPE, EGR_MASK,
				     30, 1, false);
	} else if (f == RO_F_LINK) {
		bcm5334x_ro_show_reg(s, ro, "EPC_LINK_BMAP", BLK_IPIPE,
				     EPC_LINK_BMAP, true);
	} else if (f == RO_F_PORTMAP) {
		if (bcm5334x_ro_show_mem(s, ro, "ING_PHYS_TO_LOGIC_MAP",
					 BLK_IPIPE, ING_PHYS_TO_LOGIC_MAP, 30,
					 1, false))
			goto out;
		for (port = 0; port < 30; port++) {
			if (bcm5334x_ro_reg(ro, BLK_EPIPE,
					    EGR_LOGIC_TO_PHYS_MAP | port, &v)) {
				seq_printf(s, "EGR_LOGIC_TO_PHYS_MAP %d: error\n",
					   port);
				break;
			}
			seq_printf(s, "EGR_LOGIC_TO_PHYS_MAP %d: %08x\n", port, v);
		}
	} else if (f == RO_F_XLPORT0 || f == RO_F_XLPORT1) {
		bcm5334x_ro_show_xlport(s, ro,
					BLK_XLPORT(f == RO_F_XLPORT0 ? 0 : 1));
	} else if (f == RO_F_TOP) {
		bcm5334x_ro_show_top(s, ro);
	} else if (f == RO_F_PHYS) {
		bcm5334x_ro_show_phys(s, ro);
	} else if (f == RO_F_MIB) {
		bcm5334x_ro_show_mib(s, ro);
	} else if (f == RO_F_XL) {
		bcm5334x_ro_show_xl(s, ro);
	}
out:
	mutex_unlock(&ro->lock);
	return 0;
}

static int bcm5334x_ro_open(struct inode *inode, struct file *file)
{
	return single_open(file, bcm5334x_ro_show, inode->i_private);
}

static const struct file_operations bcm5334x_ro_fops = {
	.owner = THIS_MODULE,
	.open = bcm5334x_ro_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

/*
 * No vendor-specific capability, so no CMIC BAR: said, with the size of the
 * configuration space the PCI core gave the function and its first dwords
 * at 0x000 and 0x100 (equal when the extended space only repeats the
 * header), never guessed.
 */
static void bcm5334x_no_vsec(struct pci_dev *pdev, const char *mode)
{
	u32 h0 = ~0U, h1 = ~0U;

	pci_read_config_dword(pdev, PCI_VENDOR_ID, &h0);
	pci_read_config_dword(pdev, PCI_CFG_SPACE_SIZE, &h1);
	dev_info(&pdev->dev, "%sno vendor-specific extended capability (configuration space %d bytes, +0x000 %08x, +0x100 %08x): CMIC BAR unknown, not bound\n",
		 mode, pdev->cfg_size, h0, h1);
}

/* ro-ring: begin */
static bool set_ring_map;
module_param(set_ring_map, bool, 0444);
MODULE_PARM_DESC(set_ring_map, "read-only mode: write the SBUS ring map of the chip at probe if it reads all 0 (default N)");

#define RO_RING_REGS	8	/* CMIC_SBUS_RING_MAP 0-7, read at probe */
#define RO_RING_WRITES	4	/* CMIC_SBUS_RING_MAP 0-3: blocks 0..31 */

/*
 * The S-Channel reaches a block only through its ring in the SBUS ring
 * map. ring[] holds CMIC_SBUS_RING_MAP 0-7 as read at probe. If all eight
 * read 0 and set_ring_map is on, the ring map of the chip (map, len) is
 * written to registers 0-3, nothing else (registers 4-7 stay 0, no SBUS
 * timeout, no reset); ring[] is read again, both are logged. A ring map
 * found non-zero is never written. The writes are volatile: the next reset
 * of the switch clears them. Called once, at probe, before the first
 * S-Channel request. Returns NULL if the S-Channel may be used, else why
 * not.
 */
static const char *bcm5334x_ro_ring_map(struct device *dev,
					void __iomem *cmic, u32 *ring,
					const u32 *map, unsigned int len,
					bool *written)
{
	unsigned int i;

	*written = false;
	if (memchr_inv(ring, 0, RO_RING_REGS * sizeof(*ring))) {
		if (set_ring_map)
			dev_info(dev, "read-only: SBUS ring map not 0 (%08x %08x %08x %08x %08x %08x %08x %08x): not written\n",
				 ring[0], ring[1], ring[2], ring[3], ring[4],
				 ring[5], ring[6], ring[7]);
		return NULL;
	}
	if (!set_ring_map)
		return "SBUS ring map not set by the boot loader";
	if (!map || len != RO_RING_WRITES) {
		dev_err(dev, "read-only: no SBUS ring map known for this chip: not written\n");
		return "SBUS ring map not set by the boot loader";
	}
	dev_info(dev, "read-only: SBUS ring map before %08x %08x %08x %08x %08x %08x %08x %08x, writing %08x %08x %08x %08x\n",
		 ring[0], ring[1], ring[2], ring[3], ring[4], ring[5], ring[6],
		 ring[7], map[0], map[1], map[2], map[3]);
	for (i = 0; i < RO_RING_WRITES; i++)
		writel(map[i], cmic + CMIC_SBUS_RING_MAP(i));
	*written = true;
	msleep(10);	/* settle before the first S-Channel request */
	for (i = 0; i < RO_RING_REGS; i++)
		ring[i] = readl(cmic + CMIC_SBUS_RING_MAP(i));
	dev_info(dev, "read-only: SBUS ring map after %08x %08x %08x %08x %08x %08x %08x %08x\n",
		 ring[0], ring[1], ring[2], ring[3], ring[4], ring[5], ring[6],
		 ring[7]);
	for (i = 0; i < RO_RING_REGS; i++)
		if (ring[i] != (i < RO_RING_WRITES ? map[i] : 0)) {
			dev_err(dev, "read-only: SBUS ring map not read back as written\n");
			return "SBUS ring map not read back as written";
		}
	return NULL;
}
/* ro-ring: end */

/* ro-core: begin */
/* core_init=3: the VLAN of the bridged ports and its flood group */
#define RO_BRIDGE_VID		VID_ZONE_BASE
#define RO_BRIDGE_L2MC		L2MC_ZONE
#define RO_BRIDGE_OK		GENMASK(25, 2)
#define RO_XL_OK		GENMASK(29, 26)

/*
 * core_init=3: the GE ports of <pbm> bridged together, nothing else: port
 * table baseline, copy-to-CPU controls cleared, egress masks (a member may
 * send to the other members only, every other port to none), spanning tree
 * group in forwarding, ingress tag action profile 0 of the full set-up, one
 * VLAN (RO_BRIDGE_VID, untagged, PVID of the members, hardware learning),
 * the link bitmap, then the UniMACs of the members at 1000 Mbit/s, last.
 * The same steps and values as the zones of bcm5334x_setup_passthrough(),
 * without an uplink. Volatile; every S-Channel error fails it.
 */
static int bcm5334x_ro_bridge(struct bcm5334x *sw, u32 pbm)
{
	u32 all = GENMASK(NUM_PORTS - 1, 0), stg[2] = { }, prof[1] = { };
	u32 vlan[4] = { }, egr[3] = { }, mc[2] = { };
	struct bcm5334x_bulk b = { };
	int port, ret;
	u64 cfg = 0;

	ret = bcm5334x_port_baseline(sw);
	if (!ret)
		ret = bcm5334x_cpu_paths_off(sw);
	if (ret)
		return ret;
	for (port = 0; port < NUM_PORTS; port++)
		bcm5334x_mask_set(sw, &b, port,
				  pbm & BIT(port) ? all & ~(pbm & ~BIT(port)) : all);
	if (b.bad)
		return -EIO;
	ret = bcm5334x_masks_verify(sw);
	if (!ret)
		ret = bcm5334x_reg64_read(sw, BLK_IPIPE, ING_CONFIG_64, &cfg);
	if (!ret)
		ret = bcm5334x_reg64_write(sw, BLK_IPIPE, ING_CONFIG_64,
					   cfg | APPLY_EGR_MASK_ON_L2 |
					   APPLY_EGR_MASK_ON_L3);
	if (ret)
		return ret;

	for (port = 0; port < NUM_PORTS; port++)
		if (bcm5334x_port_valid(port))
			bcm5334x_field_set(stg, 2 * port, 2, STP_FORWARD);
	ret = bcm5334x_mem_set(sw, BLK_IPIPE, STG_TAB + BCM5334X_STG, stg, 2);
	if (!ret)
		ret = bcm5334x_mem_set(sw, BLK_EPIPE, EGR_VLAN_STG + BCM5334X_STG,
				       stg, 2);
	bcm5334x_field_set(prof, 2, 2, TAG_ACTION_ADD);		/* UT_OTAG */
	bcm5334x_field_set(prof, 8, 2, TAG_ACTION_ADD);		/* SIT_OTAG */
	bcm5334x_field_set(prof, 12, 2, TAG_ACTION_REPLACE);	/* SOT_POTAG */
	bcm5334x_field_set(prof, 20, 2, TAG_ACTION_REPLACE);	/* DT_POTAG */
	if (!ret)
		ret = bcm5334x_mem_set(sw, BLK_IPIPE, ING_VLAN_TAG_ACTION_PROFILE,
				       prof, 1);
	if (!ret)
		ret = bcm5334x_vlan_dead(sw);
	if (ret)
		return ret;

	bcm5334x_field_set(vlan, 0, 30, pbm);			/* PORT_BITMAP */
	bcm5334x_field_set(vlan, 38, 1, 1);			/* VALID */
	bcm5334x_field_set(vlan, 39, 9, BCM5334X_STG);		/* STG */
	bcm5334x_field_set(vlan, 89, 12, RO_BRIDGE_L2MC);	/* BC_IDX */
	bcm5334x_field_set(vlan, 101, 12, RO_BRIDGE_L2MC);	/* UUC_IDX */
	bcm5334x_field_set(vlan, 113, 12, RO_BRIDGE_L2MC);	/* UMC_IDX */
	bcm5334x_field_set(egr, 0, 30, pbm);			/* UT_BITMAP */
	bcm5334x_field_set(egr, 30, 30, pbm);			/* PORT_BITMAP */
	bcm5334x_field_set(egr, 60, 8, BCM5334X_STG);		/* STG */
	bcm5334x_field_set(egr, 68, 1, 1);			/* VALID */
	bcm5334x_field_set(mc, 8, 30, pbm);			/* PORT_BITMAP */
	bcm5334x_field_set(mc, 38, 1, 1);			/* VALID */
	ret = bcm5334x_mem_set(sw, BLK_IPIPE, L2MC + RO_BRIDGE_L2MC, mc, 2);
	if (!ret)
		ret = bcm5334x_mem_set(sw, BLK_IPIPE, VLAN_TAB + RO_BRIDGE_VID,
				       vlan, 4);
	if (!ret)
		ret = bcm5334x_mem_set(sw, BLK_EPIPE, EGR_VLAN + RO_BRIDGE_VID,
				       egr, 3);
	for (port = 0; port < NUM_PORTS && !ret; port++) {
		u32 pt[8] = { };

		if (!(pbm & BIT(port)))
			continue;
		ret = bcm5334x_mem_read(sw, BLK_IPIPE, PORT_TAB + port, pt, 8);
		if (ret)
			break;
		bcm5334x_field_set(pt, 24, 12, RO_BRIDGE_VID);	/* PORT_VID */
		bcm5334x_field_set(pt, 92, 6, 0);		/* TAG_ACTION_PROFILE_PTR */
		bcm5334x_field_set(pt, 121, 4, CML_LEARN_FWD);	/* CML_FLAGS_NEW */
		bcm5334x_field_set(pt, 125, 4, CML_LEARN_FWD);	/* CML_FLAGS_MOVE */
		ret = bcm5334x_mem_write(sw, BLK_IPIPE, PORT_TAB + port, pt, 8);
	}
	if (!ret)
		ret = bcm5334x_reg_set(sw, BLK_IPIPE, L2_AGE_TIMER,
				       L2_AGE_ENA | FIELD_PREP(L2_AGE_VAL, 300));
	if (!ret)
		ret = bcm5334x_reg64_write(sw, BLK_IPIPE, EPC_LINK_BMAP, pbm);
	if (!ret)
		ret = bcm5334x_masks_verify(sw);
	/* the XLMAC of an XL port is turned on by bcm5334x_ro_xl, after */
	for (port = 0; port < NUM_PORTS && !ret; port++)
		if (pbm & RO_BRIDGE_OK & BIT(port))
			ret = bcm5334x_mac_enable(sw, port);
	if (!ret) {
		sw->link_bmap = pbm;
		dev_info(&sw->pdev->dev, "read-only: ports %#x bridged in VLAN %d, GE MACs enabled\n",
			 pbm, RO_BRIDGE_VID);
	}
	return ret;
}

static int core_init;
module_param(core_init, int, 0444);
MODULE_PARM_DESC(core_init, "read-only mode: bring the switch core out of reset at probe, after the SBUS ring map (0: no, default; 1: core; 2: core, port maps and TDM calendars; 3: as 2, MMU thresholds and the GE ports of bridge_ports bridged together)");

static unsigned int bridge_ports;
module_param(bridge_ports, uint, 0444);
MODULE_PARM_DESC(bridge_ports, "core_init=3: bitmap of the ports bridged together in one VLAN, untagged: GE ports (switch ports 2-25, MACs enabled at 1000 Mbit/s) and XL ports also in xl_ports (at least two ports; default 0)");

static unsigned int xl_ports;
module_param(xl_ports, uint, 0444);
MODULE_PARM_DESC(xl_ports, "core_init=2 or 3, BCM53346 only: bitmap of the XL ports (bit n = switch port 26 + n) brought up as 10G XFI: core clock 135 MHz before the TDM calendars, XLPORT0 and TSC with PLL divider 66, the XLMACs of these ports at 10G last; nothing forwards to or from them (default 0: none)");

/*
 * Core clock to 135 MHz, as the vendor init does when a TSC port runs
 * above 1G: CMIC_TO_CORE_PLL_LOAD, channel 0 divider 25, load enable of
 * channels 0 and 1. Between the port maps and the TDM calendars.
 */
#define TOP_MISC_CONTROL_1	0x02031400
#define  TOP_CMIC_TO_CORE_PLL_LOAD	BIT(11)
#define TOP_CORE_PLL_CTRL2	0x02038800
#define  TOP_CORE_PLL_LOAD_EN_CH01	(BIT(18) | BIT(19))
#define TOP_CORE_PLL_CTRL4	0x02039000
#define  TOP_CORE_PLL_MSTR_CH0_MDIV	GENMASK(10, 3)
#define  TOP_CORE_PLL_MDIV_135	0x19

static int bcm5334x_core_pll_135(struct bcm5334x *sw)
{
	u32 v = 0, a = 0, b = 0, c = 0;
	int ret;

	ret = bcm5334x_reg_setbits(sw, BLK_TOP, TOP_MISC_CONTROL_1,
				   TOP_CMIC_TO_CORE_PLL_LOAD);
	if (!ret)
		ret = bcm5334x_reg_read(sw, BLK_TOP, TOP_CORE_PLL_CTRL4, &v);
	if (!ret)
		ret = bcm5334x_reg_set(sw, BLK_TOP, TOP_CORE_PLL_CTRL4,
				       (v & ~TOP_CORE_PLL_MSTR_CH0_MDIV) |
				       FIELD_PREP(TOP_CORE_PLL_MSTR_CH0_MDIV,
						  TOP_CORE_PLL_MDIV_135));
	if (!ret)
		ret = bcm5334x_reg_setbits(sw, BLK_TOP, TOP_CORE_PLL_CTRL2,
					   TOP_CORE_PLL_LOAD_EN_CH01);
	usleep_range(1000, 2000);
	if (!ret)
		ret = bcm5334x_reg_read(sw, BLK_TOP, TOP_MISC_CONTROL_1, &a);
	if (!ret)
		ret = bcm5334x_reg_read(sw, BLK_TOP, TOP_CORE_PLL_CTRL4, &b);
	if (!ret)
		ret = bcm5334x_reg_read(sw, BLK_TOP, TOP_CORE_PLL_CTRL2, &c);
	dev_info(&sw->pdev->dev, "read-only: core clock 135 MHz: TOP_MISC_CONTROL_1 %08x, TOP_CORE_PLL_CTRL4 %08x (was %08x), TOP_CORE_PLL_CTRL2 %08x%s\n",
		 a, b, v, c, ret ? " (failed)" : "");
	return ret;
}

/*
 * xl_lpbk, on the lanes of xl_ports only: XLMAC local loopback (XLMAC_CTRL
 * LOCAL_LPBK, RX_LSS_CTRL bits 1:0 set), TSC PCS local loopback (0x9009
 * bit 4 + lane, through lane 0), TSC PMD remote loopback (0x9009 bit 8 +
 * lane, and TX_PI_EN, 0x9200 bit 0 of the lane). The lanes are not
 * restarted. Volatile.
 */
static int bcm5334x_xl_lpbk(struct bcm5334x *sw, unsigned int lanes)
{
	int blk = BLK_XLPORT(0), lane, ret = 0;
	u64 v;

	for (lane = 0; lane < 4 && !ret; lane++) {
		if (!(lanes & BIT(lane)))
			continue;
		if (xl_lpbk & BIT(lane)) {
			ret = bcm5334x_reg64_read(sw, blk, XLMAC_RX_LSS_CTRL | lane, &v);
			if (!ret)
				ret = bcm5334x_reg64_write(sw, blk, XLMAC_RX_LSS_CTRL | lane, v | 3);
			if (!ret)
				ret = bcm5334x_reg64_read(sw, blk, XLMAC_CTRL | lane, &v);
			if (!ret)
				ret = bcm5334x_reg64_write(sw, blk, XLMAC_CTRL | lane,
							   v | XLMAC_LOCAL_LPBK);
		}
		if (!ret && (xl_lpbk & BIT(4 + lane))) {
			const struct bcm5334x_tsc_op op = TL(0x9009, BIT(4 + lane), BIT(4 + lane));

			ret = bcm5334x_tsc_run(sw, 0, &op, 1);
		}
		if (!ret && (xl_lpbk & BIT(8 + lane))) {
			const struct bcm5334x_tsc_op op[] = {
				TL(0x9200, 0x0001, 0x0001),	/* TX_PI_EN */
				TL(0x9009, BIT(8 + lane), BIT(8 + lane)),
			};

			ret = bcm5334x_tsc_run(sw, lane, &op[0], 1);
			if (!ret)
				ret = bcm5334x_tsc_run(sw, 0, &op[1], 1);
		}
	}
	dev_info(&sw->pdev->dev, "read-only: XL loopbacks %#x on lanes %#x%s\n",
		 xl_lpbk & 0xfff, lanes, ret ? " (failed)" : "");
	return ret;
}

/*
 * xl_ports: XLPORT0 out of reset, the TSC as 10G XFI for the chosen
 * lanes, then their XLMACs at 10G. No VLAN, mask or port table entry
 * reaches them: nothing forwards to or from these ports.
 */
static int bcm5334x_ro_xl(struct bcm5334x *sw, unsigned int lanes)
{
	int lane, ret;

	ret = bcm5334x_setup_xlport(sw);
	if (!ret)
		ret = bcm5334x_setup_tsc_xfi(sw, lanes);
	for (lane = 0; lane < 4 && !ret; lane++)
		if (lanes & BIT(lane))
			ret = bcm5334x_xlmac_enable(sw, 26 + lane, true);
	if (!ret && xl_lpbk)
		ret = bcm5334x_xl_lpbk(sw, lanes);
	if (!ret)
		dev_info(&sw->pdev->dev, "read-only: XL ports %#x up as 10G XFI (TSC PLL divider 66), not forwarding; lane swap %#06x, FEC lanes %#x, polarity flips RX %#x TX %#x, loopbacks %#x\n",
			 lanes << 26, bcm5334x_xl_swap(), xl_fec & 0xf, xl_pol & 0xf,
			 (xl_pol >> 4) & 0xf, xl_lpbk & 0xfff);
	return ret;
}

/*
 * Volatile bring-up of a BCM53346 the boot loader left in reset (all of
 * TOP_SOFT_RESET_REG and TOP_SOFT_RESET_REG_2 at 0), in the order of the
 * vendor reset of the BCM56150 family: every block into reset, port
 * blocks out of reset, time sync and its PLL, CMIC_SBUS_TIMEOUT, IP and
 * MMU out of reset, MMU port mapping and arbiter TDM, EP out of reset,
 * then the hardware clear of the IPIPE and EPIPE memories. Level 2 adds
 * the port maps of both pipelines, the GPORT blocks and the TDM calendar
 * of the ingress arbiter. No MAC is enabled, no PHY is touched, nothing
 * forwards. Only with the chip's SBUS ring map in place (written by
 * set_ring_map or found equal to it). Every S-Channel error fails it; the
 * switch is then put back into reset. NULL on success, else why not.
 */
static const char *bcm5334x_ro_core_init(struct bcm5334x_ro *ro,
					 const struct bcm5334x_chip *chip)
{
	struct device *dev = &ro->pdev->dev;
	struct bcm5334x_bulk b = { };
	struct bcm5334x *sw;
	u32 r1 = 0, r2 = 0;
	unsigned int i;
	int ret;

	if (core_init < 1 || core_init > 3) {
		dev_err(dev, "read-only: core_init=%d unknown: no bring-up\n",
			core_init);
		return "core_init out of range";
	}
	if (!chip->ring_map || chip->ring_map_len != RO_RING_WRITES ||
	    !chip->tdm)
		return "no set-up known for this chip";
	if (core_init == 3 && (hweight32(bridge_ports) < 2 ||
			       (bridge_ports & ~(RO_BRIDGE_OK | (xl_ports & RO_XL_OK))))) {
		dev_err(dev, "read-only: core_init=3 needs two ports or more in bridge_ports (%#x): GE ports, XL ports of xl_ports: no bring-up\n",
			bridge_ports);
		return "bridge_ports out of range";
	}
	if (xl_ports && (core_init < 2 || (xl_ports & ~RO_XL_OK) ||
			 chip != &bcm5334x_chip_8346)) {
		dev_err(dev, "read-only: xl_ports %#x needs core_init=2 or 3, ports 26-29 (bits 26-29) and a BCM53346: no bring-up\n",
			xl_ports);
		return "xl_ports out of range";
	}
	for (i = 0; i < RO_RING_REGS; i++)
		if (ro->ring[i] != (i < RO_RING_WRITES ? chip->ring_map[i] : 0)) {
			dev_err(dev, "read-only: SBUS ring map is not the one of the chip: no bring-up\n");
			return "SBUS ring map is not the one of the chip";
		}
	sw = kzalloc(sizeof(*sw), GFP_KERNEL);
	if (!sw)
		return "out of memory";
	sw->pdev = ro->pdev;
	sw->chip = chip;
	sw->cmic = ro->cmic;
	sw->strict = true;
	mutex_init(&sw->schan_lock);
	mutex_init(&sw->miim_lock);
	mutex_init(&sw->tsc_lock);

	ret = bcm5334x_reset_ports(sw);
	if (!ret)
		ret = bcm5334x_reset_core(sw);
	if (!ret)
		ret = bcm5334x_clear_pipes(sw);
	if (!ret && core_init >= 2) {
		ret = bcm5334x_setup_ports(sw);
		if (!ret && xl_ports)
			ret = bcm5334x_core_pll_135(sw);
		/* level 3: TDM calendars and MMU thresholds of the full set-up */
		if (!ret)
			ret = core_init == 3 ? bcm5334x_setup_mmu(sw) :
					       bcm5334x_setup_tdm(sw, &b);
		if (!ret && b.bad)
			ret = -EIO;
	}
	if (!ret && core_init == 3)
		ret = bcm5334x_ro_bridge(sw, bridge_ports);
	if (!ret && xl_ports)
		ret = bcm5334x_ro_xl(sw, xl_ports >> 26);
	if (!ret)
		ret = bcm5334x_reg_read(sw, BLK_TOP, TOP_SOFT_RESET_REG, &r1);
	if (!ret)
		ret = bcm5334x_reg_read(sw, BLK_TOP, TOP_SOFT_RESET_REG_2, &r2);
	if (ret) {
		dev_err(dev, "read-only: core bring-up failed: %d (%d of %d bulk writes bad), switch put back into reset\n",
			ret, b.bad, b.writes);
		bcm5334x_quiesce(sw);
		kfree(sw);
		return "core bring-up failed";
	}
	dev_info(dev, "read-only: core bring-up level %d done: TOP_SOFT_RESET_REG %08x, TOP_SOFT_RESET_REG_2 %08x, CMIC_SBUS_TIMEOUT %#x, %d bulk writes\n",
		 core_init, r1, r2, readl(ro->cmic + CMIC_SBUS_TIMEOUT),
		 b.writes);
	ro->sbus_timeout = readl(ro->cmic + CMIC_SBUS_TIMEOUT);
	ro->core_done = core_init;
	ro->sw = sw;	/* kept for the MIIM reads of "phys" */
	return NULL;
}

/*
 * "phys": the PHYs of internal MDIO bus 0 (QGPHYs) once the core is out of
 * reset, read only: identifier, BMCR and BMSR of addresses 1-31 (clause 22
 * reads, nothing written to a PHY)
 */
static void bcm5334x_ro_show_phys(struct seq_file *s, struct bcm5334x_ro *ro)
{
	int addr, id1, id2, bmcr, bmsr;

	if (!ro->sw) {
		seq_puts(s, "core not brought up at probe (core_init=0): PHYs in reset\n");
		return;
	}
	for (addr = 1; addr < 32; addr++) {
		id1 = bcm5334x_qgphy_read(ro->sw, addr, MII_PHYSID1);
		id2 = bcm5334x_qgphy_read(ro->sw, addr, MII_PHYSID2);
		if (id1 < 0 || id2 < 0) {
			seq_printf(s, "phy %2d: error %d\n", addr, id1 < 0 ? id1 : id2);
			return;
		}
		if ((id1 == 0xffff && id2 == 0xffff) || (!id1 && !id2))
			continue;
		bmcr = bcm5334x_qgphy_read(ro->sw, addr, MII_BMCR);
		/* latched low: the second read is the link now */
		bcm5334x_qgphy_read(ro->sw, addr, MII_BMSR);
		bmsr = bcm5334x_qgphy_read(ro->sw, addr, MII_BMSR);
		seq_printf(s, "phy %2d: id %04x:%04x bmcr %04x bmsr %04x%s%s\n",
			   addr, id1, id2, bmcr, bmsr,
			   bmcr >= 0 && (bmcr & BMCR_PDOWN) ? " power-down" : "",
			   bmsr >= 0 && (bmsr & BMSR_LSTATUS) ? " link" : "");
	}
}
/*
 * "mib": UniMAC command word and MIB counters of the GE ports 2-25, read
 * only (32-bit counters, not cleared on read), and the link bitmap
 */
static void bcm5334x_ro_show_mib(struct seq_file *s, struct bcm5334x_ro *ro)
{
	static const struct { const char *name; u32 reg; } c[] = {
		{ "rpkt", GPORT_GRPKT }, { "rbyt", GPORT_GRBYT },
		{ "rmca", GPORT_GRMCA }, { "rbca", GPORT_GRBCA },
		{ "rfcs", GPORT_GRFCS }, { "tpkt", GPORT_GTPKT },
		{ "tbyt", GPORT_GTBYT },
	};
	int port, i, ret;
	u64 bmap = 0;
	u32 v;

	if (!ro->sw) {
		seq_puts(s, "core not brought up at probe (core_init=0): MACs in reset\n");
		return;
	}
	for (port = 2; port <= 25; port++) {
		int blk = GPORT_BLK(port), idx = GPORT_IDX(port);

		ret = bcm5334x_reg_read(ro->sw, blk, UMAC_COMMAND_CONFIG | idx, &v);
		if (ret) {
			seq_printf(s, "port %2d: error %d\n", port, ret);
			return;
		}
		seq_printf(s, "port %2d: command_config %08x", port, v);
		for (i = 0; i < ARRAY_SIZE(c); i++) {
			ret = bcm5334x_reg_read(ro->sw, blk, c[i].reg | idx, &v);
			if (ret)
				break;
			seq_printf(s, " %s %u", c[i].name, v);
		}
		seq_printf(s, "%s\n", ret ? " error" : "");
	}
	if (!bcm5334x_reg64_read(ro->sw, BLK_IPIPE, EPC_LINK_BMAP, &bmap))
		seq_printf(s, "EPC_LINK_BMAP %#llx\n", bmap);
}
/*
 * "xl": the XL ports 26-29, read only: TSC PLL status, per lane PMD and
 * PCS live status, speed and credit words; XLMAC control and mode; the
 * XLPORT counters (64 bits, not cleared on read)
 */
static void bcm5334x_ro_show_xl(struct seq_file *s, struct bcm5334x_ro *ro)
{
	static const struct { const char *name; u32 reg; } c[] = {
		{ "rpkt", XLPORT_RPKT }, { "rbyt", XLPORT_RBYT },
		{ "rfcs", XLPORT_RFCS }, { "rerpkt", XLPORT_RERPKT },
		{ "tpkt", XLPORT_TPKT }, { "tbyt", XLPORT_TBYT },
		{ "terr", XLPORT_TERR },
	};
	static const u16 lw[] = { 0x9000, TSC_PMD_LIVE, TSC_PCS_LIVE, 0xc254, 0xc100, 0xc111, 0xc130,
				  0x9003, 0x9009, 0xc011, 0xc021, 0xc113, 0xc131, 0xc134, 0xc146,
				  0xc142, 0xc143 };
	/* latched or counting words (cleared on read, supposed): read twice */
	static const u16 l2[] = { 0xc153, 0xc152, 0xc14e, 0xc148 };
	int lane, i, v;
	u64 q;

	if (!ro->sw) {
		seq_puts(s, "core not brought up at probe (core_init=0): XL ports in reset\n");
		return;
	}
	v = bcm5334x_tsc(ro->sw, 0, 0, TSC_PLL_STATUS, false, 0);
	seq_printf(s, "tsc pll_status %#06x%s\n", v,
		   v >= 0 && (v & TSC_PLLSEQPASS) ? " locked" : "");
	if (v < 0)
		return;
	for (lane = 0; lane < 4; lane++) {
		int port = 26 + lane, blk = BLK_XLPORT(0);

		seq_printf(s, "port %d lane %d:", port, lane);
		for (i = 0; i < ARRAY_SIZE(lw); i++) {
			v = bcm5334x_tsc(ro->sw, lane, lane, lw[i], false, 0);
			seq_printf(s, " %04x=%04x", lw[i], v < 0 ? 0xffff : v);
		}
		if (!bcm5334x_reg64_read(ro->sw, blk, XLMAC_CTRL | lane, &q))
			seq_printf(s, " xlmac_ctrl %llx", q);
		for (i = 0; i < ARRAY_SIZE(l2); i++) {
			int a = bcm5334x_tsc(ro->sw, lane, lane, l2[i], false, 0);
			int b = bcm5334x_tsc(ro->sw, lane, lane, l2[i], false, 0);

			seq_printf(s, " %04x=%04x/%04x", l2[i], a < 0 ? 0xffff : a,
				   b < 0 ? 0xffff : b);
		}
		if (!bcm5334x_reg64_read(ro->sw, blk, XLMAC_MODE | lane, &q))
			seq_printf(s, " mode %llx", q);
		if (!bcm5334x_reg64_read(ro->sw, blk, XLMAC_RX_LSS_STATUS | lane, &q))
			seq_printf(s, " rx_lss_status %llx", q);
		for (i = 0; i < ARRAY_SIZE(c); i++)
			if (!bcm5334x_reg64_read(ro->sw, blk, c[i].reg | lane, &q))
				seq_printf(s, " %s %llu", c[i].name, q);
		seq_putc(s, '\n');
	}
}
/* ro-core: end */

static int bcm5334x_ro_probe(struct pci_dev *pdev,
			     const struct bcm5334x_chip *chip)
{
	struct bcm5334x_ro *ro;
	const char *why;
	int cap, i, ret;

	/* function 1 has no CMIC; the BCM53346 only */
	if (PCI_FUNC(pdev->devfn) != 0 || pdev->device != 0x8346) {
		dev_info(&pdev->dev, "read-only: function %u of %04x:%04x, not the CMIC of a BCM53346: not bound\n",
			 PCI_FUNC(pdev->devfn), pdev->vendor, pdev->device);
		return -ENODEV;
	}
	cap = pci_find_ext_capability(pdev, PCI_EXT_CAP_ID_VNDR);
	if (!cap) {
		bcm5334x_no_vsec(pdev, "read-only: ");
		return -ENODEV;
	}
	ro = devm_kzalloc(&pdev->dev, sizeof(*ro), GFP_KERNEL);
	if (!ro)
		return -ENOMEM;
	ro->pdev = pdev;
	mutex_init(&ro->lock);
	pci_read_config_dword(pdev, cap + 8, &ro->vsec);
	ro->bar = (ro->vsec & BIT(8)) ? 2 : 0;
	if (!(pci_resource_flags(pdev, ro->bar) & IORESOURCE_MEM) ||
	    pci_resource_len(pdev, ro->bar) < CMC0_SCHAN_MESSAGE(SCHAN_WORDS)) {
		dev_info(&pdev->dev, "read-only: vendor-specific capability at %#x (%#010x): BAR %d, flags %#lx, %llu bytes, cannot hold the CMIC: not bound\n",
			 cap, ro->vsec, ro->bar, pci_resource_flags(pdev, ro->bar),
			 (unsigned long long)pci_resource_len(pdev, ro->bar));
		return -ENODEV;
	}

	/* memory decoding only (PCI_COMMAND_MEMORY), no bus mastering */
	ret = pci_enable_device_mem(pdev);
	if (ret)
		return ret;
	ro->cmic = pci_iomap(pdev, ro->bar, 0);
	if (!ro->cmic) {
		pci_disable_device(pdev);
		return -ENOMEM;
	}
	ro->rev = readl(ro->cmic + CMIC_DEV_REV_ID);
	if ((ro->rev & 0xffff) != 0x8346) {
		dev_err(&pdev->dev, "read-only: CMIC_DEV_REV_ID %#010x, not a BCM53346: left alone\n",
			ro->rev);
		pci_iounmap(pdev, ro->cmic);
		pci_disable_device(pdev);
		return -ENODEV;
	}
	ro->sbus_timeout = readl(ro->cmic + CMIC_SBUS_TIMEOUT);
	for (i = 0; i < ARRAY_SIZE(ro->ring); i++)
		ro->ring[i] = readl(ro->cmic + CMIC_SBUS_RING_MAP(i));
	ro->ctrl = readl(ro->cmic + CMC0_SCHAN_CTRL);
	ro->g.state = RO_IDLE;
	BUILD_BUG_ON(ARRAY_SIZE(ro->ring) != RO_RING_REGS);
	if (ro->ctrl & (SCHAN_MSG_START | SCHAN_ABORT))
		bcm5334x_ro_close(ro, "S-Channel busy at probe");
	else if ((why = bcm5334x_ro_ring_map(&pdev->dev, ro->cmic, ro->ring,
					     chip->ring_map, chip->ring_map_len,
					     &ro->ring_written)))
		bcm5334x_ro_close(ro, why);
	else if (core_init && (why = bcm5334x_ro_core_init(ro, chip)))
		bcm5334x_ro_close(ro, why);
	if (pvtmon_init && ro->g.state == RO_IDLE)
		bcm5334x_ro_pvtmon(ro);
	pci_set_drvdata(pdev, ro);

	ro->debugfs = debugfs_create_dir("bcm5334x-ro", NULL);
	BUILD_BUG_ON(ARRAY_SIZE(ro->files) != RO_F_N);
	for (i = 0; i < RO_F_N; i++) {
		ro->files[i].ro = ro;
		ro->files[i].f = i;
		debugfs_create_file(bcm5334x_ro_files[i], 0400, ro->debugfs,
				    &ro->files[i], &bcm5334x_ro_fops);
	}
	bcm5334x_ro_hwmon_add(ro);
	dev_info(&pdev->dev, "read-only: BCM53346 rev %#010x, CMIC in BAR %d, ring map %08x %08x %08x %08x, s-channel %s\n",
		 ro->rev, ro->bar, ro->ring[0], ro->ring[1], ro->ring[2],
		 ro->ring[3], ro->g.state == RO_CLOSED ? ro->closed : "open");
	return 0;
}

static void bcm5334x_ro_remove(struct pci_dev *pdev)
{
	struct bcm5334x_ro *ro = pci_get_drvdata(pdev);

	if (!ro)
		return;
	bcm5334x_ro_hwmon_del(ro);
	debugfs_remove_recursive(ro->debugfs);
	kfree(ro->sw);
	pci_iounmap(pdev, ro->cmic);
	pci_disable_device(pdev);
}
/* ---- read-only mode: end ---- */

/* ---- full set-up of a chip with xl_xfi (BCM53346): begin ---- */
static char conduit[IFNAMSIZ];
module_param_string(conduit, conduit, sizeof(conduit), 0444);
MODULE_PARM_DESC(conduit, "BCM53346 without a device tree node for its DSA instance: network device of the 10G link to the NP, the conduit of user ports given by platform data (the first 11; default empty: no DSA instance)");

static_assert(ARRAY_SIZE(bcm5334x_pdata_names_xfi) < DSA_MAX_PORTS);

/*
 * The S-Channel reaches a block only through its ring: the SBUS ring map
 * of the chip is written if the boot loader left all of it at 0; any
 * other map fails the set-up.
 */
static int bcm5334x_xfi_ring_map(struct bcm5334x *sw)
{
	const struct bcm5334x_chip *c = sw->chip;
	u32 ring[RO_RING_REGS];
	bool zero = true;
	unsigned int i;

	for (i = 0; i < RO_RING_REGS; i++) {
		ring[i] = readl(sw->cmic + CMIC_SBUS_RING_MAP(i));
		zero &= !ring[i];
	}
	if (zero) {
		for (i = 0; i < c->ring_map_len; i++)
			writel(c->ring_map[i], sw->cmic + CMIC_SBUS_RING_MAP(i));
		msleep(10);	/* settle before the first S-Channel request */
		for (i = 0; i < RO_RING_REGS; i++)
			ring[i] = readl(sw->cmic + CMIC_SBUS_RING_MAP(i));
	}
	for (i = 0; i < RO_RING_REGS; i++)
		if (ring[i] != (i < c->ring_map_len ? c->ring_map[i] : 0)) {
			dev_err(&sw->pdev->dev, "SBUS ring map %08x %08x %08x %08x %08x %08x %08x %08x is not the one of the chip\n",
				ring[0], ring[1], ring[2], ring[3], ring[4],
				ring[5], ring[6], ring[7]);
			return -EIO;
		}
	dev_info(&sw->pdev->dev, "SBUS ring map %s\n",
		 zero ? "written" : "found in place");
	return 0;
}

/*
 * Ingress and egress tag action profiles: profile 0 adds the port VID to
 * untagged and inner-tagged frames and keeps the outer tag of a tagged
 * one; profile XLT_PROFILE, of the VLAN translation entries, also gives
 * the outer tag the new VID, on ingress and on egress.
 */
static int bcm5334x_tag_profiles(struct bcm5334x *sw)
{
	u32 prof[1] = { };
	int ret;

	bcm5334x_field_set(prof, 2, 2, TAG_ACTION_ADD);		/* UT_OTAG */
	bcm5334x_field_set(prof, 8, 2, TAG_ACTION_ADD);		/* SIT_OTAG */
	bcm5334x_field_set(prof, 12, 2, TAG_ACTION_REPLACE);	/* SOT_POTAG */
	bcm5334x_field_set(prof, 20, 2, TAG_ACTION_REPLACE);	/* DT_POTAG */
	ret = bcm5334x_mem_set(sw, BLK_IPIPE, ING_VLAN_TAG_ACTION_PROFILE,
			       prof, 1);
	if (ret)
		return ret;
	bcm5334x_field_set(prof, 14, 2, TAG_ACTION_REPLACE);	/* SOT_OTAG */
	bcm5334x_field_set(prof, 22, 2, TAG_ACTION_REPLACE);	/* DT_OTAG */
	ret = bcm5334x_mem_set(sw, BLK_IPIPE,
			       ING_VLAN_TAG_ACTION_PROFILE + XLT_PROFILE, prof, 1);
	if (ret)
		return ret;
	prof[0] = 0;
	bcm5334x_field_set(prof, 0, 2, TAG_ACTION_REPLACE);	/* DT_OTAG */
	bcm5334x_field_set(prof, 8, 2, TAG_ACTION_REPLACE);	/* SOT_OTAG */
	return bcm5334x_mem_set(sw, BLK_EPIPE,
				EGR_VLAN_TAG_ACTION_PROFILE + XLT_PROFILE, prof, 1);
}

/*
 * The forwarding base, no port forwarding yet: port table baseline,
 * copy-to-CPU controls cleared, learning limits, every egress mask closed
 * (applied to L2 and L3), the spanning tree group in forwarding, the tag
 * action profiles, the dead VLAN (PVID of the unused ports), aging, an
 * empty link bitmap. The DSA instance opens its ports.
 */
static int bcm5334x_xfi_base(struct bcm5334x *sw)
{
	u32 stg[2] = { }, all = GENMASK(NUM_PORTS - 1, 0);
	struct bcm5334x_bulk b = { };
	u64 cfg = 0;
	int port, ret;

	ret = bcm5334x_port_baseline(sw);
	if (!ret)
		ret = bcm5334x_cpu_paths_off(sw);
	if (!ret)
		ret = bcm5334x_mac_limits(sw);
	if (ret)
		return ret;
	for (port = 0; port < NUM_PORTS; port++)
		bcm5334x_mask_set(sw, &b, port, all);
	if (b.bad)
		return -EIO;
	ret = bcm5334x_masks_verify(sw);
	if (!ret)
		ret = bcm5334x_reg64_read(sw, BLK_IPIPE, ING_CONFIG_64, &cfg);
	if (!ret)
		ret = bcm5334x_reg64_write(sw, BLK_IPIPE, ING_CONFIG_64,
					   cfg | APPLY_EGR_MASK_ON_L2 |
					   APPLY_EGR_MASK_ON_L3);
	if (ret)
		return ret;
	for (port = 0; port < NUM_PORTS; port++)
		if (bcm5334x_port_valid(port))
			bcm5334x_field_set(stg, 2 * port, 2, STP_FORWARD);
	ret = bcm5334x_mem_set(sw, BLK_IPIPE, STG_TAB + BCM5334X_STG, stg, 2);
	if (!ret)
		ret = bcm5334x_mem_set(sw, BLK_EPIPE, EGR_VLAN_STG + BCM5334X_STG,
				       stg, 2);
	if (!ret)
		ret = bcm5334x_stg_ll_open(sw, stg);
	if (!ret)
		ret = bcm5334x_tag_profiles(sw);
	if (!ret)
		ret = bcm5334x_vlan_dead(sw);
	if (!ret)
		ret = bcm5334x_reg_set(sw, BLK_IPIPE, L2_AGE_TIMER,
				       L2_AGE_ENA | FIELD_PREP(L2_AGE_VAL, 300));
	if (!ret)
		ret = bcm5334x_reg64_write(sw, BLK_IPIPE, EPC_LINK_BMAP, 0);
	if (!ret)
		ret = bcm5334x_masks_verify(sw);
	return ret;
}

/* temperature monitor: TOP_PVTMON_CTRL_0 to temperature mode, monitor 0 reset then run */
static int bcm5334x_xfi_pvtmon(struct bcm5334x *sw)
{
	u32 c0 = 0, c1 = 0;
	int ret;

	ret = bcm5334x_reg_read(sw, BLK_TOP, TOP_PVTMON_CTRL_0, &c0);
	if (!ret)
		ret = bcm5334x_reg_write(sw, BLK_TOP, TOP_PVTMON_CTRL_0,
					 bcm5334x_pvtmon_ctrl0(c0));
	if (!ret)
		ret = bcm5334x_reg_read(sw, BLK_TOP, TOP_PVTMON_CTRL_1, &c1);
	if (!ret)
		ret = bcm5334x_reg_write(sw, BLK_TOP, TOP_PVTMON_CTRL_1,
					 bcm5334x_pvtmon_ctrl1(c1, false));
	if (!ret)
		ret = bcm5334x_reg_write(sw, BLK_TOP, TOP_PVTMON_CTRL_1,
					 bcm5334x_pvtmon_ctrl1(c1, true));
	return ret;
}

/*
 * Full set-up of a chip with xl_xfi, in the order of the vendor reset of
 * the BCM56150 family: SBUS ring map, port blocks and core out of reset,
 * pipeline memories cleared, port maps, core clock 135 MHz, TDM calendars
 * and MMU thresholds; then the forwarding base with every port closed, the
 * four TSC lanes as 10G XFI (FEC, lane swap and polarities of xl_fec,
 * xl_lane_swap, xl_pol), the MAC of XL port 29 (forwarding nothing), and
 * the temperature monitor. The DSA instance enables its own ports once
 * their masks and VLANs are in place. Every S-Channel error fails it (the caller puts the switch
 * back into reset).
 */
static int bcm5334x_init_xfi(struct bcm5334x *sw)
{
	u32 rev = readl(sw->cmic + CMIC_DEV_REV_ID);
	int ret;

	if ((rev & 0xffff) != 0x8346) {
		dev_err(&sw->pdev->dev, "CMIC_DEV_REV_ID %#010x, not a BCM53346: left alone\n",
			rev);
		return -ENODEV;
	}
	dev_info(&sw->pdev->dev, "%s switch, rev %#x\n", sw->chip->name,
		 rev >> 16 & 0xff);
	sw->strict = true;
	ret = bcm5334x_xfi_ring_map(sw);
	if (!ret)
		ret = bcm5334x_reset_ports(sw);
	if (!ret)
		ret = bcm5334x_reset_core(sw);
	if (!ret)
		ret = bcm5334x_clear_pipes(sw);
	if (!ret)
		ret = bcm5334x_setup_ports(sw);
	if (!ret)
		ret = bcm5334x_core_pll_135(sw);
	if (!ret)
		ret = bcm5334x_setup_mmu(sw);
	if (!ret)
		ret = bcm5334x_xfi_base(sw);
	if (!ret)
		ret = bcm5334x_setup_xlport(sw);
	if (!ret)
		ret = bcm5334x_setup_tsc_xfi(sw, 0xf);
	/*
	 * XL port 29, the second lane of the NP link: MAC up, as the NP side
	 * expects both lanes, but outside the link bitmap, its egress mask
	 * closed and on the dead VLAN: it forwards nothing. XL port 28 is
	 * enabled with the DSA instance.
	 */
	if (!ret)
		ret = bcm5334x_xlmac_enable(sw, 29, true);
	if (ret)
		return ret;
	/* the temperature is a convenience: a failure stops nothing */
	if (bcm5334x_xfi_pvtmon(sw))
		dev_warn(&sw->pdev->dev, "temperature monitor not started\n");
	dev_info(&sw->pdev->dev, "XL ports 26-29 up as 10G XFI: lane swap %#06x, FEC lanes %#x, polarity flips RX %#x TX %#x\n",
		 bcm5334x_xl_swap(), xl_fec & 0xf, xl_pol & 0xf,
		 (xl_pol >> 4) & 0xf);
	return 0;
}

#if IS_REACHABLE(CONFIG_HWMON)
static umode_t bcm5334x_hwmon_visible(const void *data,
				      enum hwmon_sensor_types type,
				      u32 attr, int channel)
{
	return 0444;
}

static int bcm5334x_hwmon_read(struct device *dev,
			       enum hwmon_sensor_types type, u32 attr,
			       int channel, long *val)
{
	struct bcm5334x *sw = dev_get_drvdata(dev);
	u32 v;
	long t;
	int ret;

	if (type != hwmon_temp)
		return -EOPNOTSUPP;
	switch (attr) {
	case hwmon_temp_max:
		*val = PVTMON_MDEG_HIGH;
		return 0;
	case hwmon_temp_crit:
		*val = PVTMON_MDEG_CRIT;
		return 0;
	case hwmon_temp_input:
		break;
	default:
		return -EOPNOTSUPP;
	}
	ret = bcm5334x_reg_read(sw, BLK_TOP, TOP_PVTMON_RESULT_0, &v);
	if (ret)
		return ret;
	t = bcm5334x_pvtmon_mdeg(v & PVTMON_TEMP_DATA);
	if (!bcm5334x_pvtmon_valid(t))
		return -ENODATA;
	*val = t;
	return 0;
}

static int bcm5334x_hwmon_label(struct device *dev,
				enum hwmon_sensor_types type, u32 attr,
				int channel, const char **str)
{
	*str = "switch";
	return 0;
}

static const struct hwmon_ops bcm5334x_hwmon_ops = {
	.is_visible = bcm5334x_hwmon_visible,
	.read = bcm5334x_hwmon_read,
	.read_string = bcm5334x_hwmon_label,
};

static const struct hwmon_chip_info bcm5334x_hwmon_chip = {
	.ops = &bcm5334x_hwmon_ops,
	.info = bcm5334x_ro_hwmon_info,
};

static void bcm5334x_hwmon_add(struct bcm5334x *sw)
{
	struct device *hw;

	hw = hwmon_device_register_with_info(&sw->pdev->dev, "bcm5334x", sw,
					     &bcm5334x_hwmon_chip, NULL);
	if (IS_ERR(hw))
		dev_warn(&sw->pdev->dev, "no hwmon device: %ld\n", PTR_ERR(hw));
	else
		sw->hwmon = hw;
}
#else
static void bcm5334x_hwmon_add(struct bcm5334x *sw) { }
#endif

/*
 * No device tree node for the DSA instance: with the conduit parameter,
 * a platform device carries it as platform data (the first user ports of
 * the layout, the CPU port last, the conduit by its device). The conduit
 * is held until remove.
 */
static void bcm5334x_dsa_pdata_add(struct bcm5334x *sw)
{
	const struct bcm5334x_dsa_layout *l = &bcm5334x_dsa_layouts_xfi[0];
	struct device *dev = &sw->pdev->dev;
	struct dsa_chip_data cd = { };
	struct platform_device *pd;
	struct net_device *c;
	int i, n;

	if (!conduit[0])
		return;
	c = dev_get_by_name(&init_net, conduit);
	if (!c) {
		dev_err(dev, "conduit %s not found: no DSA instance\n", conduit);
		return;
	}
	n = min_t(int, l->n, ARRAY_SIZE(bcm5334x_pdata_names_xfi));
	for (i = 0; i < n; i++)
		cd.port_names[i] = (char *)bcm5334x_pdata_names_xfi[i];
	cd.port_names[n] = "cpu";
	cd.netdev[n] = &c->dev;
	pd = platform_device_register_data(dev, "bcm5334x-dsa",
					   PLATFORM_DEVID_AUTO, &cd, sizeof(cd));
	if (IS_ERR(pd)) {
		dev_err(dev, "no DSA instance: %ld\n", PTR_ERR(pd));
		dev_put(c);
		return;
	}
	sw->conduit = c;
	sw->dsa_pdev = pd;
	dev_info(dev, "DSA instance from platform data: %d user ports, conduit %s\n",
		 n, conduit);
}

/*
 * The conduit named by the parameter, for a chip whose DSA instance has no
 * device tree node: false while it is not registered yet. The device tree
 * path needs no such check (the DSA core defers until its conduit exists).
 */
static bool bcm5334x_conduit_ready(struct pci_dev *pdev)
{
	struct device_node *dn;
	struct net_device *c;

	if (!conduit[0])
		return true;
	dn = of_get_compatible_child(pdev->dev.of_node, "brcm,bcm5334x-dsa");
	if (dn) {
		of_node_put(dn);
		return true;
	}
	c = dev_get_by_name(&init_net, conduit);
	if (!c)
		return false;
	dev_put(c);
	return true;
}

static void bcm5334x_dsa_pdata_del(struct bcm5334x *sw)
{
	if (sw->dsa_pdev)
		platform_device_unregister(sw->dsa_pdev);
	sw->dsa_pdev = NULL;
	if (sw->conduit)
		dev_put(sw->conduit);
	sw->conduit = NULL;
}
/* ---- full set-up of a chip with xl_xfi: end ---- */

static int bcm5334x_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	const struct bcm5334x_chip *chip = (const void *)id->driver_data;
	struct bcm5334x *sw;
	int cap, bar, ret;
	u32 vsec;

	if (readonly)
		return bcm5334x_ro_probe(pdev, chip);
	/* function 1 has no CMIC */
	if (PCI_FUNC(pdev->devfn) != 0)
		return -ENODEV;
	if (chip->ro_only || !chip->tdm || !chip->ring_map) {
		dev_info(&pdev->dev, "%s: no set-up for this chip yet, left as found\n",
			 chip->name);
		return -ENODEV;
	}

	/*
	 * conduit parameter and no such device yet (the NP probe deferred, or
	 * a wrong name): probe again later, before the switch is touched; once
	 * the driver core stops waiting, the set-up goes on without a DSA
	 * instance, as told by bcm5334x_dsa_pdata_add
	 */
	if (chip->xl_xfi && !bcm5334x_conduit_ready(pdev) &&
	    driver_deferred_probe_check_state(&pdev->dev) == -EPROBE_DEFER)
		return dev_err_probe(&pdev->dev, -EPROBE_DEFER,
				     "conduit %s not registered yet\n", conduit);

	cap = pci_find_ext_capability(pdev, PCI_EXT_CAP_ID_VNDR);
	if (!cap) {
		bcm5334x_no_vsec(pdev, "");
		return -ENODEV;
	}
	pci_read_config_dword(pdev, cap + 8, &vsec);
	bar = (vsec & BIT(8)) ? 2 : 0;

	sw = devm_kzalloc(&pdev->dev, sizeof(*sw), GFP_KERNEL);
	if (!sw)
		return -ENOMEM;
	sw->pdev = pdev;
	sw->chip = chip;
	mutex_init(&sw->schan_lock);
	mutex_init(&sw->miim_lock);
	mutex_init(&sw->tsc_lock);
	mutex_init(&sw->cfg_lock);
	sw->vlan = devm_kcalloc(&pdev->dev, VLAN_N_VID, sizeof(*sw->vlan),
				GFP_KERNEL);
	if (!sw->vlan)
		return -ENOMEM;
	INIT_DELAYED_WORK(&sw->led_work, bcm5334x_led_work);
	memset(sw->umac_speed, UMAC_SPEED_1000, sizeof(sw->umac_speed));
	memset(sw->tsc_speed, 2, sizeof(sw->tsc_speed));
	INIT_DELAYED_WORK(&sw->led_link_work, bcm5334x_led_link_work);
	INIT_DELAYED_WORK(&sw->b50220_led_work, bcm5334x_b50220_led_work);
	INIT_DELAYED_WORK(&sw->mib_work, bcm5334x_mib_work);
	spin_lock_init(&sw->mib_lock);

	ret = pcim_enable_device(pdev);
	if (ret)
		return ret;
	sw->cmic = pcim_iomap(pdev, bar, 0);
	if (!sw->cmic)
		return -ENOMEM;
	pci_set_drvdata(pdev, sw);
	if (chip->xl_xfi)
		bcm5334x_cage_pcs_init(sw);

	ret = chip->xl_xfi ? bcm5334x_init_xfi(sw) : bcm5334x_init(sw);
	if (ret) {
		/* fail-closed: a half set-up switch must not forward */
		dev_err(&pdev->dev, "init failed: %d, switch held in reset\n", ret);
		bcm5334x_quiesce(sw);
	} else if (chip->xl_xfi) {
		/* no LED program on this board: the MAC counters only */
		bcm5334x_hwmon_add(sw);
		schedule_delayed_work(&sw->mib_work, msecs_to_jiffies(2000));
	} else {
		/* LEDs are cosmetic: a failure must not stop the switch */
		int err = bcm5334x_setup_leds(sw);

		if (err)
			dev_warn(&pdev->dev, "led setup failed: %d\n", err);
	}
	if (!ret) {
		sw->debugfs = debugfs_create_dir("bcm5334x", NULL);
		debugfs_create_file("ports", 0400, sw->debugfs, sw,
				    &bcm5334x_ports_fops);
		debugfs_create_file("phys", 0400, sw->debugfs, sw,
				    &bcm5334x_phys_fops);
		debugfs_create_file("l2", 0400, sw->debugfs, sw,
				    &bcm5334x_l2_fops);
		debugfs_create_file("limits", 0400, sw->debugfs, sw,
				    &bcm5334x_limits_fops);
		debugfs_create_file("xlt", 0400, sw->debugfs, sw,
				    &bcm5334x_xlt_fops);
		debugfs_create_file("stg", 0400, sw->debugfs, sw,
				    &bcm5334x_stg_fops);
		debugfs_create_file("ing_event", 0600, sw->debugfs, sw,
				    &bcm5334x_ing_event_fops);
		/*
		 * PHY buses and the DSA instances (child nodes); without a
		 * device tree node only the zones work
		 */
		mutex_lock(&nolearn_lock);
		bcm5334x_chip = sw;
		mutex_unlock(&nolearn_lock);
		ret = bcm5334x_mdio_register(sw, &sw->mii_int, "mdio-int");
		if (!ret)
			ret = bcm5334x_mdio_register(sw, &sw->mii_ext, "mdio-ext");
		if (!ret && sw->mii_ext)
			smp_store_release(&sw->b50220_bus, sw->mii_ext);
		if (!ret && pdev->dev.of_node)
			ret = of_platform_populate(pdev->dev.of_node, NULL, NULL,
						   &pdev->dev);
		if (ret)
			dev_err(&pdev->dev, "mdio/dsa set-up failed: %d\n", ret);
		if (!ret && chip->xl_xfi) {
			struct device_node *c;

			c = of_get_compatible_child(pdev->dev.of_node,
						    "brcm,bcm5334x-dsa");
			if (!c)
				bcm5334x_dsa_pdata_add(sw);
			of_node_put(c);
		}
	}
	return 0;
}

static void bcm5334x_remove(struct pci_dev *pdev)
{
	struct bcm5334x *sw;

	if (readonly)
		return bcm5334x_ro_remove(pdev);
	sw = pci_get_drvdata(pdev);

	mutex_lock(&nolearn_lock);
	if (bcm5334x_chip == sw)
		bcm5334x_chip = NULL;
	mutex_unlock(&nolearn_lock);
	/* DSA instances first, then the switch goes into reset (no driver: no forwarding) */
	bcm5334x_dsa_pdata_del(sw);
	of_platform_depopulate(&pdev->dev);
	if (sw->hwmon)
		hwmon_device_unregister(sw->hwmon);
	sw->hwmon = NULL;
	cancel_delayed_work_sync(&sw->led_work);
	cancel_delayed_work_sync(&sw->led_link_work);
	cancel_delayed_work_sync(&sw->b50220_led_work);
	cancel_delayed_work_sync(&sw->mib_work);
	debugfs_remove_recursive(sw->debugfs);
	bcm5334x_quiesce(sw);
}

static void bcm5334x_shutdown(struct pci_dev *pdev)
{
	struct bcm5334x *sw;

	/* read-only: nothing to stop, the switch is left as found */
	if (readonly)
		return;
	sw = pci_get_drvdata(pdev);
	if (!sw)
		return;
	cancel_delayed_work_sync(&sw->led_work);
	cancel_delayed_work_sync(&sw->led_link_work);
	cancel_delayed_work_sync(&sw->b50220_led_work);
	cancel_delayed_work_sync(&sw->mib_work);
	bcm5334x_quiesce(sw);
}

static const struct pci_device_id bcm5334x_ids[] = {
	{ PCI_DEVICE(PCI_VENDOR_ID_BROADCOM, 0x8344),
	  .driver_data = (kernel_ulong_t)&bcm5334x_chip_8344 },
	{ PCI_DEVICE(PCI_VENDOR_ID_BROADCOM, 0x8346),
	  .driver_data = (kernel_ulong_t)&bcm5334x_chip_8346 },
	{ }
};
MODULE_DEVICE_TABLE(pci, bcm5334x_ids);

static struct pci_driver bcm5334x_driver = {
	.name = "bcm5334x",
	.id_table = bcm5334x_ids,
	.probe = bcm5334x_probe,
	.remove = bcm5334x_remove,
	.shutdown = bcm5334x_shutdown,
};
static int __init bcm5334x_module_init(void)
{
	int ret;

	/* read-only: the PCI driver alone, no DSA instance */
	if (readonly)
		return pci_register_driver(&bcm5334x_driver);
	ret = platform_driver_register(&bcm5334x_dsa_driver);
	if (ret)
		return ret;
	ret = pci_register_driver(&bcm5334x_driver);
	if (ret)
		platform_driver_unregister(&bcm5334x_dsa_driver);
	return ret;
}
module_init(bcm5334x_module_init);

static void __exit bcm5334x_module_exit(void)
{
	pci_unregister_driver(&bcm5334x_driver);
	if (!readonly)
		platform_driver_unregister(&bcm5334x_dsa_driver);
}
module_exit(bcm5334x_module_exit);

MODULE_DESCRIPTION("Broadcom BCM5334x switches of FortiGate appliances: pass-through zones and DSA");
MODULE_LICENSE("GPL");
