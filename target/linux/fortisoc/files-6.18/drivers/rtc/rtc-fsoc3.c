// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fortinet FortiSOC3 and FortiSOC4 internal RTC (same block)
 *
 * The block keeps time on battery. It is read; setting the time is off by
 * default and needs the allow_write parameter (rtc_fsoc3.allow_write=1 or
 * /sys/module/rtc_fsoc3/parameters/allow_write): a wrong write to a
 * battery-backed control register outlives power cycles. A board whose
 * device tree marks the clock fortinet,read-only never sets it, whatever
 * allow_write says.
 *
 * Register layout established by observation, for interoperability: byte
 * registers 4 bytes apart, BCD, accessed 8 bits wide only.
 *
 *   +0x00 control: bit 7 = running, bit 6 = stopping (polled after bit 7
 *         is cleared), bit 5 = load the time-set registers; only these
 *         three bits are ever changed, by read-modify-write
 *   +0x08 status, bit 1 = update in progress (polled before reading)
 *   +0x14 sec, +0x18 min, +0x1c hour, +0x20 wday, +0x24 mday,
 *   +0x28 month (1-12), +0x2c year (00-99): time to load
 *   +0x4c sec, +0x50 min, +0x54 hour, +0x58 wday, +0x5c mday,
 *   +0x60 month (1-12), +0x64 year (00-99): current time
 *
 * Setting the time: clear bit 7 (the clock stops), wait for bit 6 to
 * clear, set bit 5, write the time-set registers, set bit 7 again (the
 * clock restarts). If bit 6 does not clear, bit 7 is set again at once and
 * the time-set registers are left untouched (-EBUSY). The current-time
 * registers take the loaded time some time after the restart (under 3 s
 * on the 40F): read at once, they still hold the previous time, so the
 * time is not read back here (hwclock -r a few seconds later does).
 *
 * Whether bit 5 clears by itself is not established (it may read 1 at
 * rest): it is set as is and never cleared here. No alarm, no ioctl.
 * RTC_SYSTOHC must stay off: the time is only set on an explicit request
 * (hwclock -w). The range is 2000-2069, the years other systems sharing
 * this block read as 20xx.
 */

#include <linux/bcd.h>
#include <linux/io.h>
#include <linux/mod_devicetable.h>
#include <linux/moduleparam.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/rtc.h>
#include <linux/spinlock.h>

#define FSOC3_RTC_CTRL		0x00
#define FSOC3_RTC_CTRL_RUN	BIT(7)
#define FSOC3_RTC_CTRL_STOPPING	BIT(6)
#define FSOC3_RTC_CTRL_LOAD	BIT(5)
#define FSOC3_RTC_STATUS	0x08
#define FSOC3_RTC_STATUS_BUSY	BIT(1)
#define FSOC3_RTC_SET_SEC	0x14
#define FSOC3_RTC_SET_MIN	0x18
#define FSOC3_RTC_SET_HOUR	0x1c
#define FSOC3_RTC_SET_WDAY	0x20
#define FSOC3_RTC_SET_MDAY	0x24
#define FSOC3_RTC_SET_MON	0x28
#define FSOC3_RTC_SET_YEAR	0x2c
#define FSOC3_RTC_SEC		0x4c
#define FSOC3_RTC_MIN		0x50
#define FSOC3_RTC_HOUR		0x54
#define FSOC3_RTC_WDAY		0x58
#define FSOC3_RTC_MDAY		0x5c
#define FSOC3_RTC_MON		0x60
#define FSOC3_RTC_YEAR		0x64

#define FSOC3_RTC_TRIES		10000

static bool allow_write;
module_param(allow_write, bool, 0644);
MODULE_PARM_DESC(allow_write,
		 "Allow setting the battery-backed time (default: off)");

struct fsoc3_rtc {
	struct rtc_device *rtc;
	void __iomem *base;
	spinlock_t lock;	/* interrupts off while the clock is stopped */
	bool read_only;		/* fortinet,read-only: never set */
};

static int fsoc3_rtc_read_time(struct device *dev, struct rtc_time *tm)
{
	struct fsoc3_rtc *r = dev_get_drvdata(dev);
	void __iomem *b = r->base;
	u8 sec, min, hour, wday, mday, mon, year;
	int tries;

	for (tries = FSOC3_RTC_TRIES; tries; tries--) {
		if (!(readb(b + FSOC3_RTC_STATUS) & FSOC3_RTC_STATUS_BUSY))
			break;
		cpu_relax();
	}
	if (!tries)
		return -EBUSY;

	/* Seconds read before and after: retry if they changed in between */
	for (tries = FSOC3_RTC_TRIES; tries; tries--) {
		sec = readb(b + FSOC3_RTC_SEC);
		min = readb(b + FSOC3_RTC_MIN);
		hour = readb(b + FSOC3_RTC_HOUR);
		wday = readb(b + FSOC3_RTC_WDAY);
		mday = readb(b + FSOC3_RTC_MDAY);
		mon = readb(b + FSOC3_RTC_MON);
		year = readb(b + FSOC3_RTC_YEAR);
		if (readb(b + FSOC3_RTC_SEC) == sec)
			break;
	}
	if (!tries)
		return -EBUSY;

	tm->tm_sec = bcd2bin(sec & 0x7f);
	tm->tm_min = bcd2bin(min & 0x7f);
	tm->tm_hour = bcd2bin(hour & 0x3f);
	tm->tm_mday = bcd2bin(mday & 0x3f);
	tm->tm_mon = bcd2bin(mon & 0x1f) - 1;
	tm->tm_wday = bcd2bin(wday & 0x07);
	tm->tm_year = bcd2bin(year) + 100;

	return 0;
}

static int fsoc3_rtc_set_time(struct device *dev, struct rtc_time *tm)
{
	struct fsoc3_rtc *r = dev_get_drvdata(dev);
	void __iomem *b = r->base;
	struct rtc_time t;
	unsigned long flags;
	u8 before, stopped, after;
	time64_t want;
	int tries;

	if (r->read_only || !READ_ONCE(allow_write))
		return -EPERM;

	/* The core checked the range; derive the weekday from the date */
	want = rtc_tm_to_time64(tm);
	rtc_time64_to_tm(want, &t);

	spin_lock_irqsave(&r->lock, flags);

	/* Stop the clock, then wait until it reports stopped */
	before = readb(b + FSOC3_RTC_CTRL);
	writeb(before & ~FSOC3_RTC_CTRL_RUN, b + FSOC3_RTC_CTRL);
	for (tries = FSOC3_RTC_TRIES; tries; tries--) {
		stopped = readb(b + FSOC3_RTC_CTRL);
		if (!(stopped & FSOC3_RTC_CTRL_STOPPING))
			break;
		cpu_relax();
	}
	if (!tries) {
		/* Not stopped: restart it as it was, load nothing */
		writeb(readb(b + FSOC3_RTC_CTRL) | FSOC3_RTC_CTRL_RUN,
		       b + FSOC3_RTC_CTRL);
		after = readb(b + FSOC3_RTC_CTRL);
		spin_unlock_irqrestore(&r->lock, flags);
		dev_warn(dev,
			 "clock did not stop (control %#04x -> %#04x -> %#04x), time not set\n",
			 before, stopped, after);
		return -EBUSY;
	}

	writeb(readb(b + FSOC3_RTC_CTRL) | FSOC3_RTC_CTRL_LOAD,
	       b + FSOC3_RTC_CTRL);
	writeb(bin2bcd(t.tm_sec), b + FSOC3_RTC_SET_SEC);
	writeb(bin2bcd(t.tm_min), b + FSOC3_RTC_SET_MIN);
	writeb(bin2bcd(t.tm_hour), b + FSOC3_RTC_SET_HOUR);
	writeb(bin2bcd(t.tm_wday), b + FSOC3_RTC_SET_WDAY);
	writeb(bin2bcd(t.tm_mday), b + FSOC3_RTC_SET_MDAY);
	writeb(bin2bcd(t.tm_mon + 1), b + FSOC3_RTC_SET_MON);
	writeb(bin2bcd(t.tm_year % 100), b + FSOC3_RTC_SET_YEAR);
	/* Restart the clock from the loaded time */
	writeb(readb(b + FSOC3_RTC_CTRL) | FSOC3_RTC_CTRL_RUN,
	       b + FSOC3_RTC_CTRL);
	after = readb(b + FSOC3_RTC_CTRL);

	spin_unlock_irqrestore(&r->lock, flags);

	dev_info(dev, "time set to %ptR, control %#04x -> %#04x -> %#04x\n",
		 &t, before, stopped, after);

	return 0;
}

static const struct rtc_class_ops fsoc3_rtc_ops = {
	.read_time = fsoc3_rtc_read_time,
	.set_time = fsoc3_rtc_set_time,
};

static int fsoc3_rtc_probe(struct platform_device *pdev)
{
	struct fsoc3_rtc *r;
	u8 ctrl;

	r = devm_kzalloc(&pdev->dev, sizeof(*r), GFP_KERNEL);
	if (!r)
		return -ENOMEM;

	r->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(r->base))
		return PTR_ERR(r->base);

	spin_lock_init(&r->lock);
	r->read_only = of_property_read_bool(pdev->dev.of_node, "fortinet,read-only");
	platform_set_drvdata(pdev, r);

	ctrl = readb(r->base + FSOC3_RTC_CTRL);
	dev_info(&pdev->dev, "control %#04x status %#04x, time setting %s\n",
		 ctrl, readb(r->base + FSOC3_RTC_STATUS),
		 r->read_only ? "off (read-only board)" :
		 allow_write ? "allowed" : "off (allow_write)");
	/*
	 * Bit 7 clear: the clock is stopped (weak battery, or a time setting
	 * cut short). It is not restarted here, nothing is written at probe:
	 * setting the time (allow_write) restarts it.
	 */
	if (!(ctrl & FSOC3_RTC_CTRL_RUN))
		dev_warn(&pdev->dev, "clock stopped (control bit 7 clear), not restarted at probe\n");

	r->rtc = devm_rtc_allocate_device(&pdev->dev);
	if (IS_ERR(r->rtc))
		return PTR_ERR(r->rtc);

	r->rtc->ops = &fsoc3_rtc_ops;
	r->rtc->range_min = RTC_TIMESTAMP_BEGIN_2000;
	r->rtc->range_max = mktime64(2069, 12, 31, 23, 59, 59);

	return devm_rtc_register_device(r->rtc);
}

static const struct of_device_id fsoc3_rtc_of_match[] = {
	{ .compatible = "fortinet,fsoc3-rtc" },
	{ }
};

static struct platform_driver fsoc3_rtc_driver = {
	.driver = {
		.name = "fsoc3-rtc",
		.of_match_table = fsoc3_rtc_of_match,
	},
	.probe = fsoc3_rtc_probe,
};
builtin_platform_driver(fsoc3_rtc_driver);
