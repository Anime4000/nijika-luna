// SPDX-License-Identifier: GPL-2.0-only
/*
 * pon0: the PON side for the PPPoE client of this unit, on one VLAN. docs/half-bridge.md
 *
 * bridge.c says which VLAN and which upstream flow. Without them the device has no carrier,
 * sends nothing and takes nothing. From the fibre it takes only PPPoE frames of that VLAN for
 * its own address. The network driver drops each other one, as it does without this device.
 */
#include <linux/errno.h>
#include <linux/etherdevice.h>
#include <linux/if_vlan.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/netdevice.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/skbuff.h>

#include "bridge.h"
#include "l34.h"
#include "nic.h"
#include "nic_hw.h"

#define PON_MTU		(ETH_DATA_LEN + 8)	/* PPPoE with 1500 bytes inside */

static struct net_device *pon;
/* 0: off. Else the VLAN, the flow in the bits from 16 on, that for control from 24 on */
static u32 role;
static u32 taken, refused, not_sent;

static bool is_pppoe(__be16 type)
{
	return type == htons(ETH_P_PPP_DISC) || type == htons(ETH_P_PPP_SES);
}

/* IPv4 or IPv6 in a session. The rest is discovery, LCP, login and the like: the session ends
 * when these are lost, so they may use the last descriptors.
 */
static bool is_data(const struct sk_buff *skb)
{
	const struct vlan_ethhdr *h = (const struct vlan_ethhdr *)skb->data;
	const u8 *ppp = skb->data + VLAN_ETH_HLEN + 6;

	return h->h_vlan_encapsulated_proto == htons(ETH_P_PPP_SES) &&
	       skb->len >= VLAN_ETH_HLEN + 8 && ppp[0] == 0;
}

/* In the poll of the network device, for frames of the PON port that are not OMCI */
static int pon_hook(struct sk_buff *skb, const struct nj_rx_words *rx)
{
	u32 now = READ_ONCE(role);
	const struct vlan_ethhdr *h = (const struct vlan_ethhdr *)skb->data;

	if (!now || !netif_running(pon))
		return NJ_RXHOOK_CONTINUE;
	if (skb->len < VLAN_ETH_HLEN || h->h_vlan_proto != htons(ETH_P_8021Q) ||
	    (ntohs(h->h_vlan_TCI) & VLAN_VID_MASK) != (now & VLAN_VID_MASK) ||
	    !is_pppoe(h->h_vlan_encapsulated_proto) ||
	    !ether_addr_equal(h->h_dest, pon->dev_addr)) {
		refused++;
		return NJ_RXHOOK_CONTINUE;	/* to the drop of the network driver */
	}
	taken++;
	pon->stats.rx_packets++;
	pon->stats.rx_bytes += skb->len;
	skb->dev = pon;
	skb->protocol = eth_type_trans(skb, pon);
	netif_receive_skb(skb);
	return NJ_RXHOOK_STOP_NOFREE;
}

static netdev_tx_t pon_xmit(struct sk_buff *skb, struct net_device *dev)
{
	const struct vlan_ethhdr *h = (const struct vlan_ethhdr *)skb->data;
	u32 now = READ_ONCE(role);
	struct nj_tx_words tx = { 0 };
	bool ok = now && skb->len >= VLAN_ETH_HLEN && h->h_vlan_proto == htons(ETH_P_8021Q) &&
		  (ntohs(h->h_vlan_TCI) & VLAN_VID_MASK) == (now & VLAN_VID_MASK) &&
		  is_pppoe(h->h_vlan_encapsulated_proto);

	/* To the PON port on a flow of the VLAN, as an answer of OMCI goes on its flow */
	tx.opts1 = NJ_TXD_BIT25 | NJ_TXD_NO_LEARN | NJ_TXD_PORT_SEL;
	tx.opts2 = NJ_TXD_TAGGED | NJ_TXD_BIT19;
	tx.opts3 = (1U << NJ_NIC_PON_PORT) << NJ_TXD_PORTS_SHIFT |
		   (now >> (ok && !is_data(skb) ? 24 : 16) & NJ_TXD_GEM_MASK) << NJ_TXD_GEM_SHIFT;
	if (ok && !skb_put_padto(skb, ETH_ZLEN)) {
		if ((!is_data(skb) || nj_nic_tx_room()) &&
		    !nj_nic_tx_words(skb->data, (unsigned short)skb->len, &tx)) {
			dev->stats.tx_packets++;
			dev->stats.tx_bytes += skb->len;
		} else {
			not_sent++;
			dev->stats.tx_dropped++;
		}
		dev_kfree_skb_any(skb);
	} else if (!ok) {	/* IPv6 of the kernel, ARP and others do not go to the fibre */
		dev->stats.tx_dropped++;
		dev_kfree_skb_any(skb);
	}
	return NETDEV_TX_OK;
}

/* With nj_bridge_lock(). A change takes the session from the routing engine: its entries name
 * the VLAN and the flow.
 */
void nj_ponnet_role(u16 vlan, u8 flow, u8 control)
{
	u32 now = vlan ? (u32)control << 24 | (u32)flow << 16 | vlan : 0;

	if (now != role)
		nj_l34_off();
	nj_l34_client(vlan);
	if (!pon)
		return;
	WRITE_ONCE(role, now);
	if (vlan)
		netif_carrier_on(pon);
	else
		netif_carrier_off(pon);
}

bool nj_ponnet_get(u16 *vlan, u8 *flow)
{
	*vlan = role & VLAN_VID_MASK;
	*flow = (u8)(role >> 16);
	return role;
}

static int pon_open(struct net_device *dev)
{
	netif_start_queue(dev);
	return 0;
}

static int pon_stop(struct net_device *dev)
{
	netif_stop_queue(dev);
	return 0;
}

static const struct net_device_ops pon_ops = {
	.ndo_open = pon_open,
	.ndo_stop = pon_stop,
	.ndo_start_xmit = pon_xmit,
	.ndo_set_mac_address = eth_mac_addr,
	.ndo_validate_addr = eth_validate_addr,
};

static int pon_show(struct seq_file *s, void *v)
{
	u32 now = READ_ONCE(role);

	seq_printf(s, "vlan %u\nflow %u\ncontrol %u\ntaken %u\nrefused %u\nnot_sent %u\n",
		   now & VLAN_VID_MASK, now >> 16 & 0xff, now >> 24, taken, refused, not_sent);
	return 0;
}

static int __init pon_init(void)
{
	struct net_device *dev = alloc_etherdev(0);
	int rc;

	if (!dev)
		return -ENOMEM;
	strscpy(dev->name, "pon0", IFNAMSIZ);
	dev->netdev_ops = &pon_ops;
	dev->mtu = PON_MTU;
	dev->max_mtu = PON_MTU;
	eth_hw_addr_random(dev);	/* the start of the role sets the one of the unit */
	netif_carrier_off(dev);
	rc = register_netdev(dev);
	if (rc) {
		free_netdev(dev);
		return rc;
	}
	pon = dev;
	/* After OMCI, and only for the PON port */
	if (nj_nic_rxhook_register(1 << NJ_NIC_PON_PORT, 0, pon_hook))
		pr_err("nijika-pon0: no place for its hook\n");
	proc_create_single("nijika_pon0", 0444, NULL, pon_show);
	return 0;
}
late_initcall(pon_init);
