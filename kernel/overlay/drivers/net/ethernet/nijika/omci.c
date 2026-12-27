// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * OMCI between the PON and one program, /dev/nijika_omci. Facts: docs/hw/omci.md.
 *
 * read gives one message, write sends one. The receive hook runs in the poll of the
 * network device, the calls run in the program.
 */
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/poll.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/skbuff.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include "bridge.h"
#include "nic.h"
#include "nic_hw.h"

#define OMCI_QUEUE	64
#define OMCI_MAX	1500
/* Before each other hook. nic.c takes only priorities below INT_MAX */
#define OMCI_PRIORITY	(INT_MAX - 1)

static struct sk_buff_head omci_queue;
static DECLARE_WAIT_QUEUE_HEAD(omci_wait);
static unsigned long omci_open;

/* Where the answer goes: port and GEM stream of the last request */
static DEFINE_SPINLOCK(omci_lock);
static bool omci_known;
static u32 omci_port, omci_stream;

/* One writer each: the receive hook has the first three, the open program the others */
static u32 omci_received, omci_unread, omci_full, omci_sent, omci_not_sent;

static int omci_hook(struct sk_buff *skb, const struct nj_rx_words *rx)
{
	unsigned long flags;

	if (((rx->opts3 >> NJ_RXD_REASON_SHIFT) & NJ_RXD_REASON_MASK) != NJ_NIC_RX_REASON_OMCI)
		return NJ_RXHOOK_CONTINUE;

	spin_lock_irqsave(&omci_lock, flags);
	omci_port = (rx->opts3 >> NJ_RXD_SRC_PORT_SHIFT) & NJ_RXD_SRC_PORT_MASK;
	omci_stream = (rx->opts2 >> NJ_RXD_GEM_SHIFT) & NJ_RXD_GEM_MASK;
	omci_known = true;
	spin_unlock_irqrestore(&omci_lock, flags);

	omci_received++;
	if (!test_bit(0, &omci_open)) {
		omci_unread++;
		return NJ_RXHOOK_STOP;
	}
	if (skb_queue_len(&omci_queue) >= OMCI_QUEUE) {
		omci_full++;
		return NJ_RXHOOK_STOP;
	}
	skb_queue_tail(&omci_queue, skb);
	wake_up_interruptible(&omci_wait);
	return NJ_RXHOOK_STOP_NOFREE;
}

static int omci_dev_open(struct inode *inode, struct file *file)
{
	if (test_and_set_bit(0, &omci_open))
		return -EBUSY;
	skb_queue_purge(&omci_queue);
	return 0;
}

static int omci_dev_release(struct inode *inode, struct file *file)
{
	clear_bit(0, &omci_open);
	return 0;
}

static ssize_t omci_dev_read(struct file *file, char __user *to, size_t len, loff_t *pos)
{
	struct sk_buff *skb;
	ssize_t rc;

	while (!(skb = skb_dequeue(&omci_queue))) {
		if (file->f_flags & O_NONBLOCK)
			return -EAGAIN;
		rc = wait_event_interruptible(omci_wait, !skb_queue_empty(&omci_queue));
		if (rc)
			return rc;
	}
	rc = skb->len;
	if (skb->len > len)
		rc = -EMSGSIZE;
	else if (copy_to_user(to, skb->data, skb->len))
		rc = -EFAULT;
	kfree_skb(skb);
	return rc;
}

static ssize_t omci_dev_write(struct file *file, const char __user *from, size_t len, loff_t *pos)
{
	struct nj_tx_words tx = { 0 };
	unsigned long flags;
	bool known;
	u8 *buf;
	int rc;

	if (!len || len > OMCI_MAX)
		return -EINVAL;

	spin_lock_irqsave(&omci_lock, flags);
	known = omci_known;
	tx.opts3 = ((1U << omci_port) << NJ_TXD_PORTS_SHIFT) |
		   ((omci_stream & NJ_TXD_GEM_MASK) << NJ_TXD_GEM_SHIFT);
	spin_unlock_irqrestore(&omci_lock, flags);
	if (!known)
		return -ENOTCONN;
	tx.opts1 = NJ_TXD_BIT25 | NJ_TXD_NO_LEARN | NJ_TXD_PORT_SEL;
	tx.opts2 = NJ_TXD_TAGGED | NJ_TXD_BIT19;

	buf = memdup_user(from, len);
	if (IS_ERR(buf))
		return PTR_ERR(buf);
	rc = nj_nic_tx_words(buf, len, &tx);
	kfree(buf);
	if (rc) {
		omci_not_sent++;
		return -EIO;
	}
	omci_sent++;
	return len;
}

static long omci_dev_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct nj_bridge *b;
	int rc;

	if (cmd != NJ_BRIDGE_SET)
		return -ENOTTY;
	b = memdup_user((const void __user *)arg, sizeof(*b));
	if (IS_ERR(b))
		return PTR_ERR(b);
	rc = nj_bridge_set(b);
	kfree(b);
	return rc;
}

static __poll_t omci_dev_poll(struct file *file, poll_table *wait)
{
	poll_wait(file, &omci_wait, wait);
	return EPOLLOUT | EPOLLWRNORM |
	       (skb_queue_empty(&omci_queue) ? 0 : EPOLLIN | EPOLLRDNORM);
}

static const struct file_operations omci_fops = {
	.owner = THIS_MODULE,
	.open = omci_dev_open,
	.release = omci_dev_release,
	.read = omci_dev_read,
	.write = omci_dev_write,
	.poll = omci_dev_poll,
	.unlocked_ioctl = omci_dev_ioctl,
};

static struct miscdevice omci_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "nijika_omci",
	.mode = 0600,
	.fops = &omci_fops,
};

static int omci_show(struct seq_file *s, void *v)
{
	seq_printf(s, "open %d\nreceived %u\nnot_read %u\nqueue_full %u\nsent %u\nnot_sent %u\n",
		   test_bit(0, &omci_open), omci_received, omci_unread, omci_full,
		   omci_sent, omci_not_sent);
	return 0;
}

static int __init omci_init(void)
{
	int rc;

	skb_queue_head_init(&omci_queue);
	rc = misc_register(&omci_dev);
	if (rc)
		return rc;
	if (nj_nic_rxhook_register(0xff, OMCI_PRIORITY, omci_hook)) {
		misc_deregister(&omci_dev);
		return -ENOSPC;
	}
	proc_create_single("nijika_omci", 0444, NULL, omci_show);
	return 0;
}
device_initcall(omci_init);
