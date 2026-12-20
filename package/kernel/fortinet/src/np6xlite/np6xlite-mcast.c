// SPDX-License-Identifier: GPL-2.0-only
/*
 * routed IPv4 multicast of the NP6XLite.
 * Part of np6xlite-core.o: included by np6xlite-core.c after the
 * flow table helpers it uses (fnp6x_ft_cmd, fnp6x_ft_find_key,
 * fnp6x_ft_tmo), never built on its own.
 *
 * One MFC of the kernel (default table, (S,G) or (*,G)) with one oif is one
 * entry of the session engine per flow (per 5-tuple, as the stock
 * firmware keys its sessions): the production form of an IPv4 flow
 * (fnp6x_sse_entry4_stock) with act_mcena (bit 175), the destination MAC of
 * the group, pid_in = LIF of the iif, pid_out = LIF of the oif, the null
 * multicast pointers of the full form, as the stock firmware with one oif.
 * Two oifs or more: the replication list is
 * not established, the MFC is left in software (counted, logged; fail-open).
 *
 * mcast_vs (default 0, test switch): an iif or oif that is the bridge of the
 * VS (two members at least, non VLAN form) is the face of the VS, LIF vsid
 * (72), as the stock firmware keys and directs a multicast session with an
 * end on a hardware switch: pid_in = vsid with in_vid 0 (the key of a frame
 * switched by the IVS, as ft_swr_vskey), pid_out = vsid (the members are
 * reached by the hardware through the context of the VS; the source on the
 * wire is portcfg[vsid], the bridge MAC written at the VS creation). The
 * other end is a port out of the VS (wan, or a lan port routed alone);
 * mcast_vs 0: such an MFC is left in software (reason port or vs).
 *
 * mcast_offload (default 0, writable): 0 = nothing followed, no notifier,
 * no reference taken, no command: the driver of an earlier image. 1 = a FIB notifier
 * of init_net (RTNL_FAMILY_IPMR only, registered by the work: its dump
 * replays the vifs and MFCs in place); back to 0 = notifier removed, every
 * entry deleted, every reference given back. The module has no exit
 * (np6xlite-core.c): shutdown deletes the entries (fnp6x_mc_stop, from
 * fnp6x_ft_fini, while the engine still takes commands).
 *
 * Locks, in this order only:
 *   - notifier (RTNL, or RCU during the dump; atomic): a snapshot of the
 *     event (vif and its device held; MFC held, (S,G), iif, TTL thresholds)
 *     queued under mc->qlock (spinlock, leaf), the work kicked; never a
 *     command, never ft_lock;
 *   - work: np->c.ft_lock (mutex), then fnp6x_sse_lock through fnp6x_ft_cmd
 *     (the order of the flow table, ft_lock before fnp6x_sse_lock); the
 *     vif table, the entries and their counters are under ft_lock;
 *   - MFC_OFFLOAD set or cleared after ft_lock is released, under RTNL taken
 *     alone (never ft_lock and RTNL together).
 * An event lost (queue full, no memory) takes the notifier off and on again
 * (its dump gives the state back).
 *
 * (no hit under the wildcard key, every
 * frame under the 5-tuple): the key is learned from the flow. While an MFC
 * is admitted and mcast_proto is 0, a FORWARD hook of init_net (priority
 * last: after the firewall, so a flow the firewall drops is never learned)
 * sees the UDP datagrams ipmr forwards in software and hands (source, group,
 * ports, iif, oif) to the work through a small seen table (spinlock, leaf).
 * Up to NP6X_MC_FLOWS flows per MFC, each its own entry (several sources or
 * ports of one (S,G) or (*,G)); a new flow past them replaces the oldest
 * learned (the engine gives no idle time to these entries: acct 0). Other
 * protocols, fragments: left in software. mcast_proto/sport/dport not 0:
 * the key forced (the diagnosis of an earlier image), one entry per MFC, no hook.
 *
 * The entries are not linked to the lists of the flow table (no query, no
 * ageing, no DDR counter: acct 0); the engine has no hardware expiry
 * (ft_etmo). The kernel counters of an offloaded MFC stop moving: debugfs
 * np6xlite/mcast shows them; the look-ups and hits of the engine are the
 * registers 0xc470 (srhtot) and 0xc478 (srhhit) of debugfs np6xlite/sse.
 */

#if IS_ENABLED(CONFIG_IP_MROUTE)

#include <linux/netfilter_ipv4.h>	/* NF_IP_PRI_LAST */
#include <linux/udp.h>

#define NP6X_MC_MAX		256	/* MFCs followed at most */
#define NP6X_MC_HW_MAX		64	/* entries in the engine at most */
#define NP6X_MC_QMAX		1024	/* events queued at most (else lost: notifier taken again) */
#define NP6X_MC_FLAGS		32	/* MFC_OFFLOAD changes per pass (more: another pass) */
#define NP6X_MC_RETRY_MS	1000	/* a command not posted: tried again */
#define NP6X_MC_FLOWS		4	/* flows (keys learned) per MFC; more: the oldest replaced */
#define NP6X_MC_FK_FORCED	NP6X_MC_FLOWS	/* slot of the forced key (mcast_proto not 0) */
#define NP6X_MC_SEEN		16	/* flows seen in software, not yet taken by the work */
#define NP6X_MC_SEEN_HOLD_MS	1000	/* a flow handed over: not again before (frames until the insert) */

static const char * const fnp6x_mc_reason[NP6X_MC_R_NR] = {
	[NP6X_MC_R_OK] = "ok", [NP6X_MC_R_OFF] = "off", [NP6X_MC_R_GRP] = "group",
	[NP6X_MC_R_IIF] = "iif", [NP6X_MC_R_NOOIF] = "no-oif", [NP6X_MC_R_OIFS] = "oifs>1",
	[NP6X_MC_R_TTL] = "ttl", [NP6X_MC_R_PORT] = "port", [NP6X_MC_R_VS] = "vs",
	[NP6X_MC_R_MTU] = "mtu", [NP6X_MC_R_BUSY] = "busy", [NP6X_MC_R_FULL] = "full",
	[NP6X_MC_R_POST] = "post", [NP6X_MC_R_NOKEY] = "nokey",
};

enum { NP6X_MC_EV_VIF_ADD, NP6X_MC_EV_VIF_DEL, NP6X_MC_EV_SET, NP6X_MC_EV_DEL, NP6X_MC_EV_FLUSH };

struct fnp6x_mc_ev {
	struct list_head node;
	u8 type;
	u16 vif;
	struct net_device *dev;		/* VIF_ADD: held */
	struct mr_mfc *mfc;		/* SET: held; DEL: compared only */
	__be32 src, grp;
	u16 parent;
	u8 ttls[MAXVIFS];
};

/* one flow of an MFC: its key (learned, or forced) and the entry posted for it */
struct fnp6x_mc_fk {
	struct fnp6x_mc_key k;		/* learned (k.used); the forced slot keeps it unused */
	bool hw;			/* inserted, not deleted since */
	u8 reason;			/* of the last insert tried: ok, busy, full, post */
	u64 ins, del;
	struct fnp6x_ft_flow fl;	/* form posted (f, key), for fnp6x_ft_cmd */
	u8 ent[NP6X_SSE_ENTRY_LEN];	/* image of the entry posted */
};

struct fnp6x_mc {
	struct list_head node;
	struct mr_mfc *mfc;		/* held (mr_cache_hold) until freed */
	__be32 src, grp;
	u16 parent;
	u8 ttls[MAXVIFS];
	bool gone;			/* MFC deleted, or flushed: freed once out of the engine */
	bool flag;			/* MFC_OFFLOAD set by us */
	bool logged;			/* two oifs or more: logged once */
	u8 reason;
	int oif, in_oid, out_oid;
	u32 oifs;			/* bit per vif */
	unsigned int hw_n;		/* flows in the engine */
	u64 replaced;			/* flows replaced by a newer one (NP6X_MC_FLOWS) */
	struct fnp6x_mc_fk fk[NP6X_MC_FLOWS + 1];	/* learned flows, then the forced slot */
};

struct fnp6x_mcs {
	struct fnp6x *np;
	struct notifier_block nb;
	struct delayed_work work;
	spinlock_t qlock;		/* q, qn, stopping, lost and the event counters */
	struct list_head q;
	unsigned int qn;
	bool stopping, lost;
	bool reg;			/* notifier registered (work and stop only) */
	int reg_ret;
	struct list_head list;		/* entries, under ft_lock */
	unsigned int n, hw_n;
	struct net_device *vif[MAXVIFS];	/* held, under ft_lock */
	/* FORWARD hook (work and stop only), seen table under slock (leaf) */
	struct nf_hook_ops hook;
	bool hooked;
	int hook_ret;
	spinlock_t slock;
	struct fnp6x_mc_seen seen[NP6X_MC_SEEN];
	u64 seen_n, seen_full, seen_frag;	/* under slock */
	u64 hooks, unhooks, hook_err, learned, seen_hw, seen_nomfc, key_seq;	/* under ft_lock */
	/* under qlock */
	u64 ev_vif, ev_set, ev_del, ev_flush, ev_lost, ev_tb, ev_nohold;
	/* under ft_lock */
	u64 regs, unregs, reg_err, ins, del, post_err, refused_oifs, full, pend;
};

static struct fnp6x *fnp6x_mc_np;	/* set at the end of probe, NULL at shutdown */

static void fnp6x_mc_kick(void)
{
	struct fnp6x *np = READ_ONCE(fnp6x_mc_np);

	if (np && np->mc)
		mod_delayed_work(system_wq, &np->mc->work, 0);
}

np6x_tune_fn(mcast_offload, 0, 1, 1, fnp6x_mc_kick,
	     "routed IPv4 multicast of the default table to the session engine, one oif per MFC (act_mcena), two oifs or more left in software; 0: nothing followed, no notifier, no command (default 0; writable, applied at once: 0 deletes every entry)");
np6x_tune_fn(mcast_mcena, 1, 1, 1, fnp6x_mc_kick,
	     "act_mcena (bit 175) in the multicast entries (default 1, the stock form; 0 for the test setup: the same entry without it; writable, entries rewritten)");
np6x_tune_fn(mcast_proto, 0, 1, 255, fnp6x_mc_kick,
	     "0 (default): the key of each multicast entry learned from the flow (UDP forwarded by ipmr, after the firewall), up to 4 flows per MFC; not 0: diagnosis, this protocol with mcast_sport/mcast_dport forced as the key of one entry per MFC (17/40100/5001 on the test setup); writable, entries rewritten");
np6x_tune_fn(mcast_vs, 0, 1, 1, fnp6x_mc_kick,
	     "1: an iif or oif that is the bridge of the VS (non VLAN form) is the face of the VS, pid_in vsid 72 with vid 0, pid_out vsid 72 (members reached by the hardware, source = bridge MAC); 0 (default): left in software as before; writable, entries rewritten");
np6x_tune_fn(mcast_sport, 0, 1, 65535, fnp6x_mc_kick,
	     "source port of the forced key (mcast_proto not 0; default 0; writable, entries rewritten)");
np6x_tune_fn(mcast_dport, 0, 1, 65535, fnp6x_mc_kick,
	     "destination port of the forced key (mcast_proto not 0; default 0; writable, entries rewritten)");

/* queue one event; atomic (notifier) */
static void fnp6x_mc_queue(struct fnp6x_mcs *mc, struct fnp6x_mc_ev *ev)
{
	bool kick;

	spin_lock_bh(&mc->qlock);
	if (mc->qn >= NP6X_MC_QMAX) {
		mc->lost = true;
		mc->ev_lost++;
		spin_unlock_bh(&mc->qlock);
		if (ev->dev)
			dev_put(ev->dev);
		if (ev->type == NP6X_MC_EV_SET)
			mr_cache_put(ev->mfc);
		kfree(ev);
		return;
	}
	list_add_tail(&ev->node, &mc->q);
	mc->qn++;
	kick = !mc->stopping;
	spin_unlock_bh(&mc->qlock);
	if (kick)
		mod_delayed_work(system_wq, &mc->work, 0);
}

static void fnp6x_mc_lost(struct fnp6x_mcs *mc)
{
	bool kick;

	spin_lock_bh(&mc->qlock);
	mc->lost = true;
	mc->ev_lost++;
	kick = !mc->stopping;
	spin_unlock_bh(&mc->qlock);
	if (kick)
		mod_delayed_work(system_wq, &mc->work, 0);
}

/*
 * FIB notifier (atomic: RTNL held by ipmr, or RCU during the dump of the
 * registration): IPMR events of the default table only, as a snapshot
 */
static int fnp6x_mc_event(struct notifier_block *nb, unsigned long event, void *ptr)
{
	struct fnp6x_mcs *mc = container_of(nb, struct fnp6x_mcs, nb);
	struct fib_notifier_info *info = ptr;
	struct fnp6x_mc_ev *ev;

	if (info->family != RTNL_FAMILY_IPMR)
		return NOTIFY_DONE;
	switch (event) {
	case FIB_EVENT_VIF_ADD:
	case FIB_EVENT_VIF_DEL: {
		struct vif_entry_notifier_info *v =
			container_of(info, struct vif_entry_notifier_info, info);

		if (v->tb_id != RT_TABLE_DEFAULT || v->vif_index >= MAXVIFS) {
			spin_lock_bh(&mc->qlock);
			mc->ev_tb++;
			spin_unlock_bh(&mc->qlock);
			return NOTIFY_DONE;
		}
		ev = kzalloc(sizeof(*ev), GFP_ATOMIC);
		if (!ev) {
			fnp6x_mc_lost(mc);
			return NOTIFY_DONE;
		}
		ev->vif = v->vif_index;
		if (event == FIB_EVENT_VIF_ADD) {
			ev->type = NP6X_MC_EV_VIF_ADD;
			ev->dev = v->dev;
			if (ev->dev)
				dev_hold(ev->dev);
		} else {
			ev->type = NP6X_MC_EV_VIF_DEL;
		}
		spin_lock_bh(&mc->qlock);
		mc->ev_vif++;
		spin_unlock_bh(&mc->qlock);
		break;
	}
	case FIB_EVENT_ENTRY_ADD:
	case FIB_EVENT_ENTRY_REPLACE:
	case FIB_EVENT_ENTRY_DEL: {
		struct mfc_entry_notifier_info *m =
			container_of(info, struct mfc_entry_notifier_info, info);
		const struct mfc_cache *c = (const struct mfc_cache *)m->mfc;	/* _c first */

		if (m->tb_id != RT_TABLE_DEFAULT) {
			spin_lock_bh(&mc->qlock);
			mc->ev_tb++;
			spin_unlock_bh(&mc->qlock);
			return NOTIFY_DONE;
		}
		ev = kzalloc(sizeof(*ev), GFP_ATOMIC);
		if (!ev) {
			fnp6x_mc_lost(mc);
			return NOTIFY_DONE;
		}
		ev->mfc = m->mfc;
		if (event == FIB_EVENT_ENTRY_DEL) {
			ev->type = NP6X_MC_EV_DEL;	/* compared only: our entry holds it */
			spin_lock_bh(&mc->qlock);
			mc->ev_del++;
			spin_unlock_bh(&mc->qlock);
			break;
		}
		if (!refcount_inc_not_zero(&m->mfc->mfc_un.res.refcount)) {
			kfree(ev);
			spin_lock_bh(&mc->qlock);
			mc->ev_nohold++;
			spin_unlock_bh(&mc->qlock);
			return NOTIFY_DONE;
		}
		ev->type = NP6X_MC_EV_SET;
		ev->src = c->mfc_origin;
		ev->grp = c->mfc_mcastgrp;
		ev->parent = m->mfc->mfc_parent;
		memcpy(ev->ttls, m->mfc->mfc_un.res.ttls, MAXVIFS);
		spin_lock_bh(&mc->qlock);
		mc->ev_set++;
		spin_unlock_bh(&mc->qlock);
		break;
	}
	default:
		return NOTIFY_DONE;
	}
	fnp6x_mc_queue(mc, ev);
	return NOTIFY_DONE;
}

/* dump of the registration found inconsistent: what it queued is dropped, the dump comes again */
static void fnp6x_mc_dump_flush(struct notifier_block *nb)
{
	struct fnp6x_mcs *mc = container_of(nb, struct fnp6x_mcs, nb);
	struct fnp6x_mc_ev *ev = kzalloc(sizeof(*ev), GFP_ATOMIC);

	if (!ev) {
		fnp6x_mc_lost(mc);
		return;
	}
	ev->type = NP6X_MC_EV_FLUSH;
	fnp6x_mc_queue(mc, ev);
}

/* the queue taken whole (events in order) */
static void fnp6x_mc_take(struct fnp6x_mcs *mc, struct list_head *to, bool *lost)
{
	spin_lock_bh(&mc->qlock);
	list_splice_tail_init(&mc->q, to);
	mc->qn = 0;
	*lost = mc->lost;
	mc->lost = false;
	spin_unlock_bh(&mc->qlock);
}

/* events never applied (stop): their references given back */
static void fnp6x_mc_drop(struct list_head *l)
{
	struct fnp6x_mc_ev *ev, *t;

	list_for_each_entry_safe(ev, t, l, node) {
		list_del(&ev->node);
		if (ev->dev)
			dev_put(ev->dev);
		if (ev->type == NP6X_MC_EV_SET)
			mr_cache_put(ev->mfc);
		kfree(ev);
	}
}

static struct fnp6x_mc *fnp6x_mc_find(struct fnp6x_mcs *mc, const struct mr_mfc *mfc)
{
	struct fnp6x_mc *e;

	list_for_each_entry(e, &mc->list, node)
		if (!e->gone && e->mfc == mfc)
			return e;
	return NULL;
}

/* every entry gone, every vif forgotten; under ft_lock */
static void fnp6x_mc_flush(struct fnp6x_mcs *mc)
{
	struct fnp6x_mc *e;
	unsigned int i;

	list_for_each_entry(e, &mc->list, node)
		e->gone = true;
	for (i = 0; i < MAXVIFS; i++)
		if (mc->vif[i]) {
			dev_put(mc->vif[i]);
			mc->vif[i] = NULL;
		}
}

/* one event applied to the vif table and the entries; under ft_lock; @ev freed */
static void fnp6x_mc_apply(struct fnp6x_mcs *mc, struct fnp6x_mc_ev *ev)
{
	struct fnp6x_mc *e;

	switch (ev->type) {
	case NP6X_MC_EV_VIF_ADD:
		if (mc->vif[ev->vif])
			dev_put(mc->vif[ev->vif]);
		mc->vif[ev->vif] = ev->dev;	/* the reference of the event */
		break;
	case NP6X_MC_EV_VIF_DEL:
		if (mc->vif[ev->vif])
			dev_put(mc->vif[ev->vif]);
		mc->vif[ev->vif] = NULL;
		break;
	case NP6X_MC_EV_SET:
		e = fnp6x_mc_find(mc, ev->mfc);
		if (e) {
			mr_cache_put(ev->mfc);	/* ours already held */
		} else if (mc->n >= NP6X_MC_MAX ||
			   !(e = kzalloc(sizeof(*e), GFP_KERNEL))) {
			mc->full++;
			mr_cache_put(ev->mfc);
			break;
		} else {
			e->mfc = ev->mfc;	/* the reference of the event */
			e->reason = NP6X_MC_R_OFF;	/* no flow given to it before the sync decides */
			e->oif = -1;
			list_add_tail(&e->node, &mc->list);
			mc->n++;
		}
		e->src = ev->src;
		e->grp = ev->grp;
		e->parent = ev->parent;
		memcpy(e->ttls, ev->ttls, MAXVIFS);
		break;
	case NP6X_MC_EV_DEL:
		e = fnp6x_mc_find(mc, ev->mfc);
		if (e)
			e->gone = true;
		break;
	case NP6X_MC_EV_FLUSH:
		mc->ev_flush++;
		fnp6x_mc_flush(mc);
		break;
	}
	kfree(ev);
}

/* the port of ours behind a vif device: the port itself, or the one lower device of a bridge */
static struct fnp6x_port *fnp6x_mc_port(struct fnp6x *np, struct net_device *dev)
{
	struct net_device *low, *one = NULL;
	struct list_head *iter;
	unsigned int n = 0;

	if (!dev)
		return NULL;
	if (dev->netdev_ops != &fnp6x_netdev_ops) {
		if (!netif_is_bridge_master(dev))
			return NULL;
		rcu_read_lock();
		iter = &dev->adj_list.lower;
		while ((low = netdev_next_lower_dev_rcu(dev, &iter)) && n < 2) {
			one = low;
			n++;
		}
		rcu_read_unlock();
		if (n != 1 || one->netdev_ops != &fnp6x_netdev_ops)
			return NULL;	/* a bridge of two ports: replication */
		dev = one;
	}
	{
		struct fnp6x_port *p = netdev_priv(dev);

		return p->np == np ? p : NULL;
	}
}

struct fnp6x_mc_flag {
	struct mr_mfc *mfc;	/* held for the change */
	bool set;
};

/* the bridge of the VS behind a vif device, its face usable (mcast_vs); compared, never held */
static bool fnp6x_mc_vs_face(struct fnp6x *np, const struct net_device *dev)
{
	return READ_ONCE(mcast_vs) && dev && dev == READ_ONCE(np->swdev_br) &&
	       READ_ONCE(np->swdev_up) && !READ_ONCE(np->vl_on) && READ_ONCE(np->swdev_brmac);
}

/*
 * the part common to the flows of an MFC (@tp->f without key: lifs, mtu,
 * dmac, actions) or the reason to leave it in software; under ft_lock
 */
static int fnp6x_mc_base(struct fnp6x *np, struct fnp6x_mcs *mc, struct fnp6x_mc *e,
			 struct fnp6x_ft_flow *tp)
{
	struct net_device *idev, *odev;
	struct fnp6x_port *in, *out;
	unsigned int noif, thr, mtu;
	bool fin, fout;
	int r;

	e->in_oid = e->out_oid = -1;
	noif = fnp6x_mc_oifs(e->ttls, MAXVIFS, e->parent, &e->oif, &thr, &e->oifs);
	if (e->gone || !READ_ONCE(mcast_offload) || !READ_ONCE(ft_offload) ||
	    READ_ONCE(np->c.ft_stopping))
		return NP6X_MC_R_OFF;
	if (!fnp6x_mc_grp_ok((u32)e->grp))
		return NP6X_MC_R_GRP;
	idev = e->parent < MAXVIFS ? mc->vif[e->parent] : NULL;
	if (!idev)
		return NP6X_MC_R_IIF;
	r = fnp6x_mc_oif_reason(noif, thr);
	if (r)
		return r;
	odev = mc->vif[e->oif];
	fin = fnp6x_mc_vs_face(np, idev);
	fout = fnp6x_mc_vs_face(np, odev);
	in = fin ? NULL : fnp6x_mc_port(np, idev);
	out = fout ? NULL : fnp6x_mc_port(np, odev);
	if ((!in && !fin) || (!out && !fout) || (fin && fout))
		return NP6X_MC_R_PORT;
	if (in && (in->oid < 0 || !(fnp6x_ft_ports(READ_ONCE(ft_in_ports), np->bd->nports) & BIT(in->idx))))
		return NP6X_MC_R_PORT;
	if (out && (out->oid < 0 || !out->lif_mac_ok || !(fnp6x_ft_ports(READ_ONCE(ft_out_ports), np->bd->nports) & BIT(out->idx))))
		return NP6X_MC_R_PORT;
	if (in && out && in->idx == out->idx)
		return NP6X_MC_R_PORT;
	/* lan -> lan: two lan ports, or a lan port and the face (bit 0 = wan) */
	if ((fin || in->idx) && (fout || out->idx) && !READ_ONCE(ft_lan_lan))
		return NP6X_MC_R_PORT;
	/* one end only on a member of the VS: through its face only (mcast_vs) */
	if (in && out && !fnp6x_ft_vs_ok(in->swdev_in, out->swdev_in, READ_ONCE(ft_sw_routed), 0))
		return NP6X_MC_R_VS;
	if ((fin && out->swdev_in) || (fout && in->swdev_in))
		return NP6X_MC_R_VS;	/* the face and a member: switched by the IVS, not routed */
	mtu = fout ? READ_ONCE(odev->mtu) : min(READ_ONCE(odev->mtu), READ_ONCE(out->ndev->mtu));
	if (mtu > NP6X_FT_MTU_MAX)
		return NP6X_MC_R_MTU;
	e->in_oid = fin ? NP6X_SWDEV_VSID : in->oid;
	e->out_oid = fout ? NP6X_SWDEV_VSID : out->oid;
	memset(tp, 0, sizeof(*tp));
	tp->f.dip = tp->f.ndip = (u32)e->grp;
	tp->f.in_lif = e->in_oid;	/* in_vid 0 (memset): also the key of the face */
	tp->f.out_lif = e->out_oid;
	tp->f.hostq = NP6X_SSE_HOSTQ;
	tp->f.tmo = fnp6x_ft_tmo();
	tp->f.mtu = mtu;
	tp->f.count = true;
	tp->f.mcena = READ_ONCE(mcast_mcena);
	fnp6x_mc_dmac(tp->f.dip, tp->f.dmac);
	return NP6X_MC_R_OK;
}

/* the slot @k is wanted in the engine: the forced one under mcast_proto, else a learned one */
static bool fnp6x_mc_want(const struct fnp6x_mc *e, unsigned int k)
{
	if (READ_ONCE(mcast_proto))
		return k == NP6X_MC_FK_FORCED;
	return k < NP6X_MC_FLOWS && e->fk[k].k.used;
}

/* the form of slot @k (@fl: @tp and its key); under ft_lock */
static void fnp6x_mc_form(const struct fnp6x_mc *e, unsigned int k, const struct fnp6x_ft_flow *tp,
			  struct fnp6x_ft_flow *fl)
{
	memcpy(fl, tp, sizeof(*fl));
	if (k == NP6X_MC_FK_FORCED) {
		fl->f.proto = READ_ONCE(mcast_proto);
		fl->f.sip = fl->f.nsip = (u32)e->src;		/* 0: (*,G) */
		fl->f.sport = fl->f.nsport = htons(READ_ONCE(mcast_sport));
		fl->f.dport = fl->f.ndport = htons(READ_ONCE(mcast_dport));
	} else {
		fl->f.proto = e->fk[k].k.proto;
		fl->f.sip = fl->f.nsip = e->fk[k].k.sip;	/* the source of the flow, also under (*,G) */
		fl->f.sport = fl->f.nsport = e->fk[k].k.sport;
		fl->f.dport = fl->f.ndport = e->fk[k].k.dport;
	}
	fnp6x_sse_entry4(fl->key, fl->f.proto, fl->f.sip, fl->f.sport, fl->f.dip, fl->f.dport,
			 fl->f.in_lif, fl->f.vid, fl->f.hostq, fl->f.tmo, NULL);
	fl->keylen = NP6X_SSE_KEY4_LEN;
}

/* another flow still in the engine under this key (a delete owed, or another MFC); under ft_lock */
static bool fnp6x_mc_key_held(struct fnp6x_mcs *mc, const struct fnp6x_mc_fk *self, const u8 *key)
{
	struct fnp6x_mc *e;
	unsigned int k;

	list_for_each_entry(e, &mc->list, node)
		for (k = 0; k <= NP6X_MC_FK_FORCED; k++)
			if (&e->fk[k] != self && e->fk[k].hw &&
			    fnp6x_sse_key_eq(e->fk[k].fl.key, key, NP6X_SSE_KEY4_LEN))
				return true;
	return false;
}

/* the MFC a flow seen belongs to: (S,G) before (*,G), same iif and oif; under ft_lock */
static struct fnp6x_mc *fnp6x_mc_owner(struct fnp6x_mcs *mc, const struct fnp6x_mc_seen *c)
{
	struct fnp6x_mc *e, *any = NULL;

	list_for_each_entry(e, &mc->list, node) {
		if (e->gone || (e->reason != NP6X_MC_R_OK && e->reason != NP6X_MC_R_NOKEY) ||
		    (u32)e->grp != c->grp || e->parent >= MAXVIFS || e->oif < 0 ||
		    !mc->vif[e->parent] || !mc->vif[e->oif] ||
		    mc->vif[e->parent]->ifindex != c->in || mc->vif[e->oif]->ifindex != c->out)
			continue;
		if ((u32)e->src == c->sip)
			return e;
		if (!e->src && !any)
			any = e;
	}
	return any;
}

/* the flows seen by the hook given to their MFC (a slot learned or replaced); under ft_lock */
static void fnp6x_mc_learn(struct fnp6x_mcs *mc)
{
	struct fnp6x_mc_seen got[NP6X_MC_SEEN];
	unsigned int i, n = 0;

	spin_lock_bh(&mc->slock);
	for (i = 0; i < NP6X_MC_SEEN; i++)
		if (mc->seen[i].pend) {
			got[n++] = mc->seen[i];
			mc->seen[i].pend = false;	/* kept until NP6X_MC_SEEN_HOLD_MS: no kick again */
		}
	spin_unlock_bh(&mc->slock);
	for (i = 0; i < n; i++) {
		struct fnp6x_mc_key k = {
			.sip = got[i].sip, .sport = got[i].sport, .dport = got[i].dport,
			.proto = IPPROTO_UDP, .used = true,
		};
		struct fnp6x_mc *e = fnp6x_mc_owner(mc, &got[i]);
		struct fnp6x_mc_key ks[NP6X_MC_FLOWS];
		unsigned int j;
		int s, isnew;

		if (!e) {
			mc->seen_nomfc++;
			continue;
		}
		for (j = 0; j < NP6X_MC_FLOWS; j++)
			ks[j] = e->fk[j].k;	/* the keys apart: the helper of hw.h takes an array of them */
		s = fnp6x_mc_key_slot(ks, NP6X_MC_FLOWS, &k, &isnew);
		if (!isnew) {
			if (e->fk[s].hw)
				mc->seen_hw++;	/* a frame in software of a flow in the engine (before the insert, or a miss) */
			continue;
		}
		if (e->fk[s].k.used)
			e->replaced++;	/* the oldest: its entry deleted by the sync (key changed) */
		k.seq = ++mc->key_seq;
		e->fk[s].k = k;
		mc->learned++;
	}
}

/*
 * the engine brought to the flows: deletes first (gone, left in software,
 * slot not wanted, or form changed), then inserts; true if a command is owed
 * (tried again). Under ft_lock; MFC_OFFLOAD changes collected in @fv (*nf of
 * them); *hook: an MFC waits for a learned key.
 */
static bool fnp6x_mc_sync(struct fnp6x *np, struct fnp6x_mcs *mc, struct fnp6x_mc_flag *fv,
			  unsigned int *nf, bool *hook)
{
	struct fnp6x_ft_flow *tp, *tmp;
	struct fnp6x_mc *e, *t;
	bool owed = false;
	unsigned int k;
	int r;

	lockdep_assert_held(&np->c.ft_lock);
	*nf = 0;
	*hook = false;
	tp = kmalloc_array(2, sizeof(*tp), GFP_KERNEL);
	if (!tp)
		return true;
	tmp = tp + 1;
	/* pass 1: deletes */
	list_for_each_entry(e, &mc->list, node) {
		r = fnp6x_mc_base(np, mc, e, tp);
		e->reason = r;
		for (k = 0; k <= NP6X_MC_FK_FORCED; k++) {
			struct fnp6x_mc_fk *f = &e->fk[k];

			if (!f->hw)
				continue;
			if (!r && fnp6x_mc_want(e, k)) {
				fnp6x_mc_form(e, k, tp, tmp);
				if (!memcmp(&tmp->f, &f->fl.f, sizeof(tmp->f)) &&
				    !memcmp(tmp->key, f->fl.key, NP6X_SSE_KEY4_LEN))
					continue;	/* in place, unchanged */
			}
			if (fnp6x_ft_cmd(np, &f->fl, false)) {
				mc->post_err++;
				owed = true;
				continue;
			}
			f->hw = false;
			f->del++;
			e->hw_n--;
			mc->del++;
			mc->hw_n--;
		}
	}
	/* pass 2: inserts */
	list_for_each_entry(e, &mc->list, node) {
		bool any = false;

		if (e->reason)
			continue;
		r = fnp6x_mc_base(np, mc, e, tp);
		if (r) {
			e->reason = r;
			continue;
		}
		if (!READ_ONCE(mcast_proto))
			*hook = true;	/* learning: new flows of this MFC still to see */
		for (k = 0; k <= NP6X_MC_FK_FORCED; k++) {
			struct fnp6x_mc_fk *f = &e->fk[k];

			if (!fnp6x_mc_want(e, k))
				continue;
			any = true;
			if (f->hw)
				continue;
			fnp6x_mc_form(e, k, tp, tmp);
			if (fnp6x_ft_find_key(np, tmp->key, tmp->keylen)) {
				f->reason = NP6X_MC_R_BUSY;	/* a flow of the flow table holds the key */
				continue;
			}
			if (fnp6x_mc_key_held(mc, f, tmp->key)) {
				f->reason = NP6X_MC_R_BUSY;
				owed = true;
				continue;
			}
			if (mc->hw_n >= NP6X_MC_HW_MAX) {
				f->reason = NP6X_MC_R_FULL;
				continue;
			}
			memcpy(&f->fl, tmp, sizeof(*tmp));
			if (fnp6x_ft_cmd(np, &f->fl, true)) {
				mc->post_err++;
				f->reason = NP6X_MC_R_POST;
				owed = true;
				continue;
			}
			fnp6x_sse_entry4_stock(f->ent, &f->fl.f);	/* the image posted by fnp6x_ft_cmd */
			f->reason = NP6X_MC_R_OK;
			f->hw = true;
			f->ins++;
			e->hw_n++;
			mc->ins++;
			mc->hw_n++;
		}
		if (!any)
			e->reason = NP6X_MC_R_NOKEY;	/* no flow seen yet */
	}
	kfree(tp);
	/* MFC_OFFLOAD to follow e->hw_n (cleared on a gone MFC too: still held); out of the engine and gone: freed */
	list_for_each_entry_safe(e, t, &mc->list, node) {
		bool want = e->hw_n && !e->gone;

		if (e->flag != want) {
			if (*nf >= NP6X_MC_FLAGS)
				continue;	/* the next pass */
			mr_cache_hold(e->mfc);
			fv[*nf].mfc = e->mfc;
			fv[*nf].set = want;
			(*nf)++;
			e->flag = want;
		}
		if (e->gone && !e->hw_n) {
			list_del(&e->node);
			mc->n--;
			mr_cache_put(e->mfc);
			kfree(e);
		}
	}
	return owed;
}

/* MFC_OFFLOAD as collected, under RTNL alone (ft_lock released) */
static void fnp6x_mc_flags(struct fnp6x_mc_flag *fv, unsigned int nf)
{
	unsigned int i;

	if (!nf)
		return;
	rtnl_lock();
	for (i = 0; i < nf; i++) {
		if (fv[i].set)
			fv[i].mfc->mfc_flags |= MFC_OFFLOAD;
		else
			fv[i].mfc->mfc_flags &= ~MFC_OFFLOAD;
	}
	rtnl_unlock();
	for (i = 0; i < nf; i++)
		mr_cache_put(fv[i].mfc);
}

/*
 * FORWARD hook of init_net, priority last (after the firewall):
 * a UDP datagram to a routable group, not a fragment, forwarded by ipmr in
 * software (ipmr_queue_fwd_xmit) is handed to the work as a flow seen;
 * never a verdict (NF_ACCEPT), never a command; softirq
 */
static unsigned int fnp6x_mc_hook(void *priv, struct sk_buff *skb, const struct nf_hook_state *st)
{
	struct fnp6x_mcs *mc = priv;
	const struct iphdr *iph = ip_hdr(skb);
	struct fnp6x_mc_seen c = { };
	struct udphdr _u;
	const struct udphdr *u;
	int r;

	if (!ipv4_is_multicast(iph->daddr) || !st->in || !st->out)
		return NF_ACCEPT;
	if (iph->protocol != IPPROTO_UDP || !fnp6x_mc_grp_ok((u32)iph->daddr))
		return NF_ACCEPT;
	if (ip_is_fragment(iph)) {
		spin_lock_bh(&mc->slock);
		mc->seen_frag++;
		spin_unlock_bh(&mc->slock);
		return NF_ACCEPT;	/* a fragment carries no ports (the first) or is not seen whole */
	}
	u = skb_header_pointer(skb, skb_network_offset(skb) + ip_hdrlen(skb), sizeof(_u), &_u);
	if (!u)
		return NF_ACCEPT;
	c.sip = (u32)iph->saddr;
	c.grp = (u32)iph->daddr;
	c.sport = (u16)u->source;
	c.dport = (u16)u->dest;
	c.in = st->in->ifindex;
	c.out = st->out->ifindex;
	spin_lock_bh(&mc->slock);
	r = fnp6x_mc_seen_put(mc->seen, NP6X_MC_SEEN, &c, jiffies,
			      msecs_to_jiffies(NP6X_MC_SEEN_HOLD_MS));
	if (r > 0)
		mc->seen_n++;
	else if (r < 0)
		mc->seen_full++;
	spin_unlock_bh(&mc->slock);
	if (r > 0 && !READ_ONCE(mc->stopping))
		mod_delayed_work(system_wq, &mc->work, 0);
	return NF_ACCEPT;
}

/* the hook on or off as the sync wants it (work, stop; no lock held: nf_hook_mutex, synchronize_net) */
static void fnp6x_mc_hook_set(struct fnp6x *np, struct fnp6x_mcs *mc, bool want)
{
	int ret;

	if (want == mc->hooked)
		return;
	if (want) {
		ret = nf_register_net_hook(&init_net, &mc->hook);
		mc->hook_ret = ret;
		mc->hooked = !ret;
	} else {
		nf_unregister_net_hook(&init_net, &mc->hook);	/* no hook running past this */
		mc->hooked = false;
		ret = 0;
		spin_lock_bh(&mc->slock);
		memset(mc->seen, 0, sizeof(mc->seen));
		spin_unlock_bh(&mc->slock);
	}
	mutex_lock(&np->c.ft_lock);
	if (ret)
		mc->hook_err++;
	else if (want)
		mc->hooks++;
	else
		mc->unhooks++;
	mutex_unlock(&np->c.ft_lock);
}

static void fnp6x_mc_work(struct work_struct *w)
{
	struct fnp6x_mcs *mc = container_of(to_delayed_work(w), struct fnp6x_mcs, work);
	struct fnp6x *np = mc->np;
	struct fnp6x_mc_flag fv[NP6X_MC_FLAGS];
	struct fnp6x_mc_ev *ev, *t;
	unsigned int nf, oifs_new = 0;
	bool on, lost, owed, again, again_lost = false, hook;
	LIST_HEAD(l);

	spin_lock_bh(&mc->qlock);
	on = mc->stopping;
	spin_unlock_bh(&mc->qlock);
	if (on)
		return;		/* queued again by a late kick: fnp6x_mc_stop owns the state */
	on = READ_ONCE(mcast_offload) && !READ_ONCE(np->c.ft_stopping);
	fnp6x_mc_take(mc, &l, &lost);
	if (mc->reg && (!on || lost)) {
		/* off, or an event lost: notifier off, state flushed (on again below: its dump) */
		unregister_fib_notifier(&init_net, &mc->nb);
		mc->reg = false;
		fnp6x_mc_take(mc, &l, &lost);
		ev = kzalloc(sizeof(*ev), GFP_KERNEL);
		mutex_lock(&np->c.ft_lock);
		mc->unregs++;
		mutex_unlock(&np->c.ft_lock);
		if (ev) {
			ev->type = NP6X_MC_EV_FLUSH;
			list_add_tail(&ev->node, &l);
		} else {
			mutex_lock(&np->c.ft_lock);
			fnp6x_mc_flush(mc);
			mutex_unlock(&np->c.ft_lock);
		}
	}
	if (on && !mc->reg) {
		/* the dump of the registration queues the vifs and MFCs in place */
		mc->reg_ret = register_fib_notifier(&init_net, &mc->nb, fnp6x_mc_dump_flush, NULL);
		mutex_lock(&np->c.ft_lock);
		if (mc->reg_ret)
			mc->reg_err++;
		else
			mc->regs++;
		mutex_unlock(&np->c.ft_lock);
		mc->reg = !mc->reg_ret;
		fnp6x_mc_take(mc, &l, &lost);
		if (lost && mc->reg) {
			/* the dump overflowed the queue: off and on again at the next pass (delayed, no loop) */
			spin_lock_bh(&mc->qlock);
			mc->lost = true;
			spin_unlock_bh(&mc->qlock);
			again_lost = true;
		}
	}
	mutex_lock(&np->c.ft_lock);
	list_for_each_entry_safe(ev, t, &l, node) {
		list_del(&ev->node);
		fnp6x_mc_apply(mc, ev);
	}
	fnp6x_mc_learn(mc);	/* flows seen by the hook, keys of the entries */
	owed = fnp6x_mc_sync(np, mc, fv, &nf, &hook);
	{
		struct fnp6x_mc *e;

		list_for_each_entry(e, &mc->list, node)
			if (e->reason == NP6X_MC_R_OIFS && !e->logged) {
				e->logged = true;	/* refusal counted and logged once per MFC */
				oifs_new++;
			}
	}
	mc->refused_oifs += oifs_new;
	if (owed)
		mc->pend++;
	again = owed || again_lost || (on && !mc->reg) || nf >= NP6X_MC_FLAGS;
	mutex_unlock(&np->c.ft_lock);
	fnp6x_mc_flags(fv, nf);
	fnp6x_mc_hook_set(np, mc, on && hook);	/* only while an MFC learns */
	if (oifs_new)
		dev_info_ratelimited(np->dev, "mcast: %u MFC(s) with two oifs or more left in software (replication list not established)\n",
				     oifs_new);
	if (again && !READ_ONCE(np->c.ft_stopping))
		queue_delayed_work(system_wq, &mc->work, msecs_to_jiffies(NP6X_MC_RETRY_MS));
}

/* debugfs np6xlite/mcast: state, vifs, entries and the image posted (no hardware read) */
static int fnp6x_mc_show(struct seq_file *m, void *v)
{
	struct fnp6x *np = dev_get_drvdata(m->private);
	struct fnp6x_mcs *mc = np->mc;
	struct fnp6x_mc *e;
	unsigned int i;

	if (!mc) {
		seq_puts(m, "mcast: not started\n");
		return 0;
	}
	spin_lock_bh(&mc->qlock);
	seq_printf(m, "mcast ev vif %llu set %llu del %llu flush %llu lost %llu other_tb %llu nohold %llu queued %u\n",
		   mc->ev_vif, mc->ev_set, mc->ev_del, mc->ev_flush, mc->ev_lost, mc->ev_tb,
		   mc->ev_nohold, mc->qn);
	spin_unlock_bh(&mc->qlock);
	mutex_lock(&np->c.ft_lock);
	seq_printf(m, "mcast offload %u mcena %u key proto %u sport %u dport %u reg %d ret %d regs %llu unregs %llu reg_err %llu\n",
		   READ_ONCE(mcast_offload), READ_ONCE(mcast_mcena), READ_ONCE(mcast_proto),
		   READ_ONCE(mcast_sport), READ_ONCE(mcast_dport), mc->reg, mc->reg_ret, mc->regs,
		   mc->unregs, mc->reg_err);
	seq_printf(m, "mcast entries %u hw %u max %u/%u ins %llu del %llu post_err %llu refused_oifs %llu full %llu pend %llu\n",
		   mc->n, mc->hw_n, NP6X_MC_MAX, NP6X_MC_HW_MAX, mc->ins, mc->del, mc->post_err,
		   mc->refused_oifs, mc->full, mc->pend);
	spin_lock_bh(&mc->slock);
	seq_printf(m, "mcast learn %s hook %d ret %d hooks %llu unhooks %llu hook_err %llu seen %llu seen_full %llu frag %llu learned %llu seen_hw %llu nomfc %llu flows/mfc %u\n",
		   READ_ONCE(mcast_proto) ? "forced" : "flow", mc->hooked, mc->hook_ret, mc->hooks,
		   mc->unhooks, mc->hook_err, mc->seen_n, mc->seen_full, mc->seen_frag, mc->learned,
		   mc->seen_hw, mc->seen_nomfc, NP6X_MC_FLOWS);
	spin_unlock_bh(&mc->slock);
	for (i = 0; i < MAXVIFS; i++) {
		struct fnp6x_port *p;

		if (!mc->vif[i])
			continue;
		p = fnp6x_mc_port(np, mc->vif[i]);
		seq_printf(m, "vif %u %s port %s oid %d\n", i, netdev_name(mc->vif[i]),
			   p ? netdev_name(p->ndev) : "-", p ? p->oid : -1);
	}
	list_for_each_entry(e, &mc->list, node) {
		unsigned int k;

		seq_printf(m, "mfc %pI4 %pI4 iif %u oifs %#x oif %d lif %d->%d %s%s%s reason %s flows %u replaced %llu kpkt %lu kbytes %lu wrong_if %lu\n",
			   &e->src, &e->grp, e->parent, e->oifs, e->oif, e->in_oid,
			   e->out_oid, e->hw_n ? "hw" : "sw", e->gone ? " gone" : "",
			   e->flag ? " offload" : "", fnp6x_mc_reason[e->reason], e->hw_n, e->replaced,
			   atomic_long_read(&e->mfc->mfc_un.res.pkt),
			   atomic_long_read(&e->mfc->mfc_un.res.bytes),
			   atomic_long_read(&e->mfc->mfc_un.res.wrong_if));
		for (k = 0; k <= NP6X_MC_FK_FORCED; k++) {
			const struct fnp6x_mc_fk *f = &e->fk[k];
			const u8 *x = f->ent;

			if (!f->hw && !f->k.used && !f->ins)
				continue;
			if (k == NP6X_MC_FK_FORCED)
				seq_printf(m, "  flow forced %s reason %s ins %llu del %llu\n",
					   f->hw ? "hw" : "sw", fnp6x_mc_reason[f->reason], f->ins, f->del);
			else
				seq_printf(m, "  flow %u proto %u %pI4:%u -> %u seq %llu %s reason %s ins %llu del %llu\n",
					   k, f->k.proto, &f->k.sip, ntohs((__be16)f->k.sport),
					   ntohs((__be16)f->k.dport), f->k.seq, f->hw ? "hw" : "sw",
					   fnp6x_mc_reason[f->reason], f->ins, f->del);
			if (!f->hw)
				continue;
			seq_printf(m, "  e19 %02x e21 %02x mcena %u hqid %u tmo %u mc_nptr %02x%02x%02x mc_cnt %u mc_tail %02x%02x%02x mtu %u pid_out %u vtag_out %u\n",
				   x[19], x[21], !!(x[21] & NP6X_SSE_E21_MCENA), x[23] >> 1,
				   x[26] | x[27] << 8, x[34], x[33], x[32], x[35], x[38], x[37], x[36],
				   x[58] | x[59] << 8, x[60] | (x[61] & 3) << 8, (x[62] & 0x0f) << 8 | x[63]);
			for (i = 0; i < NP6X_SSE_ENTRY_LEN; i += 32)
				seq_printf(m, "  ent %3u %32phN\n", i, x + i);
		}
	}
	mutex_unlock(&np->c.ft_lock);
	return 0;
}

/* end of probe: the state allocated, debugfs; the notifier only once mcast_offload is 1 */
static void fnp6x_mc_start(struct fnp6x *np)
{
	struct fnp6x_mcs *mc = devm_kzalloc(np->dev, sizeof(*mc), GFP_KERNEL);

	if (!mc) {
		dev_warn(np->dev, "mcast: no memory: multicast left in software\n");
		return;
	}
	mc->np = np;
	mc->nb.notifier_call = fnp6x_mc_event;
	spin_lock_init(&mc->qlock);
	spin_lock_init(&mc->slock);
	mc->hook.hook = fnp6x_mc_hook;	/* registered by the work only while an MFC learns */
	mc->hook.priv = mc;
	mc->hook.pf = NFPROTO_IPV4;
	mc->hook.hooknum = NF_INET_FORWARD;
	mc->hook.priority = NF_IP_PRI_LAST;
	INIT_LIST_HEAD(&mc->q);
	INIT_LIST_HEAD(&mc->list);
	INIT_DELAYED_WORK(&mc->work, fnp6x_mc_work);
	np->mc = mc;
	debugfs_create_devm_seqfile(np->dev, "mcast", np->dbg, fnp6x_mc_show);
	WRITE_ONCE(fnp6x_mc_np, np);
	if (READ_ONCE(mcast_offload))
		fnp6x_mc_kick();	/* mcast_offload=1 at load */
}

/* shutdown (before ft_stopping): notifier off, every entry deleted, every reference given back */
static void fnp6x_mc_stop(struct fnp6x *np)
{
	struct fnp6x_mcs *mc = np->mc;
	struct fnp6x_mc *e, *t;
	unsigned int i;
	bool lost;
	LIST_HEAD(l);

	if (!mc)
		return;
	WRITE_ONCE(fnp6x_mc_np, NULL);
	spin_lock_bh(&mc->qlock);
	mc->stopping = true;	/* the notifier queues, never kicks */
	spin_unlock_bh(&mc->qlock);
	cancel_delayed_work_sync(&mc->work);
	if (mc->reg)
		unregister_fib_notifier(&init_net, &mc->nb);	/* no notifier past this */
	mc->reg = false;
	fnp6x_mc_hook_set(np, mc, false);	/* no hook past this (its late kick finds stopping) */
	cancel_delayed_work_sync(&mc->work);
	fnp6x_mc_take(mc, &l, &lost);
	fnp6x_mc_drop(&l);
	mutex_lock(&np->c.ft_lock);
	list_for_each_entry_safe(e, t, &mc->list, node) {
		unsigned int k;

		for (k = 0; k <= NP6X_MC_FK_FORCED; k++)
			if (e->fk[k].hw && !fnp6x_ft_cmd(np, &e->fk[k].fl, false)) {
				mc->del++;
				mc->hw_n--;
			}
		list_del(&e->node);
		mr_cache_put(e->mfc);
		kfree(e);
	}
	mc->n = 0;
	for (i = 0; i < MAXVIFS; i++)
		if (mc->vif[i]) {
			dev_put(mc->vif[i]);
			mc->vif[i] = NULL;
		}
	mutex_unlock(&np->c.ft_lock);
}

#else	/* !CONFIG_IP_MROUTE */
static void fnp6x_mc_kick(void) { }
static void fnp6x_mc_start(struct fnp6x *np) { }
static void fnp6x_mc_stop(struct fnp6x *np) { }
#endif
