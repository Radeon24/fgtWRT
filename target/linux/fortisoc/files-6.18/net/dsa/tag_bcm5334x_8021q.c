// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * DSA 802.1Q-based tag driver for the Broadcom BCM53344 of the Fortinet
 * FortiGate 100E. Its CPU ports are front-end ports of the switch towards
 * an NP6Lite MAC, not a CMIC packet DMA, so the frames carry no Broadcom
 * header: the source and destination port travel in a tag_8021q VLAN.
 */

#include <linux/dsa/8021q.h>
#include <linux/dsa/bcm5334x.h>
#include <linux/etherdevice.h>
#include <linux/if_bridge.h>
#include <linux/mm.h>
#include <linux/slab.h>

#include "tag.h"
#include "tag_8021q.h"

#define BCM5334X_8021Q_NAME "bcm5334x-8021q"

/* changes of the VLAN-aware bridge (include/linux/dsa/bcm5334x.h) */
atomic_t bcm5334x_aware_gen = ATOMIC_INIT(0);
EXPORT_SYMBOL_GPL(bcm5334x_aware_gen);

static bool bcm5334x_8021q_aware(struct dsa_port *dp)
{
	struct net_device *br = dsa_port_bridge_dev_get(dp);

	return br && br_vlan_enabled(br);
}

/*
 * Routed by the host past bridge @br: an untagged unicast frame from the
 * address of the bridge, received by the host (not made by it), that the
 * bridge did not forward (see the caller). A flow table sends such a frame
 * straight to the port the FDB of the bridge names, which for a source
 * received in the bridge VLAN is the member standing in for it, maybe not
 * the right one.
 */
static bool bcm5334x_8021q_routed(struct sk_buff *skb, struct net_device *br)
{
	const struct ethhdr *eth = eth_hdr(skb);

	return skb->skb_iif && !skb_vlan_tag_present(skb) &&
	       !eth_type_vlan(eth->h_proto) &&
	       is_unicast_ether_addr(eth->h_dest) &&
	       ether_addr_equal(eth->h_source, br->dev_addr);
}

static struct sk_buff *bcm5334x_8021q_xmit(struct sk_buff *skb,
					   struct net_device *netdev)
{
	struct dsa_port *dp = dsa_user_to_port(netdev);
	struct net_device *br = dsa_port_bridge_dev_get(dp);
	u16 queue_mapping = skb_get_queue_mapping(skb);
	u8 pcp = netdev_txq_to_tc(netdev, queue_mapping);
	u16 tx_vid = dsa_tag_8021q_standalone_vid(dp);
	struct bridge_vlan_info vinfo;

	/*
	 * Not bridged: the standalone VLAN, whatever offload_fwd_mark says (a
	 * frame received on a bridged port keeps the mark when it is routed
	 * past the bridge, which alone clears it).
	 */
	if (!br)
		goto out;

	/*
	 * Forwarded by the bridge with offload: the bridge VLAN of a
	 * VLAN-unaware bridge, i.e. its whole broadcast domain (the switch
	 * looks the destination up). Otherwise the standalone VLAN reaches
	 * this one port, in a bridge too (see the driver).
	 */
	if (skb->offload_fwd_mark) {
		if (!br_vlan_enabled(br))
			goto bridge_vid;
		/* VLAN-aware bridge: the frame keeps its tag, the real VLAN */
		if (skb_vlan_tagged(skb))
			return skb;
		/* untagged: routed past the bridge, see below */
	}

	/*
	 * The standalone VLAN leaves a port whatever its spanning tree state
	 * (the BPDUs of a blocked port): a bridged port that does not forward
	 * sends its link-local frames only, as the bridge itself does.
	 */
	if (READ_ONCE(dp->stp_state) != BR_STATE_FORWARDING &&
	    !is_link_local_ether_addr(eth_hdr(skb)->h_dest))
		return NULL;

	if (!bcm5334x_8021q_routed(skb, br)) {
		/* marked, untagged, in a VLAN-aware bridge: no VLAN known */
		if (skb->offload_fwd_mark)
			return NULL;
		goto out;
	}
	/*
	 * Routed past the bridge: in the domain the bridge would send it to,
	 * the switch looking the destination up. For a VLAN-aware bridge, the
	 * PVID of the bridge (where the flow table found the port), if the
	 * port is a member: else not sent.
	 */
	if (!br_vlan_enabled(br))
		goto bridge_vid;
	if (br_vlan_get_pvid_rcu(br, &tx_vid) || vid_is_dsa_8021q(tx_vid) ||
	    br_vlan_get_info_rcu(netdev, tx_vid, &vinfo))
		return NULL;
	__vlan_hwaccel_put_tag(skb, htons(ETH_P_8021Q),
			       (pcp << VLAN_PRIO_SHIFT) | tx_vid);
	return skb;

bridge_vid:
	tx_vid = dsa_tag_8021q_bridge_vid(dsa_port_bridge_num_get(dp));
out:
	return dsa_8021q_xmit(skb, netdev, ETH_P_8021Q,
			      (pcp << VLAN_PRIO_SHIFT) | tx_vid);
}

static struct sk_buff *bcm5334x_8021q_rcv(struct sk_buff *skb,
					  struct net_device *netdev)
{
	int src_port = -1, switch_id = -1, vbid = -1, vid = -1;

	/*
	 * The switch tags every frame towards its CPU port. Without a tag
	 * (dsa_8021q_rcv would take bytes of the frame for one) the frame is
	 * dropped.
	 */
	if (!skb_vlan_tag_present(skb) &&
	    (eth_hdr(skb)->h_proto != htons(ETH_P_8021Q) ||
	     !pskb_may_pull(skb, VLAN_HLEN)))
		return NULL;

	dsa_8021q_rcv(skb, &src_port, &switch_id, &vbid, &vid);

	/*
	 * An internal VID of a translated 802.1Q device: its user port, the
	 * frame given back the VID it had on the wire (switch driver).
	 */
	if (src_port < 0 && vbid < 1 && vid > 0) {
		struct dsa_switch *ds = netdev->dsa_ptr->ds;
		struct bcm5334x_tagger_data *td = bcm5334x_tagger_data(ds);
		u32 x = td ? READ_ONCE(td->xlt[vid]) : 0;

		if (x & BCM5334X_XLT_VALID) {
			struct dsa_port *dp;
			u16 tci = skb_vlan_tag_get(skb);

			dp = dsa_to_port(ds, FIELD_GET(BCM5334X_XLT_PORT, x));
			if (!dp || !dsa_port_is_user(dp) || !dp->user)
				return NULL;
			skb->dev = dp->user;
			__vlan_hwaccel_put_tag(skb, htons(ETH_P_8021Q),
					       (tci & ~VLAN_VID_MASK) |
					       FIELD_GET(BCM5334X_XLT_VID, x));
			return skb;
		}
	}
	/*
	 * Any other VID is a VLAN of the VLAN-aware bridge: the source port is
	 * unknown, a member of the VLAN stands in for it (hardware learns).
	 */
	if (src_port < 0 && vbid < 1 && vid <= 0)
		return NULL;

	skb->dev = dsa_tag_8021q_find_user(netdev, src_port, switch_id,
					    vid, vbid);
	if (!skb->dev)
		return NULL;

	/*
	 * A bridged port stays in its standalone VLAN for the frames the host
	 * sends, but receives in the bridge VLAN: never trust that VID then,
	 * but for the link-local frames the switch classifies there by
	 * protocol (STP, LLDP, 802.1X, LACP: to the CPU port alone, with
	 * their source port, see the switch driver).
	 */
	if (src_port >= 0 && dsa_port_bridge_dev_get(dsa_user_to_port(skb->dev)) &&
	    !is_link_local_ether_addr(eth_hdr(skb)->h_dest))
		return NULL;

	/* such a VID only exists on the ports of a VLAN-aware bridge */
	if (src_port < 0 && vbid < 1 &&
	    !bcm5334x_8021q_aware(dsa_user_to_port(skb->dev)))
		return NULL;

	if (likely(!is_link_local_ether_addr(eth_hdr(skb)->h_dest)))
		dsa_default_offload_fwd_mark(skb);

	return skb;
}

static int bcm5334x_8021q_connect(struct dsa_switch *ds)
{
	struct bcm5334x_tagger_data *td;

	td = kvzalloc(sizeof(*td), GFP_KERNEL);
	if (!td)
		return -ENOMEM;
	ds->tagger_data = td;
	return 0;
}

static void bcm5334x_8021q_disconnect(struct dsa_switch *ds)
{
	kvfree(ds->tagger_data);
	ds->tagger_data = NULL;
}

static const struct dsa_device_ops bcm5334x_8021q_netdev_ops = {
	.name			= BCM5334X_8021Q_NAME,
	.proto			= DSA_TAG_PROTO_BCM5334X_8021Q,
	.xmit			= bcm5334x_8021q_xmit,
	.rcv			= bcm5334x_8021q_rcv,
	.connect		= bcm5334x_8021q_connect,
	.disconnect		= bcm5334x_8021q_disconnect,
	.needed_headroom	= VLAN_HLEN,
	.promisc_on_conduit	= true,
};

MODULE_DESCRIPTION("DSA tag driver for the Broadcom BCM5334x, using VLAN");
MODULE_LICENSE("GPL");
MODULE_ALIAS_DSA_TAG_DRIVER(DSA_TAG_PROTO_BCM5334X_8021Q, BCM5334X_8021Q_NAME);

module_dsa_tag_driver(bcm5334x_8021q_netdev_ops);
