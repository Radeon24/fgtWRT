// SPDX-License-Identifier: GPL-2.0-only
/*
 * tc matchall + mirred port mirror on the NP6XLite ports (of
 * plan-fwf40f-switchdev-2026-12), part of np6xlite-core.o (included after
 * fnp6x_netdev_ops).
 *
 * ndo_setup_tc keeps TC_SETUP_FT for the flow table (npcommon fnp_setup_tc)
 * and now also takes TC_SETUP_BLOCK: one flow_block_cb per port and clsact
 * direction, as dsa_user_setup_tc_block (net/dsa/user.c). The callback
 * answers TC_SETUP_CLSMATCHALL only. A replace is checked as
 * dsa_user_add_cls_matchall_mirred checks it (fnp6x_mir_check, np6xlite-hw.h).
 *
 * then the hardware step (fnp6x_mir_hw_add), after the RE of the
 * FortiOS module (fields, mode and order
 * in np6xlite-hw.h): source and target must be lan ports, members of the
 * VS of the NP (swdev bridge, not in the VLAN form); one target per VS, up
 * to one filter per source port and direction. Every entry is read,
 * changed in the bits of the mirror only, written and read back by the
 * writers of swdev (fnp6x_swdev_tbl_wr / fnp6x_swdev_reg_wr, swdev_lock);
 * while the mirror is on, fnp6x_mir_overlay keeps its bits in any entry
 * swdev rewrites (STP state, join). A failed write or read back puts
 * everything back and the filter stays in software (extack); a member
 * leaving, the VLAN form and the VS teardown drop the hardware mirror first
 * (filters kept by tc without hardware: delete and add them again).
 * DESTROY puts back what the filter held. Tunables mirror_hw, mirror_cam,
 * mirror_mode; state and hardware readings: debugfs np6xlite/mirror.
 *
 * A filter refused by the hardware step stays in software (not_in_hw): the
 * software mirror (act_mirred on the host) sees only the frames that reach
 * the host. A filter in hardware without skip_sw is also run by tc in
 * software on the frames that reach the host (copied twice): use skip_sw.
 */

np6x_tune(mirror_hw, 1, 0, 1, true,
	  "tc matchall mirred offered to the NP (1, default) or kept in software (0); taken at each filter added");
np6x_tune(mirror_cam, 1, 0, 1, true,
	  "mir_cam_en (bit 19 of 0x4618 and 0x6780) set while the hardware mirror is on (1, default, stock order) or left (0); taken when the mirror turns on");
np6x_tune(mirror_mode, 1, 1, 3, false,
	  "value of igr/egr_mir_mod written for a mirrored source (1, default: FortiOS, 2 and 3 not established); taken when the mirror turns on");

/* swdev writers and lookups, defined after the netdev ops */
static int fnp6x_swdev_tbl_wr(struct fnp6x *np, u32 tbl, u32 idx, const u32 *w);
static int fnp6x_swdev_tbl_rd(struct fnp6x *np, u32 tbl, u32 idx, u32 *d);
static void fnp6x_swdev_reg_wr(struct fnp6x *np, u32 off, u32 val, u32 *rb);
static int fnp6x_swdev_oid(struct fnp6x *np, const struct net_device *ndev);
static void fnp6x_mir_tx_set(struct fnp6x *np, u16 egm);

static const u32 fnp6x_mir_cam_reg[2] = { NP6X_IVS_MAC_CTRL, NP6X_OSW_IVS_MAC_CTRL };

/*
 * Called by fnp6x_swdev_tbl_wr on every entry it writes (swdev_lock): while
 * the mirror is on, the mirror bits of its entries (srctgtact of a source,
 * the context srctgtact[73], the spvact (source, 0) entries) are those of
 * the state, whatever swdev writes there.
 */
static void fnp6x_mir_overlay(struct fnp6x *np, u32 tbl, u32 idx, u32 *d)
{
	const struct fnp6x_mir_hw *m = &np->mirhw;
	unsigned int b, oid;

	if (!m->on)
		return;
	if (tbl == np->l->tbl_port_action) {
		if (idx == NP6X_SWDEV_CTX) {
			if (!np->vl_on)
				fnp6x_mir_ctx_dst_set(d, m->dst);
			return;
		}
		if (idx < NP6X_MIR_OID0 || idx >= NP6X_MIR_OID0 + 16)
			return;
		b = BIT(idx - NP6X_MIR_OID0);
		if ((m->igm | m->egm) & b)
			d[1] = fnp6x_mir_mod_set(d[1], NP6X_MIR_IGR_D1, NP6X_MIR_EGR_D1, m->igm & b,
						 m->egm & b, m->mode);
	} else if (tbl == NP6X_SPVACT && fnp6x_vl_spv_valid(d)) {
		oid = d[0] & 0x3ff;
		if ((d[0] >> 10 & 0xfff) || oid < NP6X_MIR_OID0 || oid >= NP6X_MIR_OID0 + 16)
			return;		/* (port, VID) entries: the VLAN form, never mirrored */
		b = BIT(oid - NP6X_MIR_OID0);
		if ((m->igm | m->egm) & b)
			d[2] = fnp6x_mir_mod_set(d[2], NP6X_MIR_IGR_SPV, NP6X_MIR_EGR_SPV, m->igm & b,
						 m->egm & b, m->mode);
	}
}

/* srctgtact[oid] and its spvact (oid, 0) entries: modes after the state (on) or 0 */
static int fnp6x_mir_src_wr(struct fnp6x *np, unsigned int oid)
{
	struct fnp6x_mir_hw *m = &np->mirhw;
	u32 d[4], b = BIT(oid - NP6X_MIR_OID0);
	bool ig = m->on && (m->igm & b), eg = m->on && (m->egm & b);
	unsigned int i;
	int ret;

	ret = fnp6x_swdev_tbl_rd(np, np->l->tbl_port_action, oid, d);
	if (ret)
		return ret;
	d[1] = fnp6x_mir_mod_set(d[1], NP6X_MIR_IGR_D1, NP6X_MIR_EGR_D1, ig, eg, m->mode);
	ret = fnp6x_swdev_tbl_wr(np, np->l->tbl_port_action, oid, d);
	for (i = 0; !ret && !np->vl_on && i < np->vl_spv_n; i++) {
		const struct fnp6x_vl_spv *e = &np->vl_spv[i];

		if (e->lif != oid || e->vlan)
			continue;
		ret = fnp6x_swdev_tbl_rd(np, NP6X_SPVACT, e->row, d);
		if (ret || !fnp6x_vl_spv_is(d, oid, 0))
			continue;	/* not the entry written by swdev: left */
		d[2] = fnp6x_mir_mod_set(d[2], NP6X_MIR_IGR_SPV, NP6X_MIR_EGR_SPV, ig, eg, m->mode);
		ret = fnp6x_swdev_tbl_wr(np, NP6X_SPVACT, e->row, d);
	}
	return ret;
}

/* target field of the context srctgtact[73]: the target (on) or the value read before */
static int fnp6x_mir_ctx_wr(struct fnp6x *np, bool on)
{
	struct fnp6x_mir_hw *m = &np->mirhw;
	u32 d[4];
	int ret;

	ret = fnp6x_swdev_tbl_rd(np, np->l->tbl_port_action, NP6X_SWDEV_CTX, d);
	if (ret)
		return ret;
	if (on && !m->ctx_wr) {
		m->ctx_sv = fnp6x_mir_ctx_dst(d);
		m->ctx_wr = true;	/* put back even if the read back differs */
	}
	fnp6x_mir_ctx_dst_set(d, on ? m->dst : m->ctx_sv);
	if (on)
		m->dst_wr = m->dst;
	ret = fnp6x_swdev_tbl_wr(np, np->l->tbl_port_action, NP6X_SWDEV_CTX, d);
	if (!on)
		m->ctx_wr = false;
	return ret;
}

/* mir_cam_en, bit 19 of 0x4618 and 0x6780: set (on) or as read before; that bit read back */
static int fnp6x_mir_cam_wr(struct fnp6x *np, bool on)
{
	struct fnp6x_mir_hw *m = &np->mirhw;
	unsigned int i;
	u32 v, nv, rb;
	int ret = 0;

	if (on)
		m->cam_on = true;	/* put back even if a read back differs */
	for (i = 0; i < 2; i++) {
		v = fnp6x_rd(np, fnp6x_mir_cam_reg[i]);
		if (on)
			m->cam_sv[i] = v & NP6X_MIR_CAM_EN;
		nv = on ? v | NP6X_MIR_CAM_EN : (v & ~NP6X_MIR_CAM_EN) | m->cam_sv[i];
		fnp6x_swdev_reg_wr(np, fnp6x_mir_cam_reg[i], nv, &rb);
		if ((rb ^ nv) & NP6X_MIR_CAM_EN) {
			dev_warn(np->dev, "mirror: %#x wrote %08x, read %08x\n", fnp6x_mir_cam_reg[i], nv, rb);
			ret = ret ? ret : -EIO;
		}
	}
	if (!on)
		m->cam_on = false;
	return ret;
}

/*
 * Write the state (masks and target set by the caller). On: the sources
 * whose modes changed, then the target (when new), then mir_cam_en; the first error
 * stops (the caller puts everything back). Off (no source left): mir_cam_en,
 * every source written since on, the target, all tried.
 */
static int fnp6x_mir_hw_sync(struct fnp6x *np, u16 oig, u16 oeg)
{
	struct fnp6x_mir_hw *m = &np->mirhw;
	u16 ch = (oig ^ m->igm) | (oeg ^ m->egm);
	unsigned int b;
	int ret = 0, r;

	if (m->igm | m->egm) {
		if (!m->on) {
			m->mode = READ_ONCE(mirror_mode);
			m->on = true;
		}
		for (b = 0; b < 16 && !ret; b++)
			if (ch & BIT(b)) {
				m->touched |= BIT(b);
				ret = fnp6x_mir_src_wr(np, NP6X_MIR_OID0 + b);
			}
		if (!ret && (!m->ctx_wr || m->dst_wr != m->dst))	/* first, or tc replaced the target */
			ret = fnp6x_mir_ctx_wr(np, true);
		if (!ret && !m->cam_on && READ_ONCE(mirror_cam))
			ret = fnp6x_mir_cam_wr(np, true);
		/* the transmit path gives the host frames of these members to the face */
		fnp6x_mir_tx_set(np, ret ? 0 : m->egm);
		return ret;
	}
	m->on = false;
	fnp6x_mir_tx_set(np, 0);	/* first: no host frame to the face from here on */
	if (m->cam_on)
		ret = fnp6x_mir_cam_wr(np, false);
	for (b = 0; b < 16; b++)
		if (m->touched & BIT(b)) {
			r = fnp6x_mir_src_wr(np, NP6X_MIR_OID0 + b);
			ret = ret ? ret : r;
		}
	m->touched = 0;
	if (m->ctx_wr) {
		r = fnp6x_mir_ctx_wr(np, false);
		ret = ret ? ret : r;
	}
	return ret;
}

/* every filter forgotten, everything put back (swdev_lock) */
static int fnp6x_mir_hw_off(struct fnp6x *np)
{
	struct fnp6x_mir_hw *m = &np->mirhw;
	u16 oig = m->igm, oeg = m->egm;

	memset(m->e, 0, sizeof(m->e));
	m->igm = m->egm = 0;
	return fnp6x_mir_hw_sync(np, oig, oeg);
}

static bool fnp6x_mir_hw_held(const struct fnp6x_mir_hw *m)
{
	unsigned int i;

	for (i = 0; i < NP6X_MIR_ENT_MAX; i++)
		if (m->e[i].used)
			return true;
	return m->on || m->ctx_wr || m->cam_on || m->touched;
}

/*
 * swdev_lock: a member leaves, the VLAN form or the teardown of the VS
 * comes: the hardware mirror goes first (tc keeps its filters, without
 * hardware).
 */
static void fnp6x_mir_hw_drop(struct fnp6x *np, const char *why)
{
	int ret;

	if (!fnp6x_mir_hw_held(&np->mirhw))
		return;
	ret = fnp6x_mir_hw_off(np);
	np->mirhw.drop++;
	if (ret) {
		np->mirhw.fail++;
		np->mirhw.err = ret;
	}
	dev_warn(np->dev, "mirror: hardware mirror dropped (%s, %d): tc filters left without hardware, delete and add them again\n",
		 why, ret);
}

static int fnp6x_mir_slot(const struct fnp6x_mir_hw *m, unsigned long cookie)
{
	unsigned int i;

	for (i = 0; i < NP6X_MIR_ENT_MAX; i++)
		if (m->e[i].used && m->e[i].cookie == cookie)
			return i;
	return -1;
}

/* the hardware step of a checked filter: NP6X_MIR_R_OK when written, else the reason */
static unsigned int fnp6x_mir_hw_add(struct fnp6x_port *src, struct fnp6x_port *dst, bool ingress,
				     unsigned long cookie)
{
	struct fnp6x *np = src->np;
	struct fnp6x_mir_hw *m = &np->mirhw;
	struct fnp6x_mir_hwq q = { .on = READ_ONCE(mirror_hw) };
	u16 oig = m->igm, oeg = m->egm;
	unsigned int why, i;
	int s, fr = -1, ret;

	mutex_lock(&np->swdev_lock);
	s = fnp6x_mir_slot(m, cookie);
	if (s >= 0)
		m->e[s].used = false;	/* tc replaces this filter */
	fnp6x_mir_masks(m->e, NP6X_MIR_ENT_MAX, &m->igm, &m->egm);
	q.vs_up = np->swdev_up;
	q.vlan = np->vl_on;
	q.src = fnp6x_swdev_oid(np, src->ndev);
	q.dst = fnp6x_swdev_oid(np, dst->ndev);
	q.src_in = src->swdev_in;
	q.dst_in = dst->swdev_in;
	q.cur = (m->igm | m->egm) ? m->dst : 0;
	q.srcm = m->igm | m->egm;
	for (i = 0; i < NP6X_MIR_ENT_MAX; i++) {
		if (!m->e[i].used)
			fr = fr < 0 ? (int)i : fr;
		else if (m->e[i].oid == q.src && m->e[i].ig == ingress)
			q.busy = true;
	}
	q.full = fr < 0;
	why = fnp6x_mir_hw_check(&q);
	if (why == NP6X_MIR_R_OK) {
		m->e[fr] = (struct fnp6x_mir_ent){ .cookie = cookie, .oid = q.src, .ig = ingress, .used = true };
		fnp6x_mir_masks(m->e, NP6X_MIR_ENT_MAX, &m->igm, &m->egm);
		m->dst = q.dst;
	}
	ret = (oig ^ m->igm) | (oeg ^ m->egm) || (m->on && m->dst_wr != m->dst) ?
	      fnp6x_mir_hw_sync(np, oig, oeg) : 0;
	if (ret) {
		m->fail++;
		m->err = ret;
		fnp6x_mir_hw_off(np);	/* fail-safe: all put back, every filter in software */
		why = NP6X_MIR_R_HW;
	} else if (why == NP6X_MIR_R_OK) {
		m->add++;
	}
	mutex_unlock(&np->swdev_lock);
	return why;
}

/* DESTROY: what the filter held put back (nothing for a filter in software) */
static void fnp6x_mir_hw_del(struct fnp6x *np, unsigned long cookie)
{
	struct fnp6x_mir_hw *m = &np->mirhw;
	u16 oig, oeg;
	int s, ret;

	mutex_lock(&np->swdev_lock);
	s = fnp6x_mir_slot(m, cookie);
	if (s >= 0) {
		oig = m->igm;
		oeg = m->egm;
		m->e[s].used = false;
		fnp6x_mir_masks(m->e, NP6X_MIR_ENT_MAX, &m->igm, &m->egm);
		ret = fnp6x_mir_hw_sync(np, oig, oeg);
		m->del++;
		if (ret) {
			m->fail++;
			m->err = ret;
			fnp6x_mir_hw_off(np);
		}
	}
	mutex_unlock(&np->swdev_lock);
}

static LIST_HEAD(fnp6x_mir_block_cb_list);

static struct fnp6x_port *fnp6x_mir_port(struct fnp6x *np, const struct net_device *dev)
{
	struct fnp6x_port *p;

	if (!dev || dev->netdev_ops != &fnp6x_netdev_ops)
		return NULL;
	p = netdev_priv(dev);
	return p->np == np ? p : NULL;
}

static unsigned int fnp6x_mir_act(enum flow_action_id id)
{
	switch (id) {
	case FLOW_ACTION_MIRRED:
		return NP6X_MIR_A_MIRROR;
	case FLOW_ACTION_REDIRECT:
		return NP6X_MIR_A_REDIRECT;
	case FLOW_ACTION_MIRRED_INGRESS:
		return NP6X_MIR_A_MIRROR_IN;
	default:
		return NP6X_MIR_A_OTHER;
	}
}

static int fnp6x_mir_replace(struct fnp6x_port *p, struct tc_cls_matchall_offload *cls,
			     bool ingress)
{
	struct netlink_ext_ack *extack = cls->common.extack;
	const struct flow_action *action = &cls->rule->action;
	const struct flow_action_entry *act = &action->entries[0];
	struct fnp6x *np = p->np;
	struct fnp6x_port *dst = NULL;
	struct fnp6x_mir_req r = {
		.chain = cls->common.chain_index,
		.proto_all = cls->common.protocol == htons(ETH_P_ALL),
		.nact = action->num_entries,
		.src = p->idx,
		.dst = -1,
	};
	unsigned int why;

	if (r.nact) {
		r.act = fnp6x_mir_act(act->id);
		r.dev = !!act->dev;
		dst = fnp6x_mir_port(np, act->dev);
		r.np_port = !!dst;
		if (dst)
			r.dst = dst->idx;
	}
	why = fnp6x_mir_check(&r);
	if (why == NP6X_MIR_R_OK && !flow_action_basic_hw_stats_check(action, NULL))
		why = NP6X_MIR_R_STATS;
	if (why == NP6X_MIR_R_OK)
		why = fnp6x_mir_hw_add(p, dst, ingress, cls->cookie);
	if (why == NP6X_MIR_R_OK) {
		netdev_dbg(p->ndev, "mirror %s -> %s (%s) in hardware\n", netdev_name(p->ndev),
			   netdev_name(dst->ndev), ingress ? "ingress" : "egress");
		return 0;
	}
	WRITE_ONCE(np->mir.why[why], np->mir.why[why] + 1);
	NL_SET_ERR_MSG_FMT_MOD(extack, "%s", fnp6x_mir_why[why]);
	return -EOPNOTSUPP;
}

static int fnp6x_mir_block_cb(enum tc_setup_type type, void *type_data, void *cb_priv, bool ingress)
{
	struct fnp6x_port *p = cb_priv;
	struct tc_cls_matchall_offload *cls = type_data;
	struct fnp6x *np = p->np;

	if (!tc_can_offload(p->ndev))
		return -EOPNOTSUPP;
	if (type != TC_SETUP_CLSMATCHALL) {
		WRITE_ONCE(np->mir.other, np->mir.other + 1);
		return -EOPNOTSUPP;
	}
	switch (cls->command) {
	case TC_CLSMATCHALL_REPLACE:
		WRITE_ONCE(np->mir.req, np->mir.req + 1);
		return fnp6x_mir_replace(p, cls, ingress);
	case TC_CLSMATCHALL_DESTROY:
		WRITE_ONCE(np->mir.del, np->mir.del + 1);
		fnp6x_mir_hw_del(np, cls->cookie);	/* nothing for a filter in software */
		return 0;
	default:
		WRITE_ONCE(np->mir.other, np->mir.other + 1);
		return -EOPNOTSUPP;
	}
}

static int fnp6x_mir_block_cb_ig(enum tc_setup_type type, void *type_data, void *cb_priv)
{
	return fnp6x_mir_block_cb(type, type_data, cb_priv, true);
}

static int fnp6x_mir_block_cb_eg(enum tc_setup_type type, void *type_data, void *cb_priv)
{
	return fnp6x_mir_block_cb(type, type_data, cb_priv, false);
}

/* TC_SETUP_BLOCK of a port (rtnl held): bind / unbind its clsact blocks */
static int fnp6x_mir_block(struct fnp6x_port *p, struct flow_block_offload *f)
{
	struct flow_block_cb *block_cb;
	flow_setup_cb_t *cb;

	if (f->binder_type == FLOW_BLOCK_BINDER_TYPE_CLSACT_INGRESS)
		cb = fnp6x_mir_block_cb_ig;
	else if (f->binder_type == FLOW_BLOCK_BINDER_TYPE_CLSACT_EGRESS)
		cb = fnp6x_mir_block_cb_eg;
	else
		return -EOPNOTSUPP;

	f->driver_block_list = &fnp6x_mir_block_cb_list;

	switch (f->command) {
	case FLOW_BLOCK_BIND:
		if (flow_block_cb_is_busy(cb, p, &fnp6x_mir_block_cb_list))
			return -EBUSY;
		block_cb = flow_block_cb_alloc(cb, p, p, NULL);
		if (IS_ERR(block_cb))
			return PTR_ERR(block_cb);
		flow_block_cb_add(block_cb, f);
		list_add_tail(&block_cb->driver_list, &fnp6x_mir_block_cb_list);
		WRITE_ONCE(p->np->mir.bind, p->np->mir.bind + 1);
		return 0;
	case FLOW_BLOCK_UNBIND:
		block_cb = flow_block_cb_lookup(f->block, cb, p);
		if (!block_cb)
			return -ENOENT;
		flow_block_cb_remove(block_cb, f);
		list_del(&block_cb->driver_list);
		WRITE_ONCE(p->np->mir.unbind, p->np->mir.unbind + 1);
		return 0;
	default:
		return -EOPNOTSUPP;
	}
}

static int fnp6x_setup_tc(struct net_device *ndev, enum tc_setup_type type, void *type_data)
{
	if (type == TC_SETUP_BLOCK)
		return fnp6x_mir_block(netdev_priv(ndev), type_data);
	return fnp_setup_tc(ndev, type, type_data);
}

/*
 * debugfs np6xlite/mirror: tc counters, the state of the hardware mirror,
 * then (VS up, swdev_lock) its hardware read: the target field of the
 * context srctgtact[73], igr/egr_mir_mod of srctgtact[65..68], the modes
 * of the spvact (port, 0) entries of swdev, 0x4618 / 0x6780 (bit 19 =
 * mir_cam_en). Reads only.
 */
static int fnp6x_mir_show(struct seq_file *m, void *v)
{
	struct fnp6x *np = dev_get_drvdata(m->private);
	const struct fnp6x_mir_hw *h = &np->mirhw;
	unsigned int i, oid;
	u32 d[4], r0, r1;

	seq_printf(m, "mirror hw %s bind %llu unbind %llu replace %llu destroy %llu other %llu\n",
		   h->on ? "on" : "off", READ_ONCE(np->mir.bind), READ_ONCE(np->mir.unbind),
		   READ_ONCE(np->mir.req), READ_ONCE(np->mir.del), READ_ONCE(np->mir.other));
	seq_puts(m, "refused");
	for (i = 1; i < NP6X_MIR_R_N; i++)
		seq_printf(m, " %u:%llu", i, READ_ONCE(np->mir.why[i]));
	seq_putc(m, '\n');
	for (i = 1; i < NP6X_MIR_R_N; i++)
		seq_printf(m, "  %u %s\n", i, fnp6x_mir_why[i]);
	mutex_lock(&np->swdev_lock);
	seq_printf(m, "hw add %llu del %llu drop %llu fail %llu err %d mode %u target %u igm %#x egm %#x touched %#x ctx_sv %#x%s cam %s (sv %#x %#x) tunables hw %u cam %u mode %u\n",
		   h->add, h->del, h->drop, h->fail, h->err, h->mode, h->dst, h->igm, h->egm, h->touched,
		   h->ctx_sv, h->ctx_wr ? " (written)" : "", h->cam_on ? "on" : "off", h->cam_sv[0],
		   h->cam_sv[1], READ_ONCE(mirror_hw), READ_ONCE(mirror_cam), READ_ONCE(mirror_mode));
	seq_printf(m, "tx mirror_face %u egm %#x face %llu group %llu unknown %llu other %llu (tx_vs_face %u frames %llu) relay %u\n",
		   READ_ONCE(tx_mirror_face), h->txegm, READ_ONCE(np->tx_mir_face[NP6X_TXF_MIRROR]),
		   READ_ONCE(np->tx_mir_face[NP6X_TXF_GROUP]), READ_ONCE(np->tx_mir_face[NP6X_TXF_UNKNOWN]),
		   READ_ONCE(np->tx_mir_face[NP6X_TXF_OTHER]), READ_ONCE(tx_vs_face), READ_ONCE(np->tx_vs_face),
		   READ_ONCE(np->swdev_relay));
	seq_printf(m, "tx mirror_bcast %u face %llu merged %llu merge_skip %llu\n", READ_ONCE(tx_mirror_bcast),
		   READ_ONCE(np->tx_mir_face[NP6X_TXF_BCAST]), READ_ONCE(np->tx_mir_face[NP6X_TXF_MERGED]),
		   READ_ONCE(np->tx_mir_skip[0]));
	seq_printf(m, "tx mirror_unknown %u face %llu merged %llu merge_skip %llu\n", READ_ONCE(tx_mirror_unknown),
		   READ_ONCE(np->tx_mir_face[NP6X_TXF_UFLOOD]), READ_ONCE(np->tx_mir_face[NP6X_TXF_UMERGED]),
		   READ_ONCE(np->tx_mir_skip[1]));
	for (i = 0; i < NP6X_MIR_ENT_MAX; i++)
		if (h->e[i].used)
			seq_printf(m, "  filter %u: oid %u %s -> oid %u\n", i, h->e[i].oid,
				   h->e[i].ig ? "ingress" : "egress", h->dst);
	if (!np->swdev_up) {
		seq_puts(m, "read: no VS\n");
		goto out;
	}
	r0 = fnp6x_rd(np, NP6X_IVS_MAC_CTRL);
	r1 = fnp6x_rd(np, NP6X_OSW_IVS_MAC_CTRL);
	seq_printf(m, "read: 0x4618 %08x 0x6780 %08x mir_cam_en %u %u\n", r0, r1,
		   !!(r0 & NP6X_MIR_CAM_EN), !!(r1 & NP6X_MIR_CAM_EN));
	if (!fnp6x_swdev_tbl_rd(np, np->l->tbl_port_action, NP6X_SWDEV_CTX, d))
		seq_printf(m, "read: srctgtact[%u] %08x %08x target %#x\n", NP6X_SWDEV_CTX, d[0], d[1],
			   fnp6x_mir_ctx_dst(d));
	for (oid = NP6X_PORT_LIF0 + 1; oid < NP6X_PORT_LIF0 + np->bd->nplif; oid++)
		if (!fnp6x_swdev_tbl_rd(np, np->l->tbl_port_action, oid, d))
			seq_printf(m, "read: srctgtact[%u] %08x %08x igr %u egr %u\n", oid, d[0], d[1],
				   d[1] >> NP6X_MIR_IGR_D1 & 3, d[1] >> NP6X_MIR_EGR_D1 & 3);
	for (i = 0; !np->vl_on && i < np->vl_spv_n; i++) {
		const struct fnp6x_vl_spv *e = &np->vl_spv[i];

		if (e->vlan || fnp6x_swdev_tbl_rd(np, NP6X_SPVACT, e->row, d))
			continue;
		seq_printf(m, "read: spvact row %u (lif %u, 0) %08x %08x %08x igr %u egr %u%s\n", e->row,
			   e->lif, d[0], d[1], d[2], d[2] >> NP6X_MIR_IGR_SPV & 3, d[2] >> NP6X_MIR_EGR_SPV & 3,
			   fnp6x_vl_spv_is(d, e->lif, 0) ? "" : " (other entry)");
	}
out:
	mutex_unlock(&np->swdev_lock);
	return 0;
}
