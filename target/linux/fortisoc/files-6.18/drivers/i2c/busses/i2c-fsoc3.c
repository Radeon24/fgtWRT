// SPDX-License-Identifier: GPL-2.0-only
/*
 * I2C master driver for the Fortinet FortiSOC3
 *
 * The FortiSOC3 (FortiGate 60E, 100E) has two I2C controllers of the
 * NEC/Renesas IICA family, at 0xfb004000 and 0xfb005000. The control bits
 * are those of the IICA (and of i2c-emev2), but the register map differs:
 * the control register is split in two, the status is a 16-bit register
 * and there is no separate enable register. Register layout established by
 * observation, for interoperability:
 *
 *   +0x00  data (8 bits)
 *   +0x08  control 0: bit 7 enable, bit 2 stop interrupt enable,
 *          bit 1 wait timing (1: 9th clock), bit 0 acknowledge enable
 *   +0x0c  control 1: bit 2 wait release, bit 1 start, bit 0 stop
 *   +0x10  status (16 bits): bit 8 acknowledge detected, bit 6 bus busy,
 *          bit 0 arbitration lost
 *   +0x20  flags: bit 1 start without stop detection
 *   +0x24  SCL low width, +0x28 SCL high width (16 bits)
 *
 * Two edge interrupts: transfer interrupt (index 0) and stop interrupt
 * (index 1). Neither needs to be acknowledged.
 *
 * The meaning of control 0 bits 0-2 is deduced from observed sequences
 * (initial value 0x86, set 0x03 before a start, clear bit 1 before a read).
 * A multi-byte read acknowledges every byte but the last.
 *
 * Only master mode, 7-bit addresses (a 10-bit message is refused). By
 * default the driver refuses any write but the one-byte register pointer
 * of a combined write-then-read transfer to the same address, and
 * zero-length messages (no SMBus quick command): the bus can
 * be scanned with "i2cdetect -r" and registers read with i2cget, nothing
 * can be written to a device (module parameter "allow_write" to lift it).
 * One exception, by the device tree only: "fortinet,mux-select" lists the
 * addresses of I2C multiplexers (PCA9542 of the FortiGate 80F, in front of
 * its two SFP cages) whose one-byte control register may be written alone
 * in a transfer, with a value of 0 to 7 (channel select and enable, no
 * other register behind it): what i2c-mux-pca954x writes. Nothing else of
 * those devices nor of the devices behind them can be written.
 * A second exception, by the device tree only: "fortinet,writable-address"
 * names one device and "fortinet,writable-registers" the inclusive ranges
 * of its registers (pairs of first and last register) that may be written
 * one byte at a time, alone in a transfer: register then value, two bytes,
 * nothing more (a longer write would reach the next registers through the
 * automatic increment of the address). Any other write to that device or
 * to any other device stays refused. Every accepted write is logged. The
 * driver never writes by itself: such a write only comes from a request
 * of a driver or of userspace.
 *
 * FortiSOC4 (FortiGate 40F, fortinet,fsoc4-i2c): same controllers. The
 * SCL widths of the FortiSOC3 are values of its board firmware for its
 * own input clock; on the FortiSOC4 they are derived from the input clock
 * given by the device tree (fixed clock, 504 MHz on the stock device
 * tree) and from the bus rate ("clock-frequency", at most and by default
 * 100 kHz): each half period lasts at least 5 us, above the low (4.7 us)
 * and high (4.0 us) minimums of the standard mode. A slower input clock
 * than described only makes SCL slower. The widths found at probe are
 * logged before the reset.
 */

#include <linux/bits.h>
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/i2c.h>
#include <linux/math.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>

#define FSOC3_I2C_DATA		0x00
#define FSOC3_I2C_CTL0		0x08
#define FSOC3_I2C_CTL1		0x0c
#define FSOC3_I2C_STAT		0x10
#define FSOC3_I2C_FLAG		0x20
#define FSOC3_I2C_WL		0x24
#define FSOC3_I2C_WH		0x28

#define FSOC3_I2C_CTL0_IICE	BIT(7)
#define FSOC3_I2C_CTL0_SPIE	BIT(2)
#define FSOC3_I2C_CTL0_WTIM	BIT(1)
#define FSOC3_I2C_CTL0_ACKE	BIT(0)

#define FSOC3_I2C_CTL1_WREL	BIT(2)
#define FSOC3_I2C_CTL1_STT	BIT(1)
#define FSOC3_I2C_CTL1_SPT	BIT(0)

#define FSOC3_I2C_STAT_ACKD	BIT(8)
#define FSOC3_I2C_STAT_BSY	BIT(6)
#define FSOC3_I2C_STAT_ALD	BIT(0)

#define FSOC3_I2C_FLAG_STCEN	BIT(1)

/* Initial control 0 (enable, stop interrupt, 9th clock wait), SCL widths */
#define FSOC3_I2C_CTL0_INIT	(FSOC3_I2C_CTL0_IICE | FSOC3_I2C_CTL0_SPIE | \
				 FSOC3_I2C_CTL0_WTIM)
#define FSOC3_I2C_WL_VAL	0x29c
#define FSOC3_I2C_WH_VAL	0x2f2

/* FortiSOC4: standard mode only, widths from the input clock */
#define FSOC4_I2C_MAX_HZ	100000
#define FSOC4_I2C_WIDTH_MAX	0xffff

/* fortinet,mux-select: at most this many mux addresses, values 0..7 */
#define FSOC3_I2C_MUX_MAX	4
#define FSOC3_I2C_MUX_SEL_MAX	0x07

/* fortinet,writable-registers: at most this many ranges */
#define FSOC3_I2C_WIN_MAX	8

/* What the read-only guard makes of a write message */
enum fsoc3_i2c_wr {
	FSOC3_I2C_WR_REFUSED,
	FSOC3_I2C_WR_POINTER,	/* register pointer of a read */
	FSOC3_I2C_WR_MUX,	/* control register of a listed mux */
	FSOC3_I2C_WR_WINDOW,	/* one register of the writable window */
};

/* Writable window: one device, ranges of its registers */
struct fsoc3_i2c_win {
	u8 addr;		/* 0: no window */
	unsigned int nr;
	u8 first[FSOC3_I2C_WIN_MAX];
	u8 last[FSOC3_I2C_WIN_MAX];
};

struct fsoc3_i2c_data {
	bool widths_from_clock;
};

static const struct fsoc3_i2c_data fsoc4_i2c_data = {
	.widths_from_clock = true,
};

static bool allow_write;
module_param(allow_write, bool, 0444);
MODULE_PARM_DESC(allow_write, "Allow writes to I2C devices (default: register pointer of a read only)");

struct fsoc3_i2c {
	struct device *dev;
	void __iomem *base;
	struct i2c_adapter adap;
	struct completion xfer_done;
	struct completion stop_done;
	u16 wl;
	u16 wh;
	u8 mux[FSOC3_I2C_MUX_MAX];
	unsigned int nmux;
	struct fsoc3_i2c_win win;
};

/*
 * Read-only guard (allow_write off) for write message <i> of a transfer:
 * the one-byte register pointer of a read of the same device that follows
 * it; alone in its transfer, the one-byte control register of a mux of
 * fortinet,mux-select with a value of 0..7, or a register of the writable
 * window followed by its value (two bytes). Anything else is refused.
 * Pure (harness).
 */
static enum fsoc3_i2c_wr fsoc3_i2c_write_ok(const struct i2c_msg *msgs, int num,
					    int i, const u8 *mux, unsigned int nmux,
					    const struct fsoc3_i2c_win *win)
{
	unsigned int j;

	if (msgs[i].len == 1 && i + 1 < num && (msgs[i + 1].flags & I2C_M_RD) &&
	    msgs[i + 1].addr == msgs[i].addr)
		return FSOC3_I2C_WR_POINTER;
	if (num != 1 || i != 0)
		return FSOC3_I2C_WR_REFUSED;
	if (msgs[i].len == 1 && msgs[i].buf[0] <= FSOC3_I2C_MUX_SEL_MAX)
		for (j = 0; j < nmux && j < FSOC3_I2C_MUX_MAX; j++)
			if (msgs[i].addr == mux[j])
				return FSOC3_I2C_WR_MUX;
	if (msgs[i].len != 2 || !win->addr || msgs[i].addr != win->addr)
		return FSOC3_I2C_WR_REFUSED;
	for (j = 0; j < win->nr && j < FSOC3_I2C_WIN_MAX; j++)
		if (msgs[i].buf[0] >= win->first[j] &&
		    msgs[i].buf[0] <= win->last[j])
			return FSOC3_I2C_WR_WINDOW;
	return FSOC3_I2C_WR_REFUSED;
}

static void fsoc3_i2c_set8(struct fsoc3_i2c *priv, unsigned int reg, u8 clr, u8 set)
{
	writeb((readb(priv->base + reg) & ~clr) | set, priv->base + reg);
}

/* Returns the status register, or a negative error */
static int fsoc3_i2c_wait(struct fsoc3_i2c *priv, struct completion *c)
{
	u16 st;

	if (!wait_for_completion_timeout(c, priv->adap.timeout)) {
		dev_dbg(priv->dev, "timeout, status %#06x\n",
			readw(priv->base + FSOC3_I2C_STAT));
		return -ETIMEDOUT;
	}

	st = readw(priv->base + FSOC3_I2C_STAT);
	return st & FSOC3_I2C_STAT_ALD ? -EAGAIN : st;
}

static void fsoc3_i2c_reset(struct fsoc3_i2c *priv)
{
	int retries;

	if (readb(priv->base + FSOC3_I2C_CTL0) & FSOC3_I2C_CTL0_IICE) {
		writeb(0, priv->base + FSOC3_I2C_CTL0);
		retries = 1000;
		while ((readb(priv->base + FSOC3_I2C_CTL0) & FSOC3_I2C_CTL0_IICE) &&
		       --retries)
			;
		WARN_ON(!retries);
	}

	writeb(FSOC3_I2C_FLAG_STCEN, priv->base + FSOC3_I2C_FLAG);
	writeb(FSOC3_I2C_CTL0_INIT, priv->base + FSOC3_I2C_CTL0);
	retries = 1000;
	while (!(readb(priv->base + FSOC3_I2C_CTL0) & FSOC3_I2C_CTL0_IICE) &&
	       --retries)
		;
	WARN_ON(!retries);

	writew(priv->wl, priv->base + FSOC3_I2C_WL);
	writew(priv->wh, priv->base + FSOC3_I2C_WH);
}

/* FortiSOC4: each half of the SCL period from the input clock */
static int fsoc4_i2c_widths(struct fsoc3_i2c *priv, struct clk *clk)
{
	unsigned long rate = clk ? clk_get_rate(clk) : 0;
	u32 bus_hz = FSOC4_I2C_MAX_HZ;
	u64 width;

	if (!rate)
		return dev_err_probe(priv->dev, -EINVAL, "no input clock rate\n");

	of_property_read_u32(priv->dev->of_node, "clock-frequency", &bus_hz);
	if (!bus_hz || bus_hz > FSOC4_I2C_MAX_HZ)
		return dev_err_probe(priv->dev, -EINVAL,
				     "bus rate %u Hz refused (standard mode only)\n",
				     bus_hz);

	width = DIV_ROUND_UP_ULL((u64)rate, 2ULL * bus_hz);
	if (width > FSOC4_I2C_WIDTH_MAX)
		return dev_err_probe(priv->dev, -EINVAL,
				     "SCL width %llu out of range\n", width);

	priv->wl = width;
	priv->wh = width;
	dev_info(priv->dev, "input clock %lu Hz, bus %u Hz: wl = wh = %#06x\n",
		 rate, bus_hz, priv->wh);
	return 0;
}

static void fsoc3_i2c_stop(struct fsoc3_i2c *priv)
{
	int ret;

	reinit_completion(&priv->stop_done);
	fsoc3_i2c_set8(priv, FSOC3_I2C_CTL1, 0, FSOC3_I2C_CTL1_SPT);
	ret = fsoc3_i2c_wait(priv, &priv->stop_done);
	if (ret < 0)
		dev_dbg(priv->dev, "stop: %d\n", ret);
}

static int fsoc3_i2c_xfer_msg(struct fsoc3_i2c *priv, struct i2c_msg *msg,
			      bool last)
{
	bool read = msg->flags & I2C_M_RD;
	int i, st;

	/* Start condition, address and direction, 9th clock wait */
	reinit_completion(&priv->xfer_done);
	fsoc3_i2c_set8(priv, FSOC3_I2C_CTL0, 0,
		       FSOC3_I2C_CTL0_ACKE | FSOC3_I2C_CTL0_WTIM);
	fsoc3_i2c_set8(priv, FSOC3_I2C_CTL1, 0, FSOC3_I2C_CTL1_STT);
	writeb(i2c_8bit_addr_from_msg(msg), priv->base + FSOC3_I2C_DATA);
	st = fsoc3_i2c_wait(priv, &priv->xfer_done);
	if (st < 0)
		goto out_reset;
	if (!(st & FSOC3_I2C_STAT_ACKD)) {
		fsoc3_i2c_stop(priv);
		return -ENXIO;
	}

	if (read) {
		/* 8th clock wait: data available before the acknowledge */
		reinit_completion(&priv->xfer_done);
		fsoc3_i2c_set8(priv, FSOC3_I2C_CTL0, FSOC3_I2C_CTL0_WTIM, 0);
		fsoc3_i2c_set8(priv, FSOC3_I2C_CTL1, 0, FSOC3_I2C_CTL1_WREL);
		st = fsoc3_i2c_wait(priv, &priv->xfer_done);
		if (st < 0)
			goto out_reset;

		for (i = 0; i < msg->len; i++) {
			msg->buf[i] = readb(priv->base + FSOC3_I2C_DATA);
			reinit_completion(&priv->xfer_done);
			/* Last byte: no acknowledge, 9th clock wait */
			if (i == msg->len - 1)
				fsoc3_i2c_set8(priv, FSOC3_I2C_CTL0,
					       FSOC3_I2C_CTL0_ACKE,
					       FSOC3_I2C_CTL0_WTIM);
			fsoc3_i2c_set8(priv, FSOC3_I2C_CTL1, 0,
				       FSOC3_I2C_CTL1_WREL);
			st = fsoc3_i2c_wait(priv, &priv->xfer_done);
			if (st < 0)
				goto out_reset;
		}
	} else {
		for (i = 0; i < msg->len; i++) {
			reinit_completion(&priv->xfer_done);
			writeb(msg->buf[i], priv->base + FSOC3_I2C_DATA);
			st = fsoc3_i2c_wait(priv, &priv->xfer_done);
			if (st < 0)
				goto out_reset;
			if (!(st & FSOC3_I2C_STAT_ACKD)) {
				fsoc3_i2c_stop(priv);
				return -EIO;
			}
		}
	}

	if (last)
		fsoc3_i2c_stop(priv);

	return 0;

out_reset:
	dev_dbg(priv->dev, "addr %#04x: %d, resetting\n", msg->addr, st);
	fsoc3_i2c_reset(priv);
	return st;
}

static int fsoc3_i2c_xfer(struct i2c_adapter *adap, struct i2c_msg *msgs,
			  int num)
{
	struct fsoc3_i2c *priv = i2c_get_adapdata(adap);
	int i, ret;

	/*
	 * 7-bit addresses only: a 10-bit one would reach another device.
	 * No I2C_M_RECV_LEN (SMBus block read, block process call): the
	 * length byte is not used to extend the message, the caller would
	 * get a buffer that was never filled. The SMBus emulation of the
	 * core sends such a message whatever the functionality says.
	 */
	for (i = 0; i < num; i++)
		if (msgs[i].flags & (I2C_M_TEN | I2C_M_RECV_LEN))
			return -EOPNOTSUPP;

	/*
	 * Read-only guard: a write only as the register pointer of a read
	 * of the same device, as the control register of a listed mux, or
	 * as one register of the writable window
	 */
	for (i = 0; i < num && !allow_write; i++) {
		if (msgs[i].flags & I2C_M_RD)
			continue;
		switch (fsoc3_i2c_write_ok(msgs, num, i, priv->mux, priv->nmux,
					   &priv->win)) {
		case FSOC3_I2C_WR_POINTER:
		case FSOC3_I2C_WR_MUX:
			break;
		case FSOC3_I2C_WR_WINDOW:
			dev_info(priv->dev, "write to %#04x: register %#04x <- %#04x\n",
				 msgs[i].addr, msgs[i].buf[0], msgs[i].buf[1]);
			break;
		default:
			if (msgs[i].addr == priv->win.addr && msgs[i].len >= 1)
				dev_warn_ratelimited(priv->dev,
						     "write to %#04x register %#04x (length %u) refused (outside the window)\n",
						     msgs[i].addr, msgs[i].buf[0],
						     msgs[i].len);
			else
				dev_warn_ratelimited(priv->dev,
						     "write to %#04x refused (read-only)\n",
						     msgs[i].addr);
			return -EPERM;
		}
	}

	if (readw(priv->base + FSOC3_I2C_STAT) & FSOC3_I2C_STAT_BSY)
		return -EAGAIN;

	for (i = 0; i < num; i++) {
		ret = fsoc3_i2c_xfer_msg(priv, &msgs[i], i == num - 1);
		if (ret < 0)
			return ret;
	}

	return num;
}

/* No quick command, no SMBus block read nor block process call */
static u32 fsoc3_i2c_func(struct i2c_adapter *adap)
{
	return I2C_FUNC_I2C |
	       (I2C_FUNC_SMBUS_EMUL & ~(I2C_FUNC_SMBUS_QUICK |
					I2C_FUNC_SMBUS_READ_BLOCK_DATA |
					I2C_FUNC_SMBUS_BLOCK_PROC_CALL));
}

static const struct i2c_algorithm fsoc3_i2c_algo = {
	.xfer = fsoc3_i2c_xfer,
	.functionality = fsoc3_i2c_func,
};

static const struct i2c_adapter_quirks fsoc3_i2c_quirks = {
	.flags = I2C_AQ_NO_ZERO_LEN,
};

static irqreturn_t fsoc3_i2c_xfer_irq(int irq, void *dev_id)
{
	struct fsoc3_i2c *priv = dev_id;

	complete(&priv->xfer_done);
	return IRQ_HANDLED;
}

static irqreturn_t fsoc3_i2c_stop_irq(int irq, void *dev_id)
{
	struct fsoc3_i2c *priv = dev_id;

	complete(&priv->stop_done);
	return IRQ_HANDLED;
}

/*
 * fortinet,writable-address and fortinet,writable-registers: both or
 * neither; one 7-bit address, 1 to FSOC3_I2C_WIN_MAX pairs of registers
 * (first <= last <= 0xff). Anything malformed fails the probe.
 */
static int fsoc3_i2c_window(struct fsoc3_i2c *priv)
{
	u32 a, r[2 * FSOC3_I2C_WIN_MAX];
	bool has_a = device_property_present(priv->dev, "fortinet,writable-address");
	int n, i, ret;

	n = device_property_count_u32(priv->dev, "fortinet,writable-registers");
	if (!has_a && n == -EINVAL)
		return 0;	/* absent */
	if (!has_a || n <= 0 || n % 2 || n > 2 * FSOC3_I2C_WIN_MAX)
		return dev_err_probe(priv->dev, -EINVAL,
				     "fortinet,writable-address with 1 to %d pairs of fortinet,writable-registers\n",
				     FSOC3_I2C_WIN_MAX);
	ret = device_property_read_u32(priv->dev, "fortinet,writable-address", &a);
	if (ret)
		return ret;
	if (a < 0x08 || a > 0x77)
		return dev_err_probe(priv->dev, -EINVAL,
				     "fortinet,writable-address: address %#x\n", a);
	ret = device_property_read_u32_array(priv->dev, "fortinet,writable-registers", r, n);
	if (ret)
		return ret;
	for (i = 0; i < n; i += 2)
		if (r[i] > r[i + 1] || r[i + 1] > 0xff)
			return dev_err_probe(priv->dev, -EINVAL,
					     "fortinet,writable-registers: range %#x-%#x\n",
					     r[i], r[i + 1]);
	for (i = 0; i < n; i += 2) {
		priv->win.first[i / 2] = r[i];
		priv->win.last[i / 2] = r[i + 1];
		dev_info(priv->dev, "registers %#04x-%#04x of %#04x writable, one at a time\n",
			 r[i], r[i + 1], a);
	}
	priv->win.nr = n / 2;
	priv->win.addr = a;
	return 0;
}

/* fortinet,mux-select: addresses of the muxes whose control register may be written */
static int fsoc3_i2c_mux_select(struct fsoc3_i2c *priv)
{
	u32 a[FSOC3_I2C_MUX_MAX];
	int n, i, ret;

	n = device_property_count_u32(priv->dev, "fortinet,mux-select");
	if (n == -EINVAL)
		return 0;	/* absent */
	if (n <= 0 || n > FSOC3_I2C_MUX_MAX)
		return dev_err_probe(priv->dev, -EINVAL,
				     "fortinet,mux-select: 1 to %d addresses\n",
				     FSOC3_I2C_MUX_MAX);
	ret = device_property_read_u32_array(priv->dev, "fortinet,mux-select", a, n);
	if (ret)
		return ret;
	for (i = 0; i < n; i++) {
		if (a[i] < 0x08 || a[i] > 0x77)
			return dev_err_probe(priv->dev, -EINVAL,
					     "fortinet,mux-select: address %#x\n", a[i]);
		priv->mux[i] = a[i];
		dev_info(priv->dev, "mux control register at %#04x writable (values 0-%u)\n",
			 a[i], FSOC3_I2C_MUX_SEL_MAX);
	}
	priv->nmux = n;
	return 0;
}

static int fsoc3_i2c_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const struct fsoc3_i2c_data *data = of_device_get_match_data(dev);
	struct fsoc3_i2c *priv;
	struct clk *clk;
	int irq, ret;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;
	priv->dev = dev;

	priv->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(priv->base))
		return PTR_ERR(priv->base);

	clk = devm_clk_get_optional_enabled(dev, NULL);
	if (IS_ERR(clk))
		return PTR_ERR(clk);

	priv->wl = FSOC3_I2C_WL_VAL;
	priv->wh = FSOC3_I2C_WH_VAL;
	if (data && data->widths_from_clock) {
		ret = fsoc4_i2c_widths(priv, clk);
		if (ret)
			return ret;
	}

	ret = fsoc3_i2c_mux_select(priv);
	if (ret)
		return ret;

	ret = fsoc3_i2c_window(priv);
	if (ret)
		return ret;

	init_completion(&priv->xfer_done);
	init_completion(&priv->stop_done);

	dev_info(dev, "before reset: ctl0 %#04x ctl1 %#04x stat %#06x flag %#04x wl %#06x wh %#06x\n",
		 readb(priv->base + FSOC3_I2C_CTL0),
		 readb(priv->base + FSOC3_I2C_CTL1),
		 readw(priv->base + FSOC3_I2C_STAT),
		 readb(priv->base + FSOC3_I2C_FLAG),
		 readw(priv->base + FSOC3_I2C_WL),
		 readw(priv->base + FSOC3_I2C_WH));

	fsoc3_i2c_reset(priv);

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	ret = devm_request_irq(dev, irq, fsoc3_i2c_xfer_irq, 0,
			       dev_name(dev), priv);
	if (ret)
		return ret;

	irq = platform_get_irq(pdev, 1);
	if (irq < 0)
		return irq;
	ret = devm_request_irq(dev, irq, fsoc3_i2c_stop_irq, 0,
			       dev_name(dev), priv);
	if (ret)
		return ret;

	strscpy(priv->adap.name, "FortiSOC3 I2C", sizeof(priv->adap.name));
	priv->adap.owner = THIS_MODULE;
	priv->adap.algo = &fsoc3_i2c_algo;
	priv->adap.quirks = &fsoc3_i2c_quirks;
	priv->adap.timeout = msecs_to_jiffies(200);
	priv->adap.retries = 0;
	priv->adap.dev.parent = dev;
	priv->adap.dev.of_node = dev->of_node;
	i2c_set_adapdata(&priv->adap, priv);
	platform_set_drvdata(pdev, priv);

	ret = i2c_add_adapter(&priv->adap);
	if (ret)
		return ret;

	dev_info(dev, "ctl0 %#04x stat %#06x, %s\n",
		 readb(priv->base + FSOC3_I2C_CTL0),
		 readw(priv->base + FSOC3_I2C_STAT),
		 allow_write ? "writes allowed" : "read-only");
	return 0;
}

static void fsoc3_i2c_remove(struct platform_device *pdev)
{
	struct fsoc3_i2c *priv = platform_get_drvdata(pdev);

	i2c_del_adapter(&priv->adap);
	writeb(0, priv->base + FSOC3_I2C_CTL0);
}

static const struct of_device_id fsoc3_i2c_of_match[] = {
	{ .compatible = "fortinet,fsoc4-i2c", .data = &fsoc4_i2c_data },
	{ .compatible = "fortinet,fsoc3-i2c" },
	{ }
};
MODULE_DEVICE_TABLE(of, fsoc3_i2c_of_match);

static struct platform_driver fsoc3_i2c_driver = {
	.probe = fsoc3_i2c_probe,
	.remove = fsoc3_i2c_remove,
	.driver = {
		.name = "fsoc3-i2c",
		.of_match_table = fsoc3_i2c_of_match,
	},
};
module_platform_driver(fsoc3_i2c_driver);

MODULE_DESCRIPTION("Fortinet FortiSOC3 I2C master driver");
MODULE_LICENSE("GPL");
