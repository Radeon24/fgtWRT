// SPDX-License-Identifier: GPL-2.0-only
/*
 * Flow table offload glue shared by the Fortinet network processor drivers:
 * ndo_setup_tc (TC_SETUP_FT), bind and unbind of the nftables flow table
 * blocks, dispatch of their rule commands to the driver (fnp_hw_ops), and
 * the flow table itself: flows indexed by cookie and by engine key, delete
 * posted or retried from the dead list, destroy and stats commands, and the
 * gates of the commands before ft_lock (fnp_ft_gate_in).
 *
 * Moved from the NP6XLite driver (fnp6x_setup_tc, fnp6x_setup_ft,
 * fnp6x_ft_cb, fnp6x_ft_block_free, the generic part of fnp6x_ft_parse,
 * fnp6x_ft_find, fnp6x_ft_key_busy, the generic part of fnp6x_ft_unlink,
 * fnp6x_ft_drop, fnp6x_ft_forget, fnp6x_ft_destroy, fnp6x_ft_stats) without
 * change of behaviour.
 */

#include <linux/hash.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/if_ether.h>
#include <net/netlink.h>
#include <net/netfilter/nf_flow_table.h>

#include "npcommon.h"

struct fnp_ft_block {
	struct fnp_port *port;
	void *table;
	bool both;	/* stats of both directions in the original one */
};

static LIST_HEAD(fnp_block_cb_list);

/* the live flow of a cookie; under ft_lock */
struct fnp_ft_flow *fnp_ft_find(struct fnp *np, unsigned long cookie)
{
	struct fnp_ft_flow *fl;

	hlist_for_each_entry(fl, &np->ft_chash[hash_long(cookie, np->ft_hbits)], cnode)
		if (fl->cookie == cookie)
			return fl;
	return NULL;
}

/* an engine key held by a flow, live or dead; under ft_lock */
bool fnp_ft_key_busy(struct fnp *np, const u8 *key, unsigned int len)
{
	struct fnp_ft_flow *fl;

	hlist_for_each_entry(fl, &np->ft_khash[np->ops->ft_khash(np, key, len)], knode)
		if (fl->keylen == len && !memcmp(fl->key, key, len))
			return true;
	return false;
}

/* a flow out of the indexes and the lists (the driver's ft_unlink calls it); under ft_lock */
void fnp_ft_unlink(struct fnp *np, struct fnp_ft_flow *fl)
{
	hlist_del_init(&fl->cnode);
	hlist_del_init(&fl->knode);
	list_del(&fl->node);
	np->ft_n--;
}

/*
 * delete posted (0: freed), or the flow kept on the dead list for
 * ft_dead_work: delete still to post, or (FNP_FT_DEL_KEEP) posted and
 * awaiting the driver's confirmation; under ft_lock
 */
void fnp_ft_drop(struct fnp *np, struct fnp_ft_flow *fl)
{
	int ret;

	hlist_del_init(&fl->cnode);
	ret = np->ops->ft_del(np, fl);
	if (!ret) {
		np->ops->ft_unlink(np, fl);
		if (np->ops->ft_free)
			np->ops->ft_free(fl);
		else
			kfree(fl);
		return;
	}
	list_move_tail(&fl->node, &np->ft_dead);	/* key kept busy until deleted */
	np->ft_dead_n++;
	if (!np->ft_stopping)	/* shutdown: the NP is put at rest, the engine with it */
		schedule_delayed_work(&np->ft_dead_work, ret == FNP_FT_DEL_KEEP ? 1 :
				      msecs_to_jiffies(FNP_FT_DEAD_MS));
}

/* every flow of <table> entering on port <pi> (all ports: -1) deleted: unbind, shutdown */
void fnp_ft_forget(struct fnp *np, void *table, int pi)
{
	struct fnp_ft_flow *fl, *tmp;

	mutex_lock(&np->ft_lock);
	list_for_each_entry_safe(fl, tmp, &np->ft_flows, node)
		if ((!table || fl->table == table) && (pi < 0 || fl->in_port == pi))
			fnp_ft_drop(np, fl);
	mutex_unlock(&np->ft_lock);
}

static int fnp_ft_destroy(struct fnp *np, unsigned long cookie)
{
	struct fnp_ft_flow *fl;

	mutex_lock(&np->ft_lock);
	fl = fnp_ft_find(np, cookie);
	if (fl)
		fnp_ft_drop(np, fl);
	mutex_unlock(&np->ft_lock);
	return 0;
}

/*
 * The cookie of the reply direction of the flow whose original direction
 * is <cookie>, 0 for a reply direction. A flow table cookie is the tuple
 * of the direction, in its flow_offload, alive while the command runs.
 */
static unsigned long fnp_ft_reply_cookie(unsigned long cookie)
{
	const struct flow_offload_tuple *t = (const void *)cookie;
	const struct flow_offload_tuple_rhash *th;
	const struct flow_offload *flow;

	if (!t || t->dir != FLOW_OFFLOAD_DIR_ORIGINAL)
		return 0;
	th = container_of(t, struct flow_offload_tuple_rhash, tuple);
	flow = container_of(th, struct flow_offload, tuplehash[FLOW_OFFLOAD_DIR_ORIGINAL]);
	return (unsigned long)&flow->tuplehash[FLOW_OFFLOAD_DIR_REPLY].tuple;
}

/*
 * stats command: the counters of the flow, as the driver reports them.
 * Each direction is an entry of its own. <both> (a block bound with
 * stats_both): the call of the original direction answers the reply one
 * too, in stats_reply, and the flow table makes no call of the reply
 * direction; its counters and its last use are those the call of the
 * reply direction would have reported.
 */
static int fnp_ft_stats(struct fnp *np, struct flow_cls_offload *cls, bool both)
{
	struct fnp_ft_flow *fl;
	unsigned long rc = both ? fnp_ft_reply_cookie(cls->cookie) : 0;

	mutex_lock(&np->ft_lock);
	np->ft_stats_calls++;
	fl = fnp_ft_find(np, cls->cookie);
	if (fl)
		np->ops->ft_flow_stats(np, fl, cls);
	if (rc) {
		np->ft_stats_both++;
		fl = fnp_ft_find(np, rc);
		if (fl) {
			/* added to what the other blocks of the table reported */
			struct flow_cls_offload r = { .command = FLOW_CLS_STATS, .cookie = rc,
						      .stats = cls->stats_reply };

			np->ops->ft_flow_stats(np, fl, &r);
			cls->stats_reply = r.stats;
		}
	}
	mutex_unlock(&np->ft_lock);
	return 0;
}

static int fnp_ft_cb(enum tc_setup_type type, void *type_data, void *cb_priv)
{
	const struct fnp_ft_block *blk = cb_priv;
	struct fnp_port *port = blk->port;
	struct flow_cls_offload *cls = type_data;
	struct mutex *g;
	int ret;

	if (type != TC_SETUP_CLSFLOWER)
		return -EOPNOTSUPP;
	switch (cls->command) {
	case FLOW_CLS_REPLACE:
		if (!tc_can_offload(port->ndev) || !fnp_ft_enabled(port->np))
			return -EOPNOTSUPP;
		g = fnp_ft_gate_in(port->np, cls->command);
		ret = port->np->ops->ft_replace(port, blk->table, cls);
		break;
	case FLOW_CLS_DESTROY:
		g = fnp_ft_gate_in(port->np, cls->command);
		ret = fnp_ft_destroy(port->np, cls->cookie);
		break;
	case FLOW_CLS_STATS:
		g = fnp_ft_gate_in(port->np, cls->command);
		ret = fnp_ft_stats(port->np, cls, blk->both);
		break;
	default:
		return -EOPNOTSUPP;
	}
	fnp_ft_gate_out(port->np, g);
	return ret;
}

static void fnp_ft_block_free(void *cb_priv)
{
	kfree(cb_priv);
}

static int fnp_setup_ft(struct fnp_port *port, struct flow_block_offload *f)
{
	flow_setup_cb_t *cb = fnp_ft_cb;
	const struct fnp_hw_ops *ops = port->np->ops;
	struct flow_block_cb *block_cb;
	struct fnp_ft_block *blk;
	int ret;

	if (f->binder_type != FLOW_BLOCK_BINDER_TYPE_CLSACT_INGRESS)
		return -EOPNOTSUPP;
	f->driver_block_list = &fnp_block_cb_list;
	switch (f->command) {
	case FLOW_BLOCK_BIND:
		if (!fnp_ft_enabled(port->np)) {
			NL_SET_ERR_MSG_MOD(f->extack, "flow offload not enabled (ft_offload)");
			return -EOPNOTSUPP;
		}
		block_cb = flow_block_cb_lookup(f->block, cb, port);
		if (block_cb) {
			flow_block_cb_incref(block_cb);
			return 0;
		}
		ret = ops->ft_engine(port->np, f->extack);
		if (ret)
			return ret;
		blk = kzalloc(sizeof(*blk), GFP_KERNEL);
		if (!blk)
			return -ENOMEM;
		blk->port = port;
		blk->table = f->block;
		block_cb = flow_block_cb_alloc(cb, port, blk, fnp_ft_block_free);
		if (IS_ERR(block_cb)) {
			kfree(blk);
			return PTR_ERR(block_cb);
		}
#ifdef FLOW_BLOCK_CB_STATS_BOTH
		/* the flow table then skips the reply direction (fnp_ft_stats) */
		blk->both = port->np->ft_stats_both_on && READ_ONCE(*port->np->ft_stats_both_on);
		block_cb->stats_both = blk->both;
#endif
		flow_block_cb_incref(block_cb);
		flow_block_cb_add(block_cb, f);
		list_add_tail(&block_cb->driver_list, &fnp_block_cb_list);
		if (!port->np->ft_binds++ && ops->ft_binds_up)
			ops->ft_binds_up(port->np);
		netdev_info(port->ndev, "ft: flow table bound\n");
		return 0;
	case FLOW_BLOCK_UNBIND:
		block_cb = flow_block_cb_lookup(f->block, cb, port);
		if (!block_cb)
			return -ENOENT;
		if (flow_block_cb_decref(block_cb))
			return 0;
		flow_block_cb_remove(block_cb, f);
		list_del(&block_cb->driver_list);
		ops->ft_forget(port->np, f->block, port);
		if (!--port->np->ft_binds && ops->ft_binds_down)
			ops->ft_binds_down(port->np);
		netdev_info(port->ndev, "ft: flow table unbound\n");
		return 0;
	default:
		return -EOPNOTSUPP;
	}
}

static bool fnp_ft_on(const bool *sw)
{
	return !sw || READ_ONCE(*sw);
}

/*
 * One FLOW_ACTION_MANGLE applied to a copy of the header it edits, as
 * act_pedit does: word = (word & mask) | val, both in network order, at a
 * 4-aligned offset. <set> collects the bytes written (bit i = byte i, mask
 * bits clear). -1 when the word does not fit.
 */
static int fnp_ft_mangle(u8 *hdr, unsigned int len, u32 off, u32 val, u32 mask, u32 *set)
{
	unsigned int i;
	u32 w;

	if ((off & 3) || off + 4 > len || len > 32)
		return -1;
	memcpy(&w, hdr + off, 4);
	w = (w & mask) | (val & ~mask);
	memcpy(hdr + off, &w, 4);
	for (i = 0; i < 4; i++)
		if (((const u8 *)&mask)[i] != 0xff)
			*set |= 1u << (off + i);
	return 0;
}

/* fnp_ft_mangle on the 40-byte IPv6 header copy: <set> on 64 bits */
static int fnp_ft_mangle6(u8 *hdr, unsigned int len, u32 off, u32 val, u32 mask, u64 *set)
{
	unsigned int i;
	u32 w;

	if ((off & 3) || off + 4 > len || len > 64)
		return -1;
	memcpy(&w, hdr + off, 4);
	w = (w & mask) | (val & ~mask);
	memcpy(hdr + off, &w, 4);
	for (i = 0; i < 4; i++)
		if (((const u8 *)&mask)[i] != 0xff)
			*set |= 1ULL << (off + i);
	return 0;
}

/*
 * The flow rule of nf_flow_table_offload.c read into <m> (zeroed by the
 * caller), the driver's hooks given <priv>: 0, -EXDEV (a flow of another
 * port of the table: its own callback) or FNP_FT_R_* (refused). m->v6 is
 * set as soon as the protocol is read, refusals included.
 */
int fnp_ft_parse(struct fnp_port *in, struct flow_rule *rule, struct fnp_ft_rule *m, void *priv)
{
	struct fnp *np = in->np;
	const struct fnp_hw_ops *ops = np->ops;
	struct flow_match_meta meta;
	struct flow_match_basic basic;
	struct flow_match_ipv4_addrs addrs;
	struct flow_match_ipv6_addrs addrs6;
	struct flow_match_ports ports;
	const struct flow_action_entry *act;
	bool v6;
	int i, r;

	if (!flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_META) ||
	    !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_BASIC) ||
	    !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_PORTS) ||
	    flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_ENC_CONTROL))
		return FNP_FT_R_OTHER;
	flow_rule_match_meta(rule, &meta);
	if (ops->ft_key) {
		r = ops->ft_key(np, in, rule, meta.key->ingress_ifindex, priv);
		if (r)
			return r;
	} else {
		if (flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_VLAN) ||
		    flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_CVLAN))
			return FNP_FT_R_OTHER;
		if (meta.key->ingress_ifindex != in->ndev->ifindex)
			return -EXDEV;
	}
	flow_rule_match_basic(rule, &basic);
	v6 = basic.key->n_proto == htons(ETH_P_IPV6);
	m->v6 = v6;
	if (v6 ? !fnp_ft_on(ops->ft_v6) : basic.key->n_proto != htons(ETH_P_IP))
		return FNP_FT_R_PROTO;	/* IPv6 while switched off, or not IP */
	if (!flow_rule_match_key(rule, v6 ? FLOW_DISSECTOR_KEY_IPV6_ADDRS :
				 FLOW_DISSECTOR_KEY_IPV4_ADDRS))
		return FNP_FT_R_OTHER;
	if (basic.key->ip_proto == IPPROTO_TCP ? !fnp_ft_on(ops->ft_tcp) :
	    basic.key->ip_proto == IPPROTO_UDP ? !fnp_ft_on(ops->ft_udp) : true)
		return FNP_FT_R_PROTO;
	flow_rule_match_ports(rule, &ports);
	m->proto = basic.key->ip_proto;
	m->sport = ports.key->src;
	m->dport = ports.key->dst;
	if (v6) {
		flow_rule_match_ipv6_addrs(rule, &addrs6);
		m->sip6 = addrs6.key->src;
		m->dip6 = addrs6.key->dst;
		/* struct ipv6hdr: saddr 8, daddr 24 */
		memcpy(m->ip + 8, &addrs6.key->src, 16);
		memcpy(m->ip + 24, &addrs6.key->dst, 16);
	} else {
		flow_rule_match_ipv4_addrs(rule, &addrs);
		m->sip = addrs.key->src;
		m->dip = addrs.key->dst;
		memcpy(m->ip + 12, &addrs.key->src, 4);
		memcpy(m->ip + 16, &addrs.key->dst, 4);
	}
	memcpy(m->l4 + 0, &ports.key->src, 2);
	memcpy(m->l4 + 2, &ports.key->dst, 2);

	flow_action_for_each(i, act, &rule->action) {
		switch (act->id) {
		case FLOW_ACTION_MANGLE: {
			u32 off = act->mangle.offset, val = act->mangle.val;
			u32 mask = act->mangle.mask, set4 = 0;

			switch (act->mangle.htype) {
			case FLOW_ACT_MANGLE_HDR_TYPE_ETH:
				r = fnp_ft_mangle(m->eth, sizeof(m->eth), off, val, mask,
						  &m->eth_set);
				break;
			case FLOW_ACT_MANGLE_HDR_TYPE_IP4:
				r = v6 ? -1 : fnp_ft_mangle(m->ip, 20, off, val, mask, &set4);
				m->ip_set |= set4;
				break;
			case FLOW_ACT_MANGLE_HDR_TYPE_IP6:
				r = v6 ? fnp_ft_mangle6(m->ip, sizeof(m->ip), off, val, mask,
							&m->ip_set) : -1;
				break;
			case FLOW_ACT_MANGLE_HDR_TYPE_TCP:
			case FLOW_ACT_MANGLE_HDR_TYPE_UDP:
				r = fnp_ft_mangle(m->l4, sizeof(m->l4), off, val, mask, &m->l4_set);
				break;
			default:
				r = -1;
			}
			if (r)
				return FNP_FT_R_OTHER;
			break;
		}
		case FLOW_ACTION_CSUM:
			break;		/* the engine rewrites the checksums of what it changes */
		case FLOW_ACTION_REDIRECT: {
			struct net_device *od = act->dev;

			if (m->out || !od)
				return FNP_FT_R_PORT;
			if (ops->ft_act) {
				r = ops->ft_act(np, in, act, &od, priv);
				if (r)
					return r;
			}
			if (od->netdev_ops != ops->netdev_ops)
				return FNP_FT_R_PORT;
			m->out = netdev_priv(od);
			break;
		}
		case FLOW_ACTION_VLAN_POP:
		case FLOW_ACTION_VLAN_PUSH:
		case FLOW_ACTION_VLAN_MANGLE:
			if (!ops->ft_act)
				return FNP_FT_R_OTHER;
			r = ops->ft_act(np, in, act, NULL, priv);
			if (r)
				return r;
			break;
		default:
			return FNP_FT_R_OTHER;	/* PPPoE, tunnel, XFRM... */
		}
	}
	return 0;
}

int fnp_setup_tc(struct net_device *ndev, enum tc_setup_type type, void *type_data)
{
	if (type != TC_SETUP_FT)
		return -EOPNOTSUPP;
	return fnp_setup_ft(fnp_port_of(ndev), type_data);
}
