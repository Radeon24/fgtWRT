// SPDX-License-Identifier: GPL-2.0-only
/*
 * np6xlite-devlink.c — devlink instance of the NP6XLite
 *: host protection engine (HPE) and
 * fp-anomaly checks as packet traps, trap groups, trap policers and one
 * parameter. Documented in np6xlite-devlink.rst.
 *
 * Nothing is written when the instance is created or removed (the HPE
 * block is initialised by the core before, np6xlite-hpe.h). Writes:
 *   - devlink trap set... action trap|drop on an fp-anomaly trap: the action
 *     bit (16 + i) of its word, read-modify-write through the core's armed
 *     guard (fnp6x_fpa_wr_allowed), read back; only the checks on at probe
 *     are registered (their enable bit is never changed);
 * - when the core initialised the HPE (hw.hpe): devlink trap
 *     policer set... policer 1..12 rate R: the entries of hpe_tscfg of that
 * type (FortiOS's encoding), each read
 *     back, then pkt_cred and trtmov; burst fixed (pri-type-max for the
 *     TCP/UDP types, 0 for the others), rate 1000..10^9 (FortiOS's filter);
 *     the rate is the total over the host queues of the HPE unless the
 *     core asks for the stock meaning (each queue, np6xlite-hpe.h);
 *     devlink dev param set... hpe_shaper true|false: shaper on / off
 *     (default false, fail-open). Without hw.hpe (hpe_init=0,
 * init failed): read only as.
 * The counters read are DCE0 DROP_TPE_HPE (index 96) and DCE2 index 150,
 * through the core's single reader (hifdrop_lock; the hardware clears an
 * entry when read), shown summed on policer 13.
 */
#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <net/devlink.h>

#include "np6xlite-devlink.h"

/* trap identifiers: driver specific, above the generic ones */
#define FNP6X_DL_TRAP_HPE(t)	(DEVLINK_TRAP_GENERIC_ID_MAX + 1 + (t))
#define FNP6X_DL_TRAP_FPA(n)	(DEVLINK_TRAP_GENERIC_ID_MAX + 1 + NP6X_HPE_NTYPES + (n))
/* group identifiers: one per HPE type, then fp_anomaly */
#define FNP6X_DL_GRP_HPE(t)	(DEVLINK_TRAP_GROUP_GENERIC_ID_MAX + 1 + (t))
#define FNP6X_DL_GRP_FPA	(DEVLINK_TRAP_GROUP_GENERIC_ID_MAX + 1 + NP6X_HPE_NTYPES)
/* policers: 1..12 = HPE types, 13 = pri-type-max (carries the HPE drops) */
#define FNP6X_DL_POL_PRI	(NP6X_HPE_NTYPES + 1)
#define FNP6X_DL_PARAM_HPE_SHAPER	(DEVLINK_PARAM_GENERIC_ID_MAX + 1)

#define FNP6X_DL_NTRAPS		(NP6X_HPE_NTYPES + NP6X_FPA_NTRAPS)

/*
 * HPE types in FortiOS's order (diagnose npu np6xlite hpe = type index of
 * the hardware). Thresholds: those the probe programs (fnp6x_hpe_rate_def:
 * 600 000 pps types 0-4, 10 and 11 (arp, l2_others), 200 000 types 5-9),
 * burst = CFG-max - CFG-min
 * (fnp6x_hpe_burst: pri-type-max for types 0-4, 0 for 5-11).
 */
static const char *const fnp6x_dl_hpe[NP6X_HPE_NTYPES] = {
	"hpe_tcpsyn", "hpe_tcpsyn_ack", "hpe_tcpfin_rst", "hpe_tcp_others", "hpe_udp",
	"hpe_icmp", "hpe_sctp", "hpe_esp", "hpe_ip_frag", "hpe_ip_others", "hpe_arp",
	"hpe_l2_others",
};

/* fp-anomaly trap names: word, then bit (meanings known so far:.rst) */
#define FNP6X_FPA_NAMES(w)							\
	"fpa_" w "_b00", "fpa_" w "_b01", "fpa_" w "_b02", "fpa_" w "_b03",	\
	"fpa_" w "_b04", "fpa_" w "_b05", "fpa_" w "_b06", "fpa_" w "_b07",	\
	"fpa_" w "_b08", "fpa_" w "_b09", "fpa_" w "_b10", "fpa_" w "_b11",	\
	"fpa_" w "_b12", "fpa_" w "_b13", "fpa_" w "_b14", "fpa_" w "_b15"
static const char *const fnp6x_dl_fpa_names[NP6X_FPA_NTRAPS] = {
	FNP6X_FPA_NAMES("l3v4"), FNP6X_FPA_NAMES("l3v6"), FNP6X_FPA_NAMES("l4"),
};

struct fnp6x_dl {
	struct devlink *devlink;
	struct fnp6x_dl_hw hw;
	bool closing;		/* removal: the core's "disable" of each trap writes nothing */
	u32 rate[NP6X_HPE_NTYPES];	/* thresholds programmed (put back on a failed set) */
	unsigned int ntraps;
	struct devlink_trap traps[FNP6X_DL_NTRAPS];
	struct devlink_trap_group groups[NP6X_HPE_NTYPES + 1];
	struct devlink_trap_policer policers[NP6X_HPE_NTYPES + 1];
};

struct fnp6x_dl_priv {
	struct fnp6x_dl *dl;
};

static struct fnp6x_dl *fnp6x_dl_of(struct devlink *devlink)
{
	return ((struct fnp6x_dl_priv *)devlink_priv(devlink))->dl;
}

/* fp-anomaly trap <id> -> word and bit; -1 for an HPE trap */
static int fnp6x_dl_fpa_of(u16 id, unsigned int *w, unsigned int *bit)
{
	unsigned int n;

	if (id < FNP6X_DL_TRAP_FPA(0) || id >= FNP6X_DL_TRAP_FPA(NP6X_FPA_NTRAPS))
		return -1;
	n = id - FNP6X_DL_TRAP_FPA(0);
	*w = n / NP6X_FPA_NBITS;
	*bit = n % NP6X_FPA_NBITS;
	return 0;
}

static int fnp6x_dl_trap_init(struct devlink *devlink, const struct devlink_trap *trap,
			      void *trap_ctx)
{
	return 0;	/* nothing written: the action shown is the one read at probe */
}

static int fnp6x_dl_trap_action_set(struct devlink *devlink, const struct devlink_trap *trap,
				    enum devlink_trap_action action,
				    struct netlink_ext_ack *extack)
{
	struct fnp6x_dl *dl = fnp6x_dl_of(devlink);
	unsigned int w, bit;
	u32 old, val;
	int ret;

	if (dl->closing)	/* devl_traps_unregister: leave the hardware as it is */
		return 0;
	if (fnp6x_dl_fpa_of(trap->id, &w, &bit)) {
		/* HPE: control traps, always trapped to the host */
		if (action == DEVLINK_TRAP_ACTION_TRAP)
			return 0;
		NL_SET_ERR_MSG(extack, "HPE traps are always trapped to the host");
		return -EOPNOTSUPP;
	}
	if (action != DEVLINK_TRAP_ACTION_TRAP && action != DEVLINK_TRAP_ACTION_DROP) {
		NL_SET_ERR_MSG(extack, "fp-anomaly checks: trap or drop only");
		return -EOPNOTSUPP;
	}
	if (!fnp6x_fpa_on(dl->hw.fpa_boot[w], bit)) {	/* never registered */
		NL_SET_ERR_MSG(extack, "fp-anomaly check off at probe");
		return -EOPNOTSUPP;
	}
	old = dl->hw.rd(dl->hw.ctx, fnp6x_fpa_off(w));
	val = fnp6x_fpa_set(old, bit, action == DEVLINK_TRAP_ACTION_DROP);
	if (val == old)
		return 0;
	ret = dl->hw.fpa_wr(dl->hw.ctx, fnp6x_fpa_off(w), val);
	if (ret)
		NL_SET_ERR_MSG(extack, "fp-anomaly word: write refused or not read back");
	return ret;
}

static int fnp6x_dl_policer_counter_get(struct devlink *devlink,
					const struct devlink_trap_policer *policer,
					u64 *p_drops)
{
	struct fnp6x_dl *dl = fnp6x_dl_of(devlink);

	/*
	 * Never an error (an error here aborts the netlink dump): the hardware
	 * counts the HPE drops for all types together (DCE0 entry 96 and DCE2
	 * entry 150, summed), shown on policer 13 only; the per-type policers
	 * show 0 (no counter per type).
	 */
	*p_drops = policer->id == FNP6X_DL_POL_PRI ? dl->hw.hpe_drops(dl->hw.ctx): 0;
	return 0;
}

/*
 * threshold of one HPE type (the core has checked rate and burst
 * against the policer's limits: 1000..10^9, burst fixed). Policer 13
 * (pri-type-max) is fixed. A failed write puts the previous threshold back.
 */
static int fnp6x_dl_policer_set(struct devlink *devlink, const struct devlink_trap_policer *policer,
				u64 rate, u64 burst, struct netlink_ext_ack *extack)
{
	struct fnp6x_dl *dl = fnp6x_dl_of(devlink);
	unsigned int t = policer->id - 1;
	int ret;

	if (!dl->hw.hpe) {
		NL_SET_ERR_MSG(extack, "HPE not initialised at probe: thresholds read only");
		return -EOPNOTSUPP;
	}
	if (policer->id == FNP6X_DL_POL_PRI) {
		if (rate == NP6X_HPE_PRI_TYPE_MAX && burst == NP6X_HPE_PRI_TYPE_MAX)
			return 0;
		NL_SET_ERR_MSG(extack, "pri-type-max is fixed (200000)");
		return -EOPNOTSUPP;
	}
	if (t >= NP6X_HPE_NTYPES || rate < NP6X_HPE_RATE_MIN || rate > NP6X_HPE_RATE_MAX ||
	    burst != fnp6x_hpe_burst(t)) {
		NL_SET_ERR_MSG(extack, "HPE threshold: rate 1000..1000000000, burst fixed by the type");
		return -EINVAL;
	}
	/* same value, written with the same meaning: nothing to do */
	if (rate == dl->rate[t] && (!dl->hw.hpe->prog ||
	    dl->hw.hpe->prog->nring[t] == fnp6x_hpe_nring(dl->hw.hpe)))
		return 0;
	ret = fnp6x_hpe_rate_set(dl->hw.hpe, t, (u32)rate);
	if (ret) {
		fnp6x_hpe_rate_set(dl->hw.hpe, t, dl->rate[t]);
		NL_SET_ERR_MSG(extack, "HPE threshold: write refused or not read back");
		return ret;
	}
	dl->rate[t] = (u32)rate;
	return 0;
}

static const struct devlink_ops fnp6x_dl_ops = {
	.trap_init = fnp6x_dl_trap_init,
	.trap_action_set = fnp6x_dl_trap_action_set,
	.trap_policer_set = fnp6x_dl_policer_set,
	.trap_policer_counter_get = fnp6x_dl_policer_counter_get,
	/* no trap_group_set: -EOPNOTSUPP from the core */
};

/*
 * shaper on = ts_ena read in shp_ctrl and the driver's HPE on flag
 * (no NP register holds it); without the
 * HPE initialised by this driver, ts_ena alone.
 */
static int fnp6x_dl_shaper_on(const struct fnp6x_dl *dl, u32 shp)
{
	const struct fnp6x_hpe_io *io = dl->hw.hpe;

	return io && io->on ? fnp6x_hpe_on(shp, *io->on) : !!(shp & NP6X_HPE_TS_ENA);
}

static int fnp6x_dl_shaper_get(struct devlink *devlink, u32 id,
			       struct devlink_param_gset_ctx *ctx)
{
	struct fnp6x_dl *dl = fnp6x_dl_of(devlink);

	ctx->val.vbool = fnp6x_dl_shaper_on(dl, dl->hw.rd(dl->hw.ctx, NP6X_HPE_SHP_CTRL));
	return 0;
}

static int fnp6x_dl_shaper_validate(struct devlink *devlink, u32 id,
				    union devlink_param_value val,
				    struct netlink_ext_ack *extack)
{
	if (val.vbool && !fnp6x_dl_of(devlink)->hw.hpe) {
		NL_SET_ERR_MSG(extack, "HPE shaper: HPE not initialised at probe (thresholds table not programmed)");
		return -EOPNOTSUPP;
	}
	return 0;
}

/*
 * true = shaper on (a failure turns it off again),
 * false = shaper off when any enable bit is set (else nothing written).
 * Without hw.hpe: false while off accepted, anything else refused.
 */
static int fnp6x_dl_shaper_set(struct devlink *devlink, u32 id,
			       struct devlink_param_gset_ctx *ctx,
			       struct netlink_ext_ack *extack)
{
	struct fnp6x_dl *dl = fnp6x_dl_of(devlink);
	u32 shp = dl->hw.rd(dl->hw.ctx, NP6X_HPE_SHP_CTRL);
	u32 ref = dl->hw.rd(dl->hw.ctx, NP6X_HPE_REF_CTRL);
	int ret;

	if (!dl->hw.hpe) {
		if (!ctx->val.vbool && !fnp6x_dl_shaper_on(dl, shp))
			return 0;
		NL_SET_ERR_MSG(extack, "HPE shaper: not driven by this driver");
		return -EOPNOTSUPP;
	}
	if (!ctx->val.vbool) {
		if (!fnp6x_hpe_any(shp, ref))
			return 0;
		ret = fnp6x_hpe_ts_disable(dl->hw.hpe);
		if (ret)
			NL_SET_ERR_MSG(extack, "HPE shaper: turning off refused or not read back");
		return ret;
	}
	if (fnp6x_dl_shaper_on(dl, shp) && (ref & NP6X_HPE_REF_ON))
		return 0;
	if (dl->hw.hpe->pre_on) {
		ret = dl->hw.hpe->pre_on(dl->hw.hpe->ctx);
		if (ret) {
			NL_SET_ERR_MSG(extack, "HPE shaper: test switches not applied or not read back, left off");
			return ret;
		}
	}
	ret = fnp6x_hpe_ts_enable(dl->hw.hpe);
	if (ret) {
		fnp6x_hpe_ts_disable(dl->hw.hpe);
		NL_SET_ERR_MSG(extack, "HPE shaper: turning on refused or not read back, turned off");
	}
	return ret;
}

static const struct devlink_param fnp6x_dl_params[] = {
	DEVLINK_PARAM_DRIVER(FNP6X_DL_PARAM_HPE_SHAPER, "hpe_shaper", DEVLINK_PARAM_TYPE_BOOL,
			     BIT(DEVLINK_PARAM_CMODE_RUNTIME), fnp6x_dl_shaper_get,
			     fnp6x_dl_shaper_set, fnp6x_dl_shaper_validate),
};

/* tables of the instance: HPE traps always, fp-anomaly traps of the checks on at probe */
static void fnp6x_dl_tables(struct fnp6x_dl *dl)
{
	unsigned int t, w, bit, n = 0;

	for (t = 0; t < NP6X_HPE_NTYPES; t++) {
		u32 r = fnp6x_hpe_rate_def(t), b = fnp6x_hpe_burst(t);
		/* settable (FortiOS's filter) once the core programmed the table, else fixed */
		u32 lo = dl->hw.hpe ? NP6X_HPE_RATE_MIN : r, hi = dl->hw.hpe ? NP6X_HPE_RATE_MAX : r;

		dl->rate[t] = r;
		dl->policers[t] = (struct devlink_trap_policer)
			DEVLINK_TRAP_POLICER(t + 1, r, b, hi, lo, b, b);
		dl->groups[t] = (struct devlink_trap_group) {
			.name = fnp6x_dl_hpe[t], .id = FNP6X_DL_GRP_HPE(t),
			.generic = false, .init_policer_id = t + 1,
		};
		dl->traps[n++] = (struct devlink_trap)
			DEVLINK_TRAP_DRIVER(CONTROL, TRAP, FNP6X_DL_TRAP_HPE(t),
					    fnp6x_dl_hpe[t], FNP6X_DL_GRP_HPE(t), 0);
	}
	dl->policers[NP6X_HPE_NTYPES] = (struct devlink_trap_policer)
		DEVLINK_TRAP_POLICER(FNP6X_DL_POL_PRI, NP6X_HPE_PRI_TYPE_MAX, NP6X_HPE_PRI_TYPE_MAX,
				     NP6X_HPE_PRI_TYPE_MAX, NP6X_HPE_PRI_TYPE_MAX,
				     NP6X_HPE_PRI_TYPE_MAX, NP6X_HPE_PRI_TYPE_MAX);
	dl->groups[NP6X_HPE_NTYPES] = (struct devlink_trap_group) {
		.name = "fp_anomaly", .id = FNP6X_DL_GRP_FPA, .generic = false,
		.init_policer_id = 0,
	};
	for (w = 0; w < NP6X_FPA_NW; w++)
		for (bit = 0; bit < NP6X_FPA_NBITS; bit++) {
			u32 v = dl->hw.fpa_boot[w];
			unsigned int k = w * NP6X_FPA_NBITS + bit;

			if (!fnp6x_fpa_on(v, bit))
				continue;
			dl->traps[n] = (struct devlink_trap) {
				.type = DEVLINK_TRAP_TYPE_DROP,
				.init_action = fnp6x_fpa_drop(v, bit) ? DEVLINK_TRAP_ACTION_DROP :
									DEVLINK_TRAP_ACTION_TRAP,
				.generic = false, .id = FNP6X_DL_TRAP_FPA(k),
				.name = fnp6x_dl_fpa_names[k], .init_group_id = FNP6X_DL_GRP_FPA,
			};
			n++;
		}
	dl->ntraps = n;
}

struct fnp6x_dl *fnp6x_dl_create(const struct fnp6x_dl_hw *hw)
{
	struct devlink *devlink;
	struct fnp6x_dl *dl;
	int ret;

	if (!hw || !hw->dev || !hw->rd || !hw->fpa_wr || !hw->hpe_drops || !hw->fpa_boot)
		return ERR_PTR(-EINVAL);
	dl = kzalloc(sizeof(*dl), GFP_KERNEL);
	if (!dl)
		return ERR_PTR(-ENOMEM);
	dl->hw = *hw;
	fnp6x_dl_tables(dl);
	devlink = devlink_alloc(&fnp6x_dl_ops, sizeof(struct fnp6x_dl_priv), hw->dev);
	if (!devlink) {
		kfree(dl);
		return ERR_PTR(-ENOMEM);
	}
	((struct fnp6x_dl_priv *)devlink_priv(devlink))->dl = dl;
	dl->devlink = devlink;

	devl_lock(devlink);
	ret = devl_trap_policers_register(devlink, dl->policers, ARRAY_SIZE(dl->policers));
	if (ret)
		goto err_unlock;
	ret = devl_trap_groups_register(devlink, dl->groups, ARRAY_SIZE(dl->groups));
	if (ret)
		goto err_policers;
	ret = devl_traps_register(devlink, dl->traps, dl->ntraps, dl);
	if (ret)
		goto err_groups;
	ret = devl_params_register(devlink, fnp6x_dl_params, ARRAY_SIZE(fnp6x_dl_params));
	if (ret)
		goto err_traps;
	ret = devl_register(devlink);
	if (ret)
		goto err_params;
	devl_unlock(devlink);
	dev_info(hw->dev, "devlink: %u traps (%u fp-anomaly), %zu policers, %s\n",
		 dl->ntraps, dl->ntraps - NP6X_HPE_NTYPES, ARRAY_SIZE(dl->policers),
		 hw->hpe ? "HPE thresholds settable, hpe_shaper off" : "HPE read only");
	return dl;

err_params:
	devl_params_unregister(devlink, fnp6x_dl_params, ARRAY_SIZE(fnp6x_dl_params));
err_traps:
	dl->closing = true;
	devl_traps_unregister(devlink, dl->traps, dl->ntraps);
err_groups:
	devl_trap_groups_unregister(devlink, dl->groups, ARRAY_SIZE(dl->groups));
err_policers:
	devl_trap_policers_unregister(devlink, dl->policers, ARRAY_SIZE(dl->policers));
err_unlock:
	devl_unlock(devlink);
	devlink_free(devlink);
	kfree(dl);
	return ERR_PTR(ret);
}

void fnp6x_dl_destroy(struct fnp6x_dl *dl)
{
	struct devlink *devlink;

	if (IS_ERR_OR_NULL(dl))
		return;
	devlink = dl->devlink;
	dl->closing = true;	/* before the traps go: their "disable" writes nothing */
	devl_lock(devlink);
	devl_unregister(devlink);
	devl_params_unregister(devlink, fnp6x_dl_params, ARRAY_SIZE(fnp6x_dl_params));
	devl_traps_unregister(devlink, dl->traps, dl->ntraps);
	devl_trap_groups_unregister(devlink, dl->groups, ARRAY_SIZE(dl->groups));
	devl_trap_policers_unregister(devlink, dl->policers, ARRAY_SIZE(dl->policers));
	devl_unlock(devlink);
	devlink_free(devlink);
	kfree(dl);
}
