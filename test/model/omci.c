// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Test of omci.c: which frames it takes, the queue, and the descriptor of an answer. */
#include "kernel.h"
#include <limits.h>
#include <fcntl.h>
#include <poll.h>

char klog[4096];
int failures;
u32 readl(const void *a) { (void)a; return 0; }
void writel(u32 v, void *a) { (void)v; (void)a; }

/* What omci.c uses of the kernel */
struct sk_buff { struct sk_buff *next; unsigned int len; u8 *data; u8 room[64]; };
struct sk_buff_head { struct sk_buff *first, **end; unsigned int n; };
static int freed;
static void skb_queue_head_init(struct sk_buff_head *q) { q->first = NULL; q->end = &q->first; q->n = 0; }
static unsigned int skb_queue_len(struct sk_buff_head *q) { return q->n; }
static bool skb_queue_empty(struct sk_buff_head *q) { return !q->n; }
static void skb_queue_tail(struct sk_buff_head *q, struct sk_buff *s)
{ s->next = NULL; *q->end = s; q->end = &s->next; q->n++; }
static struct sk_buff *skb_dequeue(struct sk_buff_head *q)
{
	struct sk_buff *s = q->first;

	if (s && !(q->first = s->next))
		q->end = &q->first;
	q->n -= !!s;
	return s;
}
static void kfree_skb(struct sk_buff *s) { freed++; free(s); }
static void skb_queue_purge(struct sk_buff_head *q)
{ struct sk_buff *s; while ((s = skb_dequeue(q))) kfree_skb(s); }

#define __user
#define THIS_MODULE NULL
#define MISC_DYNAMIC_MINOR 255
#define DEFINE_SPINLOCK(x) int x
#define spin_lock_irqsave(l, f) ((void)(l), (f) = 0)
#define spin_unlock_irqrestore(l, f) ((void)(l), (void)(f))
#define DECLARE_WAIT_QUEUE_HEAD(x) int x
#define wake_up_interruptible(w) ((void)(w))
#define wait_event_interruptible(w, c) ((void)(w), -EINTR)
#define poll_wait(f, w, p) ((void)(w))
#define test_bit(n, a) (!!(*(a) & (1ul << (n))))
#define clear_bit(n, a) (*(a) &= ~(1ul << (n)))
static int test_and_set_bit(int n, unsigned long *a)
{ int was = test_bit(n, a); *a |= 1ul << n; return was; }
#define copy_to_user(t, f, n) (memcpy(t, f, n), 0)
#define IS_ERR(p) (!(p))
#define PTR_ERR(p) (-ENOMEM)
#define kfree free
static void *memdup_user(const void *p, size_t n) { void *q = malloc(n); memcpy(q, p, n); return q; }
typedef unsigned int __poll_t;
typedef int poll_table;
#define EPOLLIN POLLIN
#define EPOLLOUT POLLOUT
#define EPOLLRDNORM POLLRDNORM
#define EPOLLWRNORM POLLWRNORM
typedef uint16_t u16;
struct inode { int i; };
struct file { unsigned int f_flags; };
struct file_operations {
	void *owner;
	int (*open)(struct inode *, struct file *), (*release)(struct inode *, struct file *);
	ssize_t (*read)(struct file *, char *, size_t, loff_t *);
	ssize_t (*write)(struct file *, const char *, size_t, loff_t *);
	__poll_t (*poll)(struct file *, poll_table *);
	long (*unlocked_ioctl)(struct file *, unsigned int, unsigned long);
};
struct miscdevice { int minor; const char *name; int mode; const struct file_operations *fops; };
static int misc_register(struct miscdevice *d) { return d->mode != 0600; }
static void misc_deregister(struct miscdevice *d) { (void)d; }
struct seq_file { int i; };
#define seq_printf(s, ...) klog_add(__VA_ARGS__)
#define proc_create_single(n, m, d, f) ((void)(f))
#define device_initcall(f) static int (*start)(void) = f

#include "../../kernel/overlay/drivers/net/ethernet/nijika/omci.c"

static u16 set_rules;
int nj_bridge_set(const struct nj_bridge *b) { set_rules = b->rules; return 3; }

static nj_rxhook_fn hook;
static int hook_ports;
int nj_nic_rxhook_register(int ports, int priority, nj_rxhook_fn fn)
{
	/* nj_dispatch_rxhooks() of nic.c never calls a hook of priority INT_MAX */
	CHECK(priority < INT_MAX && priority > INT_MAX - 2);
	hook = fn; hook_ports = ports;
	return 0;
}
static struct nj_tx_words sent;
static char sent_data[OMCI_MAX + 1];
static int sent_len, tx_fails;
int nj_nic_tx_words(const void *f, unsigned short len, const struct nj_tx_words *tx)
{
	if (tx_fails)
		return -1;
	memcpy(sent_data, f, len); sent_len = len; sent = *tx;
	return 0;
}

/* A frame from the network device: as nj_dispatch_rxhooks() treats the result */
static int arrive(unsigned int reason, unsigned int port, unsigned int stream, u8 mark)
{
	struct nj_rx_words rx = { .opts2 = stream << 20, .opts3 = port << 28 | reason << 13 };
	struct sk_buff *s = calloc(1, sizeof(*s));
	int rc;

	s->data = s->room; s->len = 48; s->data[0] = mark;
	rc = hook(s, &rx);
	if (rc != NJ_RXHOOK_STOP_NOFREE)
		free(s);
	return rc;
}

int main(void)
{
	struct file f = { O_NONBLOCK }, g = { 0 };
	char b[64] = { 0 };
	int i;

	CHECK(start() == 0 && hook && (hook_ports & 4));
	CHECK(omci_fops.write(&f, b, 48, NULL) == -ENOTCONN);

	/* Another frame of the PON goes on to the drop of nic.c, OMCI never does */
	CHECK(arrive(0, 2, 5, 1) == NJ_RXHOOK_CONTINUE);
	CHECK(arrive(245, 2, 5, 1) == NJ_RXHOOK_CONTINUE);
	CHECK(arrive(246, 2, 5, 1) == NJ_RXHOOK_STOP && omci_unread == 1);

	CHECK(omci_fops.open(NULL, &f) == 0 && omci_fops.open(NULL, &g) == -EBUSY);
	CHECK(omci_fops.read(&f, b, 64, NULL) == -EAGAIN);
	CHECK(omci_fops.read(&g, b, 64, NULL) == -EINTR);
	CHECK(!(omci_fops.poll(&f, NULL) & POLLIN) && (omci_fops.poll(&f, NULL) & POLLOUT));

	/* In order, and a full queue drops the new one */
	for (i = 0; i < OMCI_QUEUE + 3; i++)
		CHECK(arrive(246, 2, 127, i) == (i < OMCI_QUEUE ? NJ_RXHOOK_STOP_NOFREE : NJ_RXHOOK_STOP));
	CHECK(omci_full == 3 && (omci_fops.poll(&f, NULL) & POLLIN));
	for (i = 0; i < OMCI_QUEUE - 1; i++)
		CHECK(omci_fops.read(&f, b, 64, NULL) == 48 && (u8)b[0] == i);
	CHECK(omci_fops.read(&f, b, 47, NULL) == -EMSGSIZE);
	CHECK(freed == OMCI_QUEUE);

	/* The answer: PON port only, the stream of the request, ports from the descriptor */
	{
		struct nj_bridge br = { .rules = 77 };

		CHECK(omci_fops.unlocked_ioctl(&f, NJ_BRIDGE_SET, (unsigned long)&br) == 3 && set_rules == 77);
		CHECK(omci_fops.unlocked_ioctl(&f, NJ_BRIDGE_SET + 1, (unsigned long)&br) == -ENOTTY);
	}
	b[0] = 0x5a;
	CHECK(omci_fops.write(&f, b, 48, NULL) == 48 && sent_len == 48 && sent_data[0] == 0x5a);
	CHECK(sent.opts1 == 0x02240000 && sent.opts2 == 0x80080000 && sent.opts3 == 0x027f0000);
	CHECK(omci_fops.write(&f, b, 0, NULL) == -EINVAL);
	CHECK(omci_fops.write(&f, sent_data, OMCI_MAX + 1, NULL) == -EINVAL);
	tx_fails = 1;
	CHECK(omci_fops.write(&f, b, 48, NULL) == -EIO && omci_not_sent == 1 && omci_sent == 1);

	/* What waited for the last program is not for the next one */
	CHECK(arrive(246, 2, 5, 9) == NJ_RXHOOK_STOP_NOFREE);
	omci_fops.release(NULL, &f);
	CHECK(omci_fops.open(NULL, &g) == 0 && omci_fops.read(&f, b, 64, NULL) == -EAGAIN);
	omci_show(NULL, NULL);
	CHECK(strstr(klog, "open 1\n") && strstr(klog, "queue_full 3\n"));
	(void)omci_dev;
	return failures != 0;
}
