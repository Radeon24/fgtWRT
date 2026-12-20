// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fortinet FortiSOC4 internal temperature sensor
 *
 * The sensor sits in the window of the system manager (fortinet,sysmgr
 * phandle, a syscon): no register range of its own. Register layout and
 * conversion established by observation, for interoperability; all
 * accesses 32 bits wide, offsets from the system manager:
 *
 *   +0x3d8 command: 0xffff000c starts a conversion (written each time)
 *   +0x398 status: bits 3:1 must read 0 before a conversion is read, bits
 *          1:0 are written 1 to clear it after the data are read, bit 3
 *          still set 10 ms later means no acknowledge; bits 15:4 are a
 *          signed 12-bit calibration constant
 *   +0x3ac first measurement: two signed 12-bit fields, 23:12 and 11:0
 *   +0x3a8 second measurement: the same
 *
 * The fields of the first measurement are the ends of the range of the
 * sensor in degrees (a = 125, b = -40 on the boards known), those of the
 * second its codes at these ends (c, d) and the calibration constant k
 * is the code measured: the temperature is the linear interpolation
 *   t = b + (k - d) * (a - b) / (c - d)  degrees,
 * computed in thousandths of a degree (the unit of hwmon) as
 *   q = (a - b) * 1000 / (c - d) rounded,  t = k * q + b * 1000 - d * q
 * (q rounded to the nearest: within half a code step of the exact value).
 *
 * Only +0x3d8 and +0x398 are ever written, with the values above: never
 * any other register of the system manager (it also holds the reset, the
 * release of the secondary cores and the CPU clock selection). A reading
 * is kept one second; a debugfs file shows the raw words of the last
 * conversion. No interrupt, no trip handled here: a thermal zone of the
 * device tree may use the sensor (no fan on the boards known).
 */

#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/hwmon.h>
#include <linux/jiffies.h>
#include <linux/math64.h>
#include <linux/mfd/syscon.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/seq_file.h>

#define FSOC4_TS_STATUS		0x398
#define FSOC4_TS_STATUS_BUSY	0xe		/* bits 3:1 before a read */
#define FSOC4_TS_STATUS_CLEAR	0x3		/* bits 1:0, written 1 */
#define FSOC4_TS_STATUS_NOACK	BIT(3)		/* after the clear */
#define FSOC4_TS_MEAS2		0x3a8
#define FSOC4_TS_MEAS1		0x3ac
#define FSOC4_TS_CMD		0x3d8
#define FSOC4_TS_CMD_START	0xffff000c
#define FSOC4_TS_FIELDS		0xffffff	/* both fields 0: no data */
#define FSOC4_TS_CLEAR_MS	10
#define FSOC4_TS_CACHE		HZ

struct fsoc4_ts {
	struct device *dev;
	struct regmap *map;
	struct mutex lock;	/* one conversion at a time, cache */
	unsigned long stamp;
	bool valid;
	long milli;
	int err;
	/* last conversion, raw */
	u32 status, meas1, meas2, status2;
	s64 conv;	/* thousandths of a degree */
};

static s32 fsoc4_ts_s12(u32 v)
{
	return sign_extend32(v & 0xfff, 11);
}

/*
 * The conversion of the raw words into thousandths of a degree; -ERANGE
 * when the second measurement has no span (division by zero).
 */
static int fsoc4_ts_milli(u32 meas1, u32 meas2, u32 status, s64 *milli)
{
	s32 a = fsoc4_ts_s12(meas1 >> 12), b = fsoc4_ts_s12(meas1);
	s32 c = fsoc4_ts_s12(meas2 >> 12), d = fsoc4_ts_s12(meas2);
	s32 k = fsoc4_ts_s12((status & 0xffff) >> 4);
	s64 q;

	if (c == d)
		return -ERANGE;
	q = DIV_S64_ROUND_CLOSEST((s64)(a - b) * 1000, c - d);
	*milli = (s64)k * q + (s64)b * 1000 - (s64)d * q;
	return 0;
}

/* One conversion: the only writes are the start command and the clear. */
static int fsoc4_ts_convert(struct fsoc4_ts *ts)
{
	u32 st, m1, m2, st2;
	int ret;

	ret = regmap_write(ts->map, FSOC4_TS_CMD, FSOC4_TS_CMD_START);
	if (ret)
		return ret;
	ret = regmap_read(ts->map, FSOC4_TS_STATUS, &st);
	if (ret)
		return ret;
	ts->status = st;
	if (st & FSOC4_TS_STATUS_BUSY)
		return -EBUSY;		/* not cleared since the last one */
	ret = regmap_read(ts->map, FSOC4_TS_MEAS1, &m1);
	if (ret)
		return ret;
	ts->meas1 = m1;
	if (!(m1 & FSOC4_TS_FIELDS))
		return -ENODATA;
	ret = regmap_read(ts->map, FSOC4_TS_MEAS2, &m2);
	if (ret)
		return ret;
	ts->meas2 = m2;
	if (!(m2 & FSOC4_TS_FIELDS))
		return -ENODATA;
	ret = regmap_read(ts->map, FSOC4_TS_STATUS, &st);
	if (ret)
		return ret;
	ret = regmap_write(ts->map, FSOC4_TS_STATUS,
			   (st & 0xffff) | FSOC4_TS_STATUS_CLEAR);
	if (ret)
		return ret;
	msleep(FSOC4_TS_CLEAR_MS);
	ret = regmap_read(ts->map, FSOC4_TS_STATUS, &st2);
	if (ret)
		return ret;
	ts->status2 = st2;
	if (st2 & FSOC4_TS_STATUS_NOACK)
		return -EIO;		/* overflow or no acknowledge */
	return fsoc4_ts_milli(m1, m2, st2, &ts->conv);
}

static int fsoc4_ts_get(struct fsoc4_ts *ts, long *milli)
{
	int ret;

	mutex_lock(&ts->lock);
	if (!ts->valid || time_after(jiffies, ts->stamp + FSOC4_TS_CACHE)) {
		ts->err = fsoc4_ts_convert(ts);
		if (!ts->err)
			ts->milli = ts->conv;
		ts->stamp = jiffies;
		ts->valid = true;
	}
	ret = ts->err;
	*milli = ts->milli;
	mutex_unlock(&ts->lock);
	return ret;
}

static umode_t fsoc4_ts_is_visible(const void *data,
				   enum hwmon_sensor_types type, u32 attr,
				   int channel)
{
	if (type == hwmon_temp &&
	    (attr == hwmon_temp_input || attr == hwmon_temp_label))
		return 0444;
	return 0;
}

static int fsoc4_ts_read(struct device *dev, enum hwmon_sensor_types type,
			 u32 attr, int channel, long *val)
{
	if (type != hwmon_temp || attr != hwmon_temp_input)
		return -EOPNOTSUPP;
	return fsoc4_ts_get(dev_get_drvdata(dev), val);
}

static int fsoc4_ts_read_string(struct device *dev,
				enum hwmon_sensor_types type, u32 attr,
				int channel, const char **str)
{
	if (type != hwmon_temp || attr != hwmon_temp_label)
		return -EOPNOTSUPP;
	*str = "soc";
	return 0;
}

static const struct hwmon_ops fsoc4_ts_ops = {
	.is_visible = fsoc4_ts_is_visible,
	.read = fsoc4_ts_read,
	.read_string = fsoc4_ts_read_string,
};

static const struct hwmon_channel_info * const fsoc4_ts_info[] = {
	HWMON_CHANNEL_INFO(chip, HWMON_C_REGISTER_TZ),
	HWMON_CHANNEL_INFO(temp, HWMON_T_INPUT | HWMON_T_LABEL),
	NULL
};

static const struct hwmon_chip_info fsoc4_ts_chip = {
	.ops = &fsoc4_ts_ops,
	.info = fsoc4_ts_info,
};

/* Raw words of the last conversion; reading it starts none. */
static int fsoc4_ts_raw_show(struct seq_file *s, void *unused)
{
	struct fsoc4_ts *ts = s->private;

	mutex_lock(&ts->lock);
	seq_printf(s, "valid %d err %d\n", ts->valid, ts->err);
	seq_printf(s, "status 0x%08x meas1 0x%08x meas2 0x%08x status2 0x%08x\n",
		   ts->status, ts->meas1, ts->meas2, ts->status2);
	seq_printf(s, "a %d b %d c %d d %d k %d\n",
		   fsoc4_ts_s12(ts->meas1 >> 12), fsoc4_ts_s12(ts->meas1),
		   fsoc4_ts_s12(ts->meas2 >> 12), fsoc4_ts_s12(ts->meas2),
		   fsoc4_ts_s12((ts->status2 & 0xffff) >> 4));
	seq_printf(s, "conversion %lld m°C, cached %ld m°C\n", ts->conv, ts->milli);
	mutex_unlock(&ts->lock);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(fsoc4_ts_raw);

static void fsoc4_ts_debugfs_remove(void *dir)
{
	debugfs_remove_recursive(dir);
}

static int fsoc4_ts_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device *hwmon;
	struct fsoc4_ts *ts;
	struct dentry *dir;
	long milli;
	int ret;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;
	ts->dev = dev;
	mutex_init(&ts->lock);
	ts->map = syscon_regmap_lookup_by_phandle(dev->of_node,
						  "fortinet,sysmgr");
	if (IS_ERR(ts->map))
		return dev_err_probe(dev, PTR_ERR(ts->map),
				     "system manager not found\n");

	/* A first conversion, as the stock firmware does at init */
	ret = fsoc4_ts_get(ts, &milli);
	if (ret)
		dev_warn(dev, "first reading failed: %d (status 0x%08x, measurements 0x%08x 0x%08x, status 0x%08x)\n",
			 ret, ts->status, ts->meas1, ts->meas2, ts->status2);
	else
		dev_info(dev, "%ld m°C\n", milli);

	hwmon = devm_hwmon_device_register_with_info(dev, "fsoc4_thermal", ts,
						     &fsoc4_ts_chip, NULL);
	if (IS_ERR(hwmon))
		return PTR_ERR(hwmon);

	dir = debugfs_create_dir("fsoc4-thermal", NULL);
	debugfs_create_file("raw", 0400, dir, ts, &fsoc4_ts_raw_fops);
	return devm_add_action_or_reset(dev, fsoc4_ts_debugfs_remove, dir);
}

static const struct of_device_id fsoc4_ts_of_match[] = {
	{ .compatible = "fortinet,fsoc4-thermal" },
	{ }
};
MODULE_DEVICE_TABLE(of, fsoc4_ts_of_match);

static struct platform_driver fsoc4_ts_driver = {
	.driver = {
		.name = "fsoc4-thermal",
		.of_match_table = fsoc4_ts_of_match,
	},
	.probe = fsoc4_ts_probe,
};
module_platform_driver(fsoc4_ts_driver);

MODULE_DESCRIPTION("Fortinet FortiSOC4 internal temperature sensor");
MODULE_LICENSE("GPL");
