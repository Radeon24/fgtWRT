/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Sequence interpreter of the debug image "debug NP" of the FortiGate 40F
 * a text file of simple lines drives volatile
 * writes in the NP window, so that an idea is tried without a rebuild.
 * Used by debugfs np6xlite/seq and, at probe, by the
 * hwinit mode (/lib/firmware/np6xlite-hwinit.seq). Included by
 * np6xlite-dbg.h; pure parsing and checks, the accesses go through the
 * callbacks of struct fnp6x_seq_io (user-space test).
 *
 * Format: one command per line, words separated by blanks, numbers in
 * decimal or 0x hexadecimal (u32), "#" starts a comment (to the end of the
 * line), blank lines ignored, at most NP6X_SEQ_LINE_MAX characters a line.
 * Offsets are relative to the NP window (0xF5000000), 4-aligned.
 *
 *   w     <off> <val>                write, read back, all 32 bits compared
 *   wi    <off> <val> <ign>          write, read back compared outside <ign>
 *                                    (command, status or counter bits)
 *   wm    <off> <mask> <val>         read, (old & ~mask) | (val & mask),
 *                                    write, read back compared on <mask>
 *   wmi   <off> <mask> <val> <ign>   as wm, read back compared on
 *                                    <mask> & ~<ign> (read-only or
 *                                    self-clearing bits of the mask)
 *   r     <off>                      read, logged
 *   poll  <off> <mask> <val> <max>   read until (rd & mask) == val, at most
 *                                    <max> reads 1 us apart (<= 100000)
 *   delay <us>                       wait (<= 1000000)
 *   fill  <off> <count> <stride> <val>
 *                                    <count> words at off + i * stride
 *                                    (direct table), each read back
 *   tz    <ctrl> <n> <width> [<first>]
 *                                    QWA table at <ctrl>: entries first..
 *                                    first+n-1 written with four zero data
 *                                    words, each read back on <width> bits
 *   tf    <ctrl> <first> <n> <width> <d0> [<d1> [<d2> [<d3>]]]
 *                                    the same entries written with the data
 *                                    words given (only those: +8, +0x10...),
 *                                    read back on <width> bits
 *   tw    <ctrl> <idx> <width> <d0> [<d1> [<d2> [<d3>]]]
 *                                    one entry (tf with n = 1)
 *   ivscmd <word> [<dati0> <dati1>]  IVS command interface: dati0/dati1
 *                                    (0x46e0/0x46e8) written and read back,
 *                                    then mgm_cmd 0x46c0 <- word, done (bit
 *                                    17) awaited (1000 reads); refused while
 *                                    a command of the IVS is in progress
 *   ivsflush [<n>]                   MAC table of the IVS: dati 0, then the
 *                                    flush words of addresses 0..n-1 (n <=
 *                                    4112, default 4112) as step ivr does,
 *                                    the last word written back without start
 *   rx_enable                        MAC receive enable of the ports the
 *                                    driver set up (debugfs); at probe a
 *                                    marker: what follows runs once the
 *                                    driver's ports are up
 *
 * Widths: 1..128; QWA index below 2^26; table counts below NP6X_SEQ_TBL_MAX.
 * The whole file is parsed and checked (window bound of every address)
 * before the first access: one bad line refuses the file. The run stops
 * at the first read-back that differs, poll that ends, or busy command;
 * the report (fnp6x_seq_status, debugfs seq_status) names the line.
 */
#ifndef NP6XLITE_DBG_SEQ_H
#define NP6XLITE_DBG_SEQ_H

#define NP6X_SEQ_LINE_MAX	160
#define NP6X_SEQ_ARGS		8
#define NP6X_SEQ_SIZE_MAX	(256 * 1024)	/* bytes of one sequence */
#define NP6X_SEQ_POLL_MAX	100000
#define NP6X_SEQ_DELAY_MAX	1000000
#define NP6X_SEQ_TBL_MAX	0x10000		/* entries of one tz / tf line */
#define NP6X_SEQ_FILL_MAX	0x4000		/* words of one fill line */
#define NP6X_SEQ_IDX_LIM	(1u << 26)	/* QWA index field (fnp6x_dbg_qwa) */
#define NP6X_SEQ_QWA_POLLS	1000		/* busy (bit 31) reads, as fnp6x_dbg_qwa */
#define NP6X_SEQ_TEXT		80		/* failing line kept for the report */

enum {
	NP6X_SEQ_NOP,		/* blank or comment */
	NP6X_SEQ_W, NP6X_SEQ_WI, NP6X_SEQ_WM, NP6X_SEQ_R, NP6X_SEQ_POLL, NP6X_SEQ_DELAY,
	NP6X_SEQ_FILL, NP6X_SEQ_TZ, NP6X_SEQ_TF, NP6X_SEQ_TW, NP6X_SEQ_IVSCMD,
	NP6X_SEQ_IVSFLUSH, NP6X_SEQ_RXEN, NP6X_SEQ_WMI, NP6X_SEQ_TWMAC,
};

static const struct { const char *name; unsigned char op, min, max; } fnp6x_seq_words[] = {
	{ "w", NP6X_SEQ_W, 2, 2 },
	{ "wi", NP6X_SEQ_WI, 3, 3 },
	{ "wm", NP6X_SEQ_WM, 3, 3 },
	{ "wmi", NP6X_SEQ_WMI, 4, 4 },
	{ "r", NP6X_SEQ_R, 1, 1 },
	{ "poll", NP6X_SEQ_POLL, 4, 4 },
	{ "delay", NP6X_SEQ_DELAY, 1, 1 },
	{ "fill", NP6X_SEQ_FILL, 4, 4 },
	{ "tz", NP6X_SEQ_TZ, 3, 4 },
	{ "tf", NP6X_SEQ_TF, 5, 8 },
	{ "tw", NP6X_SEQ_TW, 4, 7 },
	{ "ivscmd", NP6X_SEQ_IVSCMD, 1, 3 },
	{ "ivsflush", NP6X_SEQ_IVSFLUSH, 0, 1 },
	{ "rx_enable", NP6X_SEQ_RXEN, 0, 0 },
	{ "twmac", NP6X_SEQ_TWMAC, 4, 4 },
};
#define NP6X_SEQ_NR_WORDS	(sizeof(fnp6x_seq_words) / sizeof(fnp6x_seq_words[0]))

/* errors of a line (fnp6x_seq_status.err), names in fnp6x_seq_err_name */
enum {
	NP6X_SEQ_E_OK, NP6X_SEQ_E_WORD, NP6X_SEQ_E_ARGS, NP6X_SEQ_E_NUM, NP6X_SEQ_E_LONG,
	NP6X_SEQ_E_RANGE, NP6X_SEQ_E_WINDOW, NP6X_SEQ_E_READBACK, NP6X_SEQ_E_POLL,
	NP6X_SEQ_E_BUSY, NP6X_SEQ_E_IVS, NP6X_SEQ_E_RXEN, NP6X_SEQ_E_SIZE, NP6X_SEQ_E_AFTER,
	NP6X_SEQ_E_ENV, NP6X_SEQ_E_NR
};

static const char *const fnp6x_seq_err_name[NP6X_SEQ_E_NR] = {
	"ok", "unknown command", "wrong number of arguments", "bad number", "line too long",
	"argument out of range", "address outside the NP window", "read-back differs",
	"poll ended", "command busy", "IVS command not done", "rx_enable failed",
	"sequence too large", "second rx_enable", "writes not allowed or NP fault",
};

/* states of a run */
enum { NP6X_SEQ_ST_IDLE, NP6X_SEQ_ST_OK, NP6X_SEQ_ST_FAILED, NP6X_SEQ_ST_RXEN };

static const char *const fnp6x_seq_st_name[] = { "idle", "ok", "failed", "rxen" };

struct fnp6x_seq_cmd {
	unsigned int op, n;
	u32 a[NP6X_SEQ_ARGS];
};

struct fnp6x_seq_status {
	int state;
	int err;			/* NP6X_SEQ_E_* of the stop */
	unsigned int lines;		/* lines of the sequence */
	unsigned int line;		/* line of the stop (1-based), 0 none */
	unsigned int cmds;		/* commands executed */
	unsigned int writes;		/* register writes */
	unsigned int entries;		/* table entries written and checked */
	unsigned int reads;		/* register reads (r, poll, read-backs) */
	u32 off, want, got;		/* of the stop: address, expected, read */
	int masked;			/* table entry: want 0, got = mask of the words that differ */
	unsigned long resume;		/* byte after the rx_enable marker (probe) */
	char text[NP6X_SEQ_TEXT];	/* line of the stop */
};

/* accesses, given by the caller (module or harness) */
struct fnp6x_seq_io {
	void *ctx;
	u32 (*rd)(void *ctx, u32 off);
	void (*wr)(void *ctx, u32 off, u32 val);
	/* value of a "w" line, NULL: the one of the line (window of the NP) */
	u32 (*map)(void *ctx, u32 off, u32 val);
	/* QWA: nw data words written (0: read of the four words), command, busy polled */
	int (*qwa)(void *ctx, u32 ctrl, u32 idx, u32 *d, unsigned int nw);
	void (*delay)(void *ctx, unsigned int us);
	/* NULL: rx_enable is the probe marker */
	int (*rx_enable)(void *ctx, struct fnp6x_seq_status *st);
	/* MAC of board port <port> (909Lmac, twmac); NULL: twmac refused */
	int (*port_mac)(void *ctx, u32 port, u8 mac[6]);
	/*
	 * one register write: before, written, read back (NULL: none); then, on a
	 * read back that differs outside the ignored bits, "rbdiff" (off, wanted,
	 * read, ignored bits); after a fill line, "fillsum" (off, count, val,
	 * stride), its writes being the "fill" events just before
	 */
	void (*log)(void *ctx, unsigned int line, const char *what, u32 off, u32 b, u32 v, u32 rb);
	void (*resched)(void *ctx);
};

static inline int fnp6x_seq_blank(char c)
{
	return c == ' ' || c == '\t' || c == '\r';
}

/* u32 in decimal or 0x hexadecimal, the whole word; 0 or -1 */
static inline int fnp6x_seq_num(const char *s, unsigned int n, u32 *v)
{
	unsigned long long x = 0;
	unsigned int i = 0, base = 10, d;

	if (!n)
		return -1;
	if (n > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		base = 16;
		i = 2;
	}
	for (; i < n; i++) {
		char c = s[i];

		if (c >= '0' && c <= '9')
			d = c - '0';
		else if (base == 16 && c >= 'a' && c <= 'f')
			d = c - 'a' + 10;
		else if (base == 16 && c >= 'A' && c <= 'F')
			d = c - 'A' + 10;
		else
			return -1;
		x = x * base + d;
		if (x > 0xffffffffull)
			return -1;
	}
	*v = (u32)x;
	return 0;
}

/* one line (without its newline) into <c>: NP6X_SEQ_E_* */
static inline int fnp6x_seq_parse(const char *s, unsigned int len, struct fnp6x_seq_cmd *c)
{
	unsigned int i = 0, w, k, nw = 0;
	int op = -1;

	c->op = NP6X_SEQ_NOP;
	c->n = 0;
	if (len > NP6X_SEQ_LINE_MAX)
		return NP6X_SEQ_E_LONG;
	for (k = 0; k < len; k++)
		if (s[k] == '#')
			break;
	len = k;
	while (i < len) {
		while (i < len && fnp6x_seq_blank(s[i]))
			i++;
		if (i == len)
			break;
		w = i;
		while (i < len && !fnp6x_seq_blank(s[i]))
			i++;
		if (!nw++) {
			for (k = 0; k < NP6X_SEQ_NR_WORDS; k++)
				if (strlen(fnp6x_seq_words[k].name) == i - w &&
				    !memcmp(fnp6x_seq_words[k].name, s + w, i - w))
					break;
			if (k == NP6X_SEQ_NR_WORDS)
				return NP6X_SEQ_E_WORD;
			op = k;
			continue;
		}
		if (c->n >= fnp6x_seq_words[op].max)
			return NP6X_SEQ_E_ARGS;
		if (fnp6x_seq_num(s + w, i - w, &c->a[c->n]))
			return NP6X_SEQ_E_NUM;
		c->n++;
	}
	if (op < 0)
		return NP6X_SEQ_E_OK;	/* blank or comment */
	if (c->n < fnp6x_seq_words[op].min)
		return NP6X_SEQ_E_ARGS;
	c->op = fnp6x_seq_words[op].op;
	return NP6X_SEQ_E_OK;
}

/* the five words of the QWA window at <ctrl> admitted by the window guard */
static inline int fnp6x_seq_qwa_ok(const struct fnp6x_layout *l, u32 ctrl)
{
	unsigned int i;

	if (ctrl & 7 || ctrl > l->win_size)
		return 0;
	for (i = 0; i <= 4; i++)
		if (fnp6x_dbg_excluded(l, ctrl + 8 * i))
			return 0;
	return 1;
}

static inline int fnp6x_seq_width_ok(u32 w)
{
	return w >= 1 && w <= 128;
}

/* ranges and window bound of every address a parsed command touches: NP6X_SEQ_E_* */
static inline int fnp6x_seq_check(const struct fnp6x_layout *l, const struct fnp6x_seq_cmd *c)
{
	const u32 *a = c->a;
	u32 i;

	switch (c->op) {
	case NP6X_SEQ_W:
	case NP6X_SEQ_WI:
	case NP6X_SEQ_WM:
	case NP6X_SEQ_WMI:
	case NP6X_SEQ_R:
		return fnp6x_dbg_excluded(l, a[0]) ? NP6X_SEQ_E_WINDOW : NP6X_SEQ_E_OK;
	case NP6X_SEQ_POLL:
		if (!a[3] || a[3] > NP6X_SEQ_POLL_MAX || (a[2] & ~a[1]))
			return NP6X_SEQ_E_RANGE;
		return fnp6x_dbg_excluded(l, a[0]) ? NP6X_SEQ_E_WINDOW : NP6X_SEQ_E_OK;
	case NP6X_SEQ_DELAY:
		return a[0] > NP6X_SEQ_DELAY_MAX ? NP6X_SEQ_E_RANGE : NP6X_SEQ_E_OK;
	case NP6X_SEQ_FILL:
		if (!a[1] || a[1] > NP6X_SEQ_FILL_MAX || !a[2] || a[2] & 3 || a[2] > 0x1000)
			return NP6X_SEQ_E_RANGE;
		for (i = 0; i < a[1]; i++)
			if (fnp6x_dbg_excluded(l, a[0] + i * a[2]))
				return NP6X_SEQ_E_WINDOW;
		return NP6X_SEQ_E_OK;
	case NP6X_SEQ_TZ:
		if (!a[1] || a[1] > NP6X_SEQ_TBL_MAX || !fnp6x_seq_width_ok(a[2]) ||
		    (c->n > 3 && (a[3] >= NP6X_SEQ_IDX_LIM || a[1] > NP6X_SEQ_IDX_LIM - a[3])) ||
		    a[1] > NP6X_SEQ_IDX_LIM)
			return NP6X_SEQ_E_RANGE;
		return fnp6x_seq_qwa_ok(l, a[0]) ? NP6X_SEQ_E_OK : NP6X_SEQ_E_WINDOW;
	case NP6X_SEQ_TF:
		if (!a[2] || a[2] > NP6X_SEQ_TBL_MAX || !fnp6x_seq_width_ok(a[3]) ||
		    a[1] >= NP6X_SEQ_IDX_LIM || a[2] > NP6X_SEQ_IDX_LIM - a[1])
			return NP6X_SEQ_E_RANGE;
		return fnp6x_seq_qwa_ok(l, a[0]) ? NP6X_SEQ_E_OK : NP6X_SEQ_E_WINDOW;
	case NP6X_SEQ_TW:
		if (!fnp6x_seq_width_ok(a[2]) || a[1] >= NP6X_SEQ_IDX_LIM)
			return NP6X_SEQ_E_RANGE;
		return fnp6x_seq_qwa_ok(l, a[0]) ? NP6X_SEQ_E_OK : NP6X_SEQ_E_WINDOW;
	case NP6X_SEQ_TWMAC:
		if (!fnp6x_seq_width_ok(a[2]) || a[1] >= NP6X_SEQ_IDX_LIM || a[3] > 31)
			return NP6X_SEQ_E_RANGE;
		if (a[0] != NP6X_DBG_T_PORTCFG_C && a[0] != NP6X_DBG_T_ISWAMAC_C)
			return NP6X_SEQ_E_RANGE;	/* only the two MAC tables are allowed */
		return fnp6x_seq_qwa_ok(l, a[0]) ? NP6X_SEQ_E_OK : NP6X_SEQ_E_WINDOW;
	case NP6X_SEQ_IVSCMD:
		if (c->n == 2)
			return NP6X_SEQ_E_ARGS;	/* dati0 and dati1 together */
		return NP6X_SEQ_E_OK;		/* fixed offsets, inside the window */
	case NP6X_SEQ_IVSFLUSH:
		if (c->n && (!a[0] || a[0] > NP6X_DBG_IVR_FLUSH_N))
			return NP6X_SEQ_E_RANGE;
		return NP6X_SEQ_E_OK;
	default:
		return NP6X_SEQ_E_OK;
	}
}

/* stop of a run on line <line> */
static inline int fnp6x_seq_stop(struct fnp6x_seq_status *st, int err, u32 off, u32 want, u32 got,
				 int masked)
{
	st->state = NP6X_SEQ_ST_FAILED;
	st->err = err;
	st->off = off;
	st->want = want;
	st->got = got;
	st->masked = masked;
	return -1;
}

/* one register write, read back compared outside <ign> */
static inline int fnp6x_seq_wr(const struct fnp6x_seq_io *io, struct fnp6x_seq_status *st,
			       const char *what, u32 off, u32 val, u32 ign, int have_b, u32 b)
{
	u32 rb;

	if (!have_b)
		b = io->rd(io->ctx, off);
	io->wr(io->ctx, off, val);
	rb = io->rd(io->ctx, off);
	st->writes++;
	st->reads += 2 - !!have_b;
	if (io->log)
		io->log(io->ctx, st->line, what, off, b, val, rb);
	if ((rb ^ val) & ~ign) {
		if (io->log)
			io->log(io->ctx, st->line, "rbdiff", off, val, rb, ign);
		return fnp6x_seq_stop(st, NP6X_SEQ_E_READBACK, off, val & ~ign, rb & ~ign, 0);
	}
	return 0;
}

/* table entries first..first+n-1 at <ctrl>: the <nw> words of <d> written, read back on <width> */
static inline int fnp6x_seq_tbl(const struct fnp6x_seq_io *io, struct fnp6x_seq_status *st,
				u32 ctrl, u32 first, u32 n, u32 width, const u32 *d, unsigned int nw)
{
	u32 idx, w[4], r[4];
	unsigned int i, diff;
	int ret;

	for (idx = first; idx < first + n; idx++) {
		for (i = 0; i < 4; i++)
			w[i] = i < nw ? d[i] : 0;
		ret = io->qwa(io->ctx, ctrl, idx, w, nw);
		if (!ret)
			ret = io->qwa(io->ctx, ctrl, idx, r, 0);
		if (ret)
			return fnp6x_seq_stop(st, NP6X_SEQ_E_BUSY, ctrl, idx, 0, 0);
		st->entries++;
		/* words not written are not compared: the entry keeps what was there */
		if (nw < 4 && width > 32 * nw)
			width = 32 * nw;
		if (!fnp6x_dbg_tbl_same(width, w, r)) {
			for (i = 0, diff = 0; i < 4; i++)
				diff |= (w[i] != r[i]) << i;
			return fnp6x_seq_stop(st, NP6X_SEQ_E_READBACK, ctrl, idx, diff, 1);
		}
		if (io->resched && !((idx - first + 1) & 0xff))
			io->resched(io->ctx);
	}
	if (io->log)
		io->log(io->ctx, st->line, "tbl", ctrl, first, n, width);
	return 0;
}

/* wait for done (bit 17) of the IVS command interface */
static inline int fnp6x_seq_ivs_done(const struct fnp6x_seq_io *io, struct fnp6x_seq_status *st,
				     u32 *rb)
{
	unsigned int i;

	for (i = 0; i < NP6X_DBG_IVR_POLLS; i++) {
		*rb = io->rd(io->ctx, NP6X_DBG_IVR_CMD);
		st->reads++;
		if (*rb & NP6X_DBG_IVR_DONE)
			return 0;
		io->delay(io->ctx, 1);
	}
	return -1;
}

/* one IVS command: refused while one is in progress (start set, done clear) */
static inline int fnp6x_seq_ivscmd(const struct fnp6x_seq_io *io, struct fnp6x_seq_status *st,
				   u32 word)
{
	u32 rb = io->rd(io->ctx, NP6X_DBG_IVR_CMD);

	st->reads++;
	if ((rb & NP6X_DBG_IVR_START) && !(rb & NP6X_DBG_IVR_DONE))
		return fnp6x_seq_stop(st, NP6X_SEQ_E_BUSY, NP6X_DBG_IVR_CMD, word, rb, 0);
	io->wr(io->ctx, NP6X_DBG_IVR_CMD, word);
	st->writes++;
	if (!(word & NP6X_DBG_IVR_START))
		return 0;
	if (fnp6x_seq_ivs_done(io, st, &rb))
		return fnp6x_seq_stop(st, NP6X_SEQ_E_IVS, NP6X_DBG_IVR_CMD, word, rb, 0);
	return 0;
}

static inline int fnp6x_seq_exec(const struct fnp6x_seq_io *io, struct fnp6x_seq_status *st,
				 const struct fnp6x_seq_cmd *c)
{
	static const u32 zero[4];
	const u32 *a = c->a;
	u32 b, v = 0, i;

	switch (c->op) {
	case NP6X_SEQ_W:
		return fnp6x_seq_wr(io, st, "w", a[0],
				    io->map ? io->map(io->ctx, a[0], a[1]) : a[1], 0, 0, 0);
	case NP6X_SEQ_WI:
		return fnp6x_seq_wr(io, st, "wi", a[0], a[1], a[2], 0, 0);
	case NP6X_SEQ_WM:
		b = io->rd(io->ctx, a[0]);
		st->reads++;
		v = (b & ~a[1]) | (a[2] & a[1]);
		return fnp6x_seq_wr(io, st, "wm", a[0], v, ~a[1], 1, b);
	case NP6X_SEQ_WMI:
		b = io->rd(io->ctx, a[0]);
		st->reads++;
		v = (b & ~a[1]) | (a[2] & a[1]);
		return fnp6x_seq_wr(io, st, "wmi", a[0], v, ~a[1] | a[3], 1, b);
	case NP6X_SEQ_R:
		v = io->rd(io->ctx, a[0]);
		st->reads++;
		if (io->log)
			io->log(io->ctx, st->line, "r", a[0], v, v, v);
		return 0;
	case NP6X_SEQ_POLL:
		for (i = 0; i < a[3]; i++) {
			v = io->rd(io->ctx, a[0]);
			st->reads++;
			if ((v & a[1]) == a[2])
				return 0;
			io->delay(io->ctx, 1);
		}
		return fnp6x_seq_stop(st, NP6X_SEQ_E_POLL, a[0], a[2], v & a[1], 0);
	case NP6X_SEQ_DELAY:
		io->delay(io->ctx, a[0]);
		return 0;
	case NP6X_SEQ_FILL: {
		int r = 0;

		for (i = 0; i < a[1] && !r; i++)
			r = fnp6x_seq_wr(io, st, "fill", a[0] + i * a[2], a[3], 0, 0, 0);
		if (io->log)
			io->log(io->ctx, st->line, "fillsum", a[0], a[1], a[3], a[2]);
		return r;
	}
	case NP6X_SEQ_TZ:
		return fnp6x_seq_tbl(io, st, a[0], c->n > 3 ? a[3] : 0, a[1], a[2], zero, 4);
	case NP6X_SEQ_TF:
		return fnp6x_seq_tbl(io, st, a[0], a[1], a[2], a[3], a + 4, c->n - 4);
	case NP6X_SEQ_TW:
		return fnp6x_seq_tbl(io, st, a[0], a[1], 1, a[2], a + 3, c->n - 3);
	case NP6X_SEQ_TWMAC: {
		u8 mac[6];
		u32 d[4];

		if (!io->port_mac || io->port_mac(io->ctx, a[3], mac))
			return fnp6x_seq_stop(st, NP6X_SEQ_E_RANGE, a[0], a[1], 0, 0);
		d[0] = mac[0] | mac[1] << 8 | mac[2] << 16 | (u32)mac[3] << 24;
		d[1] = mac[4] | mac[5] << 8;
		d[2] = d[3] = 0;
		if (a[0] == NP6X_DBG_T_PORTCFG_C)
			d[1] |= (u32)(a[3] << 2 | 1) << 16;	/* sublink_id 54:48 = mac_port<<2|1 */
		else
			d[1] |= NP6X_DBG_PLIF_MACFL;		/* 0x00070000, bits 50:48 */
		return fnp6x_seq_tbl(io, st, a[0], a[1], 1, a[2], d, 4);
	}
	case NP6X_SEQ_IVSCMD:
		if (c->n == 3 &&
		    (fnp6x_seq_wr(io, st, "ivscmd", NP6X_DBG_IVR_DATI0, a[1], 0, 0, 0) ||
		     fnp6x_seq_wr(io, st, "ivscmd", NP6X_DBG_IVR_DATI1, a[2], 0, 0, 0)))
			return -1;
		return fnp6x_seq_ivscmd(io, st, a[0]);
	case NP6X_SEQ_IVSFLUSH:
		v = c->n ? a[0] : NP6X_DBG_IVR_FLUSH_N;
		if (fnp6x_seq_wr(io, st, "ivsflush", NP6X_DBG_IVR_DATI0, 0, 0, 0, 0) ||
		    fnp6x_seq_wr(io, st, "ivsflush", NP6X_DBG_IVR_DATI1, 0, 0, 0, 0))
			return -1;
		for (i = 0; i < v; i++) {
			if (fnp6x_seq_ivscmd(io, st, fnp6x_dbg_ivr_word(i)))
				return -1;
			if (io->resched && !((i + 1) & 0xff))
				io->resched(io->ctx);
		}
		/* the last word without start: done, hit, hit_idx are the NP's (bits 17..31) */
		return fnp6x_seq_wr(io, st, "ivsflush", NP6X_DBG_IVR_CMD,
				    fnp6x_dbg_ivr_word(v - 1) & ~(u32)NP6X_DBG_IVR_START,
				    (u32)GENMASK(31, 17), 0, 0);
	case NP6X_SEQ_RXEN:
		if (!io->rx_enable)
			return 0;	/* marker: the caller stops */
		if (io->rx_enable(io->ctx, st))
			return st->state == NP6X_SEQ_ST_FAILED ? -1 :
			       fnp6x_seq_stop(st, NP6X_SEQ_E_RXEN, 0, 0, 0, 0);
		return 0;
	default:
		return 0;
	}
}

/* the line of <buf> starting at <pos>: its length, <next> = start of the next one */
static inline unsigned int fnp6x_seq_line(const char *buf, unsigned long len, unsigned long pos,
					  unsigned long *next)
{
	unsigned long e = pos;

	while (e < len && buf[e] != '\n' && buf[e])
		e++;
	*next = e < len ? e + 1 : e;
	return (unsigned int)(e - pos > 0xffff ? 0xffff : e - pos);
}

static inline void fnp6x_seq_keep(struct fnp6x_seq_status *st, const char *s, unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n && i < NP6X_SEQ_TEXT - 1; i++)
		st->text[i] = (s[i] >= 0x20 && s[i] < 0x7f) ? s[i] : '?';
	st->text[i] = 0;
}

/*
 * Pass 1 over buf[from..len): every line parsed and checked, nothing
 * accessed. With <marker> (probe), a second rx_enable is an error.
 * Returns 0 or -1 (st: failed, err and line set).
 */
static inline int fnp6x_seq_validate(const struct fnp6x_layout *l, struct fnp6x_seq_status *st,
				     const char *buf, unsigned long len, unsigned long from,
				     int marker)
{
	struct fnp6x_seq_cmd c;
	unsigned long pos = from, next;
	unsigned int n, line = 0, rxen = 0;
	int e;

	if (len > NP6X_SEQ_SIZE_MAX)
		return fnp6x_seq_stop(st, NP6X_SEQ_E_SIZE, 0, NP6X_SEQ_SIZE_MAX, (u32)len, 0);
	while (pos < len) {
		n = fnp6x_seq_line(buf, len, pos, &next);
		line++;
		e = fnp6x_seq_parse(buf + pos, n, &c);
		if (!e)
			e = fnp6x_seq_check(l, &c);
		if (!e && c.op == NP6X_SEQ_RXEN && marker && rxen++)
			e = NP6X_SEQ_E_AFTER;
		if (e) {
			st->line = line;
			fnp6x_seq_keep(st, buf + pos, n);
			return fnp6x_seq_stop(st, e, 0, 0, 0, 0);
		}
		pos = next;
	}
	st->lines = line;
	return 0;
}

/*
 * A run over buf[from..len): validated whole first, then executed line by
 * line. With io->rx_enable NULL (probe), the run stops after the rx_enable
 * marker, st->state NP6X_SEQ_ST_RXEN and st->resume the byte after it.
 * <line0>: lines before <from> (numbering of a resumed run).
 * Returns 0 (ok or stopped at the marker) or -1 (st->state failed).
 */
static inline int fnp6x_seq_run(const struct fnp6x_layout *l, const struct fnp6x_seq_io *io,
				struct fnp6x_seq_status *st, const char *buf, unsigned long len,
				unsigned long from, unsigned int line0)
{
	struct fnp6x_seq_cmd c;
	unsigned long pos = from, next;
	unsigned int n;

	memset(st, 0, sizeof(*st));
	if (fnp6x_seq_validate(l, st, buf, len, from, !io->rx_enable)) {
		st->line += line0;
		return -1;
	}
	st->line = line0;
	while (pos < len) {
		n = fnp6x_seq_line(buf, len, pos, &next);
		st->line++;
		fnp6x_seq_parse(buf + pos, n, &c);
		if (c.op != NP6X_SEQ_NOP) {
			if (fnp6x_seq_exec(io, st, &c)) {
				fnp6x_seq_keep(st, buf + pos, n);
				return -1;
			}
			st->cmds++;
			if (c.op == NP6X_SEQ_RXEN && !io->rx_enable) {
				st->state = NP6X_SEQ_ST_RXEN;
				st->resume = next;
				return 0;
			}
		}
		pos = next;
	}
	st->state = NP6X_SEQ_ST_OK;
	return 0;
}

/*
 * hwinit at probe: the driver's own stage D (tbl_init) is played
 * instead of the sequence when the file is missing or the run failed, so
 * that the network comes up as without hwinit. 1: fall back.
 */
static inline int fnp6x_seq_hwinit_fallback(int have_file, const struct fnp6x_seq_status *st)
{
	if (!have_file)
		return 1;
	return st->state != NP6X_SEQ_ST_OK && st->state != NP6X_SEQ_ST_RXEN;
}

/*
 * Gate of the generic sequence writers (debugfs seq, the sequence lines of
 * npdbg_cmd): (every lower level and 0
 * refused) and no NP fault. hwinit at probe is opened by the image
 * (module parameter), not by this gate.
 */
static inline int fnp6x_seq_env_ok(unsigned int env, int hw_fault)
{
	return env == NP6X_DBG_LVL_ANY && !hw_fault;
}

/*
 * The report of a run (debugfs seq_status, one line per run, then the
 * line of the stop): "seq <who> state <idle|ok|failed|rxen> lines <n>
 * line <l> cmds <c> writes <w> entries <e> reads <r> err <code> off <x>
 * want <x> got <x> masked <0|1>", then "seq <who> stop <text>" when
 * failed ("<error name>: <line>"). Same text in the module and the harness.
 */
static inline int fnp6x_seq_fmt(char *b, unsigned long n, const char *who,
				const struct fnp6x_seq_status *st)
{
	int k = snprintf(b, n,
			 "seq %s state %s lines %u line %u cmds %u writes %u entries %u reads %u err %d off %#x want %#x got %#x masked %d\n",
			 who, fnp6x_seq_st_name[st->state & 3], st->lines, st->line, st->cmds,
			 st->writes, st->entries, st->reads, st->err, st->off, st->want, st->got,
			 st->masked);

	if (st->state == NP6X_SEQ_ST_FAILED && k > 0 && (unsigned long)k < n)
		k += snprintf(b + k, n - k, "seq %s stop %s: %s\n", who,
			      fnp6x_seq_err_name[st->err >= 0 && st->err < NP6X_SEQ_E_NR ? st->err : 0],
			      st->text);
	return k;
}

/*
 * One line of np6xlite-snap.map (debugfs snap): "r <bloc/reg> <off>" or
 * "t <bloc/table> <ctrl> <rows>", "#" comment. 0 = entry, -1 = blank or
 * comment, NP6X_SEQ_E_* = refused (bad form, address outside the window,
 * rows above NP6X_SEQ_TBL_MAX). <mac>: the table may hold a MAC address
 * (name containing "mac", otrunk/portcfg, iswp/ent: the IVS MAC table, as
 * fnp6x_dbg_tstop2): bits 47:0 masked.
 */
#define NP6X_SNAP_KEY	64

struct fnp6x_snap_ent {
	char key[NP6X_SNAP_KEY];
	u32 off, rows;
	int mac;
};

static inline int fnp6x_snap_parse(const struct fnp6x_layout *l, const char *s, unsigned int len,
				   struct fnp6x_snap_ent *e)
{
	unsigned int i = 0, w[4], wl[4], n = 0, k;
	u32 v;

	if (len > NP6X_SEQ_LINE_MAX)
		return NP6X_SEQ_E_LONG;
	for (k = 0; k < len && s[k] != '#'; k++)
		;
	len = k;
	while (i < len && n < 4) {
		while (i < len && fnp6x_seq_blank(s[i]))
			i++;
		if (i == len)
			break;
		w[n] = i;
		while (i < len && !fnp6x_seq_blank(s[i]))
			i++;
		wl[n] = i - w[n];
		n++;
	}
	while (i < len && fnp6x_seq_blank(s[i]))
		i++;
	if (!n)
		return -1;
	if (i < len || wl[0] != 1 || (s[w[0]] != 'r' && s[w[0]] != 't') ||
	    n != (s[w[0]] == 'r' ? 3u : 4u) || wl[1] >= NP6X_SNAP_KEY)
		return NP6X_SEQ_E_ARGS;
	for (k = 0; k < wl[1]; k++) {
		char c = s[w[1] + k];

		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '/' ||
		      c == '[' || c == ']'))
			return NP6X_SEQ_E_ARGS;
	}
	memcpy(e->key, s + w[1], wl[1]);
	e->key[wl[1]] = 0;
	if (fnp6x_seq_num(s + w[2], wl[2], &e->off))
		return NP6X_SEQ_E_NUM;
	e->rows = 0;
	if (n == 4) {
		if (fnp6x_seq_num(s + w[3], wl[3], &v))
			return NP6X_SEQ_E_NUM;
		if (!v || v > NP6X_SEQ_TBL_MAX)
			return NP6X_SEQ_E_RANGE;
		e->rows = v;
		if (!fnp6x_seq_qwa_ok(l, e->off))
			return NP6X_SEQ_E_WINDOW;
	} else if (fnp6x_dbg_excluded(l, e->off)) {
		return NP6X_SEQ_E_WINDOW;
	}
	e->mac = !!strstr(e->key, "mac") || !strcmp(e->key, "otrunk/portcfg") ||
		 !strcmp(e->key, "iswp/ent");
	return 0;
}

/* entry words of a table that may hold a MAC address: bits 47:0 read as zero */
static inline void fnp6x_snap_mask(const struct fnp6x_snap_ent *e, u32 *d)
{
	if (e->mac) {
		d[0] = 0;
		d[1] &= 0xffff0000;
	}
}

/* reads of a snap, given by the caller (module or harness); nothing is written */
struct fnp6x_snap_io {
	void *ctx;
	u32 (*rd)(void *ctx, u32 off);
	int (*qwa_rd)(void *ctx, u32 ctrl, u32 idx, u32 *d);	/* four words; non-zero: busy */
	void (*out)(void *ctx, const char *s);
	void (*resched)(void *ctx);
};

struct fnp6x_snap_count {
	unsigned int regs, tbls, ents, bad, busy;
};

/*
 * One snap over the map <map> (np6xlite-snap.map): "bloc/reg = 0x<val>
 * (0x<off>)" per register, "bloc/table/ent_<i>/qwa/data{l,h,x,y} =
 * 0x<w>" per entry non-zero after the MAC mask (the lines tools/np-diff.py
 * --ours reads), "# snap: ..." for a refused line, a busy table and the
 * summary. Every address passed fnp6x_snap_parse (window guard) first.
 * A QWA read writes the index into the table's ctrl word: the tables are
 * read only with <tables> (fnp6x_seq_env_ok), else one
 * "# snap: <table> not read" line each.
 */
static inline void fnp6x_snap_run(const struct fnp6x_layout *l, const struct fnp6x_snap_io *io,
				  const char *map, unsigned long len, int tables,
				  struct fnp6x_snap_count *cnt)
{
	static const char *const wn[4] = { "datal", "datah", "datax", "datay" };
	char b[NP6X_SNAP_KEY + 64];
	unsigned long pos = 0, next;
	struct fnp6x_snap_ent e;
	unsigned int n, i, line = 0;
	u32 idx, d[4];
	int ret;

	memset(cnt, 0, sizeof(*cnt));
	while (pos < len) {
		n = fnp6x_seq_line(map, len, pos, &next);
		line++;
		ret = fnp6x_snap_parse(l, map + pos, n, &e);
		pos = next;
		if (ret < 0)
			continue;
		if (ret > 0) {
			cnt->bad++;
			snprintf(b, sizeof(b), "# snap: line %u refused (%s)\n", line,
				 fnp6x_seq_err_name[ret < NP6X_SEQ_E_NR ? ret : 0]);
			io->out(io->ctx, b);
			continue;
		}
		if (!e.rows) {
			snprintf(b, sizeof(b), "%s = 0x%08x (0x%05x)\n", e.key, io->rd(io->ctx, e.off),
				 e.off);
			io->out(io->ctx, b);
			cnt->regs++;
			continue;
		}
		if (!tables) {
			snprintf(b, sizeof(b), "# snap: %s not read (needed)\n", e.key);
			io->out(io->ctx, b);
			continue;
		}
		cnt->tbls++;
		for (idx = 0; idx < e.rows; idx++) {
			if (io->qwa_rd(io->ctx, e.off, idx, d)) {
				cnt->busy++;
				snprintf(b, sizeof(b), "# snap: %s[%u] busy, table stopped\n", e.key, idx);
				io->out(io->ctx, b);
				break;
			}
			fnp6x_snap_mask(&e, d);
			if (io->resched && !((idx + 1) & 0xff))
				io->resched(io->ctx);
			if (!(d[0] | d[1] | d[2] | d[3]))
				continue;
			cnt->ents++;
			for (i = 0; i < 4; i++) {
				snprintf(b, sizeof(b), "%s/ent_%u/qwa/%s = 0x%08x\n", e.key, idx, wn[i], d[i]);
				io->out(io->ctx, b);
			}
		}
	}
	snprintf(b, sizeof(b), "# snap: %u registers, %u tables, %u non-zero entries, %u lines refused\n",
		 cnt->regs, cnt->tbls, cnt->ents, cnt->bad);
	io->out(io->ctx, b);
}

#endif /* NP6XLITE_DBG_SEQ_H */
