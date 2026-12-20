/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Code shared by the Fortinet network processor drivers (npcommon).
 *
 * The objects of npcommon/ are linked into each driver module (Kbuild):
 * no module of its own, no exported symbol, one copy per driver. A driver
 * embeds a struct fnp as the first member of its own state and starts the
 * private area of each port netdev with a struct fnp_port (see below); the
 * shared code reaches the driver through struct fnp_hw_ops, on the
 * control path only (flow table bind and rule callbacks): nothing per
 * packet goes through it.
 *
 * Moved from the NP6XLite driver without change of behaviour (np-common
 * split).
 */
#ifndef FORTINET_NPCOMMON_H
#define FORTINET_NPCOMMON_H

#include <linux/ethtool.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/netdevice.h>
#include <net/flow_offload.h>
#include <net/pkt_cls.h>
#include <linux/workqueue.h>

struct fnp;
struct fnp_port;
struct fnp_ft_flow;

/*
 * Operations of a driver called by the shared code (control path only).
 * Flow table: ft_replace serves the replace command of a bound block (the
 * destroy and stats commands are served here, fnp_ft_destroy and
 * fnp_ft_stats); ft_engine is called at the first bind of a block on a
 * port, before anything is allocated (an error refuses the bind);
 * ft_forget drops the flows of a block unbound from a port; ft_binds_up
 * and ft_binds_down (optional) run when the count of bound blocks leaves
 * and comes back to zero.
 * Flow table entries (all under ft_lock): ft_khash hashes an engine key
 * into the 1 << ft_hbits buckets of ft_khash; ft_del posts the delete of a
 * flow to the engine (0: posted); ft_unlink takes a flow out of the
 * indexes and the counts (the driver's part, then fnp_ft_unlink);
 * ft_flow_stats reports the counters of a live flow to a stats command.
 * Rule parse (fnp_ft_parse), both optional: ft_key judges the VLAN keys of
 * a rule and an ingress other than the port (NULL: refused, -EXDEV for the
 * ingress); ft_act resolves the device of a redirect (*od, may be
 * replaced) and judges the VLAN actions (od NULL; NULL hook: refused).
 * They return 0 or a FNP_FT_R_* reason (ft_key: or -EXDEV). The constant
 * data of the parse comes with the operations.
 */
struct fnp_hw_ops {
	int  (*ft_replace)(struct fnp_port *in, void *table, struct flow_cls_offload *cls);
	int  (*ft_engine)(struct fnp *np, struct netlink_ext_ack *extack);
	void (*ft_forget)(struct fnp *np, void *table, struct fnp_port *port);
	void (*ft_binds_up)(struct fnp *np);
	void (*ft_binds_down)(struct fnp *np);
	u32  (*ft_khash)(const struct fnp *np, const u8 *key, unsigned int len);
	int  (*ft_del)(struct fnp *np, struct fnp_ft_flow *fl);	/* 0 done, FNP_FT_DEL_KEEP, -errno retried */
	void (*ft_unlink)(struct fnp *np, struct fnp_ft_flow *fl);
	void (*ft_free)(struct fnp_ft_flow *fl);	/* NULL: kfree */
	void (*ft_flow_stats)(struct fnp *np, struct fnp_ft_flow *fl, struct flow_cls_offload *cls);
	int  (*ft_key)(struct fnp *np, struct fnp_port *in, struct flow_rule *rule,
		       int ingress_ifindex, void *priv);
	int  (*ft_act)(struct fnp *np, struct fnp_port *in, const struct flow_action_entry *act,
		       struct net_device **od, void *priv);
	/* rule parse: the netdev ops of the driver's ports (redirect target) */
	const struct net_device_ops *netdev_ops;
	/* protocol switches of the driver (module parameters), NULL: always on */
	const bool *ft_v6, *ft_tcp, *ft_udp;
};

/* gates of the flow table commands: FLOW_CLS_REPLACE, _DESTROY, _STATS */
#define FNP_FT_GATES	3
static_assert(FLOW_CLS_REPLACE == 0 && FLOW_CLS_DESTROY == 1 && FLOW_CLS_STATS == 2);

/*
 * Shared state, first member of the driver's state (a struct fnp pointer
 * and the driver's state pointer are then the same address).
 */
struct fnp {
	const struct fnp_hw_ops *ops;
	/* flow offload switch of the driver (module parameter), NULL: always on */
	const bool *ft_enable;
	/*
	 * stats of both directions in the call of the original one, read at
	 * each bind (module parameter), NULL: never (fnp_ft_stats)
	 */
	const bool *ft_stats_both_on;	/* driver choice: both directions in one call */
	unsigned int ft_binds;		/* flow table blocks bound, all ports */
	const char (*gstrings)[ETH_GSTRING_LEN];	/* ethtool statistics names */
	unsigned int n_gstrings;
	/*
	 * Flow table (npcommon-ft.c): live flows indexed by cookie and by
	 * engine key, flows whose delete is still to be posted on ft_dead
	 * (their key kept busy), retried by the driver's ft_dead_work. The
	 * driver sizes and sets the indexes and initialises the rest.
	 */
	struct mutex ft_lock;		/* flows, indexes, counters; before the engine lock */
	struct list_head ft_flows, ft_dead;
	struct hlist_head *ft_chash;	/* by cookie, 1 << ft_hbits */
	struct hlist_head *ft_khash;	/* by key, same size */
	unsigned int ft_hbits;
	unsigned int ft_n, ft_dead_n;
	bool ft_stopping;		/* shutdown: ft_dead_work never armed again */
	struct delayed_work ft_dead_work;
	u64 ft_stats_calls;
	u64 ft_stats_both;		/* reply directions answered in an original call */
	/*
	 * Gates of the flow table commands, one per command (replace,
	 * destroy, stats), taken before ft_lock by the callbacks of the bound
	 * blocks while *ft_gate is set (the driver's switch; NULL: no gate,
	 * the mutexes then never used). The flowtable queues of the core run
	 * up to their max_active works at once; every command of this driver
	 * waits on the single ft_lock, so the works beyond one per command
	 * gain nothing and only lengthen the wait of the driver's own works
	 * for that lock. One per command keeps the three queues apart, as the
	 * core keeps them. ft_cb_in: commands inside the callbacks; ft_cb_lk:
	 * those past their gate (waiting for ft_lock or holding it); their
	 * most at once in ft_cb_hi and ft_lk_hi, zeroed by the driver.
	 */
	const unsigned int *ft_gate;
	struct mutex ft_gates[FNP_FT_GATES];
	atomic_t ft_cb_in, ft_cb_lk;
	unsigned int ft_cb_hi, ft_lk_hi;
};

/*
 * Start of the private area of a port netdev. A driver overlays it with
 * its own two first members (a pointer to its state, of which struct fnp
 * is the first member, and the netdev), in an anonymous union.
 */
struct fnp_port {
	struct fnp *np;
	struct net_device *ndev;
};

static inline struct fnp_port *fnp_port_of(struct net_device *ndev)
{
	return netdev_priv(ndev);
}

static inline bool fnp_ft_enabled(const struct fnp *np)
{
	return !np->ft_enable || READ_ONCE(*np->ft_enable);
}

static inline void fnp_ft_hi(unsigned int *hi, unsigned int n)
{
	unsigned int o = READ_ONCE(*hi);

	while (n > o) {
		unsigned int p = cmpxchg(hi, o, n);

		if (p == o)
			break;
		o = p;
	}
}

/*
 * A flow table command entering a callback of a bound block: its gate
 * taken while the driver's switch is set (returned, NULL otherwise), to be
 * given back by fnp_ft_gate_out once the command is done.
 */
static inline struct mutex *fnp_ft_gate_in(struct fnp *np, enum flow_cls_command cmd)
{
	struct mutex *g = NULL;

	fnp_ft_hi(&np->ft_cb_hi, atomic_inc_return(&np->ft_cb_in));
	if ((unsigned int)cmd < FNP_FT_GATES && np->ft_gate && READ_ONCE(*np->ft_gate)) {
		g = &np->ft_gates[cmd];
		mutex_lock(g);
	}
	fnp_ft_hi(&np->ft_lk_hi, atomic_inc_return(&np->ft_cb_lk));
	return g;
}

static inline void fnp_ft_gate_out(struct fnp *np, struct mutex *g)
{
	atomic_dec(&np->ft_cb_lk);
	if (g)
		mutex_unlock(g);
	atomic_dec(&np->ft_cb_in);
}

#define FNP_FT_KEY_MAX	40	/* engine key, bytes */
#define FNP_FT_DEAD_MS	100	/* delay of a delete retry */
#define FNP_FT_DEL_KEEP	1	/* ft_del: posted, the flow kept on the dead list until the driver confirms it */

/*
 * Start of a flow of the flow table. A driver overlays it with its own
 * first members (same names, same types, same order) in an anonymous union,
 * at offset 0 of its flow (allocated by kmalloc, freed here by kfree).
 */
struct fnp_ft_flow {
	struct list_head node;		/* np->ft_flows, or np->ft_dead */
	struct hlist_node cnode;	/* np->ft_chash, by cookie (live flows) */
	struct hlist_node knode;	/* np->ft_khash, by key */
	unsigned long cookie;
	void *table;			/* flow block of the table */
	unsigned int in_port, out_port;	/* board port index */
	unsigned int retries;
	u8 keylen;
	u8 key[FNP_FT_KEY_MAX];
};

/* why a flow is not offloaded; a driver's own reason indexes keep these values */
enum {
	FNP_FT_OK,
	FNP_FT_R_PORT,		/* in/out port not allowed */
	FNP_FT_R_MAC,		/* destination or source MAC not usable */
	FNP_FT_R_NAT,		/* header rewrite not supported */
	FNP_FT_R_PROTO,		/* not IPv4/IPv6 TCP/UDP, or the protocol not enabled */
	FNP_FT_R_BUSY,		/* key still held by another flow */
	FNP_FT_R_OTHER,		/* keys, actions */
	FNP_FT_R_NR
};

/*
 * A flow rule of nf_flow_table_offload.c as fnp_ft_parse reads it, to be
 * zeroed by the caller: addresses and ports of the key, copies of the
 * Ethernet header (16), of the IP header (IPv4 20 or IPv6 40, addresses of
 * the key in place beforehand) and of the TCP/UDP ports (4) with the
 * MANGLE actions applied, the bytes written in <*_set> (bit i = byte i),
 * and the port of the redirect.
 */
struct fnp_ft_rule {
	bool v6;
	u8 proto;
	__be32 sip, dip;		/* IPv4 */
	struct in6_addr sip6, dip6;	/* IPv6 */
	__be16 sport, dport;
	u8 eth[16], ip[40], l4[4];
	u32 eth_set, l4_set;
	u64 ip_set;
	struct fnp_port *out;
};

/* flow table offload (npcommon-ft.c) */
int fnp_setup_tc(struct net_device *ndev, enum tc_setup_type type, void *type_data);
int fnp_ft_parse(struct fnp_port *in, struct flow_rule *rule, struct fnp_ft_rule *m, void *priv);
struct fnp_ft_flow *fnp_ft_find(struct fnp *np, unsigned long cookie);
bool fnp_ft_key_busy(struct fnp *np, const u8 *key, unsigned int len);
void fnp_ft_unlink(struct fnp *np, struct fnp_ft_flow *fl);
void fnp_ft_drop(struct fnp *np, struct fnp_ft_flow *fl);
void fnp_ft_forget(struct fnp *np, void *table, int pi);

/* ethtool statistics names (npcommon-ethtool.c); the values stay in the driver */
void fnp_get_strings(struct net_device *ndev, u32 sset, u8 *data);
int fnp_get_sset_count(struct net_device *ndev, int sset);

#endif /* FORTINET_NPCOMMON_H */
