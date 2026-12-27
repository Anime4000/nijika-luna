// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Test of nic_hw.h: where a frame of the CPU may go, and what a received one says. */
#include "kernel.h"

char klog[4096];
int failures;
u32 readl(const void *a) { (void)a; return 0; }
void writel(u32 v, void *a) { (void)v; (void)a; }

#include "../../kernel/overlay/drivers/net/ethernet/nijika/nic_hw.h"

int main(void)
{
	struct nj_rx_desc rx = { 0 };
	struct nj_tx_desc tx;
	unsigned int p;

	/* Port 2 is the PON, 3 the CPU, 0 a lookup that can flood. None of them, ever. */
	for (p = 0; p < 256; p++)
		CHECK(!(nj_nic_stack_tx_mask(p) & ~3u));
	CHECK(nj_nic_stack_tx_mask(NJ_NIC_DEV_PORT_CATCHALL) == 1);
	nj_nic_tx_pack(&tx, 1, 0, 0, 0);
	CHECK(tx.opts3 == 1u << 23 && (tx.opts1 & NJ_TXD_ADD_CRC) && !(tx.opts1 & NJ_TXD_PORT_SEL));

	rx.opts1 = NJ_RXD_FIRST | NJ_RXD_LAST | 64;
	rx.opts3 = 2u << 28;
	CHECK(nj_nic_rx_from_pon(&rx) && nj_nic_rx_whole(&rx) && nj_nic_rx_len(&rx) == 64);
	rx.opts1 &= ~NJ_RXD_FIRST; rx.opts3 = 0;
	CHECK(!nj_nic_rx_from_pon(&rx) && !nj_nic_rx_whole(&rx));

	/* 1530 bytes with one VLAN tag at MTU 1508, 1534 with two (CLAUDE.md, section 5) */
	CHECK(NJ_NIC_RX_BUF_SIZE >= 1534 && NJ_NIC_RX_ALLOC == NJ_NIC_RX_BUF_SIZE + 2);
	return failures != 0;
}
