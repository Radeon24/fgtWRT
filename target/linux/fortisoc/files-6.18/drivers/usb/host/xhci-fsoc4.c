// SPDX-License-Identifier: GPL-2.0-only
/*
 * xHCI glue for the Fortinet FortiSOC4 (FortiGate 40F)
 *
 * The xHCI controller of the FortiSOC4 is a generic one (generic-xhci,
 * xhci-plat) once the system manager has enabled it. The board firmware
 * does, before it probes the controller (sequence established by
 * observation, for interoperability):
 *   sysmgr+0x118 |= 0x18000000, then sysmgr+0x118 |= 0x78000000,
 *   sysmgr+0x158  = 0x7fffffff.
 * The boot loader leaves 0x118 = 0x158 = 0x06023d40 (cold and warm boot).
 * Then, once the controller is probed (usb_add_hcd done), the board
 * firmware sets bit 0 of xHCI + 0x1044 (read-modify-write). That is the
 * interrupt enable of the host glue (INTEN.XHC, same offset and bit as the
 * Renesas RZ/G3E glue, xhci-rzg3e-regs.h): while it is 0 the controller
 * runs but its interrupt never reaches the GIC (IRQ count 0, every
 * command times out, "Command Aborted").
 *
 * Register model (deduced from the boot loader, not measured): the block
 * 0x100-0x17c of the system manager has a "set" view at the base and a
 * "clear" view at base + 0x40, both reading the same value. Writing 1 in
 * the set view sets that bit, writing 0 leaves it; writing 0 in the clear
 * view clears that bit, writing 1 leaves it (the environment of the boot
 * loader writes 0x202 straight into 0x100 to release core 1 without
 * putting core 0 in reset, and 0xfffffdfd into 0x140 to reset core 1
 * again). So 0x158 is the clear view of 0x118, and the 0x7fffffff the
 * board firmware writes there clears bit 31 of 0x118, already 0.
 *
 * Warm reboot (3 warm reboots out of 4): "Host System Error"
 * (USBSTS.HSE) right at the probe, then "Host Controller Error" without
 * end and a stuck boot. Two causes, read in the code:
 * - the storm: xhci_irq leaves USBSTS.EINT set on HSE/HCE and only
 *   halts (USBCMD.INTE and HSEE cleared); the output of this glue does
 *   not follow them (the interrupts went on after the halt, at the pace
 *   of the console), it is gated by INTEN.XHC alone;
 * - the error: the reboot (syscon-reboot, a reset of the cores) does not
 *   go through a reset of the controller in Linux: xhci_shutdown only
 *   halts it and leaves DCBAAP, CRCR and ERSTBA programmed with the
 *   buffers of the kernel going down. Linux notes for Renesas
 *   controllers (xhci_zero_64b_regs, xhci.c) that a reset while they
 *   are programmed makes extra accesses, even halted, until a fatal
 *   fault (HSE); the RZ/G3E glue is the closest relative of this one.
 *   If the registers survive the warm reset, the reset that
 *   xhci_gen_setup does in the next kernel runs on addresses that are
 *   no longer buffers of the controller (hypothesis: the state before
 *   that reset is logged at each probe, to be read in testing).
 *
 * Choices:
 * - both views are read and logged first; with setup=0 nothing is
 *   written and the controller is not created (read-only probe);
 * - they must read the same (mirror), or nothing is written;
 * - nothing is written when the bits are already set;
 * - the value read is written back with the bits set, in the set view
 *   (value | 0x18000000, then value | 0x78000000): right under the model
 *   above (the 1s already set are written again, no effect) and for a
 *   plain register (read-modify-write, no other bit cleared); the clear
 *   view is never written (the warm reset gives 0x06023d40 back, read
 *   in testing);
 * - both views are read back and must be equal with the bits set, or the
 *   controller is not created; nothing is undone by software (going back
 *   is a power cut);
 * - the region of the generic-xhci child is mapped by the glue without
 *   claiming it (the child owns it); once the clock is on and before the
 *   child exists, USBCMD, USBSTS, DCBAAP and INTEN are read and logged
 *   (reads only: the state the boot loader and the reset leave);
 * - the controller is the generic-xhci child of the glue node, created
 *   only after the sequence (of_platform_populate); no dma-coherent, as
 *   in the device tree of the stock firmware;
 * - INTEN.XHC (xHCI + 0x1044 bit 0) is set after of_platform_populate,
 *   and only when the generic-xhci child is bound to its driver
 *   (xhci-plat-hcd: reset and run done, as in the board firmware):
 *   read, written with bit 0 set (read-modify-write) and read back, both
 *   logged; nothing else there (not HSE, bit 2, nor the PIPE registers
 *   that the Linux RZ/G3E glue writes and the board firmware does not);
 *   child not created or not bound: nothing written, logged (load
 *   xhci-plat-hcd first); inten=0: not written (earlier behaviour);
 * - not set either when USBSTS already shows HSE or HCE (or reads all
 *   ones): the controller is recreated instead (below);
 * - the glue shares the interrupt of the controller (IRQF_SHARED, as
 *   xhci-plat), requested before INTEN.XHC is set: on HSE, HCE or all
 *   ones in USBSTS with INTEN.XHC set, it clears INTEN.XHC (read-modify-
 *   write, the line falls) and hands the controller over to a work item;
 *   otherwise IRQ_NONE, nothing written;
 * - that work item removes the child and creates it again (the probe of
 *   xhci-plat halts and resets it: HCRST clears HSE and HCE), at most
 *   "recover" times in a row, never once the system is going down;
 *   beyond, USB stays off until the next boot, the system runs. The
 *   count starts again from zero when the last recreation is more than
 *   FSOC4_USB_QUIET_MS (10 minutes) old: errors weeks apart do not add
 *   up, a controller that fails again at once still stops;
 * - at shutdown (the child is shut down first: xhci_shutdown has
 *   halted it), INTEN.XHC is cleared, the controller is halted if it is
 *   not, then reset (HCRST, then CNR awaited), while the buffers it
 *   points to are still those of this kernel; DCBAAP is logged before
 *   and after; nothing is written when the region is not mapped;
 * - nothing is undone at removal; the child is removed.
 *
 * Warm reboot (2 warm reboots out of 13): the key is not enumerated
 * ("Error while assigning device slot ID: Command Aborted") while the
 * shared line takes about 20 800 interrupts a second, with neither HSE nor
 * HCE: USBCMD 0x5, USBSTS 0, IMAN 0x2, the event ring of this kernel empty
 * from its first entry (no event ever written there, the command
 * completions included), ERDP unchanged. The pace is that of the
 * interrupter moderation (IMOD interval 0xa0 = 40 us, plus the time of the
 * handlers: 48 us), and the kernel did not disable the line ("nobody
 * cared"), so xhci_irq found EINT set and returned IRQ_HANDLED: the
 * controller believes its event ring holds events this kernel never sees
 * (written elsewhere), and asserts its interrupter again after each IMOD
 * interval, as the specification wants for a ring that is not empty
 * (xHCI 1.2, 4.17.2). The glue only reads in its handler, it holds nothing.
 * The next boot (HCRST, new rings) gives the key back. Guard, whatever the
 * source of the level:
 * - the handler of the glue counts the interrupts where the event ring
 *   dequeue pointer (ERDP of interrupter 0, bits 63:4) has not moved since
 *   the previous interrupt: no event consumed in between; "stall_irqs" of
 *   them within "stall_ms" (default 1000 in 1000 ms; a working controller
 *   consumes at least one event per interrupt, and this one takes 160
 *   interrupts over a whole boot) make a storm without event: INTEN.XHC is
 *   cleared (the line falls), the state is logged (dev_notice) and the
 *   controller is recreated by the same work item, within the same
 *   "recover" budget as HSE/HCE (no loop of recreation);
 * - counters for diagnosis, read only, in the sysfs directory of the
 *   glue: irqs (calls of its handler), stalls (storms without event seen),
 *   recreated (controllers recreated since the probe, all of them);
 * - stall_irqs=0: no such guard; the runtime registers outside
 *   the region: no such guard either, logged.
 *
 * FortiGate 80F (internal USB hub: the controller works at every boot) --
 * memory found modified by a single byte while the controller was running
 * (hypothesis: writes of the controller outside the buffers of this kernel).
 * A controller is never left running on buffers that are no longer its own:
 * - at the probe, once the clock is on and before the child exists, the
 *   state left by the boot loader is logged (dev_notice); when the
 *   controller runs (USBSTS.HCH clear) or holds a context array (DCBAAP not
 *   zero), it is halted (USBCMD.RUN cleared, HCH awaited) and reset (HCRST,
 *   then CNR awaited) right away, rather than at the reset of xhci-plat
 *   (probe_reset=0: logged only, earlier behaviour);
 * - on an error or a storm without event, the handler of the glue also
 *   clears USBCMD.RUN (one write, no wait) after INTEN.XHC; the work item
 *   then halts and resets the controller before the child is removed (its
 *   buffers are freed by the removal) and when it gives up (recreated
 *   "recover" times: the controller stays halted and reset, not running
 *   without interrupt);
 * - on a panic (panic notifier, panic_halt=1), INTEN.XHC is cleared and the
 *   controller halted and reset with short bounds, without lock and without
 *   sleeping: a panic restart does not go through the shutdown above, and
 *   the boot loader then runs with the controller still writing into
 *   memory.
 * Halt and reset are the writes of the shutdown path, nothing else.
 *
 * FortiGate 80F, USB off (6 boots out of 6: two hub_event workers
 * blocked for good, the hung task detector reports them at 243 s) -- the
 * work item gave up (USBSTS 0x15 after the start, recreated twice) and halted
 * and reset the controller, but left the child bound: two HCDs registered on
 * a halted controller, whose interrupt is gated off (INTEN.XHC cleared, so
 * xhci_irq never sees the error and xhci-hcd never marks itself halted).
 * The hub of the connected port then queues Enable Slot: xhci_alloc_dev
 * waits for its completion while holding hcd->address0_mutex (hub.c,
 * hub_port_connect), the command timer finds a stopped ring and re-arms
 * itself every 5 s without end (xhci_handle_stopped_cmd_ring), and the
 * hub of the other bus waits on the same mutex (shared by both HCDs).
 * Now, once halted and reset, the work item removes the child as the
 * recreation does (of_platform_depopulate): no HCD stays registered on a
 * controller that no longer runs. Removal rather than usb_hc_died: the
 * latter marks the HCD dead for usbcore but not xhci-hcd (xhc_state stays
 * neither DYING nor HALTED, the command already queued keeps its endless
 * timer), and marking xhci-hcd from the glue would touch its private state
 * outside its lock; xhci_plat_remove sets XHCI_STATE_REMOVING first, so
 * a command already queued completes (aborted) at its next timeout and the
 * locks of the hub are released, then the HCDs go.
 *
 * FortiGate 80F, recreation (1 boot out of 8: Oops in rcu_core,
 * callback pointer modified, 46 us after the reset that precedes the
 * removal) -- the handler logged the storm before it cleared USBCMD.RUN.
 * On the serial console a line takes about 190 ms, printed from the hard
 * interrupt (the next line, from the work item, is 192 ms later): the
 * controller kept running that long after the storm was seen, then until
 * the work item halted it. Now:
 * - on an error or a storm, the handler clears INTEN.XHC and USBCMD.RUN and
 *   awaits USBSTS.HCH (polled, bounded by the 16 ms of xHCI 1.2, 5.4.1)
 *   before anything else; it logs nothing: the state it read and the time
 *   the halt took are kept and logged by the work item;
 * - the work item waits for any handler still running on the shared line
 *   (synchronize_irq) before it resets the controller and removes the
 *   child, in the recreation and when it gives up;
 * - each step is logged (dev_info), the test setup reads them;
 * - test triggers, root only, RAM only: writing 1 to "recreate" or
 *   "usb_off" in the sysfs directory of the glue takes the path of an error
 *   seen by the handler (INTEN.XHC and USBCMD.RUN cleared, HCH awaited,
 *   work item), "usb_off" going straight to the give-up; "recover" can be
 *   written (module parameter) to allow more recreations per probe.
 * With the controller halted, a command xhci-hcd had queued completes
 * (aborted) only at its timeout (5 s, XHCI_STATE_REMOVING set by the
 * removal): a removal can take several such timeouts.
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/kstrtox.h>
#include <linux/ktime.h>
#include <linux/mfd/syscon.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/of_platform.h>
#include <linux/panic_notifier.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/spinlock.h>
#include <linux/sysfs.h>
#include <linux/workqueue.h>

#define FSOC4_SYSMGR_USB_SET		0x118	/* set view */
#define FSOC4_SYSMGR_USB_CLR		0x158	/* clear view, read only here */
#define FSOC4_SYSMGR_USB_STEP1		0x18000000
#define FSOC4_SYSMGR_USB_STEP2		0x78000000

/* host glue of the controller, in the generic-xhci child's region */
#define FSOC4_XHCI_INTEN		0x1044
#define FSOC4_XHCI_INTEN_XHC		BIT(0)

/* xHCI registers (xHCI 1.2, section 5): operational base = CAPLENGTH */
#define FSOC4_XHCI_CAPLENGTH(v)		((v) & 0xff)
#define FSOC4_XHCI_USBCMD		0x00
#define FSOC4_XHCI_USBSTS		0x04
#define FSOC4_XHCI_DCBAAP_LO		0x30
#define FSOC4_XHCI_DCBAAP_HI		0x34
#define FSOC4_XHCI_RTSOFF		0x18	/* capability: runtime base */
#define FSOC4_XHCI_RTSOFF_MASK		(~0x1fU)
#define FSOC4_XHCI_IR0			0x20	/* runtime: interrupter 0 */
#define FSOC4_XHCI_IR_SIZE		0x20
#define FSOC4_XHCI_IMAN			0x00
#define FSOC4_XHCI_IMOD			0x04
#define FSOC4_XHCI_ERDP_LO		0x18
#define FSOC4_XHCI_ERDP_HI		0x1c
#define FSOC4_XHCI_ERDP_PTR		(~(u64)0xf)	/* DESI and EHB left out */
#define FSOC4_XHCI_CMD_RUN		BIT(0)
#define FSOC4_XHCI_CMD_HCRST		BIT(1)
#define FSOC4_XHCI_STS_HCH		BIT(0)
#define FSOC4_XHCI_STS_HSE		BIT(2)
#define FSOC4_XHCI_STS_CNR		BIT(11)
#define FSOC4_XHCI_STS_HCE		BIT(12)
#define FSOC4_XHCI_STS_DEAD		(FSOC4_XHCI_STS_HSE | FSOC4_XHCI_STS_HCE)

/* Spacing of the writes, not measured: generous. */
#define FSOC4_USB_DELAY_US		100
/* Halt and reset: the bounds of xhci_halt() and xhci_reset() (long) */
#define FSOC4_USB_HALT_US		32000
/* Halt in the handler: the bound of the specification (xHCI 1.2, 5.4.1) */
#define FSOC4_USB_IRQ_HALT_US		16000
#define FSOC4_USB_RESET_US		(10 * USEC_PER_SEC)
/* On a panic: no sleep, short bounds (the restart follows) */
#define FSOC4_USB_PANIC_RESET_US	100000

static unsigned int setup = 1;
module_param(setup, uint, 0444);
MODULE_PARM_DESC(setup, "0: read and log the system manager only, 1: enable the controller (default)");

static unsigned int inten = 1;
module_param(inten, uint, 0444);
MODULE_PARM_DESC(inten, "1: set INTEN.XHC (xHCI + 0x1044 bit 0) once the controller is bound (default), 0: leave it");

static unsigned int recover = 2;
module_param(recover, uint, 0644);
MODULE_PARM_DESC(recover, "times in a row the controller is recreated after an error, a storm or a write to recreate, one more than 10 min old not counted (default 2, 0: halted, reset and removed at the first one)");

static unsigned int stall_irqs = 1000;
module_param(stall_irqs, uint, 0444);
MODULE_PARM_DESC(stall_irqs, "interrupts without any event consumed (ERDP unchanged) within stall_ms that make a storm: INTEN.XHC cleared, controller recreated (default 1000, 0: no such guard)");

static unsigned int stall_ms = 1000;
module_param(stall_ms, uint, 0444);
MODULE_PARM_DESC(stall_ms, "window of stall_irqs, in ms (default 1000)");

static unsigned int shutdown_reset = 1;
module_param(shutdown_reset, uint, 0444);
MODULE_PARM_DESC(shutdown_reset, "1: clear INTEN.XHC, halt and reset the controller at shutdown (default), 0: leave it");

static unsigned int probe_reset = 1;
module_param(probe_reset, uint, 0444);
MODULE_PARM_DESC(probe_reset, "1: halt and reset a controller left running or programmed by the boot loader, before the child exists (default), 0: log only");

static unsigned int panic_halt = 1;
module_param(panic_halt, uint, 0444);
MODULE_PARM_DESC(panic_halt, "1: clear INTEN.XHC, halt and reset the controller on a panic (default), 0: leave it");

/* A recreation older than this one is not counted against "recover" */
#define FSOC4_USB_QUIET_MS	(10 * 60 * 1000)

struct fsoc4_usb {
	struct device *dev;
	void __iomem *base;	/* region of the child, not claimed; NULL: unusable */
	void __iomem *op;	/* operational registers */
	void __iomem *ir;	/* interrupter 0; NULL: no guard without event */
	spinlock_t lock;	/* INTEN.XHC, dead, give_up, off, ev */
	struct work_struct work;
	unsigned int tries;	/* recreations in a row, against "recover" */
	unsigned int recreated;	/* all of them, since the probe */
	unsigned long last_try;	/* jiffies of the last recreation */
	bool dead;		/* INTEN.XHC cleared on an error, work pending */
	bool give_up;		/* usb_off written: no recreation */
	bool off;		/* given up: child removed until the next boot */
	bool stopping;
	/* what stopped the controller, logged by the work item */
	struct {
		const char *cause;	/* NULL: nothing to log */
		u32 sts, iman, imod;
		u64 erdp;
		unsigned int idle, ms;	/* storm: interrupts, duration */
		unsigned int halt_us;
		int halt;		/* 0 halted, -ETIMEDOUT, -EIO */
	} ev;
	int irq;
	/* storm without event: ERDP seen at the previous interrupt, run */
	u64 erdp;
	unsigned int idle;	/* interrupts of the run without ERDP moving */
	unsigned long idle_start;	/* jiffies, first interrupt of the run */
	unsigned long irqs, stalls;	/* diagnosis counters (sysfs) */
	struct notifier_block panic_nb;
};

static int fsoc4_usb_read(struct device *dev, struct regmap *sysmgr,
			  u32 *set, u32 *clr, const char *when)
{
	int ret;

	ret = regmap_read(sysmgr, FSOC4_SYSMGR_USB_SET, set);
	if (!ret)
		ret = regmap_read(sysmgr, FSOC4_SYSMGR_USB_CLR, clr);
	if (ret)
		return dev_err_probe(dev, ret, "cannot read the system manager\n");
	dev_dbg(dev, "%s: sysmgr+0x%03x %#010x, +0x%03x %#010x\n", when,
		   FSOC4_SYSMGR_USB_SET, *set, FSOC4_SYSMGR_USB_CLR, *clr);
	return 0;
}

static int fsoc4_usb_enable(struct device *dev, struct regmap *sysmgr)
{
	u32 set, clr;
	int ret;

	ret = fsoc4_usb_read(dev, sysmgr, &set, &clr, "before");
	if (ret)
		return ret;

	if (!setup) {
		dev_info(dev, "setup=0: nothing written, no controller\n");
		return -ENODEV;
	}

	if (set != clr)
		return dev_err_probe(dev, -EIO,
				     "+0x%03x is not a mirror of +0x%03x: nothing written\n",
				     FSOC4_SYSMGR_USB_CLR, FSOC4_SYSMGR_USB_SET);

	if ((set & FSOC4_SYSMGR_USB_STEP2) == FSOC4_SYSMGR_USB_STEP2) {
		dev_notice(dev, "already enabled, nothing written\n");
		return 0;
	}

	regmap_write(sysmgr, FSOC4_SYSMGR_USB_SET, set | FSOC4_SYSMGR_USB_STEP1);
	udelay(FSOC4_USB_DELAY_US);
	regmap_write(sysmgr, FSOC4_SYSMGR_USB_SET, set | FSOC4_SYSMGR_USB_STEP2);
	udelay(FSOC4_USB_DELAY_US);

	ret = fsoc4_usb_read(dev, sysmgr, &set, &clr, "after");
	if (ret)
		return ret;
	if (set != clr || (set & FSOC4_SYSMGR_USB_STEP2) != FSOC4_SYSMGR_USB_STEP2)
		return dev_err_probe(dev, -EIO,
				     "bits not set as expected: no controller, power cut to go back\n");
	return 0;
}

static u32 fsoc4_usb_sts(struct fsoc4_usb *u)
{
	return readl(u->op + FSOC4_XHCI_USBSTS);
}

static bool fsoc4_usb_sts_dead(u32 sts)
{
	/* all ones (no answer) carries HSE and HCE as well */
	return sts & FSOC4_XHCI_STS_DEAD;
}

/* clock on, child not created yet: what the boot loader and the reset left */
static void fsoc4_usb_log_state(struct fsoc4_usb *u, const char *when)
{
	dev_notice(u->dev, "%s: USBCMD %#010x USBSTS %#010x DCBAAP %#010x:%08x INTEN %#010x\n",
		   when, readl(u->op + FSOC4_XHCI_USBCMD), fsoc4_usb_sts(u),
		   readl(u->op + FSOC4_XHCI_DCBAAP_HI), readl(u->op + FSOC4_XHCI_DCBAAP_LO),
		   readl(u->base + FSOC4_XHCI_INTEN));
}

/* region of the generic-xhci child, mapped without claiming it */
static void fsoc4_usb_map(struct fsoc4_usb *u)
{
	struct device *dev = u->dev;
	struct device_node *np;
	struct resource res;
	u32 rts;
	int ret;

	np = of_get_compatible_child(dev->of_node, "generic-xhci");
	if (!np) {
		dev_warn(dev, "no generic-xhci child: xHCI registers not used\n");
		return;
	}
	ret = of_address_to_resource(np, 0, &res);
	u->irq = of_irq_get(np, 0);
	of_node_put(np);
	if (ret || resource_size(&res) < FSOC4_XHCI_INTEN + sizeof(u32)) {
		dev_warn(dev, "controller region not usable (%d): xHCI registers not used\n", ret);
		return;
	}
	u->base = devm_ioremap(dev, res.start, resource_size(&res));
	if (!u->base) {
		dev_warn(dev, "cannot map the controller region: xHCI registers not used\n");
		return;
	}
	u->op = u->base + FSOC4_XHCI_CAPLENGTH(readl(u->base));
	rts = readl(u->base + FSOC4_XHCI_RTSOFF) & FSOC4_XHCI_RTSOFF_MASK;
	if (rts && (resource_size_t)rts + FSOC4_XHCI_IR0 + FSOC4_XHCI_IR_SIZE <= resource_size(&res))
		u->ir = u->base + rts + FSOC4_XHCI_IR0;
	else
		dev_warn(dev, "runtime registers at %#x, outside the region: no guard against a storm without event\n",
			 rts);
}

static bool fsoc4_usb_child_bound(struct device *dev, bool *created)
{
	struct platform_device *child;
	struct device_node *np;
	bool bound = false;

	*created = false;
	np = of_get_compatible_child(dev->of_node, "generic-xhci");
	if (!np)
		return false;
	child = of_find_device_by_node(np);
	of_node_put(np);
	if (child) {
		*created = true;
		device_lock(&child->dev);
		bound = device_is_bound(&child->dev);
		device_unlock(&child->dev);
		put_device(&child->dev);
	}
	return bound;
}

/* INTEN.XHC cleared (read-modify-write), lock held */
static void fsoc4_usb_mask_locked(struct fsoc4_usb *u)
{
	u32 v = readl(u->base + FSOC4_XHCI_INTEN);

	if (v & FSOC4_XHCI_INTEN_XHC)
		writel(v & ~FSOC4_XHCI_INTEN_XHC, u->base + FSOC4_XHCI_INTEN);
}

static u64 fsoc4_usb_erdp(struct fsoc4_usb *u)
{
	return ((u64)readl(u->ir + FSOC4_XHCI_ERDP_HI) << 32 |
		readl(u->ir + FSOC4_XHCI_ERDP_LO)) & FSOC4_XHCI_ERDP_PTR;
}

/* the run starts again at the next interrupt (INTEN.XHC set again) */
static void fsoc4_usb_stall_reset(struct fsoc4_usb *u)
{
	u->erdp = ~(u64)0;
	u->idle = 0;
}

/*
 * Storm without event, lock held: true at the stall_irqs-th interrupt in a
 * row, within stall_ms, that finds ERDP where the previous one left it.
 * An interrupt that finds ERDP moved (events consumed) ends the run.
 */
static bool fsoc4_usb_stalled(struct fsoc4_usb *u, unsigned long now)
{
	u64 erdp;

	if (!u->ir || !stall_irqs)
		return false;
	erdp = fsoc4_usb_erdp(u);
	if (erdp != u->erdp) {
		u->erdp = erdp;
		u->idle = 0;
		return false;
	}
	if (!u->idle || time_after(now, u->idle_start + msecs_to_jiffies(stall_ms))) {
		u->idle = 1;
		u->idle_start = now;
		return false;
	}
	return ++u->idle >= stall_irqs;
}

/* USBCMD.RUN cleared, one write, no wait (any context) */
static void fsoc4_usb_run_off(struct fsoc4_usb *u)
{
	u32 cmd = readl(u->op + FSOC4_XHCI_USBCMD);

	if (cmd != ~(u32)0 && (cmd & FSOC4_XHCI_CMD_RUN))
		writel(cmd & ~FSOC4_XHCI_CMD_RUN, u->op + FSOC4_XHCI_USBCMD);
}

/*
 * Lock held, any context, nothing logged: INTEN.XHC cleared, USBCMD.RUN
 * cleared and USBSTS.HCH awaited (polled), the controller marked dead; the
 * work item logs ev. The caller schedules the work item.
 */
static void fsoc4_usb_dma_off_locked(struct fsoc4_usb *u, const char *cause, u32 sts)
{
	ktime_t t0 = ktime_get();

	fsoc4_usb_mask_locked(u);
	if (sts == ~(u32)0) {
		u->ev.halt = -EIO;
	} else {
		fsoc4_usb_run_off(u);
		u->ev.halt = readl_poll_timeout_atomic(u->op + FSOC4_XHCI_USBSTS, sts,
						       sts & FSOC4_XHCI_STS_HCH, 10,
						       FSOC4_USB_IRQ_HALT_US);
	}
	u->ev.halt_us = ktime_us_delta(ktime_get(), t0);
	u->ev.cause = cause;
	u->dead = true;
}

/* process context: what stopped the controller, logged once */
static void fsoc4_usb_log_ev(struct fsoc4_usb *u)
{
	struct device *dev = u->dev;
	unsigned long flags;
	typeof(u->ev) ev;

	spin_lock_irqsave(&u->lock, flags);
	ev = u->ev;
	u->ev.cause = NULL;
	spin_unlock_irqrestore(&u->lock, flags);
	if (!ev.cause)
		return;
	if (ev.idle)
		dev_notice(dev, "storm without event: %u interrupts in %u ms, ERDP %#llx unchanged, USBSTS %#010x IMAN %#010x IMOD %#010x: INTEN.XHC cleared (%lu)\n",
			   ev.idle, ev.ms, (unsigned long long)ev.erdp, ev.sts, ev.iman,
			   ev.imod, u->stalls);
	else if (fsoc4_usb_sts_dead(ev.sts))
		dev_warn(dev, "controller error, USBSTS %#010x: INTEN.XHC cleared\n", ev.sts);
	if (!ev.halt)
		dev_info(dev, "%s: DMA stopped, halted in %u us\n", ev.cause, ev.halt_us);
	else
		dev_warn(dev, "%s: not halted after %u us (%d)\n", ev.cause, ev.halt_us, ev.halt);
}

/* any handler still running on the shared line has returned */
static void fsoc4_usb_sync_irq(struct fsoc4_usb *u)
{
	if (u->irq <= 0)
		return;
	synchronize_irq(u->irq);
	dev_info(u->dev, "interrupt %d synchronized\n", u->irq);
}

/*
 * Halt (USBCMD.RUN cleared, HCH awaited) then reset (HCRST, then CNR
 * awaited) the controller, as at shutdown. INTEN.XHC is left to the caller.
 * atomic: polled without sleeping, reset bounded by
 * FSOC4_USB_PANIC_RESET_US, nothing logged on success.
 * Returns 0 once reset, -EIO when USBSTS reads all ones, -ETIMEDOUT.
 */
static int fsoc4_usb_halt_reset(struct fsoc4_usb *u, const char *when, bool atomic)
{
	u32 cmd, sts, lo, hi;
	int ret;

	sts = fsoc4_usb_sts(u);
	if (sts == ~(u32)0) {
		if (!atomic)
			dev_warn(u->dev, "%s: USBSTS reads all ones, controller left as it is\n", when);
		return -EIO;
	}
	lo = readl(u->op + FSOC4_XHCI_DCBAAP_LO);
	hi = readl(u->op + FSOC4_XHCI_DCBAAP_HI);
	cmd = readl(u->op + FSOC4_XHCI_USBCMD);
	if (!(sts & FSOC4_XHCI_STS_HCH)) {
		writel(cmd & ~FSOC4_XHCI_CMD_RUN, u->op + FSOC4_XHCI_USBCMD);
		if (atomic)
			ret = readl_poll_timeout_atomic(u->op + FSOC4_XHCI_USBSTS, sts,
							sts & FSOC4_XHCI_STS_HCH, 10,
							FSOC4_USB_HALT_US);
		else
			ret = readl_poll_timeout(u->op + FSOC4_XHCI_USBSTS, sts,
						 sts & FSOC4_XHCI_STS_HCH, 100, FSOC4_USB_HALT_US);
		if (ret) {
			if (!atomic)
				dev_warn(u->dev, "%s: not halted (USBSTS %#010x), no reset\n",
					 when, sts);
			return ret;
		}
		cmd = readl(u->op + FSOC4_XHCI_USBCMD);
	}
	writel(cmd | FSOC4_XHCI_CMD_HCRST, u->op + FSOC4_XHCI_USBCMD);
	if (atomic) {
		ret = readl_poll_timeout_atomic(u->op + FSOC4_XHCI_USBCMD, cmd,
						!(cmd & FSOC4_XHCI_CMD_HCRST), 10,
						FSOC4_USB_PANIC_RESET_US);
		if (!ret)
			ret = readl_poll_timeout_atomic(u->op + FSOC4_XHCI_USBSTS, sts,
							!(sts & FSOC4_XHCI_STS_CNR), 10,
							FSOC4_USB_PANIC_RESET_US);
		return ret;
	}
	ret = readl_poll_timeout(u->op + FSOC4_XHCI_USBCMD, cmd,
				 !(cmd & FSOC4_XHCI_CMD_HCRST), 1000, FSOC4_USB_RESET_US);
	if (!ret)
		ret = readl_poll_timeout(u->op + FSOC4_XHCI_USBSTS, sts,
					 !(sts & FSOC4_XHCI_STS_CNR), 1000, FSOC4_USB_RESET_US);
	dev_notice(u->dev, "%s: halted, reset %s, DCBAAP %#010x:%08x -> %#010x:%08x, USBSTS %#010x\n",
		   when, ret ? "not finished" : "done", hi, lo,
		   readl(u->op + FSOC4_XHCI_DCBAAP_HI), readl(u->op + FSOC4_XHCI_DCBAAP_LO),
		   fsoc4_usb_sts(u));
	return ret;
}

/* INTEN.XHC cleared under the lock, then halted and reset (process context) */
static void fsoc4_usb_quiesce(struct fsoc4_usb *u, const char *when)
{
	unsigned long flags;

	if (!u->base)
		return;
	spin_lock_irqsave(&u->lock, flags);
	fsoc4_usb_mask_locked(u);
	spin_unlock_irqrestore(&u->lock, flags);
	fsoc4_usb_halt_reset(u, when, false);
}

static irqreturn_t fsoc4_usb_irq(int irq, void *data)
{
	struct fsoc4_usb *u = data;
	irqreturn_t ret = IRQ_NONE;
	unsigned long now = jiffies;
	u32 sts;

	spin_lock(&u->lock);
	u->irqs++;
	if (u->dead || !(readl(u->base + FSOC4_XHCI_INTEN) & FSOC4_XHCI_INTEN_XHC))
		goto out;
	sts = fsoc4_usb_sts(u);
	if (fsoc4_usb_sts_dead(sts)) {
		/*
		 * xhci_irq leaves EINT set and the line up: only INTEN.XHC
		 * drops it. Nothing is logged here: a console line takes
		 * longer than the controller may run.
		 */
		fsoc4_usb_dma_off_locked(u, "controller error", sts);
		u->ev.idle = 0;
	} else if (fsoc4_usb_stalled(u, now)) {
		fsoc4_usb_dma_off_locked(u, "storm", sts);
		u->stalls++;
		u->ev.idle = u->idle;
		u->ev.ms = jiffies_to_msecs(now - u->idle_start);
		u->ev.erdp = u->erdp;
		u->ev.iman = readl(u->ir + FSOC4_XHCI_IMAN);
		u->ev.imod = readl(u->ir + FSOC4_XHCI_IMOD);
	} else {
		goto out;
	}
	u->ev.sts = sts;
	if (!u->stopping)
		schedule_work(&u->work);
	ret = IRQ_HANDLED;
out:
	spin_unlock(&u->lock);
	return ret;
}

/*
 * INTEN.XHC, as the board firmware after usb_add_hcd: only on a bound
 * generic-xhci child, and only on a controller without HSE/HCE.
 * Returns true when the controller must be recreated.
 */
static bool fsoc4_usb_inten(struct fsoc4_usb *u)
{
	struct device *dev = u->dev;
	unsigned long flags;
	bool created, retry = false;
	u32 v, w, sts;

	if (!inten) {
		dev_info(dev, "inten=0: xHCI+%#x not written\n", FSOC4_XHCI_INTEN);
		return false;
	}
	if (!u->base) {
		dev_warn(dev, "controller region not mapped: xHCI+%#x not written\n",
			 FSOC4_XHCI_INTEN);
		return false;
	}
	if (!fsoc4_usb_child_bound(dev, &created)) {
		dev_warn(dev, "controller %s (xhci-plat-hcd not loaded?): xHCI+%#x not written\n",
			 created ? "not bound" : "not created", FSOC4_XHCI_INTEN);
		return false;
	}

	spin_lock_irqsave(&u->lock, flags);
	v = readl(u->base + FSOC4_XHCI_INTEN);
	sts = fsoc4_usb_sts(u);
	if (fsoc4_usb_sts_dead(sts)) {
		fsoc4_usb_dma_off_locked(u, "error after the start", sts);
		u->ev.idle = 0;
		u->ev.sts = sts;
		retry = true;
		spin_unlock_irqrestore(&u->lock, flags);
		dev_warn(dev, "USBSTS %#010x after the start: xHCI+%#x not written\n", sts,
			 FSOC4_XHCI_INTEN);
		return retry;
	}
	u->dead = false;
	fsoc4_usb_stall_reset(u);
	if (v & FSOC4_XHCI_INTEN_XHC) {
		spin_unlock_irqrestore(&u->lock, flags);
		dev_dbg(dev, "before: xHCI+%#x %#010x, INTEN.XHC already set, nothing written\n",
			   FSOC4_XHCI_INTEN, v);
		return false;
	}
	writel(v | FSOC4_XHCI_INTEN_XHC, u->base + FSOC4_XHCI_INTEN);
	w = readl(u->base + FSOC4_XHCI_INTEN);
	spin_unlock_irqrestore(&u->lock, flags);
	dev_dbg(dev, "before: xHCI+%#x %#010x, after: %#010x (USBSTS %#010x)\n",
		   FSOC4_XHCI_INTEN, v, w, sts);
	if (!(w & FSOC4_XHCI_INTEN_XHC))
		dev_warn(dev, "INTEN.XHC reads back 0: no interrupt expected\n");
	return false;
}

static void fsoc4_usb_work(struct work_struct *work)
{
	struct fsoc4_usb *u = container_of(work, struct fsoc4_usb, work);
	struct device *dev = u->dev;
	unsigned long flags;
	unsigned int max;
	bool give_up, asked;
	int ret;

	for (;;) {
		fsoc4_usb_log_ev(u);
		if (u->stopping || system_state != SYSTEM_RUNNING) {
			dev_warn(dev, "controller error: not recreated, the system is going down\n");
			return;
		}
		max = READ_ONCE(recover);
		spin_lock_irqsave(&u->lock, flags);
		/* the controller ran long enough since the last recreation */
		if (u->tries && time_after(jiffies, u->last_try +
					   msecs_to_jiffies(FSOC4_USB_QUIET_MS)))
			u->tries = 0;
		asked = u->give_up;
		give_up = asked || u->tries >= max;
		spin_unlock_irqrestore(&u->lock, flags);
		if (give_up) {
			dev_err(dev, "%s: recreated %u times in a row, USB off until the next boot\n",
				asked ? "usb_off" : "controller error", u->tries);
			fsoc4_usb_sync_irq(u);
			fsoc4_usb_quiesce(u, "given up");
			/* no HCD left on a halted controller */
			of_platform_depopulate(dev);
			spin_lock_irqsave(&u->lock, flags);
			u->off = true;
			spin_unlock_irqrestore(&u->lock, flags);
			dev_notice(dev, "USB off: controller removed, no host left registered\n");
			return;
		}
		spin_lock_irqsave(&u->lock, flags);
		u->tries++;
		u->recreated++;
		u->last_try = jiffies;
		spin_unlock_irqrestore(&u->lock, flags);
		dev_warn(dev, "controller error: recreating it (%u/%u)\n", u->tries, max);
		fsoc4_usb_sync_irq(u);
		/* halted and reset while its buffers are still allocated */
		fsoc4_usb_quiesce(u, "before the removal");
		of_platform_depopulate(dev);
		dev_info(dev, "child removed\n");
		ret = of_platform_populate(dev->of_node, NULL, NULL, dev);
		if (ret) {
			dev_err(dev, "cannot create the controller again (%d)\n", ret);
			return;
		}
		dev_info(dev, "child created again\n");
		if (!fsoc4_usb_inten(u)) {
			if (!READ_ONCE(u->dead))
				dev_info(dev, "controller recreated (%u/%u)\n", u->tries, max);
			return;
		}
	}
}

/*
 * Controller left running, or programmed, by the boot loader: halted and
 * reset before the child exists (clock on, region mapped).
 */
static void fsoc4_usb_probe_reset(struct fsoc4_usb *u)
{
	u32 sts = fsoc4_usb_sts(u);
	u32 lo = readl(u->op + FSOC4_XHCI_DCBAAP_LO);
	u32 hi = readl(u->op + FSOC4_XHCI_DCBAAP_HI);

	if (sts == ~(u32)0)
		return;
	if ((sts & FSOC4_XHCI_STS_HCH) && !lo && !hi)
		return;
	if (!probe_reset) {
		dev_notice(u->dev, "probe_reset=0: controller %s by the boot loader left as it is\n",
			   sts & FSOC4_XHCI_STS_HCH ? "programmed" : "running");
		return;
	}
	fsoc4_usb_halt_reset(u, sts & FSOC4_XHCI_STS_HCH ? "programmed at the probe" :
			     "running at the probe", false);
}

/* panic: no lock (its holder may be stopped), no sleep, no log */
static int fsoc4_usb_panic(struct notifier_block *nb, unsigned long event, void *data)
{
	struct fsoc4_usb *u = container_of(nb, struct fsoc4_usb, panic_nb);
	u32 v = readl(u->base + FSOC4_XHCI_INTEN);

	if (v != ~(u32)0 && (v & FSOC4_XHCI_INTEN_XHC))
		writel(v & ~FSOC4_XHCI_INTEN_XHC, u->base + FSOC4_XHCI_INTEN);
	fsoc4_usb_halt_reset(u, "panic", true);
	return NOTIFY_DONE;
}

static void fsoc4_usb_panic_off(void *data)
{
	struct fsoc4_usb *u = data;

	atomic_notifier_chain_unregister(&panic_notifier_list, &u->panic_nb);
}

static int fsoc4_usb_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct regmap *sysmgr;
	struct fsoc4_usb *u;
	int ret;

	sysmgr = syscon_regmap_lookup_by_phandle(dev->of_node, "fortinet,sysmgr");
	if (IS_ERR(sysmgr))
		return dev_err_probe(dev, PTR_ERR(sysmgr), "no system manager\n");

	u = devm_kzalloc(dev, sizeof(*u), GFP_KERNEL);
	if (!u)
		return -ENOMEM;
	u->dev = dev;
	u->irq = -ENXIO;
	spin_lock_init(&u->lock);
	INIT_WORK(&u->work, fsoc4_usb_work);
	platform_set_drvdata(pdev, u);

	ret = fsoc4_usb_enable(dev, sysmgr);
	if (ret)
		return ret;

	fsoc4_usb_map(u);
	if (u->base) {
		fsoc4_usb_log_state(u, "before the reset");
		fsoc4_usb_probe_reset(u);
		if (panic_halt) {
			u->panic_nb.notifier_call = fsoc4_usb_panic;
			atomic_notifier_chain_register(&panic_notifier_list, &u->panic_nb);
			ret = devm_add_action_or_reset(dev, fsoc4_usb_panic_off, u);
			if (ret)
				return ret;
		}
	}

	ret = of_platform_populate(dev->of_node, NULL, NULL, dev);
	if (ret)
		return dev_err_probe(dev, ret, "cannot create the controller\n");

	/* before INTEN.XHC: an error at the first interrupt is caught */
	if (u->base && inten) {
		if (u->irq > 0)
			ret = devm_request_irq(dev, u->irq, fsoc4_usb_irq, IRQF_SHARED,
					       dev_name(dev), u);
		else
			ret = u->irq ? u->irq : -ENXIO;
		if (ret)
			dev_warn(dev, "interrupt not shared (%d): no guard against an interrupt storm\n",
				 ret);
	}
	if (fsoc4_usb_inten(u))
		schedule_work(&u->work);
	return 0;
}

static void fsoc4_usb_stop(struct fsoc4_usb *u)
{
	unsigned long flags;

	spin_lock_irqsave(&u->lock, flags);
	u->stopping = true;
	spin_unlock_irqrestore(&u->lock, flags);
	cancel_work_sync(&u->work);
}

static void fsoc4_usb_shutdown(struct platform_device *pdev)
{
	struct fsoc4_usb *u = platform_get_drvdata(pdev);

	if (!u)
		return;
	fsoc4_usb_stop(u);
	if (!u->base || !shutdown_reset)
		return;
	fsoc4_usb_quiesce(u, "shutdown");
}

static void fsoc4_usb_remove(struct platform_device *pdev)
{
	struct fsoc4_usb *u = platform_get_drvdata(pdev);

	if (u)
		fsoc4_usb_stop(u);
	of_platform_depopulate(&pdev->dev);
}

/* diagnosis counters, read only */
static ssize_t fsoc4_usb_count(struct device *dev, char *buf, int which)
{
	struct fsoc4_usb *u = dev_get_drvdata(dev);
	unsigned long flags, v;

	if (!u)
		return -ENODEV;
	spin_lock_irqsave(&u->lock, flags);
	v = which == 0 ? u->irqs : which == 1 ? u->stalls : u->recreated;
	spin_unlock_irqrestore(&u->lock, flags);
	return sysfs_emit(buf, "%lu\n", v);
}

static ssize_t irqs_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return fsoc4_usb_count(dev, buf, 0);
}
static DEVICE_ATTR_RO(irqs);

static ssize_t stalls_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return fsoc4_usb_count(dev, buf, 1);
}
static DEVICE_ATTR_RO(stalls);

static ssize_t recreated_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return fsoc4_usb_count(dev, buf, 2);
}
static DEVICE_ATTR_RO(recreated);

/*
 * Test triggers (write-only, root): "1" takes the path of an error seen by
 * the handler. -EBUSY while a recreation is under way, -ENODEV once USB is
 * off or the glue is going away.
 */
static ssize_t fsoc4_usb_trigger(struct device *dev, const char *buf, size_t count,
				 bool off)
{
	struct fsoc4_usb *u = dev_get_drvdata(dev);
	unsigned long flags;
	unsigned int v;
	int ret;

	ret = kstrtouint(buf, 0, &v);
	if (ret)
		return ret;
	if (v != 1)
		return -EINVAL;
	if (!u || !u->base)
		return -ENODEV;
	spin_lock_irqsave(&u->lock, flags);
	if (u->stopping || u->off) {
		ret = -ENODEV;
	} else if (u->dead) {
		ret = -EBUSY;
	} else {
		if (off)
			u->give_up = true;
		fsoc4_usb_dma_off_locked(u, off ? "usb_off (sysfs)" : "recreate (sysfs)",
					 fsoc4_usb_sts(u));
		u->ev.idle = 0;
		u->ev.sts = 0;
		schedule_work(&u->work);
	}
	spin_unlock_irqrestore(&u->lock, flags);
	return ret ? ret : count;
}

static ssize_t recreate_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	return fsoc4_usb_trigger(dev, buf, count, false);
}
static DEVICE_ATTR_WO(recreate);

static ssize_t usb_off_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	return fsoc4_usb_trigger(dev, buf, count, true);
}
static DEVICE_ATTR_WO(usb_off);

static struct attribute *fsoc4_usb_attrs[] = {
	&dev_attr_irqs.attr,
	&dev_attr_stalls.attr,
	&dev_attr_recreated.attr,
	&dev_attr_recreate.attr,
	&dev_attr_usb_off.attr,
	NULL
};
ATTRIBUTE_GROUPS(fsoc4_usb);

static const struct of_device_id fsoc4_usb_of_match[] = {
	{ .compatible = "fortinet,fsoc4-usb" },
	{ }
};
MODULE_DEVICE_TABLE(of, fsoc4_usb_of_match);

static struct platform_driver fsoc4_usb_driver = {
	.probe = fsoc4_usb_probe,
	.remove = fsoc4_usb_remove,
	.shutdown = fsoc4_usb_shutdown,
	.driver = {
		.name = "xhci-fsoc4",
		.of_match_table = fsoc4_usb_of_match,
		.dev_groups = fsoc4_usb_groups,
	},
};
module_platform_driver(fsoc4_usb_driver);

/* xhci-plat-hcd binds the child during of_platform_populate */
MODULE_SOFTDEP("pre: xhci-plat-hcd");
MODULE_DESCRIPTION("Fortinet FortiSOC4 xHCI glue");
MODULE_LICENSE("GPL");
