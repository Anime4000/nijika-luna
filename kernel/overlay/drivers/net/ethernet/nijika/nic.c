// SPDX-FileCopyrightText: 2026 Andre Ziviani
// SPDX-License-Identifier: GPL-2.0-or-later
// Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/odi_nic.c,
// commit 6aa8212479e2f3312003a5075f4791d95570694a.
// Changed for Nijika Luna, 2026-12-25: names, one network device (eth0, the host port) in
// place of five, largest MTU set, no hook for the watchdog driver of ODI OSS.
/*
 * nic.c -- the RTL9602C CPU-port Ethernet NIC: one RX ring (and, with
 * nijika_nic.omci_ring, a second one the switch routes OMCI to) and one TX ring
 * behind one net_device, plus two entry points for nj_omci.c
 * (nic.h): an RX hook, so OMCI frames reach omcid without a
 * net_device of their own, and a TX call with caller-filled descriptor
 * words.
 *
 * Scope: a bridge ONU with management on br0. No multi-WAN, no bridge
 * shortcut (the kernel bridge does it), no external switch, no hardware
 * LSO, no descriptors in SRAM.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include <linux/interrupt.h>
#include <linux/dma-mapping.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <asm/addrspace.h> /* CPHYSADDR() */
#include <asm/mach-rtl9602c/rlx5281.h>
#include <linux/ethtool.h>
#include <linux/if_ether.h>
#include <linux/platform_device.h>
#include <linux/atomic.h>
#include <linux/jiffies.h>
#include <linux/workqueue.h>
#include <linux/reboot.h>
#include <linux/notifier.h>
#include <linux/panic_notifier.h>
#include <linux/unaligned.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/rtnetlink.h>
#include <asm/mach-rtl9602c/irq.h>
#include <asm/mach-rtl9602c/regs.h>

#include "nic_hw.h"
#include "nic.h"

/* The NIC interrupt as a Linux irq: board source 26 plus the irqchip base. */
#define NJ_NIC_IRQ_NUM		RTL9602C_VIRQ(RTL9602C_IRQ_GMAC)

#define DRV_NAME "nijika_nic"

/* Development tracing, off by default: the first interrupts and RX
 * descriptors, the ring register read-backs at open, and a state dump
 * 15 s and 45 s after the first open (nj_state_dump_work()). The storm
 * guard in nj_irq() stays on regardless.
 */
static bool nj_nic_debug;
module_param_named(debug, nj_nic_debug, bool, 0644);
MODULE_PARM_DESC(debug, "trace the first interrupts and RX descriptors, dump the NIC state after open (default off)");

/* nijika_nic.omci_ring: run the second RX ring and route the OMCI frames to
 * it, or (the default) run ring 1 alone, with the same register values as
 * before the OMCI ring existed. Both rings are allocated and served either
 * way; the parameter switches multi-ring RX on or off, at once when a
 * device is open (nj_nic_omci_ring_set(), nj_rx_multi_apply()).
 */
static bool nj_nic_omci_ring;

/* ---- MMIO access -------------------------------------------------------
 *
 * The registers are not all 32 bits wide, so every access names its width.
 */
static void __iomem *nj_mmio;

static inline u32 nj_r32(u32 off) { return readl(nj_mmio + off); }
static inline void nj_w32(u32 off, u32 val) { writel(val, nj_mmio + off); }
static inline u16 nj_r16(u32 off) { return readw(nj_mmio + off); }
static inline void nj_w16(u32 off, u16 val) { writew(val, nj_mmio + off); }
static inline u8 nj_r8(u32 off) { return readb(nj_mmio + off); }
static inline void nj_w8(u32 off, u8 val) { writeb(val, nj_mmio + off); }

/* Descriptor stores the DMA engine must see before the next store: the
 * body of a descriptor before its ownership bit, and every returned
 * ownership bit before the engine is stopped. A sync, which drains the
 * write buffer. Not wmb(): the kernel is built as CPU_R3000, where
 * wmb() emits no instruction (rtl9602c-barrier.h).
 */
#define nj_dma_wmb()	rtl9602c_sync()

/* ---- Net devices and switch-port mapping -------------------------------
 *
 * RX frames are handed to the device that claims their source port.
 * There is one device, eth0: the host port, and the catch-all.
 */
#define NJ_PORT_CATCHALL	NJ_NIC_DEV_PORT_CATCHALL	/* eth0: never matched by src_port_num */
#define NJ_PORT_LAN0		NJ_NIC_DEV_PORT_LAN0		/* eth0.2 */
#define NJ_PORT_LAN1		NJ_NIC_DEV_PORT_LAN1		/* eth0.3 */
#define NJ_PORT_NONE		NJ_NIC_DEV_PORT_NONE		/* nas0, pon0: no traffic reaches these here */

#define NJ_NUM_DEVS 1

struct nj_port {
	struct net_device *dev;
	unsigned int port;		/* NJ_PORT_* -- which src_port_num this device claims */
};

/* ---- Shared NIC state: one ring set behind the net_device -------
 *
 * Two RX rings, the second in use only with nijika_nic.omci_ring on
 * (multi-ring RX). NJ_RXR_DATA is ring 1, which takes every frame of
 * internal priority 0 to 6 (all of them with one ring): the host side, the
 * management traffic, ARP. NJ_RXR_OMCI is the ring the switch then routes
 * priority 7 to, the priority
 * of the OMCI frames it traps (nic_hw.h, NJ_NIC_OMCI_PRIO), so a
 * flood from the host side that keeps ring 1 full cannot take the
 * descriptors OMCI needs: with one ring, another open implementation's
 * measurements on this chip lost 8 of 440 OMCI messages of a registration
 * under a host flood, and none of 442 with the second ring. Every poll
 * serves the OMCI ring first. Both rings go through the same frame path
 * (nj_rx_ring()), so the PON-port drop and the RX hooks apply alike.
 */
enum { NJ_RXR_DATA, NJ_RXR_OMCI, NJ_RXR_NUM };

struct nj_rxr {
	struct nj_rx_desc *desc;
	dma_addr_t dma;
	struct sk_buff **skb;
	unsigned int depth;
	unsigned int head;	/* next descriptor to inspect */
	u32 taken;		/* descriptors taken back from this ring */
};

static const unsigned int nj_rxr_depth[NJ_RXR_NUM] = {
	[NJ_RXR_DATA] = NJ_RX_RING_DEPTH,
	[NJ_RXR_OMCI] = NJ_RX2_RING_DEPTH,
};

struct nijika_nic {
	struct nj_rxr rx[NJ_RXR_NUM];

	struct nj_tx_desc *tx_ring;
	dma_addr_t tx_ring_dma;
	/* Per-slot TX bounce buffers (callers hand raw payloads, copied into
	 * a buffer we own), with the mapping nj_tx_reclaim() unmaps.
	 */
	void **tx_buf;
	dma_addr_t *tx_dma;
	unsigned int *tx_len;

	unsigned int tx_tail;	/* next descriptor to fill */
	unsigned int tx_reclaim;	/* next descriptor to reclaim */
	/* The TX ring exists and the hardware runs: set under lock once the
	 * first open is done, cleared under lock first thing in the last
	 * stop, before anything is torn down. nj_nic_xmit_raw() has no
	 * net_device to stop, so it asks this under the same lock it holds
	 * for every ring access.
	 */
	bool tx_up;

	struct napi_struct napi;
	struct net_device *napi_dev;	/* NAPI is device-scoped; any of ours will do */
	spinlock_t lock;

	struct nj_port ports[NJ_NUM_DEVS];
	int irq_requested;

	/* Interrupt-storm guard (nic_hw.h, nj_irq_storm_note()): more
	 * than NJ_IRQ_STORM_TRIP_COUNT interrupts that do no work within
	 * NJ_IRQ_STORM_WINDOW_MS mask the NIC and disable the line. A masked,
	 * limping boot beats a silent livelock. A NIC left
	 * that way stays so until a restart.
	 */
	struct nj_irq_storm irq_storm;
	int irq_storm_tripped;

	/* The development state dump, after the first open only
	 * (nijika_nic.debug).
	 */
	struct delayed_work state_dump_work;
	int state_dump_fire;		/* 0 before first firing, 1 after it */

	/* TX reclaim runs from NAPI (RX and the TX-completion interrupt) and
	 * from ndo_start_xmit. Two safety nets cover an interrupt that does
	 * not come, so a missing TOK is the old polled behaviour and never a
	 * TX stall: tx_stall_work, while the queues are stopped (a stopped
	 * queue no longer calls ndo_start_xmit, and with no RX traffic nothing
	 * else would wake it), and tx_backstop_work, armed by every frame
	 * queued and re-armed while descriptors remain in flight.
	 */
	struct delayed_work tx_stall_work;
	struct delayed_work tx_backstop_work;

	/* Diagnostic counters (/proc/nijika_nic, the dump, the pre-reset line),
	 * read without locking.
	 */
	unsigned int irq_entries;
	unsigned int napi_polls;
	unsigned int tok_irqs;		/* entries with the TX-completion bit set */
	unsigned int tok_work;		/* ... of which scheduled a reclaim */
	unsigned int tok_idle;		/* ... of which found nothing to reclaim */
	unsigned int tx_queued;		/* frames queued, under nj.lock */
	u32 tok_seen_queued;		/* tx_queued at the last idle TOK, irq context only */
	unsigned int backstop_reclaims;	/* work runs that freed descriptors the interrupt had not */

	/* RX descriptors the poll has taken back from the hardware, frames
	 * and drops alike: a measure of RX progress. Never reset, so
	 * a reader only ever looks at the difference.
	 */
	u32 rx_taken;

	/* Frames from the PON port (/proc/nijika_nic): every one handed to the
	 * RX hooks, OMCI included, and the ones no hook took, dropped before
	 * a net_device. rx_pon_dropped stays 0 while the switch keeps the
	 * fibre away from the CPU port.
	 */
	u32 rx_pon;
	u32 rx_pon_dropped;
	u32 rx_split_dropped;

	/* The parking ring for RX rings 3 to 6 (nic_hw.h, "Multi-ring
	 * RX"): two descriptors the CPU owns, and a buffer they point at so
	 * that even a stray engine write lands in memory of ours.
	 */
	struct nj_rx_desc *park;
	dma_addr_t park_dma;

	/* rx2_routed: multi-ring RX is on and priority 7 goes to the OMCI
	 * ring (nijika_nic.omci_ring, nj_rx_multi_apply()). rx2_other counts
	 * frames on it that are not OMCI (a host frame that arrived with
	 * priority 7), which take its descriptors too.
	 */
	int rx2_routed;
	u32 rx2_other;

	/* RX_NO_DESC_CNT folded in at every poll: frames the engine dropped
	 * with no free descriptor, on either ring.
	 */
	u32 rx_missed;
	u16 rx_missed_last;
};

static struct nijika_nic nj;

/* A platform device only so the DMA API has a struct device with a DMA
 * mask: the MIPS dma-mapping code dereferences dev->coherent_dma_mask, and
 * a NULL device hangs the first ndo_open silently.
 */
static struct platform_device *nj_pdev;

/* ---- RX classification hooks: nj_nic_rxhook_register -----------------
 *
 * nj_omci.c registers here instead of opening its own net_device.
 */

#define NJ_MAX_RXHOOKS 8

struct nj_rxhook {
	int used;
	int portmask;
	int priority;
	nj_rxhook_fn fn;
};

static struct nj_rxhook nj_rxhooks[NJ_MAX_RXHOOKS];
static DEFINE_SPINLOCK(nj_rxhook_lock);

/* Returns 0, or -1 when the table is full. */
int nj_nic_rxhook_register(int portmask, int priority, nj_rxhook_fn rx)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&nj_rxhook_lock, flags);
	for (i = 0; i < NJ_MAX_RXHOOKS; i++) {
		if (!nj_rxhooks[i].used) {
			nj_rxhooks[i].used = 1;
			nj_rxhooks[i].portmask = portmask;
			nj_rxhooks[i].priority = priority;
			nj_rxhooks[i].fn = rx;
			break;
		}
	}
	spin_unlock_irqrestore(&nj_rxhook_lock, flags);
	if (i == NJ_MAX_RXHOOKS) {
		pr_warn(DRV_NAME ": rxhook table full, portmask 0x%x priority %d dropped\n",
			portmask, priority);
		return -1;
	}
	pr_info(DRV_NAME ": rxhook portmask 0x%x priority %d registered\n", portmask, priority);
	return 0;
}

/* Walk the matching hooks from the highest priority down, until one
 * consumes the frame. Returns nonzero when the frame
 * was consumed (and freed, or taken over), 0 when the caller should
 * deliver it to the net device.
 */
static int nj_dispatch_rxhooks(const struct nj_rx_desc *d, unsigned int src_port,
				struct sk_buff *skb)
{
	struct nj_rx_words info = { d->opts1, d->addr, d->opts2, d->opts3 };
	int done_prio = INT_MAX;

	for (;;) {
		struct nj_rxhook *best = NULL;
		unsigned long flags;
		nj_rxhook_fn fn;
		int i, ret;

		spin_lock_irqsave(&nj_rxhook_lock, flags);
		for (i = 0; i < NJ_MAX_RXHOOKS; i++) {
			if (!nj_rxhooks[i].used)
				continue;
			if (!(nj_rxhooks[i].portmask & (1 << src_port)))
				continue;
			if (nj_rxhooks[i].priority >= done_prio)
				continue;
			if (!best || nj_rxhooks[i].priority > best->priority)
				best = &nj_rxhooks[i];
		}
		fn = best ? best->fn : NULL;
		if (best)
			done_prio = best->priority;
		spin_unlock_irqrestore(&nj_rxhook_lock, flags);

		if (!fn)
			return 0;
		ret = fn(skb, &info);
		if (ret == NJ_RXHOOK_STOP) {
			dev_kfree_skb(skb);
			return 1;
		}
		if (ret == NJ_RXHOOK_STOP_NOFREE)
			return 1;
	}
}

/* ---- TX with caller-filled descriptor words ---------------------------
 *
 * nj_omci.c sends OMCI replies with an explicit destination port and GEM
 * stream, not through ndo_start_xmit. struct nj_tx_words is the
 * descriptor itself (nic.h): the port mask is in opts3, not opts1.
 */
/* opts1 bits the caller may set; own, eor, fs, ls and the length are ours. */
#define NJ_TXINFO_OPTS1_KEEP	(NJ_TXD_IP_CSUM | NJ_TXD_L4_CSUM | NJ_TXD_BIT25 | (1U << 24) | \
				 NJ_TXD_ADD_CRC | NJ_TXD_BIT22 | NJ_TXD_NO_LEARN | (7U << 18))

static int nj_nic_xmit_desc(unsigned int port_mask, unsigned int prio, int dislrn,
			      const void *data, unsigned int len);
static int nj_nic_xmit_raw(u32 opts1, u32 opts2, u32 opts3,
			     const void *data, unsigned int len);

/* A raw frame, its length, and the descriptor words the caller filled. */
int nj_nic_tx_words(const void *frame, unsigned short len, const struct nj_tx_words *tx)
{
	if (!frame || !tx)
		return -1;
	if (len > NJ_NIC_RX_BUF_SIZE)
		len = NJ_NIC_RX_BUF_SIZE;
	return nj_nic_xmit_raw(tx->opts1 & NJ_TXINFO_OPTS1_KEEP, tx->opts2, tx->opts3,
				frame, len);
}

/* ---- Ring setup --------------------------------------------------------
 *
 * dma_alloc_coherent gets the uncached mapping and the physical address
 * atomically, with no manual KSEG1 aliasing or cache writeback.
 */
/* One RX ring, every descriptor handed to the hardware with a mapped
 * buffer. The base must be NJ_DESC_ALIGN-aligned, or the engine and the
 * driver disagree about the ring without any error.
 */
static int nj_rxr_alloc(struct device *dev, struct nj_rxr *r, unsigned int depth)
{
	unsigned int i;

	r->depth = depth;
	r->head = 0;
	r->desc = dma_alloc_coherent(dev, sizeof(*r->desc) * depth, &r->dma, GFP_KERNEL);
	r->skb = kcalloc(depth, sizeof(*r->skb), GFP_KERNEL);
	if (!r->desc || !r->skb)
		return -ENOMEM;
	if (!nj_desc_aligned(r->desc, (u32)r->dma)) {
		pr_err(DRV_NAME ": rx ring base not %u-byte aligned (virt %p dma 0x%08x)\n",
		       NJ_DESC_ALIGN, r->desc, (u32)r->dma);
		return -EFAULT;
	}

	for (i = 0; i < depth; i++) {
		struct sk_buff *skb = dev_alloc_skb(NJ_NIC_RX_ALLOC);
		dma_addr_t dma;

		if (!skb)
			return -ENOMEM;
		dma = dma_map_single(dev, skb->data, NJ_NIC_RX_ALLOC, DMA_FROM_DEVICE);
		if (dma_mapping_error(dev, dma)) {
			dev_kfree_skb(skb);
			return -ENOMEM;
		}
		r->skb[i] = skb;
		r->desc[i].addr = (u32)dma;
		r->desc[i].opts1 = NJ_RXD_HANDOFF((i == depth - 1) ? NJ_RXD_WRAP : 0);
		r->desc[i].opts2 = 0;
		r->desc[i].opts3 = 0;
	}
	return 0;
}

static int nj_rings_alloc(struct device *dev)
{
	size_t tx_sz = sizeof(struct nj_tx_desc) * NJ_TX_RING_DEPTH;
	unsigned int i;
	int ret;

	for (i = 0; i < NJ_RXR_NUM; i++) {
		ret = nj_rxr_alloc(dev, &nj.rx[i], nj_rxr_depth[i]);
		if (ret)
			return ret;
	}

	/* The parking ring and its buffer, one coherent page: the
	 * descriptors zeroed (CPU-owned, so the engine never writes them),
	 * the last one marked as the end of the ring.
	 */
	nj.park = dma_alloc_coherent(dev, NJ_NIC_PARK_ALLOC, &nj.park_dma, GFP_KERNEL);
	if (!nj.park)
		return -ENOMEM;
	if (!nj_desc_aligned(nj.park, (u32)nj.park_dma)) {
		pr_err(DRV_NAME ": parking ring not %u-byte aligned (virt %p dma 0x%08x)\n",
		       NJ_DESC_ALIGN, nj.park, (u32)nj.park_dma);
		return -EFAULT;
	}
	for (i = 0; i < NJ_NIC_RX_PARK_DEPTH; i++) {
		nj.park[i].addr = (u32)nj.park_dma + NJ_NIC_PARK_BUF_OFF;
		nj.park[i].opts1 = (i == NJ_NIC_RX_PARK_DEPTH - 1) ? NJ_RXD_WRAP : 0;
		nj.park[i].opts2 = 0;
		nj.park[i].opts3 = 0;
	}

	nj.tx_ring = dma_alloc_coherent(dev, tx_sz, &nj.tx_ring_dma, GFP_KERNEL);
	nj.tx_buf = kcalloc(NJ_TX_RING_DEPTH, sizeof(*nj.tx_buf), GFP_KERNEL);
	nj.tx_dma = kcalloc(NJ_TX_RING_DEPTH, sizeof(*nj.tx_dma), GFP_KERNEL);
	nj.tx_len = kcalloc(NJ_TX_RING_DEPTH, sizeof(*nj.tx_len), GFP_KERNEL);
	if (!nj.tx_ring || !nj.tx_buf || !nj.tx_dma || !nj.tx_len)
		return -ENOMEM;

	if (!nj_desc_aligned(nj.tx_ring, (u32)nj.tx_ring_dma)) {
		pr_err(DRV_NAME ": tx ring base not %u-byte aligned (virt %p dma 0x%08x)\n",
		       NJ_DESC_ALIGN, nj.tx_ring, (u32)nj.tx_ring_dma);
		return -EFAULT;
	}

	for (i = 0; i < NJ_TX_RING_DEPTH; i++) {
		nj.tx_ring[i].opts1 = (i == NJ_TX_RING_DEPTH - 1) ? NJ_TXD_WRAP : 0;
	}

	/* The hardware starts ring 1 and the TX ring at index 0 after
	 * nj_reset_hw(), so a reopen after the last close starts ours there
	 * too. The OMCI ring starts where its engine index is, once
	 * multi-ring RX is turned on (nj_rx_multi_apply()).
	 */
	nj.tx_tail = 0;
	nj.tx_reclaim = 0;

	return 0;
}

/* Every non-NULL skb slot is a buffer the ring owns and that is still
 * mapped at desc[i].addr: nj_rxr_alloc() fills a slot only once its
 * mapping succeeded, and nj_rx_ring() swaps a slot only for a replacement
 * that is already mapped. A slot is filled only when desc was allocated.
 */
static void nj_rxr_free(struct device *dev, struct nj_rxr *r)
{
	unsigned int i;

	if (r->skb) {
		for (i = 0; i < r->depth; i++) {
			if (!r->skb[i])
				continue;
			dma_unmap_single(dev, r->desc[i].addr,
					 NJ_NIC_RX_ALLOC, DMA_FROM_DEVICE);
			dev_kfree_skb(r->skb[i]);
		}
		kfree(r->skb);
		r->skb = NULL;
	}
	if (r->desc)
		dma_free_coherent(dev, sizeof(*r->desc) * r->depth, r->desc, r->dma);
	r->desc = NULL;
}

static void nj_rings_free(struct device *dev)
{
	unsigned int i;

	for (i = 0; i < NJ_RXR_NUM; i++)
		nj_rxr_free(dev, &nj.rx[i]);
	if (nj.park)
		dma_free_coherent(dev, NJ_NIC_PARK_ALLOC, nj.park, nj.park_dma);
	nj.park = NULL;
	if (nj.tx_buf) {
		for (i = 0; i < NJ_TX_RING_DEPTH; i++) {
			if (!nj.tx_buf[i])
				continue;
			dma_unmap_single(dev, nj.tx_dma[i], nj.tx_len[i], DMA_TO_DEVICE);
			kfree(nj.tx_buf[i]);
		}
		kfree(nj.tx_buf);
		nj.tx_buf = NULL;
	}
	kfree(nj.tx_dma);
	nj.tx_dma = NULL;
	kfree(nj.tx_len);
	nj.tx_len = NULL;
	if (nj.tx_ring)
		dma_free_coherent(dev, sizeof(struct nj_tx_desc) * NJ_TX_RING_DEPTH,
				   nj.tx_ring, nj.tx_ring_dma);
	nj.tx_ring = NULL;
}

/* ---- Hardware init, in the required order ------------------------------ */

/* A clock-gate cycle of the NIC block, not a register soft reset.
 * NJ_SOC_BLOCK_EN is defined as its KSEG1 alias; ioremap() takes the
 * physical address (a KSEG1 value maps a page that does not exist, and the
 * first readl hangs with no exception).
 */
static void nj_reset_hw(void)
{
	void __iomem *blk = ioremap(CPHYSADDR(NJ_SOC_BLOCK_EN), 4);

	if (!blk) {
		pr_warn(DRV_NAME ": could not map the block-enable register, skipping the clock-gate cycle\n");
		return;
	}
	writel(readl(blk) & ~NJ_SOC_BLOCK_EN_NIC, blk);
	mdelay(10);
	writel(readl(blk) | NJ_SOC_BLOCK_EN_NIC, blk);
	iounmap(blk);
}

/* RX checksum and jumbo, every interrupt source acked, TX config and the
 * CPU tag engine.
 */
static void nj_init_hw_mac(void)
{
	nj_w8(NJ_NIC_CTRL + 3 /* CTRL is the byte at offset 0x3B of the 0x38 word */,
	       NJ_NIC_CTRL_RX_CSUM | NJ_NIC_CTRL_RX_JUMBO);

	nj_w16(NJ_NIC_IRQ_STATUS, NJ_NIC_IRQ_ALL);
	nj_w32(NJ_NIC_RING_IRQ_STATUS, 0xFFFFFFFFU);

	/* RING_IRQ_MASK/RING_IRQ_STATUS are the separate sources of RX rings
	 * 2-6, used only with FIFO_CFG RING_IRQS set. With it clear, ring 1
	 * and the OMCI ring both interrupt through IRQ_MASK/IRQ_STATUS
	 * (IRQ_RX_OK), which is all nj_irq() reads and acks. Unmasking here
	 * (or setting RING_IRQS) could route a ring through a status nj_irq()
	 * never acks: an interrupt that re-asserts forever.
	 */
	nj_w32(NJ_NIC_RING_IRQ_MASK, 0x0U);

	nj_w32(NJ_NIC_TX_CFG, NJ_NIC_TX_CFG_VAL);

	/* The CPU tag engine off, then on with the full profile: written once
	 * with the final value, it stays in a stale state.
	 */
	nj_w32(NJ_NIC_TAG_CTRL, 0);
	nj_w32(NJ_NIC_TAG_CTRL, NJ_NIC_TAG_CTRL_ON);

	/* VDSL and PON port fields: 0. The LAN and management path does not
	 * use them, and their switch-side port numbers are not documented.
	 */
	nj_w32(NJ_NIC_TAG_CTRL1, NJ_NIC_TAG1_VAL(0, 0, NJ_NIC_TAG1_SID0));
}

/* The ring bases, the RX ring depth and count, flow control and pause. */
static void nj_init_hw_rings(void)
{
	struct nj_rxr *r1 = &nj.rx[NJ_RXR_DATA], *r2 = &nj.rx[NJ_RXR_OMCI];

	pr_info(DRV_NAME ": tx ring phys 0x%08x (%u entries), rx ring phys 0x%08x (%u entries), omci ring phys 0x%08x (%u entries)\n",
		(u32)nj.tx_ring_dma, NJ_TX_RING_DEPTH, (u32)r1->dma, r1->depth,
		(u32)r2->dma, r2->depth);

	nj_w32(NJ_NIC_TX1_RING, (u32)nj.tx_ring_dma);
	nj_w32(NJ_NIC_TX1_INDEX, 0);
	if (nj_nic_debug)
		pr_info(DRV_NAME ": tx1_ring wrote 0x%08x read back 0x%08x, tx1_index read back 0x%08x\n",
			(u32)nj.tx_ring_dma, nj_r32(NJ_NIC_TX1_RING), nj_r32(NJ_NIC_TX1_INDEX));

	nj_w32(NJ_NIC_RX1_RING, (u32)r1->dma);
	r1->head = 0;

	/* RX1_LAST is the depth minus one, 12 bits split low byte / high
	 * nibble; RX1_CPU_IDX and the two thresholds are single bytes of one
	 * word (nic_hw.h), and a wider write clobbers its neighbours.
	 * Every one of them fits its low byte (the BUILD_BUG_ONs in
	 * nj_nic_init()), so no high nibble is written.
	 */
	nj_w8(NJ_NIC_RX1_LAST, (u8)((NJ_RX_RING_DEPTH - 1) & 0xFF));
	nj_w8(NJ_NIC_RX1_LAST_HI, (u8)(((NJ_RX_RING_DEPTH - 1) >> 8) & 0x0F));

	/* Flow control: every descriptor starts out handed to the hardware,
	 * and nj_rx_cpu_idx_update() moves the index along from here.
	 */
	nj_w8(NJ_NIC_FC_ON_LEVEL, NJ_NIC_FC_ON);
	nj_w8(NJ_NIC_FC_OFF_LEVEL, NJ_NIC_FC_OFF);
	nj_w8(NJ_NIC_RX1_CPU_IDX, (u8)nj_nic_rx_cpu_idx(0, NJ_RX_RING_DEPTH));

	if (nj_nic_debug)
		pr_info(DRV_NAME ": rx1_ring wrote 0x%08x read back 0x%08x, rx1_last read back %u/%u, fc word read back 0x%08x\n",
			(u32)r1->dma, nj_r32(NJ_NIC_RX1_RING),
			nj_r8(NJ_NIC_RX1_LAST), nj_r8(NJ_NIC_RX1_LAST_HI), nj_r32(NJ_NIC_RX1_CPU_IDX));

	/* The OMCI ring and rings 3 to 6 are left alone here: with RUN1
	 * MULTI_RX clear the engine runs ring 1 only, and nj_rx_multi_apply()
	 * programs them when multi-ring RX is turned on.
	 */

	nj_w32(NJ_NIC_R13FC, 0);

	nj_w8(NJ_NIC_MSR, nj_r8(NJ_NIC_MSR) | NJ_NIC_MSR_FC_ON);
}

/* The station (own MAC) address; there is one register pair for all
 * devices.
 */
static void nj_set_station(const u8 *addr)
{
	nj_w32(NJ_NIC_STATION0, get_unaligned_be32(addr));
	nj_w32(NJ_NIC_STATION4, ((u32)addr[4] << 24) | ((u32)addr[5] << 16));
}

/* The RX FIFO, the RX ring map and the accept mode. */
static void nj_init_hw_rx(void)
{
	unsigned int i;

	/* FIFO_CFG RING_IRQS stays clear: see nj_init_hw_mac(). */
	nj_w32(NJ_NIC_FIFO_CFG, NJ_NIC_FIFO_RX_2K);

	/* The single-ring route words (nic_hw.h); multi-ring RX rewrites
	 * them (nj_rx_multi_apply()).
	 */
	for (i = 0; i < NJ_NIC_RX_RING_MAP_WORDS; i++)
		nj_w32(NJ_NIC_RX_RING_MAP + 4 * i, nj_nic_rx_ring_map(0));

	/* Promiscuous: broadcast, multicast, own and any unicast, the hash
	 * filter wide open. At reset the MAC accepts nothing. The switch
	 * filters by port, so this costs nothing.
	 */
	nj_w32(NJ_NIC_MCHASH0, 0xFFFFFFFFU);
	nj_w32(NJ_NIC_MCHASH4, 0xFFFFFFFFU);
	nj_w32(NJ_NIC_RX_FILTER, NJ_NIC_RX_FILTER_ALL);
}

/* Programs everything but the interrupt mask and the go bits
 * (nj_start_hw()).
 */
static void nj_init_hw(struct net_device *mac_dev)
{
	nj_reset_hw();
	nj_init_hw_mac();
	nj_init_hw_rings();
	nj_set_station(mac_dev->dev_addr);
	nj_init_hw_rx();
}

/* Enabling is kept apart from programming: the interrupt mask and the go
 * bits are written only once request_irq and napi_enable have succeeded,
 * so no interrupt can arrive with no handler or a disabled NAPI context.
 */
static void nj_start_hw(void)
{
	nj_w16(NJ_NIC_IRQ_MASK, NJ_NIC_IRQ_POLL_SOURCES);
	nj_w32(NJ_NIC_RUN1, NJ_NIC_RUN1_VAL);
	nj_w32(NJ_NIC_RUN, NJ_NIC_RUN_VAL);
}

/* The DMA engine is not reset with the CPU: after a watchdog reset it
 * kept receiving into our ring while U-Boot and the stock kernel booted,
 * and the stock kernel died at random points. Plain MMIO and memory
 * writes only, so this is safe from the watchdog deadline, a reboot
 * notifier and a panic notifier alike.
 */
static void nj_quiesce_hw(void)
{
	unsigned int i, r;

	if (!nj_mmio)
		return;
	nj_w32(NJ_NIC_RUN, 0);
	nj_w32(NJ_NIC_RUN1, 0);
	nj_w16(NJ_NIC_IRQ_MASK, 0);
	nj_w32(NJ_NIC_RING_IRQ_MASK, 0);
	nj_w16(NJ_NIC_IRQ_STATUS, NJ_NIC_IRQ_ALL);
	nj_w32(NJ_NIC_RING_IRQ_STATUS, 0xFFFFFFFFU);
	for (r = 0; r < NJ_RXR_NUM; r++)
		if (nj.rx[r].desc)
			for (i = 0; i < nj.rx[r].depth; i++)
				nj.rx[r].desc[i].opts1 &= ~NJ_RXD_HW;
	nj_dma_wmb();
}

static void nj_stop_hw(void)
{
	nj_quiesce_hw();
	if (nj.irq_requested)
		synchronize_irq(NJ_NIC_IRQ_NUM);
	udelay(10);
}

static int nj_reboot_notify(struct notifier_block *nb, unsigned long action, void *data)
{
	nj_quiesce_hw();
	return NOTIFY_DONE;
}

static struct notifier_block nj_reboot_nb = { .notifier_call = nj_reboot_notify };
static struct notifier_block nj_panic_nb = { .notifier_call = nj_reboot_notify };

/* ---- TX ---------------------------------------------------------------
 *
 * One ring behind the net_device and nj_omci.c. When it cannot take
 * another frame every queue is stopped; reclaim wakes them all once the
 * ring has drained to NJ_TX_WAKE_USED entries in flight, so a stop/wake
 * cycle is not paid on every freed slot.
 */
#define NJ_TX_WAKE_USED	(NJ_TX_RING_DEPTH / 2)
#define NJ_TX_STALL_POLL_MS	10	/* tx_stall_work period while stopped */
#define NJ_TX_BACKSTOP_MS	100	/* tx_backstop_work period while frames are in flight */

static int nj_nic_xmit_desc(unsigned int port_mask, unsigned int prio, int dislrn,
			      const void *data, unsigned int len)
{
	struct nj_tx_desc t;

	nj_nic_tx_pack(&t, port_mask, 0, prio, dislrn);
	return nj_nic_xmit_raw(t.opts1, t.opts2, t.opts3, data, len);
}

/* The one test for "cannot take another frame": nj_nic_xmit_raw() refuses
 * on it and nj_start_xmit() stops the queues on it. Caller holds nj.lock.
 */
static bool nj_tx_full_locked(void)
{
	lockdep_assert_held(&nj.lock);
	return nj_ring_is_full(nj.tx_reclaim, nj_ring_next(nj.tx_tail, NJ_TX_RING_DEPTH),
				NJ_TX_RING_DEPTH);
}

/* Fewer than NJ_TX_KEEP descriptors are left. Bulk traffic stops here, so an answer to the
 * OLT and the control frames of PPPoE still find a place. Caller holds nj.lock.
 */
#define NJ_TX_KEEP	4
static bool nj_tx_low_locked(void)
{
	unsigned int used = (nj.tx_tail + NJ_TX_RING_DEPTH - nj.tx_reclaim) % NJ_TX_RING_DEPTH;

	lockdep_assert_held(&nj.lock);
	return used + 1 + NJ_TX_KEEP > NJ_TX_RING_DEPTH;
}

/* One TX descriptor from caller-supplied words: opts1 flags (never own,
 * eor, fs, ls or the length), opts2 (CPU tag), opts3 (port mask, stream).
 */
static int nj_nic_xmit_raw(u32 opts1, u32 opts2, u32 opts3,
			     const void *data, unsigned int len)
{
	unsigned long flags;
	unsigned int idx;
	struct nj_tx_desc *d;
	dma_addr_t dma;
	void *buf;

	spin_lock_irqsave(&nj.lock, flags);

	if (!nj.tx_up) {
		spin_unlock_irqrestore(&nj.lock, flags);
		return -ENETDOWN;
	}

	idx = nj.tx_tail;
	if (nj_tx_full_locked()) {
		spin_unlock_irqrestore(&nj.lock, flags);
		return -ENOBUFS;
	}

	buf = kmalloc(len, GFP_ATOMIC);
	if (!buf) {
		spin_unlock_irqrestore(&nj.lock, flags);
		return -ENOMEM;
	}
	memcpy(buf, data, len);
	dma = dma_map_single(&nj_pdev->dev, buf, len, DMA_TO_DEVICE);
	if (dma_mapping_error(&nj_pdev->dev, dma)) {
		kfree(buf);
		spin_unlock_irqrestore(&nj.lock, flags);
		return -ENOMEM;
	}

	d = &nj.tx_ring[idx];
	/* The FCS and the CPU tag are forced on for every frame: the OMCI
	 * caller sets neither, and a reply without an FCS makes the OLT
	 * retransmit the request.
	 */
	d->opts2 = opts2 | NJ_TXD_TAGGED;
	d->opts3 = opts3;
	d->addr = (u32)dma;
	d->opts1 = (opts1 & ~(NJ_TXD_HW | NJ_TXD_WRAP | NJ_TXD_FIRST | NJ_TXD_LAST | NJ_TXD_SIZE_MASK)) |
		   NJ_TXD_FIRST | NJ_TXD_LAST | NJ_TXD_ADD_CRC | (len & NJ_TXD_SIZE_MASK) |
		   ((idx == NJ_TX_RING_DEPTH - 1) ? NJ_TXD_WRAP : 0);
	nj_dma_wmb();
	d->opts1 |= NJ_TXD_HW;	/* HW bit set last */

	nj.tx_buf[idx] = buf;
	nj.tx_dma[idx] = dma;
	nj.tx_len[idx] = len;
	nj.tx_tail = nj_ring_next(idx, NJ_TX_RING_DEPTH);
	nj.tx_queued++;

	nj_w32(NJ_NIC_RUN, nj_r32(NJ_NIC_RUN) | NJ_NIC_RUN_TX_KICK);

	/* No-op while already pending: the period runs from the first frame. */
	schedule_delayed_work(&nj.tx_backstop_work, msecs_to_jiffies(NJ_TX_BACKSTOP_MS));

	spin_unlock_irqrestore(&nj.lock, flags);
	return 0;
}

static void nj_tx_wake_queues(void)
{
	int i;

	for (i = 0; i < NJ_NUM_DEVS; i++) {
		struct net_device *dev = nj.ports[i].dev;

		if (dev && netif_running(dev) && netif_queue_stopped(dev))
			netif_wake_queue(dev);
	}
}

static bool nj_tx_any_stopped(void)
{
	int i;

	for (i = 0; i < NJ_NUM_DEVS; i++) {
		struct net_device *dev = nj.ports[i].dev;

		if (dev && netif_running(dev) && netif_queue_stopped(dev))
			return true;
	}
	return false;
}

/* True when the oldest descriptor in flight has been handed back, i.e. a
 * reclaim would free something. From the interrupt handler, to tell a
 * TX-completion entry with work from one without.
 */
static bool nj_tx_reclaimable(void)
{
	unsigned long flags;
	bool ready;

	spin_lock_irqsave(&nj.lock, flags);
	ready = nj.tx_reclaim != nj.tx_tail &&
		!(nj.tx_ring[nj.tx_reclaim].opts1 & NJ_TXD_HW);
	spin_unlock_irqrestore(&nj.lock, flags);
	return ready;
}

/* Reclaim runs from the NAPI poll (scheduled by RX and by the TX-completion
 * interrupt), from ndo_start_xmit and, as safety nets for a missing
 * interrupt, from tx_stall_work and tx_backstop_work. Returns how many
 * descriptors it freed.
 */
static unsigned int nj_tx_reclaim(void)
{
	unsigned long flags;
	unsigned int used, freed = 0;

	spin_lock_irqsave(&nj.lock, flags);
	while (nj.tx_reclaim != nj.tx_tail) {
		struct nj_tx_desc *d = &nj.tx_ring[nj.tx_reclaim];

		if (d->opts1 & NJ_TXD_HW)
			break;
		dma_unmap_single(&nj_pdev->dev, nj.tx_dma[nj.tx_reclaim],
				  nj.tx_len[nj.tx_reclaim], DMA_TO_DEVICE);
		kfree(nj.tx_buf[nj.tx_reclaim]);
		nj.tx_buf[nj.tx_reclaim] = NULL;
		nj.tx_reclaim = nj_ring_next(nj.tx_reclaim, NJ_TX_RING_DEPTH);
		freed++;
	}
	used = nj_ring_used(nj.tx_reclaim, nj.tx_tail, NJ_TX_RING_DEPTH);
	spin_unlock_irqrestore(&nj.lock, flags);

	/* Pairs with the smp_mb() in nj_tx_stop_queues(): either the sender
	 * sees the slots freed above when it re-checks, or this sees its
	 * queues stopped. Either way no queue stays stopped on a drained ring.
	 */
	smp_mb();
	if (used <= NJ_TX_WAKE_USED)
		nj_tx_wake_queues();
	return freed;
}

static void nj_tx_stop_queues(void)
{
	int i;

	for (i = 0; i < NJ_NUM_DEVS; i++)
		if (nj.ports[i].dev)
			netif_stop_queue(nj.ports[i].dev);
	/* Pairs with the smp_mb() in nj_tx_reclaim(). Re-check after the
	 * stop: a reclaim that ran before it saw no stopped queue to wake;
	 * this one wakes them if the ring has drained since.
	 */
	smp_mb();
	nj_tx_reclaim();
	if (nj_tx_any_stopped())
		schedule_delayed_work(&nj.tx_stall_work, msecs_to_jiffies(NJ_TX_STALL_POLL_MS));
}

static void nj_tx_stall_work(struct work_struct *work)
{
	if (nj_tx_reclaim())
		nj.backstop_reclaims++;
	if (nj_tx_any_stopped())
		schedule_delayed_work(&nj.tx_stall_work, msecs_to_jiffies(NJ_TX_STALL_POLL_MS));
}

/* Frees what the TX-completion interrupt (or the next poll) has not, then
 * re-arms while frames remain in flight. With the interrupt working it finds
 * nothing and backstop_reclaims stays put.
 */
static void nj_tx_backstop_work(struct work_struct *work)
{
	bool in_flight;
	unsigned long flags;

	if (nj_tx_reclaim())
		nj.backstop_reclaims++;
	spin_lock_irqsave(&nj.lock, flags);
	in_flight = nj.tx_reclaim != nj.tx_tail;
	spin_unlock_irqrestore(&nj.lock, flags);
	if (in_flight)
		schedule_delayed_work(&nj.tx_backstop_work, msecs_to_jiffies(NJ_TX_BACKSTOP_MS));
}

static netdev_tx_t nj_start_xmit(struct sk_buff *skb, struct net_device *dev)
{
	struct nj_port *p = netdev_priv(dev);
	/* Host-side ports only, never the fibre; 0 for nas0/pon0, which are
	 * not wired to a switch port here (nic_hw.h).
	 */
	unsigned int mask = nj_nic_stack_tx_mask(p->port);
	unsigned long flags;
	bool full;
	int ret;

	if (!mask) {
		dev_kfree_skb_any(skb);
		dev->stats.tx_dropped++;
		return NETDEV_TX_OK;
	}

	ret = nj_nic_xmit_desc(mask, 0, 0, skb->data, skb->len);
	if (ret == -ENOBUFS) {
		/* Only when another sender (nj_omci.c, which has no queue to
		 * stop) took the last slot since this queue was last checked.
		 */
		nj_tx_stop_queues();
		return NETDEV_TX_BUSY;
	}
	if (ret) {
		dev->stats.tx_dropped++;
	} else {
		dev->stats.tx_packets++;
		dev->stats.tx_bytes += skb->len;
	}
	dev_kfree_skb_any(skb);
	nj_tx_reclaim();

	spin_lock_irqsave(&nj.lock, flags);
	full = nj_tx_low_locked();
	spin_unlock_irqrestore(&nj.lock, flags);
	if (full)
		nj_tx_stop_queues();
	return NETDEV_TX_OK;
}

/* For pon0, before a frame of data */
bool nj_nic_tx_room(void)
{
	unsigned long flags;
	bool low;

	nj_tx_reclaim();
	spin_lock_irqsave(&nj.lock, flags);
	low = nj_tx_low_locked();
	spin_unlock_irqrestore(&nj.lock, flags);
	return !low;
}

/* ---- RX and NAPI -------------------------------------------------------- */

static struct net_device *nj_dev_for_port(unsigned int src_port)
{
	int i;

	for (i = 0; i < NJ_NUM_DEVS; i++)
		if (nj.ports[i].port == src_port)
			return nj.ports[i].dev;
	/* No specific claimant: deliver to the catch-all -- eth0 sees what
	 * nothing more specific claims.
	 */
	for (i = 0; i < NJ_NUM_DEVS; i++)
		if (nj.ports[i].port == NJ_PORT_CATCHALL)
			return nj.ports[i].dev;
	return NULL;
}

static unsigned int nj_rx_log_count;

/* Tell the engine how far the CPU has handed descriptors back
 * (nic_hw.h, RX1_CPU_IDX and RX2_CPU_IDX), after the own bit: the index
 * must never count a descriptor the engine cannot see as its own yet. Once
 * per descriptor, as the stock driver does, so the index only ever moves by
 * one: once per poll it could move by the whole NAPI budget, which is the
 * ring-1 depth, and a full poll then wrote the same byte as the one before.
 * Ring 1 takes one byte, the OMCI ring a whole word.
 */
static void nj_rx_cpu_idx_update(unsigned int ring)
{
	const struct nj_rxr *r = &nj.rx[ring];
	unsigned int idx = nj_nic_rx_cpu_idx(r->head, r->depth);

	nj_dma_wmb();
	if (ring == NJ_RXR_DATA)
		nj_w8(NJ_NIC_RX1_CPU_IDX, (u8)idx);
	else
		nj_w32(NJ_NIC_RX2_CPU_IDX, idx);
}

/* Take up to budget frames from one ring. Both rings share everything
 * below: the RX hooks (OMCI, IGMP), the drop of a frame from the PON port
 * that no hook took, and the hand-off to the net devices.
 */
static int nj_rx_ring(unsigned int ring, int budget)
{
	struct nj_rxr *r = &nj.rx[ring];
	int done = 0;

	while (done < budget) {
		struct nj_rx_desc *d = &r->desc[r->head];
		struct sk_buff *skb, *fresh;
		dma_addr_t fresh_dma;
		unsigned int len, src_port;
		struct net_device *dev;

		if (d->opts1 & NJ_RXD_HW)
			break;

		len = nj_nic_rx_len(d);
		src_port = nj_nic_rx_src_port(d);
		skb = r->skb[r->head];

		/* nijika_nic.debug: the first descriptors, raw. */
		if (nj_nic_debug && nj_rx_log_count < 6) {
			pr_info(DRV_NAME ": rx ring %u desc[%u] opts1=0x%08x opts2=0x%08x opts3=0x%08x len=%u src_port=%u first bytes %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x\n",
				ring, r->head, d->opts1, d->opts2, d->opts3, len, src_port,
				skb->data[0], skb->data[1], skb->data[2], skb->data[3],
				skb->data[4], skb->data[5], skb->data[6], skb->data[7],
				skb->data[8], skb->data[9], skb->data[10], skb->data[11]);
			nj_rx_log_count++;
		}

		if (ring == NJ_RXR_OMCI && nj_nic_rx_reason(d) != NJ_NIC_RX_REASON_OMCI)
			nj.rx2_other++;

		if (!nj_nic_rx_whole(d)) {
			/* One piece of a frame longer than the buffer. Only the
			 * first piece has the CPU tag, so the rest would read as
			 * source port 0 and skip the PON test below: drop every
			 * piece, which also covers a first one.
			 */
			nj.rx_split_dropped++;
			pr_warn_once(DRV_NAME ": RX descriptor without FIRST and LAST (opts1=0x%08x), dropped; counted in rx_split_dropped\n",
				     d->opts1);
			dev = nj_dev_for_port(NJ_PORT_CATCHALL);
			if (dev)
				dev->stats.rx_length_errors++;
			goto requeue;
		}

		if ((d->opts1 & (NJ_RXD_BAD_CRC | NJ_RXD_TOO_LONG)) ||
		    len <= ETH_FCS_LEN || len > NJ_NIC_RX_BUF_SIZE) {
			/* Drop, and give the same buffer back: it is still mapped
			 * from its last refill, so it is not mapped again (that
			 * leaked a mapping each time). The length comes from the
			 * descriptor, so a bad one is caught before the buffer is
			 * given up.
			 */
			dev = nj_dev_for_port(NJ_PORT_CATCHALL);
			if (dev)
				dev->stats.rx_errors++;
			goto requeue;
		}

		dev = nj_dev_for_port(src_port);

		/* The replacement is allocated and mapped before the received
		 * buffer is given up. If either fails, the frame is dropped and
		 * the received buffer, still mapped, goes back to the hardware
		 * as it is: the ring never points at a buffer it does not own.
		 */
		fresh = dev_alloc_skb(NJ_NIC_RX_ALLOC);
		if (fresh) {
			fresh_dma = dma_map_single(&nj_pdev->dev, fresh->data,
						   NJ_NIC_RX_ALLOC, DMA_FROM_DEVICE);
			if (dma_mapping_error(&nj_pdev->dev, fresh_dma)) {
				dev_kfree_skb(fresh);
				fresh = NULL;
			}
		}
		if (!fresh) {
			if (dev)
				dev->stats.rx_dropped++;
			goto requeue;
		}

		dma_unmap_single(&nj_pdev->dev, d->addr,
				  NJ_NIC_RX_ALLOC, DMA_FROM_DEVICE);
		r->skb[r->head] = fresh;
		skb_reserve(skb, NJ_NIC_RX_OFFSET);
		skb_put(skb, len - ETH_FCS_LEN);

		if (dev) {
			skb->dev = dev;
			dev->stats.rx_packets++;
			dev->stats.rx_bytes += len;
			/* Hooks see the frame at the MAC header, as the stock
			 * callers expect it; eth_type_trans pulls the header and is
			 * only right for the net device path.
			 *
			 * A frame from the PON port that no hook took (OMCI is
			 * taken) is dropped here: nothing from the fibre reaches
			 * the IP stack, whatever the switch let through.
			 */
			if (nj_nic_rx_from_pon(d))
				nj.rx_pon++;
			if (!nj_dispatch_rxhooks(d, src_port, skb)) {
				if (nj_nic_rx_from_pon(d)) {
					nj.rx_pon_dropped++;
					dev->stats.rx_dropped++;
					dev_kfree_skb(skb);
				} else {
					skb->protocol = eth_type_trans(skb, dev);
					netif_receive_skb(skb);
				}
			}
		} else {
			dev_kfree_skb(skb);
		}

		/* Only now: the hooks above get the descriptor words as the
		 * hardware returned them, addr included.
		 */
		d->addr = (u32)fresh_dma;
requeue:
		d->opts2 = 0;
		d->opts3 = 0;
		nj_dma_wmb();
		d->opts1 = NJ_RXD_HANDOFF(r->head == r->depth - 1 ? NJ_RXD_WRAP : 0);

		r->head = nj_ring_next(r->head, r->depth);
		nj_rx_cpu_idx_update(ring);
		r->taken++;
		nj.rx_taken++;
		done++;
	}
	return done;
}

/* The OMCI ring first, so a full budget of ring-1 frames cannot hold an
 * OMCI frame back; it is served even while nothing is routed to it, so a
 * frame that arrived before a route change is never left behind. Then the
 * frames the engine dropped for want of a descriptor, read once a poll.
 */
static int nj_poll(struct napi_struct *napi, int budget)
{
	u16 missed_now;
	int done;

	done = nj_rx_ring(NJ_RXR_OMCI, budget);
	done += nj_rx_ring(NJ_RXR_DATA, budget - done);

	missed_now = nj_r16(NJ_NIC_RX_NO_DESC_CNT);
	nj.rx_missed += nj_nic_u16_delta(missed_now, nj.rx_missed_last);
	nj.rx_missed_last = missed_now;

	nj.napi_polls++;
	nj_tx_reclaim();

	if (done < budget) {
		napi_complete(napi);
		nj_w16(NJ_NIC_IRQ_MASK, NJ_NIC_IRQ_POLL_SOURCES);
	}
	return done;
}

/* nijika_nic.debug logs the first 20 interrupts. The storm guard
 * (nj_irq_storm_note()) counts only the entries that schedule no poll
 * work, RX or TX reclaim.
 */
static unsigned int nj_irq_log_count;

static irqreturn_t nj_irq(int irq, void *dev_id)
{
	int work = 0;
	u16 isr;

	nj.irq_entries++;	/* every entry: did the line fire at all */

	if (nj.irq_storm_tripped)
		return IRQ_NONE;

	isr = nj_r16(NJ_NIC_IRQ_STATUS);

	if (nj_nic_debug && nj_irq_log_count < 20) {
		pr_info(DRV_NAME ": irq entry #%u, irq_status=0x%04x\n", nj_irq_log_count, isr);
		nj_irq_log_count++;
	}

	/* Not ours (the line is shared): the kernel spurious-interrupt
	 * detector counts IRQ_NONE, so a line stuck with nothing set for us
	 * is its business, not the guard below.
	 */
	if (!isr)
		return IRQ_NONE;

	nj_w16(NJ_NIC_IRQ_STATUS, isr);	/* write-1-clear */

	if (isr & NJ_NIC_IRQ_TX_OK)
		nj.tok_irqs++;

	if (nj_nic_irq_has_work(isr, (isr & NJ_NIC_IRQ_TX_OK) ? nj_tx_reclaimable() : 0)) {
		nj_w16(NJ_NIC_IRQ_MASK, 0);	/* mask the poll sources until the poll re-arms them */
		if (napi_schedule_prep(&nj.napi)) {
			__napi_schedule(&nj.napi);
			work = 1;
			if (isr & NJ_NIC_IRQ_TX_OK)
				nj.tok_work++;
		}
	} else if (isr & NJ_NIC_IRQ_TX_OK) {
		nj.tok_idle++;
		/* The transmit path got to the descriptor first: not a storm
		 * while it keeps queueing frames. Without any TX activity
		 * between two such entries it is, and the guard counts it.
		 */
		if (nj_nic_tx_progress(&nj.tok_seen_queued, READ_ONCE(nj.tx_queued)))
			work = 1;
	}

	if (nj_irq_storm_note(&nj.irq_storm, jiffies_to_msecs(jiffies), work)) {
		u32 imr_now = nj_r32(NJ_NIC_RING_IRQ_MASK);

		nj_w16(NJ_NIC_IRQ_MASK, 0);
		nj_w32(NJ_NIC_RING_IRQ_MASK, 0);
		nj.irq_storm_tripped = 1;
		pr_alert(DRV_NAME ": interrupt storm, masked -- last irq_status=0x%04x ring_irq_mask was 0x%08x\n",
			 isr, imr_now);
		disable_irq_nosync(NJ_NIC_IRQ_NUM);
	}
	return IRQ_HANDLED;
}

/* nijika_nic.debug: the NIC registers, the ring state and the counters, three
 * lines, 15 s after the first open and again 30 s later. The ramlog keeps
 * them across a watchdog revert.
 */
#define NJ_STATE_DUMP_DELAY_MS		15000	/* first dump, after ndo_open */
#define NJ_STATE_DUMP_RETRY_MS		30000	/* second dump, only if fire == 1 */
static void nj_state_dump_work(struct work_struct *work)
{
	unsigned int i, tx_own = 0, rx_owned_clear = 0;
	struct net_device *eth0 = nj.ports[0].dev;

	(void)work;
	nj.state_dump_fire++;

	pr_info(DRV_NAME ": dump%d regs: irq_status=0x%04x irq_mask=0x%04x ring_irq_mask=0x%08x ring_irq_status=0x%08x run=0x%08x run1=0x%08x xfer=0x%08x pause=0x%02x tag_ctrl=0x%08x fifo_cfg=0x%08x\n",
		nj.state_dump_fire,
		nj_r16(NJ_NIC_IRQ_STATUS), nj_r16(NJ_NIC_IRQ_MASK), nj_r32(NJ_NIC_RING_IRQ_MASK),
		nj_r32(NJ_NIC_RING_IRQ_STATUS), nj_r32(NJ_NIC_RUN), nj_r32(NJ_NIC_RUN1),
		nj_r32(NJ_NIC_XFER_STATUS), nj_r8(NJ_NIC_MSR), nj_r32(NJ_NIC_TAG_CTRL),
		nj_r32(NJ_NIC_FIFO_CFG));

	for (i = 0; i < NJ_TX_RING_DEPTH; i++)
		if (nj.tx_ring[i].opts1 & NJ_TXD_HW)
			tx_own++;
	for (i = 0; i < nj.rx[NJ_RXR_DATA].depth; i++)
		if (!(nj.rx[NJ_RXR_DATA].desc[i].opts1 & NJ_RXD_HW))
			rx_owned_clear++;

	pr_info(DRV_NAME ": dump%d ring: tx1_ring=0x%08x tx1_index=0x%08x rx1_ring=0x%08x rx1_index=0x%08x rx1_fc=0x%08x rx_head=%u tx_tail=%u tx_reclaim=%u tx_own=%u rx_clear=%u rxd0_opts1=0x%08x rx2_index=0x%08x rx2_cpu_idx=0x%08x rx2_head=%u rx_map=0x%08x\n",
		nj.state_dump_fire,
		nj_r32(NJ_NIC_TX1_RING), nj_r32(NJ_NIC_TX1_INDEX),
		nj_r32(NJ_NIC_RX1_RING), nj_r32(NJ_NIC_RX1_INDEX), nj_r32(NJ_NIC_RX1_CPU_IDX),
		nj.rx[NJ_RXR_DATA].head, nj.tx_tail, nj.tx_reclaim, tx_own, rx_owned_clear,
		nj.rx[NJ_RXR_DATA].desc[0].opts1,
		nj_r32(NJ_NIC_RX2_INDEX), nj_r32(NJ_NIC_RX2_CPU_IDX), nj.rx[NJ_RXR_OMCI].head,
		nj_r32(NJ_NIC_RX_RING_MAP));

	pr_info(DRV_NAME ": dump%d counters: irq_entries=%u napi_polls=%u tok_irqs=%u tok_work=%u tok_idle=%u backstop_reclaims=%u eth0 tx=%lu rx=%lu drop=%lu\n",
		nj.state_dump_fire, nj.irq_entries, nj.napi_polls,
		nj.tok_irqs, nj.tok_work, nj.tok_idle, nj.backstop_reclaims,
		eth0 ? eth0->stats.tx_packets : 0, eth0 ? eth0->stats.rx_packets : 0,
		eth0 ? eth0->stats.tx_dropped : 0);

	if (nj.state_dump_fire == 1)
		schedule_delayed_work(&nj.state_dump_work, msecs_to_jiffies(NJ_STATE_DUMP_RETRY_MS));
}

/* ---- net_device_ops ----------------------------------------------------
 *
 * The first open brings the shared hardware up; the others share it. The
 * carrier is on at open: the link state is a switch-side interrupt this
 * driver does not take.
 */

static atomic_t nj_open_count = ATOMIC_INIT(0);

static void nj_regw_apply(const struct nj_nic_regw *w, unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++) {
		if (w[i].width == 8)
			nj_w8(w[i].off, (u8)w[i].val);
		else if (w[i].width == 16)
			nj_w16(w[i].off, (u16)w[i].val);
		else
			nj_w32(w[i].off, w[i].val);
	}
}

/* Multi-ring RX on or off (nic_hw.h, "Multi-ring RX: the enable and
 * disable sequences"), with a device open, under the RTNL: from the first
 * ndo_open and from the parameter, so the two never interleave. On, NAPI
 * is held off while ring 2 is reprogrammed, since the poll reads its head,
 * and scheduled again afterwards: an interrupt in between masked the
 * poll sources and could not schedule the poll that re-arms them.
 */
static void nj_rx_multi_apply(bool on)
{
	struct nj_nic_regw w[NJ_NIC_MULTI_RX_ON_MAX];
	struct nj_nic_multi_rx_cfg c;
	unsigned int n, r, head = 0;

	ASSERT_RTNL();
	if (on == !!nj.rx2_routed)
		return;

	if (!on) {
		n = nj_nic_multi_rx_off(w);
		nj_regw_apply(w, n);
		WRITE_ONCE(nj.rx2_routed, 0);
		pr_info(DRV_NAME ": omci ring off: one RX ring, run1=0x%08x\n", nj_r32(NJ_NIC_RUN1));
		return;
	}

	memset(&c, 0, sizeof(c));
	c.rx2_dma = (u32)nj.rx[NJ_RXR_OMCI].dma;
	c.rx2_depth = nj.rx[NJ_RXR_OMCI].depth;
	c.park_dma = (u32)nj.park_dma;
	for (r = 2; r <= NJ_NIC_RX_PARK_LAST; r++)
		c.hw_idx[r] = nj_r16(NJ_NIC_RXN_INDEX(r));

	napi_disable(&nj.napi);
	n = nj_nic_multi_rx_on(&c, w, &head);
	if (n) {
		nj_regw_apply(w, n);
		nj.rx[NJ_RXR_OMCI].head = head;
		WRITE_ONCE(nj.rx2_routed, 1);
	}
	napi_enable(&nj.napi);
	local_bh_disable();
	napi_schedule(&nj.napi);
	local_bh_enable();

	if (!n) {
		pr_warn(DRV_NAME ": omci ring not turned on: an RX ring engine index is beyond its ring (rings 2..6: %u %u %u %u %u)\n",
			c.hw_idx[2], c.hw_idx[3], c.hw_idx[4], c.hw_idx[5], c.hw_idx[6]);
		return;
	}
	pr_info(DRV_NAME ": omci ring on: ring 2 at engine index %u, rings 3..6 parked, run1=0x%08x route=0x%08x pause=0x%02x\n",
		head, nj_r32(NJ_NIC_RUN1), nj_r32(NJ_NIC_RX_RING_MAP), nj_r8(NJ_NIC_MSR));
}

/* Written on the command line it is read before any device is open and
 * takes effect at the first ndo_open; written to
 * /sys/module/nijika_nic/parameters/omci_ring while one is, at once.
 */
static int nj_nic_omci_ring_set(const char *val, const struct kernel_param *kp)
{
	bool on;
	int rc;

	rc = kstrtobool(val, &on);
	if (rc)
		return rc;
	rtnl_lock();
	nj_nic_omci_ring = on;
	if (atomic_read(&nj_open_count) > 0)
		nj_rx_multi_apply(on);
	rtnl_unlock();
	return 0;
}

static const struct kernel_param_ops nj_nic_omci_ring_ops = {
	.set = nj_nic_omci_ring_set,
	.get = param_get_bool,
};
module_param_cb(omci_ring, &nj_nic_omci_ring_ops, &nj_nic_omci_ring, 0644);
MODULE_PARM_DESC(omci_ring, "run a second receive ring and route the OMCI frames to it (default: no, one ring)");

static int nj_ndo_open(struct net_device *dev)
{
	unsigned long flags;

	if (nj_nic_debug)
		pr_info(DRV_NAME ": ndo_open(%s), open_count was %d\n",
			dev->name, atomic_read(&nj_open_count));

	if (atomic_inc_return(&nj_open_count) == 1) {
		int ret = nj_rings_alloc(&nj_pdev->dev);

		if (ret) {
			pr_err(DRV_NAME ": nj_rings_alloc failed, ret %d\n", ret);
			nj_rings_free(&nj_pdev->dev);
			atomic_dec(&nj_open_count);
			return ret;
		}
		nj.napi_dev = dev;
		nj.irq_storm.count = 0;
		nj.irq_storm_tripped = 0;
		nj_irq_log_count = 0;
		nj_init_hw(dev);

		ret = request_irq(NJ_NIC_IRQ_NUM, nj_irq, IRQF_SHARED, DRV_NAME, &nj);
		if (ret) {
			pr_err(DRV_NAME ": request_irq failed, ret %d\n", ret);
			nj_rings_free(&nj_pdev->dev);
			atomic_dec(&nj_open_count);
			return ret;
		}
		nj.irq_requested = 1;
		napi_enable(&nj.napi);
		nj_start_hw();
		spin_lock_irqsave(&nj.lock, flags);
		nj.tx_up = true;
		spin_unlock_irqrestore(&nj.lock, flags);
		pr_info(DRV_NAME ": IRQ requested, NAPI enabled, hardware live\n");

		nj.irq_entries = 0;
		nj.napi_polls = 0;
		nj.tok_irqs = 0;
		nj.tok_work = 0;
		nj.tok_idle = 0;
		nj.tok_seen_queued = READ_ONCE(nj.tx_queued);
		nj.backstop_reclaims = 0;
		nj.rx_missed_last = nj_r16(NJ_NIC_RX_NO_DESC_CNT);
		nj.state_dump_fire = 0;
		/* nj_reset_hw() left one RX ring running, whatever ran before. */
		nj.rx2_routed = 0;
		if (nj_nic_omci_ring)
			nj_rx_multi_apply(true);
		if (nj_nic_debug)
			schedule_delayed_work(&nj.state_dump_work,
					      msecs_to_jiffies(NJ_STATE_DUMP_DELAY_MS));
	}

	netif_carrier_on(dev);
	netif_start_queue(dev);
	if (nj_nic_debug)
		pr_info(DRV_NAME ": ndo_open(%s) done\n", dev->name);
	return 0;
}

static int nj_ndo_stop(struct net_device *dev)
{
	unsigned long flags;

	netif_stop_queue(dev);
	netif_carrier_off(dev);

	if (atomic_dec_return(&nj_open_count) == 0) {
		/* First: a raw sender (nj_omci.c) sits inside the ring code
		 * only under nj.lock, so once this is out no one is in it, no
		 * new one gets in, and none can re-arm the backstop below.
		 */
		spin_lock_irqsave(&nj.lock, flags);
		nj.tx_up = false;
		spin_unlock_irqrestore(&nj.lock, flags);
		cancel_delayed_work_sync(&nj.state_dump_work);
		napi_disable(&nj.napi);
		/* After napi_disable and with every queue down, nothing can
		 * re-arm it; it must be gone before the rings are freed.
		 */
		cancel_delayed_work_sync(&nj.tx_stall_work);
		nj_stop_hw();
		if (nj.irq_requested) {
			free_irq(NJ_NIC_IRQ_NUM, &nj);
			nj.irq_requested = 0;
		}
		/* The backstop is armed by every queued frame, not only from a
		 * stopped queue: cancel it once the hardware is quiet too.
		 */
		cancel_delayed_work_sync(&nj.tx_backstop_work);
		nj_rings_free(&nj_pdev->dev);
	}
	return 0;
}

/* ---- For a watchdog rule (nic.h) ------------------------------------------- */

bool nj_nic_rx_taken(u32 *taken)
{
	if (atomic_read(&nj_open_count) == 0)
		return false;	/* closed: no RX expected, nothing to judge */
	/* Ring 1 only: the ring the host side and the management traffic
	 * arrive on. OMCI on the OMCI ring must not keep the rule from seeing
	 * a ring 1 that takes nothing.
	 */
	*taken = READ_ONCE(nj.rx[NJ_RXR_DATA].taken);
	return true;
}

/* One line, from the watchdog timer right before it resets: MMIO reads
 * and plain fields only. rx1_fc is the word at RX1_CPU_IDX (index, then
 * the two thresholds); rx1_index has the hardware index in its high half.
 */
void nj_nic_report(void)
{
	pr_emerg(DRV_NAME ": irq_status=0x%04x irq_mask=0x%04x rx1_index=0x%08x rx1_fc=0x%08x rx2_index=0x%08x rx2_cpu_idx=0x%08x pause=0x%02x rx_head=%u rx2_head=%u rx_taken=%u rx_missed=%u irq_entries=%u napi_polls=%u tok_irqs=%u tok_work=%u backstop_reclaims=%u storm=%d\n",
		 nj_r16(NJ_NIC_IRQ_STATUS), nj_r16(NJ_NIC_IRQ_MASK),
		 nj_r32(NJ_NIC_RX1_INDEX), nj_r32(NJ_NIC_RX1_CPU_IDX),
		 nj_r32(NJ_NIC_RX2_INDEX), nj_r32(NJ_NIC_RX2_CPU_IDX), nj_r8(NJ_NIC_MSR),
		 nj.rx[NJ_RXR_DATA].head, nj.rx[NJ_RXR_OMCI].head, nj.rx_taken, nj.rx_missed,
		 nj.irq_entries, nj.napi_polls,
		 nj.tok_irqs, nj.tok_work, nj.backstop_reclaims, nj.irq_storm_tripped);
}

/* /proc/nijika_nic: the interrupt and reclaim counters, one per line, then
 * the frames from the PON port (rx_pon, OMCI included) and those dropped
 * because no RX hook took them (rx_pon_dropped), then the descriptors
 * dropped for not being a whole frame (rx_split_dropped). Then the OMCI
 * ring: omci_ring 1 while priority 7 is routed to it (0 when
 * nijika_nic.omci_ring is off or its engine index was beyond it at open),
 * rx1_taken and rx2_taken the descriptors taken from each ring (their sum
 * is rx_taken while the counters have not wrapped), rx2_other the frames on
 * the OMCI ring that were not OMCI, and rx_missed the frames the engine
 * dropped with no free descriptor on either ring. tok_irqs
 * is the number of interrupt entries that carried the TX-completion bit:
 * zero under TX traffic means the interrupt does not fire on this unit and
 * every reclaim came from the poll, the xmit path or the backstop.
 * backstop_reclaims counts work runs that freed descriptors nothing else
 * had: it stays near zero when the interrupt is doing its job.
 */
static int nj_nic_proc_show(struct seq_file *m, void *v)
{
	seq_printf(m, "irq_entries %u\nnapi_polls %u\ntok_irqs %u\ntok_work %u\ntok_idle %u\nbackstop_reclaims %u\nrx_taken %u\nstorm_tripped %d\nrx_pon %u\nrx_pon_dropped %u\nrx_split_dropped %u\n",
		   nj.irq_entries, nj.napi_polls, nj.tok_irqs, nj.tok_work,
		   nj.tok_idle, nj.backstop_reclaims, nj.rx_taken, nj.irq_storm_tripped,
		   nj.rx_pon, nj.rx_pon_dropped, nj.rx_split_dropped);
	seq_printf(m, "omci_ring %d\nrx1_taken %u\nrx2_taken %u\nrx2_other %u\nrx_missed %u\n",
		   READ_ONCE(nj.rx2_routed), nj.rx[NJ_RXR_DATA].taken,
		   nj.rx[NJ_RXR_OMCI].taken, nj.rx2_other, nj.rx_missed);
	return 0;
}

static int nj_ndo_set_mac_address(struct net_device *dev, void *p)
{
	struct sockaddr *addr = p;

	if (!is_valid_ether_addr(addr->sa_data))
		return -EADDRNOTAVAIL;
	eth_hw_addr_set(dev, addr->sa_data);

	/* The station address follows the device that brought the hardware
	 * up; the others keep their dev_addr for the stack only.
	 */
	if (dev == nj.napi_dev)
		nj_set_station(dev->dev_addr);
	return 0;
}

static void nj_get_drvinfo(struct net_device *dev, struct ethtool_drvinfo *info)
{
	strscpy(info->driver, DRV_NAME, sizeof(info->driver));
	strscpy(info->bus_info, "platform", sizeof(info->bus_info));
}

static const struct ethtool_ops nj_ethtool_ops = {
	.get_drvinfo = nj_get_drvinfo,
};

static const struct net_device_ops nj_netdev_ops;

bool nj_nic_dev_transmits(const struct net_device *dev)
{
	const struct nj_port *p;

	if (dev->netdev_ops != &nj_netdev_ops)
		return false;
	p = netdev_priv(dev);
	return nj_nic_stack_tx_mask(p->port) != 0;
}

static const struct net_device_ops nj_netdev_ops = {
	.ndo_open = nj_ndo_open,
	.ndo_stop = nj_ndo_stop,
	.ndo_start_xmit = nj_start_xmit,
	.ndo_set_mac_address = nj_ndo_set_mac_address,
	.ndo_validate_addr = eth_validate_addr,
	/* .ndo_change_mtu unset: the core enforces min_mtu/max_mtu itself. */
};

/* ---- Init --------------------------------------------------------------- */

static const char * const nj_dev_names[NJ_NUM_DEVS] = { "eth0" };
static const unsigned int nj_dev_ports[NJ_NUM_DEVS] = { NJ_PORT_CATCHALL };

/* The largest frame in one receive buffer, without header, two VLAN tags and FCS */
#define NJ_MAX_MTU	(NJ_NIC_RX_BUF_SIZE - ETH_HLEN - 8 - ETH_FCS_LEN)

/* The platform device the DMA API works on (nj_pdev), with 32-bit masks.
 * platform_device_register_simple() sets no dma_mask pointer, and without
 * one dma_set_mask() fails with -EIO.
 */
static int nj_nic_dma_device_register(void)
{
	int ret;

	nj_pdev = platform_device_register_simple(DRV_NAME, -1, NULL, 0);
	if (IS_ERR(nj_pdev)) {
		pr_err(DRV_NAME ": failed to register platform device\n");
		ret = PTR_ERR(nj_pdev);
		nj_pdev = NULL;
		return ret;
	}
	nj_pdev->dev.dma_mask = &nj_pdev->dev.coherent_dma_mask;
	ret = dma_set_coherent_mask(&nj_pdev->dev, DMA_BIT_MASK(32));
	if (!ret)
		ret = dma_set_mask(&nj_pdev->dev, DMA_BIT_MASK(32));
	if (ret) {
		pr_err(DRV_NAME ": failed to set DMA mask\n");
		platform_device_unregister(nj_pdev);
		nj_pdev = NULL;
	}
	return ret;
}

static void nj_nic_unregister_netdevs(void)
{
	int i;

	for (i = 0; i < NJ_NUM_DEVS; i++) {
		if (nj.ports[i].dev) {
			unregister_netdev(nj.ports[i].dev);
			free_netdev(nj.ports[i].dev);
			nj.ports[i].dev = NULL;
		}
	}
}

/* The net device, NAPI on it (the catch-all), which services
 * the one ring set. On failure none stays registered.
 */
static int nj_nic_register_netdevs(void)
{
	int i, ret;

	for (i = 0; i < NJ_NUM_DEVS; i++) {
		struct net_device *dev = alloc_etherdev(sizeof(struct nj_port));
		struct nj_port *p;

		if (!dev) {
			ret = -ENOMEM;
			goto err;
		}
		strscpy(dev->name, nj_dev_names[i], IFNAMSIZ);
		dev->netdev_ops = &nj_netdev_ops;
		dev->ethtool_ops = &nj_ethtool_ops;
		dev->max_mtu = NJ_MAX_MTU;
		eth_hw_addr_random(dev);	/* rcS sets the one of the unit */

		p = netdev_priv(dev);
		p->dev = dev;
		p->port = nj_dev_ports[i];
		nj.ports[i].dev = dev;
		nj.ports[i].port = nj_dev_ports[i];

		if (i == 0)
			netif_napi_add_weight(dev, &nj.napi, nj_poll, NAPI_POLL_WEIGHT);

		ret = register_netdev(dev);
		if (ret) {
			free_netdev(dev);
			nj.ports[i].dev = NULL;
			goto err;
		}
	}
	return 0;
err:
	nj_nic_unregister_netdevs();
	return ret;
}

static int __init nj_nic_init(void)
{
	int ret;

	/* One byte each, high nibbles left at 0: nj_init_hw_rings(). */
	BUILD_BUG_ON(NJ_RX_RING_DEPTH > 256);
	BUILD_BUG_ON(NJ_NIC_FC_OFF > 255 || NJ_NIC_FC_OFF >= NJ_RX_RING_DEPTH);
	BUILD_BUG_ON(NJ_NIC_FC_ON >= NJ_NIC_FC_OFF);
	/* The OMCI ring thresholds are one byte each, the depth a 16-bit field. */
	BUILD_BUG_ON(NJ_NIC_RX2_FC_OFF > 255 || NJ_NIC_RX2_FC_OFF >= NJ_RX2_RING_DEPTH);
	BUILD_BUG_ON(NJ_NIC_RX2_FC_ON >= NJ_NIC_RX2_FC_OFF);
	BUILD_BUG_ON(NJ_RX2_RING_DEPTH > 0x10000);
	/* The parking ring: its descriptors before its buffer, the buffer as
	 * large as any RX buffer.
	 */
	BUILD_BUG_ON(NJ_NIC_RX_PARK_DEPTH * sizeof(struct nj_rx_desc) > NJ_NIC_PARK_BUF_OFF);
	BUILD_BUG_ON(NJ_NIC_PARK_ALLOC - NJ_NIC_PARK_BUF_OFF < NJ_NIC_RX_ALLOC);

	nj_mmio = ioremap(CPHYSADDR(NJ_NIC_MMIO_BASE), NJ_NIC_MMIO_SIZE);
	if (!nj_mmio) {
		pr_err(DRV_NAME ": failed to map MMIO window\n");
		return -ENODEV;
	}

	ret = nj_nic_dma_device_register();
	if (ret)
		goto err_unmap;

	spin_lock_init(&nj.lock);
	INIT_DELAYED_WORK(&nj.tx_stall_work, nj_tx_stall_work);
	INIT_DELAYED_WORK(&nj.tx_backstop_work, nj_tx_backstop_work);
	INIT_DELAYED_WORK(&nj.state_dump_work, nj_state_dump_work);

	/* Before the net devices: the first ndo_open starts the DMA engine,
	 * and from then on a reboot, a panic or a watchdog reset must stop it.
	 */
	register_reboot_notifier(&nj_reboot_nb);
	atomic_notifier_chain_register(&panic_notifier_list, &nj_panic_nb);

	ret = nj_nic_register_netdevs();
	if (ret)
		goto err_notifiers;

	proc_create_single("nijika_nic", 0444, NULL, nj_nic_proc_show);

	pr_info(DRV_NAME ": %d net devices registered, IRQ %d\n", NJ_NUM_DEVS, NJ_NIC_IRQ_NUM);
	return 0;

err_notifiers:
	atomic_notifier_chain_unregister(&panic_notifier_list, &nj_panic_nb);
	unregister_reboot_notifier(&nj_reboot_nb);
	platform_device_unregister(nj_pdev);
	nj_pdev = NULL;
err_unmap:
	iounmap(nj_mmio);
	nj_mmio = NULL;	/* nj_quiesce_hw() tests it */
	return ret;
}

module_init(nj_nic_init);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Open driver for the RTL9602C CPU-port NIC");
MODULE_AUTHOR("Andre Ziviani");
