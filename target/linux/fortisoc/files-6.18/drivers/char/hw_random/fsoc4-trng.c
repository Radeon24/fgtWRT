// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fortinet FortiSOC4 random number generator
 *
 * The generator sits in the register window of the NP6XLite network
 * processor, which its driver owns: it is mapped here without claiming
 * it, as the GPIO block is. Register layout established by observation,
 * for interoperability: 32-bit registers 8 bytes apart, offsets from the
 * block (0xf501f980):
 *
 *   +0x00 configuration: 0x09fe0082 enables the generator (its eight ring
 *         oscillators, the test unit and the host seed); bits 6:2 are
 *         status, set by the generator once enabled (0x09fe00be reads
 *         back on the 40F), and are left out when the value is compared
 *   +0x18 count of failed tests (bits 15:0)
 *   +0x28 data: writing it (0) pops a word from the FIFO, which then
 *         reads back the word
 *   +0x30 number of words in the FIFO
 *
 * Only the offsets above are read, always 32 bits wide and 8-byte aligned:
 * a read at an offset of the page that is not a register (4 modulo 8 for
 * instance) is never acknowledged and stalls the SoC. The data register is
 * only written and read for a word the FIFO count announced: never when it
 * reads 0. The other registers of the block (oscillator PLLs, test windows,
 * interrupt timer) are left as the boot loader set them; no interrupt.
 *
 * The second range of the node is the clock gate status of the crypto
 * block of the NP (0xf501e000, 0x08, 0x10), read once, never written.
 *
 * The bring-up goes in stages (stage parameter, read at probe), each one
 * doing what the previous ones do first; below 4 the probe stops there:
 *   0  read the three clock gate words
 *   1  read the configuration
 *   2  read the FIFO count three times, one second apart
 *   3  write the configuration if it is not 0x09fe0082 (status bits left
 *      out) or the count stayed 0, read it back, read the count again one
 *      second later
 *   4  pop 64 words (count first), compare the failed tests before and
 *      after, then register the hwrng
 * The default is stage=0 (reads only); the 40F image loads it with stage=4.
 *
 * The generator is not characterised (no statistical assessment of its
 * output): its words are mixed into the input pool with almost no entropy
 * credited (quality 1 per 1024 bits by default, as drivers/crypto/
 * atmel-sha204a.c does for a source of doubtful entropy). The hwrng core
 * reads a quality of 0 as full credit (1024): 0 is refused and replaced by 1.
 *
 * Once registered, every read checks again what the probe with stage=4 checked once: the
 * failed test count must not move, the FIFO count must be a plausible
 * count (16 bits; all ones is what a gated or reset block reads), and no
 * word may be zero, all ones or equal to the word before it.
 *
 * A FIFO count that is not a count stops the generator at once: the block
 * is gated or reset, nothing statistical. The other two are health tests,
 * with a false alarm rate that is not zero (a healthy source repeats a
 * 32-bit word once in 2^32): as the intermittent and permanent failures
 * of SP 800-90B (crypto/jitterentropy.c resets on the first, stops on the
 * second; drivers/char/hw_random/omap-rng.c counts alarms before it shuts
 * an oscillator down), a failed check only drops the words of its read
 * (cleared, none fed to the pool, the read returns no data: the core waits
 * and reads again), takes the failed test count as the new reference and
 * warns (rate limited). The generator stops for good when at least
 * FSOC4_TRNG_HIST_STOP of the last FSOC4_TRNG_HIST checks failed: a source
 * that fails half of its checks is broken, not unlucky. The core reads it
 * about once a minute (no entropy credited, it waits a reseed interval):
 * from about two failed checks in thirty seen on the 40F, the chance of
 * sixteen in a window of thirty-two by luck is below 1e-10; a stuck or
 * dead source, failing every check, is stopped at its sixteenth read and
 * none of its words reach the pool meanwhile. Stopped, every later read
 * returns -EIO until the module is reloaded.
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/hw_random.h>
#include <linux/io.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/string.h>

#define FSOC4_TRNG_CFG		0x00
#define FSOC4_TRNG_CFG_ON	0x09fe0082
#define FSOC4_TRNG_CFG_STATUS	GENMASK(6, 2)	/* set by the generator */
#define FSOC4_TRNG_TF_CNT	0x18
#define FSOC4_TRNG_DATA		0x28
#define FSOC4_TRNG_RNUM		0x30
#define FSOC4_TRNG_SIZE		0x80

#define FSOC4_CG_WORDS		3		/* 0x00, 0x08, 0x10 */
#define FSOC4_CG_SIZE		0x18

#define FSOC4_TRNG_RNUM_MAX	0xffff		/* above: not a count */
#define FSOC4_TRNG_TF_MASK	0xffff

#define FSOC4_TRNG_HIST		32	/* checks remembered (bits of hist) */
#define FSOC4_TRNG_HIST_STOP	16	/* failed among them: the generator stopped */

#define FSOC4_TRNG_PROBE_WORDS	64
#define FSOC4_TRNG_POLLS	2000		/* x 5 us when waiting */

static unsigned int stage;
module_param(stage, uint, 0444);
MODULE_PARM_DESC(stage, "Bring-up stage 0-4 (default 0, read only; 4: register the hwrng)");

static unsigned int quality = 1;
module_param(quality, uint, 0444);
MODULE_PARM_DESC(quality, "Entropy credited per 1024 bits, 1-1024 (default 1: mixed, almost no credit; 0 is read as 1)");

struct fsoc4_trng {
	struct hwrng rng;
	struct device *dev;
	void __iomem *base;
	void __iomem *cg;
	u32 tf;		/* failed test count at the last check */
	u32 last;	/* last word read */
	u32 hist;	/* bit 0: the last check, set when it failed */
	u32 drops;	/* failed checks since the probe (reads dropped) */
	bool failed;	/* stopped: no more reads */
};

/* The only register accessors: 32 bits, 8-byte aligned offsets. */
static u32 fsoc4_trng_rd(struct fsoc4_trng *t, unsigned int off)
{
	if (WARN_ON_ONCE((off & 7) || off >= FSOC4_TRNG_SIZE))
		return 0;
	return readl(t->base + off);
}

static void fsoc4_trng_wr(struct fsoc4_trng *t, unsigned int off, u32 val)
{
	if (WARN_ON_ONCE(off != FSOC4_TRNG_CFG && off != FSOC4_TRNG_DATA))
		return;
	writel(val, t->base + off);
}

/*
 * Pops up to n words, never more than the FIFO count read first: the data
 * register is not touched when it is 0, nor when the count is not
 * plausible (*bad set then). Returns the number of words.
 */
static unsigned int fsoc4_trng_pop(struct fsoc4_trng *t, u32 *buf,
				   unsigned int n, bool *bad)
{
	unsigned int avail = fsoc4_trng_rd(t, FSOC4_TRNG_RNUM), i;

	if (avail > FSOC4_TRNG_RNUM_MAX) {
		*bad = true;
		return 0;
	}
	if (avail < n)
		n = avail;
	for (i = 0; i < n; i++) {
		fsoc4_trng_wr(t, FSOC4_TRNG_DATA, 0);
		buf[i] = fsoc4_trng_rd(t, FSOC4_TRNG_DATA);
	}
	return n;
}

static void fsoc4_trng_fail(struct fsoc4_trng *t, const char *why, u32 val)
{
	t->failed = true;
	dev_err(t->dev, "continuous test failed (%s 0x%08x): generator stopped, reload the module to try again\n",
		why, val);
}

enum { FSOC4_TRNG_OK, FSOC4_TRNG_DROP, FSOC4_TRNG_STOP };

/*
 * A check recorded in <hist> (the last FSOC4_TRNG_HIST checks, bit 0 the
 * newest, set = failed): passed, failed (its words dropped), or failed
 * with FSOC4_TRNG_HIST_STOP failures or more among the checks remembered.
 */
static int fsoc4_trng_judge(u32 *hist, bool fail)
{
	*hist = (*hist << 1) | fail;
	if (!fail)
		return FSOC4_TRNG_OK;
	return hweight32(*hist) >= FSOC4_TRNG_HIST_STOP ? FSOC4_TRNG_STOP : FSOC4_TRNG_DROP;
}

/*
 * Continuous tests of the words popped (the core serialises the reads):
 * no word zero, all ones or equal to the one before it (across reads), and
 * the failed test count unchanged since the previous check. A failure
 * leaves the reference (count, last word) where the read left the block,
 * the next check judged on its own words. Returns FSOC4_TRNG_*.
 */
static int fsoc4_trng_check(struct fsoc4_trng *t, const u32 *w,
			    unsigned int n)
{
	u32 tf = fsoc4_trng_rd(t, FSOC4_TRNG_TF_CNT) & FSOC4_TRNG_TF_MASK;
	const char *why = NULL;
	unsigned int i;
	u32 val = 0;
	int r;

	if (tf != t->tf) {
		why = "failed test count";
		val = tf;
	}
	for (i = 0; i < n; i++) {
		if (!why && (!w[i] || w[i] == ~0U || w[i] == t->last)) {
			why = "word";
			val = w[i];
		}
		t->last = w[i];
	}
	t->tf = tf;
	r = fsoc4_trng_judge(&t->hist, why);
	if (r == FSOC4_TRNG_STOP) {
		fsoc4_trng_fail(t, why, val);
	} else if (r == FSOC4_TRNG_DROP) {
		t->drops++;
		dev_warn_ratelimited(t->dev, "continuous test failed (%s 0x%08x): %u words dropped (%u failed checks, %u of the last %u)\n",
				     why, val, n, t->drops, hweight32(t->hist), FSOC4_TRNG_HIST);
	}
	return r;
}

static int fsoc4_trng_read(struct hwrng *rng, void *data, size_t max,
			   bool wait)
{
	struct fsoc4_trng *t = container_of(rng, struct fsoc4_trng, rng);
	unsigned int polls = wait ? FSOC4_TRNG_POLLS : 1, n = 0;
	bool bad = false;

	if (t->failed)
		return -EIO;
	max /= sizeof(u32);
	while (!n && max && polls--) {
		n = fsoc4_trng_pop(t, data, max, &bad);
		if (bad) {
			fsoc4_trng_fail(t, "FIFO count",
					fsoc4_trng_rd(t, FSOC4_TRNG_RNUM));
			return -EIO;
		}
		if (!n && polls)
			udelay(5);
	}
	if (n) {
		int r = fsoc4_trng_check(t, data, n);

		if (r != FSOC4_TRNG_OK) {
			memzero_explicit(data, n * sizeof(u32));
			return r == FSOC4_TRNG_STOP ? -EIO : 0;
		}
	}
	return n * sizeof(u32);
}

static int fsoc4_trng_stages(struct fsoc4_trng *t)
{
	u32 cfg, rnum[3], w[FSOC4_TRNG_PROBE_WORDS], tf0, tf1;
	unsigned int i, j, n, same = 0, zero = 0, ones = 0, bits = 0;
	struct device *dev = t->dev;
	bool bad = false;

	/* 0: clock gates */
	dev_info(dev, "stage 0: clock gates 0x%08x 0x%08x 0x%08x\n",
		 readl(t->cg + 0x00), readl(t->cg + 0x08), readl(t->cg + 0x10));
	if (stage < 1)
		return -ENODEV;

	/* 1: configuration */
	cfg = fsoc4_trng_rd(t, FSOC4_TRNG_CFG);
	dev_info(dev, "stage 1: configuration 0x%08x (enabled value 0x%08x)\n",
		 cfg, FSOC4_TRNG_CFG_ON);
	if (stage < 2)
		return -ENODEV;

	/* 2: FIFO count */
	for (i = 0; i < 3; i++) {
		if (i)
			msleep(1000);
		rnum[i] = fsoc4_trng_rd(t, FSOC4_TRNG_RNUM);
	}
	dev_info(dev, "stage 2: FIFO count %u %u %u\n", rnum[0], rnum[1],
		 rnum[2]);
	if (stage < 3)
		return -ENODEV;

	/* 3: enable if needed */
	if ((cfg & ~FSOC4_TRNG_CFG_STATUS) != FSOC4_TRNG_CFG_ON ||
	    !(rnum[0] | rnum[1] | rnum[2])) {
		fsoc4_trng_wr(t, FSOC4_TRNG_CFG, FSOC4_TRNG_CFG_ON);
		dev_info(dev, "stage 3: configuration 0x%08x -> 0x%08x, read back 0x%08x\n",
			 cfg, FSOC4_TRNG_CFG_ON, fsoc4_trng_rd(t, FSOC4_TRNG_CFG));
		msleep(1000);
	} else {
		dev_info(dev, "stage 3: already enabled, nothing written\n");
	}
	rnum[0] = fsoc4_trng_rd(t, FSOC4_TRNG_RNUM);
	dev_info(dev, "stage 3: FIFO count %u\n", rnum[0]);
	if (stage < 4)
		return -ENODEV;

	/* 4: words */
	tf0 = fsoc4_trng_rd(t, FSOC4_TRNG_TF_CNT);
	for (n = 0, i = 0; n < FSOC4_TRNG_PROBE_WORDS && i < 100; i++) {
		unsigned int got = fsoc4_trng_pop(t, w + n,
						  FSOC4_TRNG_PROBE_WORDS - n,
						  &bad);

		if (bad)
			break;

		n += got;
		if (!got)
			msleep(10);
	}
	tf1 = fsoc4_trng_rd(t, FSOC4_TRNG_TF_CNT);
	for (i = 0; i < n; i++) {
		zero += !w[i];
		ones += w[i] == ~0U;
		bits += hweight32(w[i]);
		for (j = 0; j < i; j++)
			same += w[i] == w[j];
	}
	dev_info(dev, "stage 4: %u words, %u repeated, %u zero, %u all ones, %u of %u bits set, failed tests 0x%04x -> 0x%04x\n",
		 n, same, zero, ones, bits, n * 32, tf0 & 0xffff, tf1 & 0xffff);
	if (bad || n < FSOC4_TRNG_PROBE_WORDS || same || zero || ones ||
	    (tf1 & FSOC4_TRNG_TF_MASK) != (tf0 & FSOC4_TRNG_TF_MASK)) {
		dev_err(dev, "stage 4: words not as expected, hwrng not registered\n");
		return -EIO;
	}
	t->tf = tf1 & FSOC4_TRNG_TF_MASK;
	t->last = w[n - 1];
	memzero_explicit(w, sizeof(w));
	return 0;
}

static int fsoc4_trng_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fsoc4_trng *t;
	struct resource *res;
	int ret;

	t = devm_kzalloc(dev, sizeof(*t), GFP_KERNEL);
	if (!t)
		return -ENOMEM;
	t->dev = dev;

	/* Inside the window of the network processor: mapped, not claimed */
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res || resource_size(res) < FSOC4_TRNG_SIZE || (res->start & 7))
		return -EINVAL;
	t->base = devm_ioremap(dev, res->start, FSOC4_TRNG_SIZE);
	res = platform_get_resource(pdev, IORESOURCE_MEM, 1);
	if (!res || resource_size(res) < FSOC4_CG_SIZE || (res->start & 7))
		return -EINVAL;
	t->cg = devm_ioremap(dev, res->start, FSOC4_CG_SIZE);
	if (!t->base || !t->cg)
		return -ENOMEM;

	ret = fsoc4_trng_stages(t);
	if (ret)
		return ret;

	t->rng.name = "fsoc4-trng";
	t->rng.read = fsoc4_trng_read;
	t->rng.quality = clamp(quality, 1U, 1024U);
	ret = devm_hwrng_register(dev, &t->rng);
	if (ret)
		return ret;
	dev_info(dev, "registered, quality %u\n", t->rng.quality);
	return 0;
}

static const struct of_device_id fsoc4_trng_of_match[] = {
	{ .compatible = "fortinet,fsoc4-trng" },
	{ }
};
MODULE_DEVICE_TABLE(of, fsoc4_trng_of_match);

static struct platform_driver fsoc4_trng_driver = {
	.driver = {
		.name = "fsoc4-trng",
		.of_match_table = fsoc4_trng_of_match,
	},
	.probe = fsoc4_trng_probe,
};
module_platform_driver(fsoc4_trng_driver);

MODULE_DESCRIPTION("Fortinet FortiSOC4 random number generator");
MODULE_LICENSE("GPL");
