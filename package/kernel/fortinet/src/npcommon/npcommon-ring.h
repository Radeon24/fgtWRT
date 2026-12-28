/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Host descriptor rings of the Fortinet network processor drivers, shared
 * as static inline functions: included by the driver,
 * compiled into its fast path, no indirect call per packet.
 *
 * Before the inclusion the driver defines:
 *   FNP_NP            its state type; members dev (struct device *) and
 *                     napi_dev (struct net_device *, receive buffers)
 *   FNP_RING          its ring type; members size, head, tail, desc, wb,
 *                     skb (struct sk_buff **), buf (dma_addr_t *) and blen
 *                     (u32 *, mapped length, 0: none)
 *   FNP_RX_BUF        receive buffer length
 *   FNP_RX_LEN        optional: length of the next receive buffer, read at
 *                     each refill (default FNP_RX_BUF); recorded in blen[],
 *                     fnp_hw_rxd_fill reads it there
 *   FNP_RX_GFP        optional: zone flags added to the receive buffer
 *                     allocation (default 0, GFP_ATOMIC alone)
 *   FNP_TXD_CTX       type of the per-frame context of fnp_hw_txd_fill
 *   fnp_hw_rxd_fill(np, r, i, dma)            receive descriptor i, its
 *                     write-back cleared, for the buffer at dma
 *   fnp_hw_txd_fill(np, r, i, dma, len, ctx)  transmit descriptor i
 * as inline functions or macros. What stays in the driver: register set-up
 * of the rings, the doorbell and the barrier before it, write-back formats,
 * the receive loop, the reading of the completion index, NAPI and the poll
 * timers, the transmit lock.
 *
 * Moved from the NP6XLite driver without change of behaviour (np-common
 * split).
 */
#ifndef FORTINET_NPCOMMON_RING_H
#define FORTINET_NPCOMMON_RING_H

#include <linux/dma-mapping.h>
#include <linux/netdevice.h>
#include <linux/skbuff.h>

#ifndef FNP_RX_GFP
#define FNP_RX_GFP		0
#endif

/* free entries of a ring, one always kept empty */
static inline unsigned int fnp_ring_room(const FNP_RING *r)
{
	return (r->head + r->size - r->tail - 1) % r->size;
}

/*
 * Memory of a ring (device managed): <desc_len> bytes of descriptors,
 * <wb_len> of write-back, the skb, buffer address and mapped length of
 * each entry.
 */
static inline int fnp_ring_mem(FNP_NP *np, FNP_RING *r, bool tx, size_t desc_len, size_t wb_len)
{
	unsigned int size = r->size;

	r->desc = dmam_alloc_coherent(np->dev, desc_len, &r->desc_dma, GFP_KERNEL);
	r->wb = dmam_alloc_coherent(np->dev, wb_len, &r->wb_dma, GFP_KERNEL);
	r->skb = devm_kcalloc(np->dev, size, sizeof(*r->skb), GFP_KERNEL);
	r->buf = devm_kcalloc(np->dev, size, sizeof(*r->buf), GFP_KERNEL);
	r->blen = devm_kcalloc(np->dev, size, sizeof(*r->blen), GFP_KERNEL);
	if (!r->desc || !r->wb || !r->skb || !r->buf || !r->blen)
		return -ENOMEM;
	return 0;
}

/*
 * Length of the next receive buffer: FNP_RX_LEN when the driver chooses it
 * per buffer (blen[] records it for the unmap and the length check), else
 * the fixed FNP_RX_BUF.
 */
#ifndef FNP_RX_LEN
#define FNP_RX_LEN		FNP_RX_BUF
#endif

/* one receive buffer at the tail of a ring, the doorbell left to the caller */
static inline int fnp_rx_fill_one(FNP_NP *np, FNP_RING *r)
{
	unsigned int i = r->tail, len = FNP_RX_LEN;
	struct sk_buff *skb;
	dma_addr_t dma;

	skb = __netdev_alloc_skb(np->napi_dev, len, GFP_ATOMIC | FNP_RX_GFP);
	if (!skb)
		return -ENOMEM;
	dma = dma_map_single(np->dev, skb->data, len, DMA_FROM_DEVICE);
	if (dma_mapping_error(np->dev, dma)) {
		dev_kfree_skb_any(skb);
		return -ENOMEM;
	}
	r->skb[i] = skb;
	r->buf[i] = dma;
	r->blen[i] = len;
	fnp_hw_rxd_fill(np, r, i, dma);
	r->tail = (i + 1) % r->size;
	return 0;
}

/* the mapping of transmit entry i released, if any */
static inline void fnp_tx_unmap(FNP_NP *np, FNP_RING *r, unsigned int i)
{
	u32 l = r->blen[i];

	if (!l)
		return;
	dma_unmap_single(np->dev, r->buf[i], l, DMA_TO_DEVICE);
	r->blen[i] = 0;
}

/*
 * Transmit entries completed up to <hw> (hardware head, read by the caller
 * from its write-back) released: mapping, skb, head. Nothing if <hw> is not
 * an entry in flight (head..tail). Under the caller's transmit lock.
 * Returns true if an entry was released.
 */
static inline bool fnp_tx_reclaim(FNP_NP *np, FNP_RING *r, unsigned int hw)
{
	bool done = false;

	/* only entries in flight (head..tail) may be released */
	if (hw >= r->size ||
	    (hw + r->size - r->head) % r->size > (r->tail + r->size - r->head) % r->size)
		return false;
	while (r->head != hw) {
		struct sk_buff *skb = r->skb[r->head];

		fnp_tx_unmap(np, r, r->head);
		if (skb) {
			dev_consume_skb_any(skb);
			r->skb[r->head] = NULL;
		}
		r->head = (r->head + 1) % r->size;
		done = true;
	}
	return done;
}

/*
 * One mapped frame put at the tail of a transmit ring (room checked by the
 * caller, under its transmit lock): entry, descriptor, tail. The caller
 * then writes the barrier (wmb) and rings the doorbell. Returns the entry
 * used.
 */
static inline unsigned int fnp_tx_put(FNP_NP *np, FNP_RING *r, struct sk_buff *skb,
				      dma_addr_t dma, u32 len, FNP_TXD_CTX ctx)
{
	unsigned int i = r->tail;

	r->skb[i] = skb;
	r->buf[i] = dma;
	r->blen[i] = len;
	fnp_hw_txd_fill(np, r, i, dma, len, ctx);
	r->tail = (i + 1) % r->size;
	return i;
}

#endif /* FORTINET_NPCOMMON_RING_H */
