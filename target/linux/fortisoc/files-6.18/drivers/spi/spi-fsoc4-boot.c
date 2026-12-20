// SPDX-License-Identifier: GPL-2.0-only
/*
 * Read-only access to the boot flash of the Fortinet FortiSOC4
 *
 * The FortiGate 40F keeps its boot loader, and its factory data, in a SPI
 * NOR flash behind the command port of the SoC at 0xfd300000, the port of
 * the FortiSOC3 (the stock device tree gives both the same compatible).
 * The port is driven one byte at a time:
 *  - +0x14 <- 1 ends a transaction (chip select released); the next access
 *    to +0x10 starts one;
 *  - +0x10 written: one byte sent (command, address, dummy); +0x18 bit 0
 *    is set until it is out;
 *  - +0x10 read: one byte clocked in and returned;
 *  - +0x08 is left by the boot loader; bit 3 enables the command port;
 *    +0x00, +0x04 and +0x0c are not touched.
 * The size of the flash is not taken from the device tree (the stock one
 * names a 64 MiB part on a board that carries a smaller one): the SPI NOR
 * core reads the identification, and the SFDP tables for the size.
 *
 * That model of the port comes from the FortiSOC3 and is not proven on
 * this SoC. Were each byte its own transaction, the address bytes of a read
 * would reach the flash as commands (0x06 write enable, then 0x60 or 0xc7
 * chip erase). So the probe first runs, through the port, the two reads
 * that send no address: read identification, read status, then both again.
 * The controller is registered, and a read with an address (READ, read
 * SFDP) let through, only when both identifications are equal and name a
 * Macronix flash of a known family, 2 MiB (capacity code 0x15), and both
 * status bytes are equal with write enable and write in progress clear.
 * Otherwise the probe fails with -ENODEV and nothing else is sent. A larger
 * flash is refused as well: the boot loader partition would not cover it.
 * Reads stay within the 2 MiB.
 *
 * This driver is a SPI memory controller that only reads:
 *  - an operation runs only when it is one of four read commands (READ,
 *    read identification, read status, read SFDP), single wire, 3-byte
 *    address at most, its data phase coming in. Any other operation is
 *    refused with -EROFS before a register is accessed. The controller
 *    still claims to support the single wire operations that write (page
 *    program, erase, write enable...): the SPI NOR core only takes a
 *    flash it could write, and sets up the page program and its direct
 *    mapping when it probes, without running them. The partitions of the
 *    device tree are read-only, so the MTD layer refuses writes first.
 *    The regular SPI transfers (80F TPM only, below) refuse chip select 0
 *    before any access, so there is no other path to the flash: nothing
 *    can be written to it, its status register and its protection bits
 *    included;
 *  - the registers written are those of the port only: the data register,
 *    the end of transaction register, and bit 3 of +0x08 when the boot
 *    loader left it clear. No other register of the SoC is accessed.
 * The identification and status read by the probe are logged.
 *
 * FortiGate 80F: a TPM 2.0 sits on chip select 1 of the same port, behind
 * a select line of the low GPIO bank (line 7). The stock firmware drives
 * that line high around each TPM message, between two writes of the end
 * of transaction register, and low otherwise: the line routes the chip
 * select of the port to the TPM instead of the flash. With the
 * fortinet,tpm-select-gpios property, and only then, the controller gets
 * a second chip select and regular SPI messages, for the TPM only:
 *  - half duplex, a message being the three transfers of tpm_tis_spi
 *    (header byte, three address bytes, 1 to 64 data bytes in or out),
 *    their sizes matching the header; a message for chip select 0, or of
 *    any other shape, is refused before a register is accessed. The flash
 *    stays reachable through the read operations above only;
 *  - on the wire, a message goes out as TCG SPI frames of 4 or 1 data
 *    bytes only (4 while 4 remain, then 1): the data FIFO at the same
 *    address, any other register at the address plus the offset. So the
 *    only first bytes sent with the line high are the headers 0x00 and
 *    0x03 (write of 1 or 4 bytes) and 0x80 and 0x83 (read), plus the deep
 *    power-down of the route proof. None is a command that writes, for a
 *    flash that would be selected by mistake (0x06 write enable is the
 *    header of a 7 byte write, 0x02 page program of a 3 byte one, 0x01
 *    write status of a 2 byte one, 0x20 erase of a 33 byte one): the
 *    frame code refuses any other length (counted);
 *  - TCG SPI flow control on every frame, read or write: the port cannot
 *    sample MISO while it sends a byte, so the wait flag of the TPM on the
 *    last header byte is never seen. After the header, bytes are clocked
 *    in while bit 0 is clear (the wait), 50 at most (-ETIMEDOUT); the byte
 *    with bit 0 set ends the wait, then the data go out or come in. A byte
 *    0xff there is no answer (-EIO, nothing more sent in that frame). The
 *    TPM of the 80F inserts one wait byte on every read (test);
 *    a TPM that did not wait would take the clocked byte as its first
 *    data byte;
 *  - at the probe, once the route is proven, DID_VID is read until it is
 *    neither all ones nor all zeros (the first frame after power on goes
 *    unanswered in testing), 10 times at most, 20 ms apart, then RID:
 *    vendor, device and revision are logged. The second chip select is
 *    registered in any case, unless the path closed;
 *  - the select line has to be found an output, driven low; it is driven
 *    high only for the length of a TPM message, under the lock that also
 *    serialises the flash reads, and read back after each change of
 *    level: a line that does not hold its level closes the TPM path (the
 *    message is not sent when the line did not go high; nothing is sent
 *    to the flash when it did not go low);
 *  - the route is proven before the controller is registered, by the
 *    only frame sent with the line high before that proof: deep
 *    power-down (0xb9), alone. A flash that sees it stops answering until
 *    a release from deep power-down (0xab); for the TPM it is a truncated
 *    header, ignored. Then, line low, the identification must come back
 *    as read at the probe: the flash did not see the frame, the line
 *    routes the chip select to the TPM. Otherwise (the flash was still
 *    selected, alone or with the TPM) the flash is woken up (0xab), its
 *    identification read again and logged, and the TPM is left alone.
 *    Deep power-down and its release are volatile on the Macronix MX25L:
 *    no bit of the array, of the status register or of the security
 *    registers changes, and a power cycle leaves deep power-down as well;
 *  - after each TPM message, the line low again, the same check (route
 *    ok): identification as at the probe, write enable and write in
 *    progress clear. Otherwise the flash is woken up (0xab), write enable
 *    cleared (write disable, 0x04, volatile), and no TPM message is sent
 *    any more until the next boot. A TPM header seen by the flash can be
 *    no command that writes without a write enable sent before, in an
 *    earlier frame, and no header is a write enable;
 *  - writes proven aligned before any write is allowed: the wait is
 *    clocked whether the TPM inserts one or not, and a TPM that did not
 *    wait on a write would take the clocked byte as data. So, at the
 *    probe, after the identification, the locality is requested (ACCESS
 *    <- requestUse) and ACCESS must read activeLocality and valid, then
 *    released (ACCESS <- activeLocality) and ACCESS must read valid only
 *    (a locality left active is released, and checked, first). Two
 *    different values must land: a byte clocked in place of the data
 *    cannot make both. Until then, and for the whole boot if the proof
 *    fails, every write to the TPM is refused before the port is
 *    accessed (counted): no byte reaches the data FIFO, no go, and
 *    tpm_tis fails to request its locality;
 *  - TPM side, only locality 0, and a closed list of writes to the TIS
 *    registers: locality request and release, interrupt registers, the
 *    command ready, go and response retry bits of the status register,
 *    and the data FIFO (64 bytes per command at most). The go bit, which
 *    starts a command, is written only when the bytes written to the FIFO
 *    since the last command ready or go are one whole TPM 2.0 command
 *    without sessions, of a short list: self test, capabilities, get
 *    random, startup (clear) and shutdown (clear). Any other command never
 *    runs, from the kernel or from /dev/tpm0: NV index definition or
 *    write, key creation, hierarchy control, clear, shutdown (state), PCR
 *    read included. The kernel sends no other at the probe (TPM2 HMAC
 *    sessions off: no primary key; PCR read only for a bank of an unknown
 *    hash, refused then and counted);
 *    The TPM is not left without persistent effect: startup and shutdown
 *    update the state the TPM keeps in its own non-volatile memory (reset
 *    and restart counters, orderly shutdown flag, clock), as at each
 *    start and stop of the stock firmware; shutdown (clear) at power off
 *    is the orderly stop of the kernel, without it each stop would be
 *    disorderly for the TPM. Nothing else of the TPM is written.
 *
 * debugfs fsoc4-boot-spi/tpm (0400): counters of the TPM path, from
 * memory only (messages, frames, refusals, wait bytes, route checks,
 * commands started by code, go refused, writes refused), the
 * identification read and the alignment proof run at the probe.
 *
 * The flash path has run on a FortiGate 40F and an 80F; the TPM path, on
 * the 80F only, is experimental.
 */

#include <linux/bits.h>
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio/driver.h>	/* GPIO_LINE_DIRECTION_OUT */
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/kernel.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/sizes.h>
#include <linux/spi/spi.h>
#include <linux/spi/spi-mem.h>
#include <linux/unaligned.h>

#define BS_CTRL			0x08	/* left by the boot loader */
#define BS_CTRL_EN		BIT(3)	/* enables the command port */
#define BS_DATA			0x10	/* write: byte out; read: byte in */
#define BS_END			0x14	/* 1: end of transaction */
#define BS_STATUS		0x18
#define BS_STATUS_BUSY		BIT(0)	/* byte being sent */

/* Polled after each byte sent, for 50 ms at most */
#define BS_POLL_US		1
#define BS_TIMEOUT_US		50000

#define SPINOR_RDID		0x9f
#define SPINOR_RDSR		0x05
#define SPINOR_WRDI		0x04	/* write disable: clears write enable */
#define SPINOR_DP		0xb9	/* deep power-down */
#define SPINOR_RDP		0xab	/* release from deep power-down */
/* tDP and tRES1 of the MX25L: 10 us at most, here twice that */
#define BS_TDP_US		20
#define SPINOR_SR_WIP		BIT(0)	/* write in progress */
#define SPINOR_SR_WEL		BIT(1)	/* write enable latch */

/* The only flashes taken: Macronix, 2 MiB */
#define BS_MFR			0xc2
#define BS_CAP			0x15	/* capacity code: log2 of the size */
#define BS_SIZE			BIT(BS_CAP)

static const struct fsoc4_bs_part {
	u8 type;
	const char *name;
} fsoc4_bs_parts[] = {
	{ 0x20, "Macronix MX25L" },
	{ 0x23, "Macronix MX25V" },
	{ 0x28, "Macronix MX25R" },
};

/* TPM on chip select 1 (FortiGate 80F): TIS over SPI, locality 0 */
#define BS_TPM_CS		1
#define BS_TPM_ADDR_TOP		0xd4	/* second byte of the header */
#define BS_TPM_HDR_READ		BIT(7)
#define BS_TPM_HDR_LEN		GENMASK(5, 0)	/* length - 1 */
#define BS_TPM_MAX_DATA		64
#define BS_TPM_CMD_MAX		64	/* bytes of a command, at most */
#define BS_TPM_FRAME		4	/* data bytes of a frame: 4, or 1 */
#define BS_TPM_WAIT_MAX		50	/* bytes clocked for a wait (TPM_RETRY) */
#define BS_TPM_NO_ANSWER	0xff	/* MISO high: nobody drives it */
#define BS_TPM_ID_TRIES		10	/* reads of DID_VID at the probe */
#define BS_TPM_ALIGN_TRIES	40	/* reads of ACCESS after a write, 5 ms apart */

#define TIS_LOCALITY		GENMASK(15, 12)
#define TIS_ACCESS		0x00
#define TIS_INT_ENABLE		0x08
#define TIS_INT_VECTOR		0x0c
#define TIS_INT_STATUS		0x10
#define TIS_STS			0x18
#define TIS_DATA_FIFO		0x24
#define TIS_DID_VID		0xf00
#define TIS_RID			0xf04
#define TIS_ACCESS_ESTABLISHMENT 0x01	/* read only */
#define TIS_ACCESS_REQUEST_USE	0x02
#define TIS_ACCESS_ACTIVE	0x20	/* read: activeLocality; written: released */
#define TIS_ACCESS_VALID	0x80
#define TIS_STS_COMMAND_READY	0x40
#define TIS_STS_GO		0x20
#define TIS_STS_RESPONSE_RETRY	0x02

#define TPM2_HDR_SIZE		10	/* tag, size, command code */
#define TPM2_ST_NO_SESSIONS	0x8001
#define TPM2_CC_SELF_TEST	0x143
#define TPM2_CC_STARTUP		0x144
#define TPM2_CC_GET_CAPABILITY	0x17a
#define TPM2_CC_GET_RANDOM	0x17b
#define TPM2_CC_SHUTDOWN	0x145
#define TPM2_SU_CLEAR		0x0000	/* TPM_SU_STATE (0x0001) refused */

enum { BS_ALIGN_NOT_RUN, BS_ALIGN_OK, BS_ALIGN_FAILED };
enum { BS_CC_SELFTEST, BS_CC_STARTUP, BS_CC_GETCAP, BS_CC_GETRANDOM,
       BS_CC_SHUTDOWN, BS_CC_OTHER };

struct fsoc4_bs {
	struct device *dev;
	void __iomem *base;
	u32 size;		/* 0 until the flash is identified */
	u8 id[3];		/* identification read at the probe */
	struct mutex lock;	/* port and select line */
	struct gpio_desc *tpm_sel;	/* NULL: no TPM path */
	bool tpm_closed;	/* flash status changed: no more TPM message */
	u8 tpm_cmd[BS_TPM_CMD_MAX];	/* written to the FIFO since the reset */
	unsigned int tpm_cmd_len;
	bool tpm_cmd_bad;	/* FIFO content unknown: no go until a reset */
	bool tpm_wr_ok;		/* writes proven aligned at the probe */
	struct fsoc4_bs_stats {	/* debugfs, from memory only */
		u32 msgs;		/* messages for the TPM */
		u32 refused;		/* refused before the port */
		u32 failed;		/* sent, ended in error */
		u32 frames, frames_rd, frames_wr;
		u32 frame_len_refused;	/* frame of another length */
		u32 wait_bytes;		/* bytes clocked, end of wait included */
		u32 wait_max;		/* the most for one frame (1: end only) */
		u32 wait_timeouts;	/* bit 0 never set */
		u32 no_answer;		/* 0xff in place of the end of the wait */
		u32 route_ok;		/* route checks passed after a message */
		u32 id_reads;		/* reads of DID_VID at the probe */
		u32 did_vid;		/* as read at the probe */
		u8 rid;
		u8 align;		/* BS_ALIGN_* */
		u8 access[3];		/* ACCESS: found, requested, released */
		u32 probe_msgs;		/* TPM messages of the probe itself */
		u32 cc[6];		/* commands started, BS_CC_* */
		u32 go_refused;		/* go written: refused */
		u32 wr_refused;		/* writes refused, alignment not proven */
	} st;
};

/* The only operations that reach the port: reads, single wire. */
static const struct fsoc4_bs_read_op {
	u8 opcode;
	u8 addr_nbytes;
	u8 dummy_nbytes;
	u32 max_len;		/* 0: up to the end of the address space */
} fsoc4_bs_read_ops[] = {
	{ 0x03, 3, 0, 0 },	/* READ */
	{ 0x05, 0, 0, 2 },	/* read status register */
	{ 0x5a, 3, 1, 0 },	/* read SFDP */
	{ 0x9f, 0, 0, 6 },	/* read identification */
};

static bool fsoc4_bs_single_wire(const struct spi_mem_op *op)
{
	if (op->cmd.nbytes != 1 || op->cmd.buswidth != 1 || op->cmd.dtr)
		return false;
	if (op->addr.nbytes && (op->addr.buswidth != 1 || op->addr.dtr))
		return false;
	if (op->dummy.nbytes && (op->dummy.buswidth != 1 || op->dummy.dtr))
		return false;
	if (op->data.dir != SPI_MEM_NO_DATA &&
	    (op->data.buswidth != 1 || op->data.dtr || op->data.ecc ||
	     op->data.swap16))
		return false;

	return true;
}

/* One of the read commands, whatever its length (a direct mapping has none) */
static const struct fsoc4_bs_read_op *
fsoc4_bs_read_shape(const struct spi_mem_op *op)
{
	unsigned int i;

	if (!fsoc4_bs_single_wire(op) || op->data.dir != SPI_MEM_DATA_IN)
		return NULL;

	for (i = 0; i < ARRAY_SIZE(fsoc4_bs_read_ops); i++) {
		const struct fsoc4_bs_read_op *r = &fsoc4_bs_read_ops[i];

		if (op->cmd.opcode == r->opcode &&
		    op->addr.nbytes == r->addr_nbytes &&
		    op->dummy.nbytes == r->dummy_nbytes)
			return r;
	}

	return NULL;
}

/*
 * What may reach the port: a read command with data to read, bounded; a
 * read with an address only within a flash identified by the probe.
 */
static bool fsoc4_bs_read_allowed(const struct fsoc4_bs *bs,
				  const struct spi_mem_op *op)
{
	const struct fsoc4_bs_read_op *r = fsoc4_bs_read_shape(op);
	u64 len = op->data.nbytes;

	if (!r || !len)
		return false;
	if (r->max_len && len > r->max_len)
		return false;
	if (r->addr_nbytes &&
	    (op->addr.val >= bs->size || len > bs->size - op->addr.val))
		return false;

	return true;
}

/*
 * The read commands, and the single wire operations that write: the SPI
 * NOR core wants a page program it could run, and the erase, write enable
 * and status register writes go with it. Those are claimed so that the
 * flash is taken, but refused when run. The other reads (fast read,
 * configuration register...) are not supported, so that the core keeps
 * to the plain READ.
 */
static bool fsoc4_bs_supports_op(struct spi_mem *mem,
				 const struct spi_mem_op *op)
{
	if (op->data.dir == SPI_MEM_DATA_IN)
		return !!fsoc4_bs_read_shape(op);

	return fsoc4_bs_single_wire(op);
}

static int fsoc4_bs_out(struct fsoc4_bs *bs, u8 byte)
{
	u32 status;

	writel(byte, bs->base + BS_DATA);
	return readl_poll_timeout_atomic(bs->base + BS_STATUS, status,
					 !(status & BS_STATUS_BUSY),
					 BS_POLL_US, BS_TIMEOUT_US);
}

/*
 * One transaction: the opcode, the address (big endian), the dummy bytes,
 * then len bytes in. The only code that accesses the data and end of
 * transaction registers; its callers have checked the operation.
 */
static int fsoc4_bs_xfer(struct fsoc4_bs *bs, u8 opcode, u32 addr,
			 unsigned int addr_nbytes, unsigned int dummy_nbytes,
			 u8 *buf, unsigned int len)
{
	unsigned int i;
	int ret;

	writel(1, bs->base + BS_END);
	ret = fsoc4_bs_out(bs, opcode);
	for (i = 0; !ret && i < addr_nbytes; i++)
		ret = fsoc4_bs_out(bs, addr >> (8 * (addr_nbytes - 1 - i)));
	for (i = 0; !ret && i < dummy_nbytes; i++)
		ret = fsoc4_bs_out(bs, 0);
	for (i = 0; !ret && i < len; i++) {
		buf[i] = readl(bs->base + BS_DATA);
		if (!((i + 1) & (SZ_4K - 1)))
			cond_resched();
	}
	writel(1, bs->base + BS_END);

	return ret;
}

/* Serialised by the SPI memory core (bus lock and I/O mutex). */
static int fsoc4_bs_exec_op(struct spi_mem *mem, const struct spi_mem_op *op)
{
	struct fsoc4_bs *bs = spi_controller_get_devdata(mem->spi->controller);
	int ret;

	/*
	 * Before any access: nothing but a read reaches the flash. -EROFS,
	 * not -EOPNOTSUPP, so that the SPI memory core does not try regular
	 * SPI transfers instead (there are none, but this does not rely on it).
	 */
	if (!fsoc4_bs_read_allowed(bs, op)) {
		dev_warn_ratelimited(bs->dev, "operation %#x refused\n",
				     op->cmd.opcode);
		return -EROFS;
	}

	mutex_lock(&bs->lock);
	ret = fsoc4_bs_xfer(bs, op->cmd.opcode, op->addr.val, op->addr.nbytes,
			    op->dummy.nbytes, op->data.buf.in, op->data.nbytes);
	mutex_unlock(&bs->lock);
	if (ret)
		dev_err_ratelimited(bs->dev, "operation %#x timed out\n",
				    op->cmd.opcode);

	return ret;
}

/*
 * Before any read with an address: identification and status, twice, by
 * the two commands that send nothing but their opcode. Sets bs->size when
 * the flash is taken.
 */
static int fsoc4_bs_identify(struct fsoc4_bs *bs)
{
	const struct fsoc4_bs_part *part = NULL;
	struct device *dev = bs->dev;
	u8 id[2][3], sr[2];
	unsigned int i;
	int ret;

	ret = fsoc4_bs_xfer(bs, SPINOR_RDID, 0, 0, 0, id[0], sizeof(id[0]));
	if (!ret)
		ret = fsoc4_bs_xfer(bs, SPINOR_RDSR, 0, 0, 0, &sr[0], 1);
	if (!ret)
		ret = fsoc4_bs_xfer(bs, SPINOR_RDID, 0, 0, 0, id[1],
				    sizeof(id[1]));
	if (!ret)
		ret = fsoc4_bs_xfer(bs, SPINOR_RDSR, 0, 0, 0, &sr[1], 1);
	if (ret)
		return dev_err_probe(dev, -ENODEV,
				     "flash not taken: no answer from the port (%d), no read\n",
				     ret);

	dev_info(dev, "JEDEC ID %3ph, then %3ph; status %02x, then %02x\n",
		 id[0], id[1], sr[0], sr[1]);

	if (memcmp(id[0], id[1], sizeof(id[0])) || sr[0] != sr[1])
		return dev_err_probe(dev, -ENODEV,
				     "flash not taken: answers of the port not stable, no read\n");

	for (i = 0; id[0][0] == BS_MFR && i < ARRAY_SIZE(fsoc4_bs_parts); i++)
		if (id[0][1] == fsoc4_bs_parts[i].type)
			part = &fsoc4_bs_parts[i];
	if (!part)
		return dev_err_probe(dev, -ENODEV,
				     "flash not taken: unknown identification, no read\n");

	if (id[0][2] != BS_CAP)
		return dev_err_probe(dev, -ENODEV,
				     "flash not taken: %s, capacity code %#x, not 2 MiB, no read\n",
				     part->name, id[0][2]);

	if (sr[0] & (SPINOR_SR_WEL | SPINOR_SR_WIP))
		return dev_err_probe(dev, -ENODEV,
				     "flash not taken: status %02x, write enable or in progress, no read\n",
				     sr[0]);

	memcpy(bs->id, id[0], sizeof(bs->id));
	bs->size = BS_SIZE;
	dev_info(dev, "%s, %u KiB: reads allowed\n", part->name,
		 bs->size / SZ_1K);

	return 0;
}

/*
 * TPM 2.0 commands that may run: no session, no NV index, no key, no
 * hierarchy; get random reads the RNG of the TPM only. Startup and
 * shutdown, clear only, update the state the TPM keeps itself (counters,
 * orderly shutdown flag), as any start and stop.
 */
static bool fsoc4_bs_tpm_cmd_allowed(const u8 *cmd, unsigned int len)
{
	u32 size, cc;

	if (len < TPM2_HDR_SIZE)
		return false;
	size = get_unaligned_be32(cmd + 2);
	cc = get_unaligned_be32(cmd + 6);
	if (get_unaligned_be16(cmd) != TPM2_ST_NO_SESSIONS || size != len)
		return false;

	switch (cc) {
	case TPM2_CC_SELF_TEST:
		return len == TPM2_HDR_SIZE + 1;
	case TPM2_CC_STARTUP:
	case TPM2_CC_SHUTDOWN:
		return len == TPM2_HDR_SIZE + 2 &&
		       get_unaligned_be16(cmd + TPM2_HDR_SIZE) == TPM2_SU_CLEAR;
	case TPM2_CC_GET_CAPABILITY:
		return len == TPM2_HDR_SIZE + 12;
	case TPM2_CC_GET_RANDOM:
		return len == TPM2_HDR_SIZE + 2;
	}

	return false;
}

/*
 * A TPM message: the three transfers of tpm_tis_spi in half duplex, header
 * byte, address bytes, data. Returns the data transfer, NULL when refused.
 */
static struct spi_transfer *fsoc4_bs_tpm_shape(struct spi_message *msg,
					       u8 *hdr)
{
	struct spi_transfer *t[3], *x;
	unsigned int n = 0, len;
	const u8 *a;

	list_for_each_entry(x, &msg->transfers, transfer_list) {
		if (n == ARRAY_SIZE(t))
			return NULL;
		if (x->bits_per_word != 8 || x->cs_change ||
		    (x->tx_buf && x->rx_buf) || (!x->tx_buf && !x->rx_buf) ||
		    x->tx_nbits > 1 || x->rx_nbits > 1)
			return NULL;
		t[n++] = x;
	}
	if (n != 3 || t[0]->len != 1 || !t[0]->tx_buf || t[1]->len != 3 ||
	    !t[1]->tx_buf)
		return NULL;

	hdr[0] = *(const u8 *)t[0]->tx_buf;
	a = t[1]->tx_buf;
	hdr[1] = a[0];
	hdr[2] = a[1];
	hdr[3] = a[2];
	len = (hdr[0] & BS_TPM_HDR_LEN) + 1;

	if (hdr[0] & ~(BS_TPM_HDR_READ | BS_TPM_HDR_LEN) ||
	    hdr[1] != BS_TPM_ADDR_TOP || t[2]->len != len ||
	    !(hdr[0] & BS_TPM_HDR_READ) != !t[2]->rx_buf)
		return NULL;

	return t[2];
}

/*
 * What the TPM is sent, checked before the port is accessed: 0 when the
 * message may go, -EPERM otherwise. Nothing is recorded here.
 */
static int fsoc4_bs_tpm_check(const struct fsoc4_bs *bs, const u8 *hdr,
			      const u8 *out, unsigned int len)
{
	u16 addr = hdr[2] << 8 | hdr[3];

	if (addr & TIS_LOCALITY)
		return -EPERM;
	if (hdr[0] & BS_TPM_HDR_READ)
		return 0;
	if (!bs->tpm_wr_ok)
		return -EPERM;

	switch (addr) {
	case TIS_ACCESS:
		return len == 1 && (out[0] == TIS_ACCESS_REQUEST_USE ||
				    out[0] == TIS_ACCESS_ACTIVE) ? 0 : -EPERM;
	case TIS_INT_ENABLE:
	case TIS_INT_STATUS:
		return len == 4 ? 0 : -EPERM;
	case TIS_INT_VECTOR:
		return len == 1 ? 0 : -EPERM;
	case TIS_STS:
		if (len != 1)
			return -EPERM;
		if (out[0] == TIS_STS_COMMAND_READY ||
		    out[0] == TIS_STS_RESPONSE_RETRY)
			return 0;
		if (out[0] == TIS_STS_GO && !bs->tpm_cmd_bad &&
		    fsoc4_bs_tpm_cmd_allowed(bs->tpm_cmd, bs->tpm_cmd_len))
			return 0;
		return -EPERM;
	case TIS_DATA_FIFO:
		return !bs->tpm_cmd_bad &&
		       bs->tpm_cmd_len + len <= BS_TPM_CMD_MAX ? 0 : -EPERM;
	}

	return -EPERM;
}

/* After a TPM write went out: the command as the TPM holds it */
static void fsoc4_bs_tpm_record(struct fsoc4_bs *bs, const u8 *hdr,
				const u8 *out, unsigned int len)
{
	u16 addr = hdr[2] << 8 | hdr[3];

	if (hdr[0] & BS_TPM_HDR_READ)
		return;
	if (addr == TIS_STS && out[0] == TIS_STS_GO) {
		switch (get_unaligned_be32(bs->tpm_cmd + 6)) {
		case TPM2_CC_SELF_TEST:
			bs->st.cc[BS_CC_SELFTEST]++;
			break;
		case TPM2_CC_STARTUP:
			bs->st.cc[BS_CC_STARTUP]++;
			break;
		case TPM2_CC_GET_CAPABILITY:
			bs->st.cc[BS_CC_GETCAP]++;
			break;
		case TPM2_CC_GET_RANDOM:
			bs->st.cc[BS_CC_GETRANDOM]++;
			break;
		case TPM2_CC_SHUTDOWN:
			bs->st.cc[BS_CC_SHUTDOWN]++;
			break;
		default:
			bs->st.cc[BS_CC_OTHER]++;
		}
	}
	if (addr == TIS_STS &&
	    (out[0] == TIS_STS_COMMAND_READY || out[0] == TIS_STS_GO)) {
		bs->tpm_cmd_len = 0;
		bs->tpm_cmd_bad = false;
	}
	if (addr == TIS_DATA_FIFO) {
		memcpy(bs->tpm_cmd + bs->tpm_cmd_len, out, len);
		bs->tpm_cmd_len += len;
	}
}

/* Select line to a level, read back (output latch): 0 when it holds */
static int fsoc4_bs_sel(struct gpio_desc *sel, int value)
{
	gpiod_set_raw_value_cansleep(sel, value);
	return gpiod_get_raw_value_cansleep(sel) == value ? 0 : -EIO;
}

/*
 * The flash saw nothing since the last check, select line low: after tDP
 * (a deep power-down seen by the flash has taken effect), the
 * identification is the one of the probe, then write enable and write in
 * progress are clear. 0 when so; the answers in id and sr.
 */
static int fsoc4_bs_route_ok(struct fsoc4_bs *bs, u8 id[3], u8 *sr)
{
	int ret;

	memset(id, 0, 3);
	*sr = 0xff;
	usleep_range(BS_TDP_US, 2 * BS_TDP_US);
	ret = fsoc4_bs_xfer(bs, SPINOR_RDID, 0, 0, 0, id, 3);
	if (ret)
		return ret;
	if (memcmp(id, bs->id, sizeof(bs->id)))
		return -ENODEV;
	ret = fsoc4_bs_xfer(bs, SPINOR_RDSR, 0, 0, 0, sr, 1);
	if (ret)
		return ret;
	return *sr & (SPINOR_SR_WEL | SPINOR_SR_WIP) ? -EIO : 0;
}

/*
 * The TPM path closes (or never opens): line low, the flash is released
 * from a deep power-down it may have seen, then write disable, both
 * volatile; identification and status read again and logged. Nothing is
 * sent when the line is not low (it would reach the TPM).
 */
static void fsoc4_bs_tpm_close(struct fsoc4_bs *bs, struct gpio_desc *sel)
{
	u8 id[3], sr;
	int ret;

	bs->tpm_closed = true;
	if (gpiod_get_raw_value_cansleep(sel) != 0) {
		dev_crit(bs->dev, "TPM select line does not go low: nothing sent to the flash, power cycle needed\n");
		return;
	}
	ret = fsoc4_bs_xfer(bs, SPINOR_RDP, 0, 0, 0, NULL, 0);
	if (!ret) {
		usleep_range(BS_TDP_US, 2 * BS_TDP_US);
		ret = fsoc4_bs_xfer(bs, SPINOR_WRDI, 0, 0, 0, NULL, 0);
	}
	if (!ret)
		ret = fsoc4_bs_route_ok(bs, id, &sr);
	if (ret)
		dev_err(bs->dev, "flash after release from deep power-down and write disable: identification %3ph, status %02x (%d), not as at the probe\n",
			id, sr, ret);
	else
		dev_info(bs->dev, "flash after release from deep power-down and write disable: identification %3ph, status %02x\n",
			 id, sr);
}

/*
 * The wait of the TPM, after a header: bytes clocked in while bit 0 is
 * clear, the one with bit 0 set ends it. 0, -ETIMEDOUT, -EIO (no answer),
 * or the error of the port.
 */
static int fsoc4_bs_tpm_wait(struct fsoc4_bs *bs)
{
	unsigned int w;
	u8 b;

	for (w = 1; w <= BS_TPM_WAIT_MAX; w++) {
		b = readl(bs->base + BS_DATA);
		if (!(b & BIT(0)))
			continue;
		bs->st.wait_bytes += w;
		bs->st.wait_max = max(bs->st.wait_max, w);
		if (b == BS_TPM_NO_ANSWER) {
			bs->st.no_answer++;
			return -EIO;
		}
		return 0;
	}
	bs->st.wait_bytes += BS_TPM_WAIT_MAX;
	bs->st.wait_timeouts++;

	return -ETIMEDOUT;
}

/*
 * One TCG SPI frame of 4 or 1 data bytes, the select line high: header,
 * wait, data. The only code that sends a TPM header: any other length is
 * refused before the port is accessed, so that the header byte can only
 * be 0x00, 0x03, 0x80 or 0x83.
 */
static int fsoc4_bs_tpm_frame(struct fsoc4_bs *bs, u16 addr, const u8 *out,
			      u8 *in, unsigned int len)
{
	unsigned int i;
	int ret;

	if (len != BS_TPM_FRAME && len != 1) {
		bs->st.frame_len_refused++;
		return -EINVAL;
	}

	bs->st.frames++;
	if (in)
		bs->st.frames_rd++;
	else
		bs->st.frames_wr++;
	ret = fsoc4_bs_out(bs, (in ? BS_TPM_HDR_READ : 0) | (len - 1));
	if (!ret)
		ret = fsoc4_bs_out(bs, BS_TPM_ADDR_TOP);
	if (!ret)
		ret = fsoc4_bs_out(bs, addr >> 8);
	if (!ret)
		ret = fsoc4_bs_out(bs, addr);
	if (!ret)
		ret = fsoc4_bs_tpm_wait(bs);
	for (i = 0; !ret && out && i < len; i++)
		ret = fsoc4_bs_out(bs, out[i]);
	for (i = 0; !ret && in && i < len; i++)
		in[i] = readl(bs->base + BS_DATA);
	writel(1, bs->base + BS_END);

	return ret;
}

/*
 * One TPM message, the select line high from the first frame to the last:
 * frames of 4 bytes while 4 remain, then of 1, the FIFO at its address,
 * any other register at the address plus the offset.
 */
static int fsoc4_bs_tpm_io(struct fsoc4_bs *bs, u16 addr, const u8 *out,
			   u8 *in, unsigned int len)
{
	unsigned int off, n;
	int ret, ret2;
	u8 id[3], sr;

	writel(1, bs->base + BS_END);
	ret = fsoc4_bs_sel(bs->tpm_sel, 1);
	if (ret) {
		/* nothing sent: the line may still route to the flash */
		fsoc4_bs_sel(bs->tpm_sel, 0);
		dev_crit(bs->dev, "TPM select line does not go high: message not sent, TPM path closed until the next boot\n");
		fsoc4_bs_tpm_close(bs, bs->tpm_sel);
		return -EIO;
	}
	for (off = 0; !ret && off < len; off += n) {
		n = len - off >= BS_TPM_FRAME ? BS_TPM_FRAME : 1;
		ret = fsoc4_bs_tpm_frame(bs,
					 addr == TIS_DATA_FIFO ? addr : addr + off,
					 out ? out + off : NULL,
					 in ? in + off : NULL, n);
	}

	ret2 = fsoc4_bs_sel(bs->tpm_sel, 0);
	if (!ret2)
		ret2 = fsoc4_bs_route_ok(bs, id, &sr);
	if (ret2) {
		dev_crit(bs->dev,
			 "after a TPM message: identification %3ph, status %02x (%d): TPM path closed until the next boot\n",
			 id, sr, ret2);
		fsoc4_bs_tpm_close(bs, bs->tpm_sel);
		return -EIO;
	}
	bs->st.route_ok++;

	return ret;
}

static int fsoc4_bs_transfer_one_message(struct spi_controller *ctlr,
					 struct spi_message *msg)
{
	struct fsoc4_bs *bs = spi_controller_get_devdata(ctlr);
	struct spi_transfer *d;
	u8 hdr[4] = { };
	int ret;

	msg->actual_length = 0;
	d = fsoc4_bs_tpm_shape(msg, hdr);

	mutex_lock(&bs->lock);
	bs->st.msgs++;
	if (!bs->tpm_sel || spi_get_chipselect(msg->spi, 0) != BS_TPM_CS ||
	    bs->tpm_closed || !d)
		ret = -EINVAL;
	else
		ret = fsoc4_bs_tpm_check(bs, hdr, d->tx_buf, d->len);

	if (!ret) {
		ret = fsoc4_bs_tpm_io(bs, hdr[2] << 8 | hdr[3], d->tx_buf,
				      d->rx_buf, d->len);
		if (!ret) {
			fsoc4_bs_tpm_record(bs, hdr, d->tx_buf, d->len);
			msg->actual_length = 4 + d->len;
		} else {
			/* the FIFO is unknown: no go until a command ready */
			bs->tpm_cmd_bad = true;
			bs->st.failed++;
			dev_err_ratelimited(bs->dev,
					    "TPM message (header %4ph) failed: %d\n",
					    hdr, ret);
		}
	} else {
		bs->st.refused++;
		if (d && !(hdr[0] & BS_TPM_HDR_READ)) {
			const u8 *out = d->tx_buf;

			if (!bs->tpm_wr_ok)
				bs->st.wr_refused++;
			if ((hdr[2] << 8 | hdr[3]) == TIS_STS && d->len == 1 &&
			    out[0] == TIS_STS_GO)
				bs->st.go_refused++;
		}
		dev_warn_ratelimited(bs->dev,
				     "SPI message refused (chip select %u, header %4ph): %d\n",
				     spi_get_chipselect(msg->spi, 0), hdr, ret);
	}
	mutex_unlock(&bs->lock);

	msg->status = ret;
	spi_finalize_current_message(ctlr);

	/* the status is in the message: no second message from the core */
	return 0;
}

/*
 * The TPM path, after the flash is taken: select line found an output,
 * low; the route proven by a deep power-down frame, line high, that the
 * flash must not have seen (fsoc4_bs_route_ok() line low).
 * 0 with the path open, 0 without it (bs->tpm_sel NULL), or -EPROBE_DEFER.
 */
static int fsoc4_bs_tpm_setup(struct fsoc4_bs *bs)
{
	struct device *dev = bs->dev;
	struct gpio_desc *sel;
	u8 id[3], sr;
	int dir, val, ret;

	sel = devm_gpiod_get_optional(dev, "fortinet,tpm-select", GPIOD_ASIS);
	if (IS_ERR(sel)) {
		if (PTR_ERR(sel) == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		dev_warn(dev, "TPM select line not taken (%pe): no TPM\n", sel);
		return 0;
	}
	if (!sel)
		return 0;

	dir = gpiod_get_direction(sel);
	val = gpiod_get_raw_value_cansleep(sel);
	if (dir != GPIO_LINE_DIRECTION_OUT || val != 0) {
		dev_warn(dev, "TPM select line found %s, level %d, not an output low: no TPM\n",
			 dir == GPIO_LINE_DIRECTION_OUT ? "an output" : "an input", val);
		return 0;
	}
	/*
	 * Writes nothing (the line is an output, low): records the direction
	 * in gpiolib, which refuses to set the value of a line it believes
	 * an input.
	 */
	ret = gpiod_direction_output(sel, 0);
	if (ret) {
		dev_warn(dev, "TPM select line: %d: no TPM\n", ret);
		return 0;
	}

	mutex_lock(&bs->lock);
	ret = fsoc4_bs_sel(sel, 1);
	if (!ret)
		ret = fsoc4_bs_xfer(bs, SPINOR_DP, 0, 0, 0, NULL, 0);
	if (fsoc4_bs_sel(sel, 0) && !ret)
		ret = -EIO;
	if (!ret)
		ret = fsoc4_bs_route_ok(bs, id, &sr);
	if (ret) {
		dev_warn(dev, "TPM select line high: deep power-down, then line low: identification %3ph, status %02x (%d): route not proven, no TPM\n",
			 id, sr, ret);
		fsoc4_bs_tpm_close(bs, sel);
	}
	mutex_unlock(&bs->lock);
	if (ret)
		return 0;

	bs->tpm_sel = sel;
	dev_info(dev, "TPM select line high: deep power-down not seen by the flash (identification %3ph, status %02x): route proven, TPM on chip select %d (commands filtered)\n",
		 id, sr, BS_TPM_CS);

	return 0;
}

/*
 * Route proven: DID_VID read until it is neither all ones nor all zeros
 * (the first frame after power on goes unanswered), then RID; logged.
 * Reads only, through the same frames and route checks as tpm_tis.
 * true when the identification was read.
 */
static bool fsoc4_bs_tpm_ident(struct fsoc4_bs *bs)
{
	u8 v[4] = { }, rid = 0;
	unsigned int i;
	int ret = 0;
	u32 did_vid = 0;

	mutex_lock(&bs->lock);
	for (i = 0; i < BS_TPM_ID_TRIES && !bs->tpm_closed; i++) {
		if (i)
			usleep_range(20000, 40000);
		bs->st.id_reads++;
		bs->st.probe_msgs++;
		ret = fsoc4_bs_tpm_io(bs, TIS_DID_VID, NULL, v, sizeof(v));
		did_vid = get_unaligned_le32(v);
		if (!ret && did_vid != U32_MAX && did_vid)
			break;
	}
	if (!bs->tpm_closed && i < BS_TPM_ID_TRIES) {
		bs->st.probe_msgs++;
		ret = fsoc4_bs_tpm_io(bs, TIS_RID, NULL, &rid, 1);
	}
	bs->st.did_vid = did_vid;
	bs->st.rid = rid;
	mutex_unlock(&bs->lock);

	if (bs->tpm_closed)
		return false;
	if (i == BS_TPM_ID_TRIES) {
		dev_warn(bs->dev, "TPM identification not read: DID_VID %08x after %u reads (%d)\n",
			 did_vid, i, ret);
		return false;
	}
	dev_info(bs->dev, "TPM vendor %04x, device %04x, revision %02x (DID_VID read %u times)%s\n",
		 did_vid & 0xffff, did_vid >> 16, rid, i + 1,
		 ret ? ", RID not read" : "");
	return true;
}

/* ACCESS read until it is want, BS_TPM_ALIGN_TRIES times at most */
static int fsoc4_bs_tpm_access(struct fsoc4_bs *bs, u8 want, u8 *got)
{
	unsigned int i;
	int ret;

	for (i = 0; i < BS_TPM_ALIGN_TRIES && !bs->tpm_closed; i++) {
		if (i)
			usleep_range(5000, 10000);
		bs->st.probe_msgs++;
		ret = fsoc4_bs_tpm_io(bs, TIS_ACCESS, NULL, got, 1);
		if (ret)
			return ret;
		if (*got == want)
			return 0;
	}

	return -EPROTO;
}

/* ACCESS written (its own frame, not filtered: requestUse or release) */
static int fsoc4_bs_tpm_access_wr(struct fsoc4_bs *bs, u8 v)
{
	bs->st.probe_msgs++;
	return fsoc4_bs_tpm_io(bs, TIS_ACCESS, &v, NULL, 1);
}

/*
 * Writes proven aligned: locality 0 requested, then released, each read
 * back from ACCESS, before any other write may go (bs->tpm_wr_ok). A TPM
 * that took the clocked wait byte as data would not hold both values.
 */
static void fsoc4_bs_tpm_align(struct fsoc4_bs *bs)
{
	u8 *a = bs->st.access, est;
	int ret;

	mutex_lock(&bs->lock);
	a[0] = a[1] = a[2] = 0;
	bs->st.probe_msgs++;
	ret = fsoc4_bs_tpm_io(bs, TIS_ACCESS, NULL, &a[0], 1);
	est = a[0] & TIS_ACCESS_ESTABLISHMENT;
	/* valid, nothing pending nor seized; active or not */
	if (!ret && (a[0] & ~(TIS_ACCESS_ACTIVE | TIS_ACCESS_ESTABLISHMENT)) !=
		    TIS_ACCESS_VALID)
		ret = -EPROTO;
	if (!ret && (a[0] & TIS_ACCESS_ACTIVE)) {
		/* left active: its release proven first */
		ret = fsoc4_bs_tpm_access_wr(bs, TIS_ACCESS_ACTIVE);
		if (!ret)
			ret = fsoc4_bs_tpm_access(bs, TIS_ACCESS_VALID | est, &a[2]);
	}
	if (!ret)
		ret = fsoc4_bs_tpm_access_wr(bs, TIS_ACCESS_REQUEST_USE);
	if (!ret)
		ret = fsoc4_bs_tpm_access(bs, TIS_ACCESS_VALID | TIS_ACCESS_ACTIVE |
					  est, &a[1]);
	if (!ret)
		ret = fsoc4_bs_tpm_access_wr(bs, TIS_ACCESS_ACTIVE);
	if (!ret)
		ret = fsoc4_bs_tpm_access(bs, TIS_ACCESS_VALID | est, &a[2]);
	bs->tpm_wr_ok = !ret && !bs->tpm_closed;
	bs->st.align = bs->tpm_wr_ok ? BS_ALIGN_OK : BS_ALIGN_FAILED;
	mutex_unlock(&bs->lock);

	if (bs->tpm_wr_ok)
		dev_info(bs->dev, "TPM writes aligned: ACCESS %02x, %02x after request use, %02x after release\n",
			 a[0], a[1], a[2]);
	else
		dev_err(bs->dev, "TPM write alignment not proven: ACCESS %02x, %02x after request use, %02x after release (%d): writes to the TPM refused until the next boot\n",
			a[0], a[1], a[2], ret);
}

static int fsoc4_bs_tpm_show(struct seq_file *sf, void *unused)
{
	struct fsoc4_bs *bs = sf->private;
	struct fsoc4_bs_stats st;

	mutex_lock(&bs->lock);
	st = bs->st;
	mutex_unlock(&bs->lock);

	seq_printf(sf, "path %s\n", bs->tpm_closed ? "closed" : "open");
	seq_printf(sf, "did_vid %08x rid %02x id_reads %u\n", st.did_vid,
		   st.rid, st.id_reads);
	seq_printf(sf, "messages %u refused %u failed %u route_ok %u\n",
		   st.msgs, st.refused, st.failed, st.route_ok);
	seq_printf(sf, "frames %u read %u write %u len_refused %u\n",
		   st.frames, st.frames_rd, st.frames_wr,
		   st.frame_len_refused);
	/* wait bytes include the one that ends the wait: max 1 = no wait */
	seq_printf(sf, "wait_bytes %u wait_max %u wait_timeouts %u no_answer %u\n",
		   st.wait_bytes, st.wait_max, st.wait_timeouts, st.no_answer);
	seq_printf(sf, "align %s access %02x,%02x,%02x probe_msgs %u\n",
		   st.align == BS_ALIGN_OK ? "ok" :
		   st.align == BS_ALIGN_FAILED ? "failed" : "not_run",
		   st.access[0], st.access[1], st.access[2], st.probe_msgs);
	seq_printf(sf, "cc_selftest %u cc_startup %u cc_getcap %u cc_getrandom %u cc_shutdown %u cc_other %u\n",
		   st.cc[BS_CC_SELFTEST], st.cc[BS_CC_STARTUP],
		   st.cc[BS_CC_GETCAP], st.cc[BS_CC_GETRANDOM],
		   st.cc[BS_CC_SHUTDOWN], st.cc[BS_CC_OTHER]);
	seq_printf(sf, "go_refused %u wr_refused %u\n", st.go_refused,
		   st.wr_refused);

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(fsoc4_bs_tpm);

static void fsoc4_bs_debugfs_remove(void *dir)
{
	debugfs_remove_recursive(dir);
}

static const struct spi_controller_mem_ops fsoc4_bs_mem_ops = {
	.supports_op = fsoc4_bs_supports_op,
	.exec_op = fsoc4_bs_exec_op,
};

static int fsoc4_bs_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct spi_controller *ctlr;
	struct fsoc4_bs *bs;
	u32 ctrl, status;
	int ret;

	ctlr = devm_spi_alloc_host(dev, sizeof(*bs));
	if (!ctlr)
		return -ENOMEM;
	bs = spi_controller_get_devdata(ctlr);
	bs->dev = dev;
	ret = devm_mutex_init(dev, &bs->lock);
	if (ret)
		return ret;

	bs->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(bs->base))
		return PTR_ERR(bs->base);

	ctrl = readl(bs->base + BS_CTRL);
	status = readl(bs->base + BS_STATUS);
	if (!(ctrl & BS_CTRL_EN))
		writel(ctrl | BS_CTRL_EN, bs->base + BS_CTRL);

	ctlr->dev.of_node = dev->of_node;
	ctlr->bus_num = -1;
	ctlr->num_chipselect = 1;
	ctlr->mode_bits = 0;
	ctlr->mem_ops = &fsoc4_bs_mem_ops;

	dev_info(dev, "read-only, ctrl %#x%s, status %#x\n", ctrl,
		 ctrl & BS_CTRL_EN ? "" : " (bit 3 set)", status);

	ret = fsoc4_bs_identify(bs);
	if (ret)
		return ret;

	ret = fsoc4_bs_tpm_setup(bs);
	if (ret)
		return ret;
	if (bs->tpm_sel && fsoc4_bs_tpm_ident(bs))
		fsoc4_bs_tpm_align(bs);
	if (bs->tpm_sel && !bs->tpm_closed) {
		struct dentry *dir;

		dir = debugfs_create_dir("fsoc4-boot-spi", NULL);
		debugfs_create_file("tpm", 0400, dir, bs, &fsoc4_bs_tpm_fops);
		ret = devm_add_action_or_reset(dev, fsoc4_bs_debugfs_remove, dir);
		if (ret)
			return ret;
		ctlr->num_chipselect = 2;
		ctlr->flags = SPI_CONTROLLER_HALF_DUPLEX;
		ctlr->bits_per_word_mask = SPI_BPW_MASK(8);
		ctlr->transfer_one_message = fsoc4_bs_transfer_one_message;
	}

	ret = devm_spi_register_controller(dev, ctlr);
	if (ret)
		return dev_err_probe(dev, ret, "cannot register the controller\n");

	return 0;
}

static const struct of_device_id fsoc4_bs_of_match[] = {
	{ .compatible = "fortinet,fsoc4-boot-spi" },
	{ }
};
MODULE_DEVICE_TABLE(of, fsoc4_bs_of_match);

static struct platform_driver fsoc4_bs_driver = {
	.probe = fsoc4_bs_probe,
	.driver = {
		.name = "fsoc4-boot-spi",
		.of_match_table = fsoc4_bs_of_match,
	},
};
module_platform_driver(fsoc4_bs_driver);

MODULE_DESCRIPTION("Fortinet FortiSOC4 boot flash controller (read-only)");
MODULE_LICENSE("GPL");
