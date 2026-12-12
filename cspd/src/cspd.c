/*
 * cspd: the CSP bus as a QNX resource manager.
 *
 *   /dev/csp/bus     join the bus, then read() and write() CSP frames
 *   /dev/csp/tap     read() every frame that crosses the bus (monitoring)
 *   /dev/csp/nodes   who is attached (text)
 *   /dev/csp/stats   interface and router counters (text)
 *
 * Each subsystem is its own process and reaches the bus only through cspd,
 * with one QNX message per frame. cspd knows which process owns which
 * address because the kernel tells it who sent each message, so a process
 * cannot send as another node, and when a process dies the kernel closes
 * its connection and its address is released at once.
 *
 * Frames for nodes on this machine are switched here. Everything else goes
 * to libcsp's router, which owns the links that leave the machine (UDP,
 * ZeroMQ, KISS) and also makes cspd an ordinary CSP node that answers
 * ping, ident, uptime and memory requests.
 *
 * cspd treats every client and every frame as hostile: see docs/CSPD.md,
 * "What cspd defends against".
 */

struct cspd_attr;
struct cspd_ocb;
#define IOFUNC_ATTR_T struct cspd_attr
#define IOFUNC_OCB_T  struct cspd_ocb

#include <csp/csp.h>
#include <csp/csp_cmp.h>
#include <csp/csp_id.h>
#include <csp/csp_iflist.h>
#include <csp/csp_interface.h>
#include <csp/interfaces/csp_if_qnxbus.h>
#include <csp/interfaces/csp_if_udp.h>

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/resmgr.h>
#include <sys/slog2.h>
#include <sys/stat.h>
#include <secpol/secpol.h>

#define MAX_NODES   32
#define MAX_TAPS    4
#define QUEUE_LEN   16
#define FRAME_MAX   (CSP_BUFFER_SIZE + CSP_PACKET_PADDING_BYTES)
#define TEXT_MAX    8192
#define TEXT_OPEN_MAX 64        /* open descriptors on nodes and stats */
#define ASKED_LEN   16      /* requests remembered per node, with -S */
#define ROUTER_RESERVE 4        /* libcsp buffers local nodes may not use up */
#define LOG_PER_SECOND 10       /* refusals logged per second, the rest counted */

enum { DEV_BUS, DEV_NODES, DEV_STATS, DEV_TAP, DEV_COUNT };

struct cspd_attr {
	iofunc_attr_t hdr;
	int kind;
};

typedef struct {
	bool used;
	uint16_t addr;
	char name[CSP_QNXBUS_NAME_MAX];
	pid_t pid;
	time_t since;

	/* A read() that is waiting for a frame */
	rcvid_t reader;
	int reader_scoid;
	int reader_coid;
	size_t reader_max;

	/* Frames waiting for a read(). Not a FIFO: the most urgent frame (CSP
	 * priority, then age) is read first, and when the queue is full a
	 * more urgent frame pushes out the least urgent one. */
	uint8_t frame[QUEUE_LEN][FRAME_MAX];
	uint16_t frame_len[QUEUE_LEN]; /* 0: slot is free */
	uint8_t frame_prio[QUEUE_LEN];
	uint32_t frame_seq[QUEUE_LEN];
	uint32_t seq;
	unsigned int count;

	bool fifo;              /* a tap: keep bus order, ignore priority */
	uint8_t ceiling;        /* most urgent priority it may send with, 0 for any */

	/* What this node last asked for, with -S: requests it sent from one of
	 * its reply ports. Only an answer to one of these may be delivered to
	 * such a port. One entry per reply port; with more ports in use than
	 * entries, the oldest is written over. */
	struct {
		uint16_t peer;      /* who was asked */
		uint8_t my_port;    /* the reply port the answer must come back to */
		uint8_t peer_port;  /* the port that was asked */
		bool any_peer;      /* asked by broadcast: anyone may answer */
		bool used;
	} asked[ASKED_LEN];
	unsigned int asked_next;

	/* Clients waiting in poll() or select() */
	iofunc_notify_t notify[3];

	uint32_t from_node;     /* frames accepted from the process */
	uint32_t to_node;       /* frames handed to the process */
	uint32_t drop_full;     /* dropped, process not reading fast enough */
	uint32_t drop_spoof;    /* refused, source address not its own */
	uint32_t drop_rate;     /* refused, sending faster than allowed */
	uint32_t pushed_out;    /* of drop_full: made way for a more urgent frame */

	/* Token bucket for -R */
	uint64_t token_time;
	uint32_t tokens;
} node_t;

struct cspd_ocb {
	iofunc_ocb_t hdr;
	node_t * node;          /* bus: set once the client has attached */
	bool is_text;           /* nodes, stats */
	char * text;            /* nodes, stats: snapshot taken at the first read() */
	size_t text_len;
};

static node_t nodes[MAX_NODES];
static node_t taps[MAX_TAPS];          /* readers of /dev/csp/tap, same queue as a node */
static pthread_mutex_t nodes_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t stat_attach, stat_detach, stat_noroute, stat_switched, stat_denied, stat_unlogged, stat_pushed;
static time_t started;
static bool verbose;
static size_t bus_mtu;                 /* largest frame, header included */
static unsigned int max_per_pid = 1;   /* addresses one process may hold */
static unsigned int rate_limit;        /* frames per second per node, 0: no limit */
static unsigned int text_open;

/* Addresses set aside for one user with -o. */
static struct {
	uint16_t addr;
	uid_t uid;
} owners[MAX_NODES];
static unsigned int owner_count;

/* Traffic that is not allowed, from -D. -1 matches anything. Set once at
 * start, read only afterwards. */
#define MAX_RULES 32
static struct {
	int src, dst, port;
} rules[MAX_RULES];
static unsigned int rule_count;
static uint32_t stat_filtered;

/* The most urgent CSP priority an address may send with, from -C. */
static struct {
	uint16_t addr;
	uint8_t prio;
} ceilings[MAX_NODES];
static unsigned int ceiling_count;
static uint32_t stat_lowered;

/* With -S: ports above this are reply ports. libcsp hands a frame for a
 * reply port to whatever connection of the receiver uses that port, without
 * looking at who sent it, so any node could drop frames into another node's
 * open request. cspd knows who sent what, and lets a frame through to a
 * reply port only if the receiver asked that sender, on those ports. */
static int reply_port_above = -1;
static uint32_t stat_unasked;
static uint32_t stat_outside_forged;

/* Call with nodes_lock held. One entry for each of the node's reply ports:
 * libcsp uses a port for one conversation at a time, so a request to someone
 * new from the same port ends the last one's right to answer there. */
static void asked_note(node_t * node, uint16_t peer, bool any_peer, uint8_t my_port, uint8_t peer_port) {
	unsigned int slot = ASKED_LEN;
	for (unsigned int i = 0; i < ASKED_LEN; i++) {
		if (node->asked[i].used && node->asked[i].my_port == my_port) {
			slot = i;
			break;
		}
	}
	if (slot == ASKED_LEN) {
		slot = node->asked_next++ % ASKED_LEN;
	}
	node->asked[slot].peer = peer;
	node->asked[slot].any_peer = any_peer;
	node->asked[slot].my_port = my_port;
	node->asked[slot].peer_port = peer_port;
	node->asked[slot].used = true;
}

/* Call with nodes_lock held. An address has changed hands: whoever holds it
 * next is not the node the others asked. */
static void asked_forget(uint16_t peer) {
	for (int n = 0; n < MAX_NODES; n++) {
		for (int i = 0; i < ASKED_LEN; i++) {
			if (!nodes[n].asked[i].any_peer && nodes[n].asked[i].peer == peer) {
				nodes[n].asked[i].used = false;
			}
		}
	}
}

/* Call with nodes_lock held. Did this node ask for a frame from src:sport to
 * its own port dport? */
static bool asked_for(const node_t * node, uint16_t src, uint8_t sport, uint8_t dport) {
	for (int i = 0; i < ASKED_LEN; i++) {
		if (node->asked[i].used && node->asked[i].my_port == dport && node->asked[i].peer_port == sport &&
			(node->asked[i].any_peer || node->asked[i].peer == src)) {
			return true;
		}
	}
	return false;
}

static bool rule_denies(uint16_t src, uint16_t dst, uint8_t port) {
	for (unsigned int i = 0; i < rule_count; i++) {
		if ((rules[i].src < 0 || rules[i].src == src) && (rules[i].dst < 0 || rules[i].dst == dst) &&
			(rules[i].port < 0 || rules[i].port == port)) {
			return true;
		}
	}
	return false;
}

static int bus_nexthop(csp_iface_t * iface, uint16_t via, csp_packet_t * packet, int from_me);

static csp_iface_t bus_iface = {
	.name = "BUS",
	.nexthop = bus_nexthop,
};

static void event(const char * fmt, ...) {
	char line[160];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	slog2f(NULL, 0, SLOG2_INFO, "%s", line);
	if (verbose) {
		fprintf(stderr, "cspd: %s\n", line);
	}
}

/* For things a client can cause as often as it likes. Only the first few
 * each second are logged, so a misbehaving client can neither wipe the log
 * nor stall cspd on a slow console. Dispatch thread only. */
static bool log_allowed(void) {
	static time_t window;
	static unsigned int used;
	time_t now = time(NULL);
	if (now != window) {
		window = now;
		used = 0;
	}
	if (used < LOG_PER_SECOND) {
		used++;
		return true;
	}
	pthread_mutex_lock(&nodes_lock);
	stat_unlogged++;
	pthread_mutex_unlock(&nodes_lock);
	return false;
}

static uint64_t monotonic_ns(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static uint32_t rate_burst(void) {
	return rate_limit / 10 > 16 ? rate_limit / 10 : 16;
}

/* Takes one token from the node's bucket. Dispatch thread only. */
static bool rate_ok(node_t * node) {
	if (rate_limit == 0) {
		return true;
	}
	uint64_t now = monotonic_ns();
	uint64_t earned = (now - node->token_time) * rate_limit / 1000000000u;
	if (earned > 0) {
		uint32_t burst = rate_burst();
		node->tokens = (earned >= burst || node->tokens + earned > burst) ? burst : node->tokens + (uint32_t)earned;
		node->token_time = now;
	}
	if (node->tokens == 0) {
		return false;
	}
	node->tokens--;
	return true;
}

/* ---- switching. Call with nodes_lock held. ---- */

static node_t * node_find(uint16_t addr) {
	for (int i = 0; i < MAX_NODES; i++) {
		if (nodes[i].used && nodes[i].addr == addr) {
			return &nodes[i];
		}
	}
	return NULL;
}

static void node_deliver(node_t * node, const uint8_t * frame, size_t len) {

	if (len > FRAME_MAX) {
		node->drop_full++;
		return;
	}

	if (node->reader != 0) {
		/* A read() is blocked waiting: answer it now. io_read() only lets
		 * a client wait with room for the largest frame. */
		rcvid_t rcvid = node->reader;
		node->reader = 0;
		if (MsgReply(rcvid, (long)len, frame, len) == 0) {
			node->to_node++;
			return;
		}
		/* That reader is gone. Keep the frame for the next read(). */
	}

	/* The two top bits of a CSP header are the priority, in both header
	 * versions. 0 is the most urgent. */
	uint8_t prio = node->fifo ? 0 : frame[0] >> 6;
	int slot = -1;

	if (node->count == QUEUE_LEN) {
		/* Full. Find the least urgent frame, the newest of those. */
		int worst = 0;
		for (int i = 1; i < QUEUE_LEN; i++) {
			if (node->frame_prio[i] > node->frame_prio[worst] ||
				(node->frame_prio[i] == node->frame_prio[worst] &&
				 (int32_t)(node->frame_seq[i] - node->frame_seq[worst]) > 0)) {
				worst = i;
			}
		}
		node->drop_full++;
		if (node->frame_prio[worst] <= prio) {
			return; /* nothing less urgent to give up: the new frame is dropped */
		}
		node->pushed_out++;
		stat_pushed++;
		node->count--;
		slot = worst;
	} else {
		for (int i = 0; i < QUEUE_LEN; i++) {
			if (node->frame_len[i] == 0) {
				slot = i;
				break;
			}
		}
	}

	memcpy(node->frame[slot], frame, len);
	node->frame_len[slot] = (uint16_t)len;
	node->frame_prio[slot] = prio;
	node->frame_seq[slot] = node->seq++;
	node->count++;

	if (IOFUNC_NOTIFY_INPUT_CHECK(node->notify, 1, 0)) {
		iofunc_notify_trigger(node->notify, 1, IOFUNC_NOTIFY_INPUT);
	}
}

/* The queued frame to read next: most urgent, then oldest. -1 if none. */
static int node_next(const node_t * node) {
	int best = -1;
	for (int i = 0; i < QUEUE_LEN; i++) {
		if (node->frame_len[i] == 0) {
			continue;
		}
		if (best < 0 || node->frame_prio[i] < node->frame_prio[best] ||
			(node->frame_prio[i] == node->frame_prio[best] &&
			 (int32_t)(node->frame_seq[i] - node->frame_seq[best]) < 0)) {
			best = i;
		}
	}
	return best;
}

/* Every frame that crosses the bus is copied to the readers of the tap. */
static void tap_copy(const uint8_t * frame, size_t len) {
	for (int i = 0; i < MAX_TAPS; i++) {
		if (taps[i].used) {
			node_deliver(&taps[i], frame, len);
		}
	}
}

/* Hands a frame to the local node it is addressed to, or to every local node
 * for a broadcast. Returns false if nobody here has that address. */
static bool bus_deliver(csp_packet_t * packet, const node_t * except) {

	bool delivered = false;
	bool kept_from_one = false;

	if (csp_id_is_broadcast(packet->id.dst, &bus_iface)) {
		for (int i = 0; i < MAX_NODES; i++) {
			/* A rule against one receiver holds for broadcasts too. */
			if (!nodes[i].used || &nodes[i] == except) {
				continue;
			}
			if (rule_denies(packet->id.src, nodes[i].addr, packet->id.dport)) {
				stat_filtered += !kept_from_one; /* once for the frame */
				kept_from_one = true;
				continue;
			}
			node_deliver(&nodes[i], packet->frame_begin, packet->frame_length);
			delivered = true;
		}
		return delivered;
	}

	node_t * node = node_find(packet->id.dst);
	if (node != NULL) {
		node_deliver(node, packet->frame_begin, packet->frame_length);
		delivered = true;
	}
	return delivered;
}

/* libcsp calls this for frames going to the bus: from an outside link, or
 * from cspd's own services. */
static int bus_nexthop(csp_iface_t * iface, uint16_t via, csp_packet_t * packet, int from_me) {

	(void)iface;
	(void)via;
	const char * why = NULL;

	csp_id_prepend(packet);

	pthread_mutex_lock(&nodes_lock);
	const node_t * to = node_find(packet->id.dst);
	if (!from_me && csp_iflist_is_within_subnet(packet->id.src, &bus_iface)) {
		/* A frame from an outside link that says it comes from this bus.
		 * The addresses here belong to local processes, and theirs are
		 * checked on the way in. */
		stat_outside_forged++;
		why = "an outside link cannot speak for an address on this bus";
	} else if (rule_denies(packet->id.src, packet->id.dst, packet->id.dport)) {
		stat_filtered++;
		why = "not allowed by -D";
	} else if (reply_port_above >= 0 && packet->id.dport > reply_port_above &&
			   (to == NULL || !asked_for(to, packet->id.src, packet->id.sport, packet->id.dport))) {
		stat_unasked++;
		why = "the receiver did not ask for it";
	}
	bool say = why != NULL && log_allowed();
	if (why != NULL) {
		/* refused */
	} else {
		tap_copy(packet->frame_begin, packet->frame_length);
		if (!bus_deliver(packet, NULL)) {
			stat_noroute++;
		}
	}
	pthread_mutex_unlock(&nodes_lock);
	if (say) {
		event("refused frame from %u to %u port %u arriving from %s: %s", packet->id.src, packet->id.dst,
			  packet->id.dport, from_me ? "cspd's own services" : "an outside link", why);
	}

	csp_buffer_free(packet);
	return CSP_ERR_NONE;
}

/* ---- text files ---- */

/* Appends to a text buffer and never runs past its end, however much there
 * is to say. Returns the new length. */
static size_t put(char * out, size_t max, size_t n, const char * fmt, ...) __attribute__((format(printf, 4, 5)));
static size_t put(char * out, size_t max, size_t n, const char * fmt, ...) {

	if (n >= max) {
		return max;
	}
	va_list args;
	va_start(args, fmt);
	int more = vsnprintf(out + n, max - n, fmt, args);
	va_end(args);
	if (more < 0) {
		return n;
	}
	return (size_t)more < max - n ? n + (size_t)more : max;
}

static size_t text_nodes(char * out, size_t max) {

	size_t n = 0;
	time_t now = time(NULL);

	n = put(out, max, n, "%-5s %-15s %-8s %-7s %-9s %-9s %-7s %-7s %-7s %s\n",
				  "ADDR", "NAME", "PID", "UP(s)", "FROM", "TO", "QUEUED", "DROP", "SPOOF", "LIMITED");
	pthread_mutex_lock(&nodes_lock);
	for (int i = 0; i < MAX_NODES && n < max; i++) {
		const node_t * node = &nodes[i];
		if (!node->used) {
			continue;
		}
		n = put(out, max, n, "%-5u %-15s %-8d %-7ld %-9u %-9u %-7u %-7u %-7u %u\n",
					  node->addr, node->name, (int)node->pid, (long)(now - node->since),
					  node->from_node, node->to_node, node->count, node->drop_full, node->drop_spoof,
					  node->drop_rate);
	}
	pthread_mutex_unlock(&nodes_lock);

	return n < max ? n : max;
}

static size_t text_stats(char * out, size_t max) {

	size_t n = 0;

	n = put(out, max, n, "router address %u/%u, CSP version %u, up %ld s\n",
				  bus_iface.addr, bus_iface.netmask, csp_conf.version, (long)(time(NULL) - started));
	pthread_mutex_lock(&nodes_lock);
	n = put(out, max, n, "attached %u, detached %u, switched %u, no such node %u, free buffers %d\n",
				  stat_attach, stat_detach, stat_switched, stat_noroute, csp_buffer_remaining());
	unsigned int tap_readers = 0;
	for (int i = 0; i < MAX_TAPS; i++) {
		tap_readers += taps[i].used;
	}
	n = put(out, max, n, "service requests refused %u, log lines held back %u\n", stat_denied,
				  stat_unlogged);
	n = put(out, max, n, "tap readers %u, frames pushed out by more urgent ones %u, refused by a rule %u, not asked for %u, priority lowered %u\n"
				  "frames from outside claiming a bus address %u\n\n",
				  tap_readers, stat_pushed, stat_filtered, stat_unasked, stat_lowered, stat_outside_forged);
	pthread_mutex_unlock(&nodes_lock);
	n = put(out, max, n, "%-8s %-9s %-9s %-9s %-8s %-8s %-7s %-10s %s\n",
				  "IFACE", "ADDR", "TX", "RX", "TXERR", "RXERR", "DROP", "TXBYTES", "RXBYTES");
	for (csp_iface_t * ifc = csp_iflist_get(); ifc != NULL && n < max; ifc = ifc->next) {
		char addr[16];
		snprintf(addr, sizeof(addr), "%u/%u", ifc->addr, ifc->netmask);
		n = put(out, max, n, "%-8s %-9s %-9u %-9u %-8u %-8u %-7u %-10u %u\n",
					  ifc->name, addr, ifc->tx, ifc->rx, ifc->tx_error, ifc->rx_error,
					  ifc->drop, ifc->txbytes, ifc->rxbytes);
	}

	return n < max ? n : max;
}

/* ---- resource manager handlers ---- */

static struct cspd_ocb * ocb_calloc(resmgr_context_t * ctp, struct cspd_attr * attr) {

	bool is_text = attr->kind == DEV_NODES || attr->kind == DEV_STATS;
	if (is_text && text_open >= TEXT_OPEN_MAX) {
		errno = ENFILE;
		return NULL;
	}

	struct cspd_ocb * ocb = calloc(1, sizeof(*ocb));
	if (ocb == NULL) {
		return NULL;
	}
	if (is_text) {
		ocb->is_text = true;
		text_open++;
	}
	(void)ctp;
	return ocb;
}

/* A reader of the tap gets its queue at its first read() or poll(), not at
 * open(): stat() and ls open the file too, and so can a process that is not
 * allowed to read it. */
static int tap_attach(resmgr_context_t * ctp, struct cspd_ocb * ocb) {

	if (ocb->node != NULL) {
		return EOK;
	}
	if ((ocb->hdr.ioflag & _IO_FLAG_RD) == 0) {
		return EBADF;
	}
	pthread_mutex_lock(&nodes_lock);
	for (int i = 0; i < MAX_TAPS && ocb->node == NULL; i++) {
		if (!taps[i].used) {
			memset(&taps[i], 0, sizeof(taps[i]));
			IOFUNC_NOTIFY_INIT(taps[i].notify);
			taps[i].used = true;
			taps[i].fifo = true;
			taps[i].pid = ctp->info.pid;
			ocb->node = &taps[i];
		}
	}
	pthread_mutex_unlock(&nodes_lock);
	return ocb->node != NULL ? EOK : EBUSY;
}

static void ocb_free(struct cspd_ocb * ocb) {
	if (ocb->is_text) {
		text_open--;
	}
	free(ocb->text);
	free(ocb);
}

/* The text is fixed at the first read, so that a reader who takes it in
 * several pieces sees one consistent table. */
static int text_snapshot(struct cspd_ocb * ocb) {
	static char scratch[TEXT_MAX];
	size_t len = (ocb->hdr.attr->kind == DEV_NODES) ? text_nodes(scratch, sizeof(scratch))
													: text_stats(scratch, sizeof(scratch));
	ocb->text = malloc(len ? len : 1);
	if (ocb->text == NULL) {
		return ENOMEM;
	}
	memcpy(ocb->text, scratch, len);
	ocb->text_len = len;
	return EOK;
}

static int node_read(resmgr_context_t * ctp, struct cspd_ocb * ocb, node_t * node, size_t want);

static int io_read(resmgr_context_t * ctp, io_read_t * msg, struct cspd_ocb * ocb) {

	int status = iofunc_read_verify(ctp, msg, &ocb->hdr, NULL);
	if (status != EOK) {
		return status;
	}
	if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
		return ENOSYS;
	}

	size_t want = _IO_READ_GET_NBYTES(msg);

	if (ocb->hdr.attr->kind == DEV_TAP) {
		if ((status = tap_attach(ctp, ocb)) != EOK) {
			return status;
		}
		return node_read(ctp, ocb, ocb->node, want);
	}

	if (ocb->hdr.attr->kind != DEV_BUS) {
		if (ocb->text == NULL && (status = text_snapshot(ocb)) != EOK) {
			return status;
		}
		size_t off = (size_t)ocb->hdr.offset;
		size_t left = off < ocb->text_len ? ocb->text_len - off : 0;
		size_t n = want < left ? want : left;
		ocb->hdr.offset += n;
		_IO_SET_READ_NBYTES(ctp, n);
		if (n == 0) {
			return _RESMGR_NPARTS(0);
		}
		SETIOV(ctp->iov, ocb->text + off, n);
		return _RESMGR_NPARTS(1);
	}

	node_t * node = ocb->node;
	if (node == NULL) {
		return ENOTCONN;
	}
	if (ctp->info.pid != node->pid) {
		/* An inherited or passed descriptor. The address belongs to the
		 * process that claimed it. */
		return EPERM;
	}
	return node_read(ctp, ocb, node, want);
}

static int node_read(resmgr_context_t * ctp, struct cspd_ocb * ocb, node_t * node, size_t want) {

	if (want == 0) {
		_IO_SET_READ_NBYTES(ctp, 0);
		return _RESMGR_NPARTS(0);
	}
	if (want < bus_mtu) {
		/* A frame is never cut short: a cut frame looks valid to the reader. */
		return EMSGSIZE;
	}

	pthread_mutex_lock(&nodes_lock);
	if (node->count > 0) {
		int slot = node_next(node);
		size_t n = node->frame_len[slot];
		MsgReply(ctp->rcvid, (long)n, node->frame[slot], n);
		node->frame_len[slot] = 0;
		node->count--;
		node->to_node++;
	} else if (ocb->hdr.ioflag & O_NONBLOCK) {
		pthread_mutex_unlock(&nodes_lock);
		return EAGAIN;
	} else if (node->reader != 0) {
		pthread_mutex_unlock(&nodes_lock);
		return EBUSY;
	} else {
		/* Nothing yet. Leave the client blocked; node_deliver() replies. */
		node->reader = ctp->rcvid;
		node->reader_scoid = ctp->info.scoid;
		node->reader_coid = ctp->info.coid;
		node->reader_max = want;
	}
	pthread_mutex_unlock(&nodes_lock);

	return _RESMGR_NOREPLY;
}

static int io_write(resmgr_context_t * ctp, io_write_t * msg, struct cspd_ocb * ocb) {

	int status = iofunc_write_verify(ctp, msg, &ocb->hdr, NULL);
	if (status != EOK) {
		return status;
	}
	if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
		return ENOSYS;
	}
	if (ocb->hdr.attr->kind != DEV_BUS) {
		return EROFS;
	}

	node_t * node = ocb->node;
	if (node == NULL) {
		return ENOTCONN;
	}
	if (ctp->info.pid != node->pid) {
		return EPERM;
	}

	/* The frame is parsed here, outside libcsp's small buffer pool, so that
	 * traffic between local nodes never depends on that pool. Only the
	 * dispatch thread uses this. */
	static csp_packet_t scratch;

	size_t len = _IO_WRITE_GET_NBYTES(msg);
	if (len > bus_mtu) {
		return EMSGSIZE;
	}
	int header_size = csp_id_setup_rx(&scratch);
	if (len < (size_t)header_size || resmgr_msgget(ctp, scratch.frame_begin, len, sizeof(msg->i)) != (ssize_t)len) {
		return EINVAL;
	}
	scratch.frame_length = (uint16_t)len;
	if (csp_id_strip(&scratch) != 0) {
		return EINVAL;
	}

	/* The kernel told us which connection this came from, so the source
	 * address in the frame has to be the one that connection claimed. */
	if (scratch.id.src != node->addr) {
		node->drop_spoof++;
		if (log_allowed()) {
			event("refused frame from pid %d (%s): source %u is not its address %u (%u so far)", (int)node->pid,
				  node->name, scratch.id.src, node->addr, node->drop_spoof);
		}
		return EPERM;
	}
	if (!rate_ok(node)) {
		node->drop_rate++;
		return EAGAIN;
	}
	if (rule_denies(scratch.id.src, scratch.id.dst, scratch.id.dport)) {
		pthread_mutex_lock(&nodes_lock);
		stat_filtered++;
		pthread_mutex_unlock(&nodes_lock);
		if (log_allowed()) {
			event("refused frame from node %u (%s) to %u port %u: not allowed by -D", node->addr, node->name,
				  scratch.id.dst, scratch.id.dport);
		}
		return EACCES;
	}
	uint16_t dst = scratch.id.dst;
	bool is_broadcast = csp_id_is_broadcast(dst, &bus_iface);
	bool to_reply_port = reply_port_above >= 0 && scratch.id.dport > reply_port_above;
	bool from_reply_port = reply_port_above >= 0 && scratch.id.sport > reply_port_above;
	bool on_bus = is_broadcast || csp_iflist_is_within_subnet(dst, &bus_iface);
	bool for_cspd = on_bus && !is_broadcast && dst == bus_iface.addr;

	/* Everything that can refuse the frame comes first, so that a refused
	 * frame leaves no trace: not on the tap, not in the counters. Only
	 * this thread attaches and detaches nodes, so what node_find() says
	 * here still holds below. */
	if (on_bus && !is_broadcast && !for_cspd) {
		pthread_mutex_lock(&nodes_lock);
		const node_t * to = node_find(dst);
		bool known = to != NULL;
		bool unasked = known && to_reply_port && !asked_for(to, scratch.id.src, scratch.id.sport, scratch.id.dport);
		if (!known) {
			stat_noroute++;
		}
		stat_unasked += unasked;
		pthread_mutex_unlock(&nodes_lock);
		if (!known) {
			return EHOSTUNREACH;
		}
		if (unasked) {
			if (log_allowed()) {
				event("refused frame from node %u (%s) to %u port %u: node %u did not ask for it", node->addr,
					  node->name, dst, scratch.id.dport, dst);
			}
			return EACCES;
		}
	}
	if (is_broadcast && to_reply_port) {
		/* Nobody answers a request by broadcast. */
		pthread_mutex_lock(&nodes_lock);
		stat_unasked++;
		pthread_mutex_unlock(&nodes_lock);
		if (log_allowed()) {
			event("refused broadcast from node %u (%s) to port %u: a reply port takes no broadcasts", node->addr,
				  node->name, scratch.id.dport);
		}
		return EACCES;
	}

	/* For cspd itself or for somewhere off this machine, libcsp's router
	 * takes the frame. Local nodes may not drain the pool the outside
	 * links and cspd's own services live on. A broadcast still reaches
	 * the local nodes when the pool is low. */
	csp_packet_t * packet = NULL;
	bool to_router = !on_bus || for_cspd ||
					 (is_broadcast && !rule_denies(scratch.id.src, bus_iface.addr, scratch.id.dport));
	if (to_router) {
		packet = csp_buffer_remaining() > ROUTER_RESERVE ? csp_buffer_get(0) : NULL;
		if (packet == NULL && !is_broadcast) {
			return ENOBUFS;
		}
	}

	/* A node cannot make its traffic more urgent than it is allowed to. The
	 * frame still goes, at the node's ceiling. */
	bool lowered = scratch.id.pri < node->ceiling;
	if (lowered) {
		scratch.id.pri = node->ceiling;
	}

	csp_id_prepend(&scratch);
	pthread_mutex_lock(&nodes_lock);
	stat_lowered += lowered;
	if (from_reply_port) {
		asked_note(node, dst, is_broadcast, scratch.id.sport, scratch.id.dport);
	}
	tap_copy(scratch.frame_begin, scratch.frame_length);
	if (on_bus && !for_cspd && bus_deliver(&scratch, node)) {
		stat_switched++;
	}
	pthread_mutex_unlock(&nodes_lock);
	node->from_node++;

	if (packet != NULL) {
		packet->id = scratch.id;
		packet->length = scratch.length;
		memcpy(packet->data, scratch.data, scratch.length);
		csp_qfifo_write(packet, &bus_iface, NULL);
	}

	_IO_SET_WRITE_NBYTES(ctp, len);
	return _RESMGR_NPARTS(0);
}

static int io_devctl(resmgr_context_t * ctp, io_devctl_t * msg, struct cspd_ocb * ocb) {

	int status = iofunc_devctl_default(ctp, msg, &ocb->hdr);
	if (status != _RESMGR_DEFAULT) {
		return status;
	}
	if (ocb->hdr.attr->kind != DEV_BUS) {
		return ENOTTY;
	}

	size_t nbytes = msg->i.nbytes;

	switch (msg->i.dcmd) {

		case DCMD_CSP_INFO: {
			if (nbytes < sizeof(csp_qnxbus_info_t)) {
				return EINVAL;
			}
			csp_qnxbus_info_t info = {
				.router_addr = bus_iface.addr,
				.netmask = bus_iface.netmask,
				.mtu = (uint16_t)bus_mtu,
				.version = csp_conf.version,
			};
			memset(&msg->o, 0, sizeof(msg->o));
			msg->o.nbytes = sizeof(info);
			memcpy(_DEVCTL_DATA(msg->o), &info, sizeof(info));
			return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o) + sizeof(info));
		}

		case DCMD_CSP_ATTACH: {
			if (nbytes < sizeof(csp_qnxbus_attach_t)) {
				return EINVAL;
			}
			if ((ocb->hdr.ioflag & (_IO_FLAG_RD | _IO_FLAG_WR)) != (_IO_FLAG_RD | _IO_FLAG_WR)) {
				return EBADF;
			}
			if (ocb->node != NULL) {
				return EISCONN;
			}

			/* Take the request from the message itself: the length field
			 * alone is the client's claim, not what it sent. */
			csp_qnxbus_attach_t req;
			if (resmgr_msgget(ctp, &req, sizeof(req), sizeof(msg->i)) != (ssize_t)sizeof(req)) {
				return EINVAL;
			}
			req.name[sizeof(req.name) - 1] = '\0';
			for (char * c = req.name; *c != '\0'; c++) {
				if (*c <= ' ' || *c > '~') {
					*c = '_';
				}
			}

			if (!csp_iflist_is_within_subnet(req.addr, &bus_iface) || req.addr == bus_iface.addr ||
				csp_id_is_broadcast(req.addr, &bus_iface)) {
				return EADDRNOTAVAIL;
			}

			/* Who is asking: the kernel's answer, not the client's. */
			static struct _client_info client;
			if (ConnectClientInfo(ctp->info.scoid, &client, 0) == -1) {
				return errno;
			}
			status = EOK;
			for (unsigned int i = 0; i < owner_count; i++) {
				if (owners[i].addr == req.addr && owners[i].uid != client.cred.euid) {
					status = EACCES;
				}
			}

			pthread_mutex_lock(&nodes_lock);
			node_t * node = NULL;
			unsigned int held = 0;
			for (int i = 0; i < MAX_NODES; i++) {
				if (nodes[i].used && nodes[i].pid == ctp->info.pid) {
					held++;
				}
			}
			if (status != EOK) {
				/* reserved for another user */
			} else if (node_find(req.addr) != NULL) {
				status = EADDRINUSE;
			} else if (held >= max_per_pid) {
				status = EMLINK;
			} else {
				status = ENOSPC;
				for (int i = 0; i < MAX_NODES; i++) {
					if (!nodes[i].used) {
						node = &nodes[i];
						memset(node, 0, sizeof(*node));
						IOFUNC_NOTIFY_INIT(node->notify);
						node->used = true;
						node->addr = req.addr;
						node->pid = ctp->info.pid;
						for (unsigned int c = 0; c < ceiling_count; c++) {
							if (ceilings[c].addr == req.addr) {
								node->ceiling = ceilings[c].prio;
							}
						}
						node->since = time(NULL);
						node->tokens = rate_burst();
						node->token_time = monotonic_ns();
						memcpy(node->name, req.name, sizeof(node->name));
						stat_attach++;
						status = EOK;
						break;
					}
				}
			}
			pthread_mutex_unlock(&nodes_lock);

			if (status != EOK) {
				if (log_allowed()) {
					event("refused attach of pid %d uid %d as %u (%s): %s", (int)ctp->info.pid,
						  (int)client.cred.euid, req.addr, req.name, strerror(status));
				}
				return status;
			}
			ocb->node = node;
			event("node %u (%s) attached, pid %d", node->addr, node->name, (int)node->pid);

			memset(&msg->o, 0, sizeof(msg->o));
			return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o));
		}

		default:
			return ENOTTY;
	}
}

/* The kernel asks us to release a client that is blocked in read(), because
 * it got a signal or is being killed. */
static int io_unblock(resmgr_context_t * ctp, io_pulse_t * msg, struct cspd_ocb * ocb) {

	int status = iofunc_unblock_default(ctp, msg, &ocb->hdr);
	if (status != _RESMGR_DEFAULT) {
		return status;
	}

	node_t * node = ocb->node;
	if (node != NULL) {
		pthread_mutex_lock(&nodes_lock);
		if (node->reader != 0 && node->reader == ctp->rcvid) {
			rcvid_t rcvid = node->reader;
			node->reader = 0;
			MsgError(rcvid, EINTR);
		}
		pthread_mutex_unlock(&nodes_lock);
	}
	return _RESMGR_NOREPLY;
}

/* poll() and select(): readable when a frame is waiting, always writable. */
static int io_notify(resmgr_context_t * ctp, io_notify_t * msg, struct cspd_ocb * ocb) {

	if (ocb->hdr.attr->kind == DEV_TAP) {
		int status = tap_attach(ctp, ocb);
		if (status != EOK) {
			return status;
		}
	}
	node_t * node = ocb->node;
	if (node == NULL || ocb->is_text) {
		return ENOTCONN;
	}
	pthread_mutex_lock(&nodes_lock);
	int trigger = _NOTIFY_COND_OUTPUT | (node->count > 0 ? _NOTIFY_COND_INPUT : 0);
	int status = iofunc_notify(ctp, msg, node->notify, trigger, NULL, NULL);
	pthread_mutex_unlock(&nodes_lock);
	return status;
}

/* One descriptor closed, perhaps not the last one that shares this open (a
 * dup). A read() that was waiting through it will never be answered by the
 * kernel on our behalf, so release it here. */
static int io_close_dup(resmgr_context_t * ctp, io_close_t * msg, struct cspd_ocb * ocb) {

	node_t * node = ocb->node;
	if (node != NULL) {
		pthread_mutex_lock(&nodes_lock);
		if (node->reader != 0 && node->reader_scoid == ctp->info.scoid && node->reader_coid == ctp->info.coid) {
			rcvid_t rcvid = node->reader;
			node->reader = 0;
			MsgError(rcvid, EBADF);
		}
		/* Wake this client's poll() before forgetting it asked. */
		iofunc_notify_trigger_strict(ctp, node->notify, INT_MAX, IOFUNC_NOTIFY_INPUT);
		iofunc_notify_trigger_strict(ctp, node->notify, INT_MAX, IOFUNC_NOTIFY_OUTPUT);
		iofunc_notify_trigger_strict(ctp, node->notify, INT_MAX, IOFUNC_NOTIFY_OBAND);
		iofunc_notify_remove(ctp, node->notify);
		pthread_mutex_unlock(&nodes_lock);
	}
	return iofunc_close_dup_default(ctp, msg, &ocb->hdr);
}

/* Last descriptor closed. This also runs when the process dies, however it
 * dies: the kernel closes its connections for it. */
static int io_close_ocb(resmgr_context_t * ctp, void * reserved, struct cspd_ocb * ocb) {

	node_t * node = ocb->node;
	if (node != NULL && ocb->hdr.attr->kind == DEV_TAP) {
		pthread_mutex_lock(&nodes_lock);
		if (node->reader != 0) {
			MsgError(node->reader, EBADF);
			node->reader = 0;
		}
		iofunc_notify_remove(NULL, node->notify);
		node->used = false;
		pthread_mutex_unlock(&nodes_lock);
		ocb->node = NULL;
	} else if (node != NULL) {
		pthread_mutex_lock(&nodes_lock);
		iofunc_notify_remove(NULL, node->notify);
		uint16_t addr = node->addr;
		pid_t pid = node->pid;
		char name[CSP_QNXBUS_NAME_MAX];
		memcpy(name, node->name, sizeof(name));
		if (node->reader != 0) {
			MsgError(node->reader, EBADF);
			node->reader = 0;
		}
		node->used = false;
		memset(node->asked, 0, sizeof(node->asked));
		asked_forget(addr);
		stat_detach++;
		pthread_mutex_unlock(&nodes_lock);
		ocb->node = NULL;
		event("node %u (%s) detached, pid %d gone, address released", addr, name, (int)pid);
	}
	return iofunc_close_ocb_default(ctp, reserved, &ocb->hdr);
}

/* ---- libcsp side ---- */

static void * task_router(void * param) {
	(void)param;
	while (1) {
		csp_route_work();
	}
	return NULL;
}

/* Answers a fixed set of CSP services: ping, ident, interface counters,
 * uptime, free memory and free buffers.
 *
 * libcsp's stock service handler does much more, and cspd must not: it will
 * read and write the server's memory at an address taken from the packet,
 * change routes, set the clock and reboot the machine, for anyone who can
 * get a frame here. So the reboot and process list ports are not bound, and
 * on the management port everything but ident and interface counters is
 * dropped before the handler sees it.
 *
 * A connectionless socket takes each request as it arrives, so one slow
 * client never holds up the next. It is bound to the service ports only:
 * bound to every port it would also swallow the replies to our own requests. */
static void * task_services(void * param) {

	(void)param;
	static csp_socket_t sock = {.opts = CSP_SO_CONN_LESS};
	static const uint8_t ports[] = {CSP_CMP, CSP_PING, CSP_MEMFREE, CSP_BUF_FREE, CSP_UPTIME};

	for (size_t i = 0; i < sizeof(ports) / sizeof(ports[0]); i++) {
		csp_bind(&sock, ports[i]);
	}

	while (1) {
		csp_packet_t * packet = csp_recvfrom(&sock, 10000);
		if (packet == NULL) {
			continue;
		}
		if (rule_denies(packet->id.src, packet->id.dst, packet->id.dport) ||
			rule_denies(packet->id.src, bus_iface.addr, packet->id.dport)) {
			/* A rule naming any address cspd answers on is honoured, and one
			 * naming its bus address covers them all. */
			pthread_mutex_lock(&nodes_lock);
			stat_filtered++;
			pthread_mutex_unlock(&nodes_lock);
			csp_buffer_free(packet);
			continue;
		}
		if (packet->id.dport == CSP_CMP &&
			(packet->length < 2 || (packet->data[1] != CSP_CMP_IDENT && packet->data[1] != CSP_CMP_IF_STATS))) {
			pthread_mutex_lock(&nodes_lock);
			stat_denied++;
			pthread_mutex_unlock(&nodes_lock);
			csp_buffer_free(packet);
			continue;
		}
		csp_service_handler(packet);
	}
	return NULL;
}

/* SIGTERM and SIGINT are blocked everywhere else and taken here, so that a
 * stop is logged. The kernel then closes the paths and every client's
 * read() and write() fails at once. */
static void * task_signals(void * param) {
	(void)param;
	sigset_t set;
	int sig = 0;
	sigemptyset(&set);
	sigaddset(&set, SIGTERM);
	sigaddset(&set, SIGINT);
	sigwait(&set, &sig);
	event("stopping on signal %d", sig);
	exit(EXIT_SUCCESS);
}

static int router_priority;

static void start_thread(void * (*fn)(void *), int priority) {
	pthread_attr_t attr;
	pthread_t tid;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	if (priority > 0) {
		struct sched_param param = {.sched_priority = priority};
		pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
		pthread_attr_setschedpolicy(&attr, SCHED_RR);
		pthread_attr_setschedparam(&attr, &param);
	}
	if (pthread_create(&tid, &attr, fn, NULL) != 0) {
		perror("cspd: pthread_create");
		exit(EXIT_FAILURE);
	}
	pthread_attr_destroy(&attr);
}

/* A whole number in [0, max], or exit. */
static unsigned int number(const char * text, unsigned long max, int base, const char * what) {
	char * end;
	errno = 0;
	unsigned long value = strtoul(text, &end, base);
	if (errno != 0 || end == text || *end != '\0' || value > max) {
		fprintf(stderr, "cspd: bad %s '%s' (0 to %lu)\n", what, text, max);
		exit(EXIT_FAILURE);
	}
	return (unsigned int)value;
}

static void usage(void) {
	fprintf(stderr,
			"cspd [options]\n"
			"  -a addr      address of cspd on the bus (default 16)\n"
			"  -m bits      network bits of the bus subnet (default: 16 addresses)\n"
			"  -u host      link to a ground station over UDP at this IP address\n"
			"  -l port      local UDP port (default 1501)\n"
			"  -r port      ground station UDP port (default 1500)\n"
			"  -g addr      address of cspd on the ground link (default 2)\n"
			"  -n bits      network bits of the ground link subnet (default: 16 addresses)\n"
			"  -d dir       where to appear in the path space (default /dev/csp)\n"
			"  -U uid:gid   after start, give up root and run as this user and group\n"
			"  -M mode      permissions of the bus device, octal (default 660)\n"
			"  -T mode      permissions of the tap device, octal (default 440)\n"
			"  -V version   CSP header version, 1 or 2 (default 2)\n"
			"  -o addr:uid  only this user may claim this address (repeatable)\n"
			"  -D s:d:p     refuse frames from address s to address d, port p; * for any (repeatable)\n"
			"  -C a:prio    address a may send nothing more urgent than prio, 0 critical to 3 low (repeatable)\n"
			"  -S port      ports above this are reply ports (libcsp's default: 16); a frame to one is\n"
			"               delivered only if the receiver asked the sender for it\n"
			"  -P count     addresses one process may hold (default 1)\n"
			"  -R rate      frames per second one node may send, 0 for no limit (default 0)\n"
			"  -p priority  fixed priority of the router threads (default: as started)\n"
			"  -v           also print events to stderr\n");
}

int main(int argc, char * argv[]) {

	const char * dir = "/dev/csp";
	const char * udp_host = NULL;
	unsigned int bus_addr = 16, bus_mask = 0, gnd_addr = 2, gnd_mask = 0;
	unsigned int uid = 0, gid = 0;
	unsigned int udp_lport = 1501, udp_rport = 1500; /* the ports upstream's examples use */
	bool drop = false, bus_mask_set = false, gnd_mask_set = false;
	mode_t bus_mode = 0660, tap_mode = 0440;
	int opt;

	csp_conf.version = 2;
	csp_conf.hostname = "cspd";
	csp_conf.model = "QNX CSP router";
	csp_conf.revision = "0.2";

	while ((opt = getopt(argc, argv, "a:m:u:l:r:g:n:d:U:M:T:V:o:D:C:S:P:R:p:vh")) != -1) {
		switch (opt) {
			case 'a': bus_addr = number(optarg, 16383, 0, "bus address"); break;
			case 'm': bus_mask = number(optarg, 14, 0, "bus network bits"); bus_mask_set = true; break;
			case 'u': udp_host = optarg; break;
			case 'l': udp_lport = number(optarg, 65535, 0, "port"); break;
			case 'r': udp_rport = number(optarg, 65535, 0, "port"); break;
			case 'g': gnd_addr = number(optarg, 16383, 0, "ground address"); break;
			case 'n': gnd_mask = number(optarg, 14, 0, "ground network bits"); gnd_mask_set = true; break;
			case 'd': dir = optarg; break;
			case 'U':
				if (sscanf(optarg, "%u:%u", &uid, &gid) != 2 || uid == 0) {
					fprintf(stderr, "cspd: -U wants uid:gid of an ordinary user\n");
					return EXIT_FAILURE;
				}
				drop = true;
				break;
			case 'M': bus_mode = (mode_t)number(optarg, 0777, 8, "mode"); break;
			case 'T': tap_mode = (mode_t)number(optarg, 0777, 8, "mode"); break;
			case 'V': csp_conf.version = (uint8_t)number(optarg, 2, 0, "CSP version"); break;
			case 'o': {
				unsigned int addr, owner;
				if (sscanf(optarg, "%u:%u", &addr, &owner) != 2 || addr > 16383 || owner_count == MAX_NODES) {
					fprintf(stderr, "cspd: -o wants addr:uid\n");
					return EXIT_FAILURE;
				}
				owners[owner_count].addr = (uint16_t)addr;
				owners[owner_count].uid = (uid_t)owner;
				owner_count++;
				break;
			}
			case 'C': {
				unsigned int addr, prio;
				char extra;
				if (sscanf(optarg, "%u:%u%c", &addr, &prio, &extra) != 2 || addr > 16383 || prio > 3 ||
					ceiling_count == MAX_NODES) {
					fprintf(stderr, "cspd: -C wants addr:prio, prio from 0 (critical) to 3 (low)\n");
					return EXIT_FAILURE;
				}
				ceilings[ceiling_count].addr = (uint16_t)addr;
				ceilings[ceiling_count].prio = (uint8_t)prio;
				ceiling_count++;
				break;
			}
			case 'D': {
				/* Strict: a rule with a typo in it would protect nothing. */
				static const unsigned long limit[3] = {16383, 16383, 63};
				int value[3] = {0, 0, 0};
				const char * at = optarg;
				bool good = rule_count < MAX_RULES;
				for (int i = 0; i < 3 && good; i++) {
					if (at[0] == '*') {
						value[i] = -1;
						at++;
					} else {
						char * end;
						unsigned long v = strtoul(at, &end, 10);
						good = end != at && at[0] >= '0' && at[0] <= '9' && v <= limit[i];
						value[i] = (int)v;
						at = end;
					}
					good = good && *at == (i < 2 ? ':' : '\0');
					at++;
				}
				if (!good) {
					fprintf(stderr, "cspd: -D wants src:dst:port, each a number or *, addresses to 16383, ports to 63\n");
					return EXIT_FAILURE;
				}
				rules[rule_count].src = value[0];
				rules[rule_count].dst = value[1];
				rules[rule_count].port = value[2];
				rule_count++;
				break;
			}
			case 'S': reply_port_above = (int)number(optarg, 62, 0, "port"); break;
			case 'P': max_per_pid = number(optarg, MAX_NODES, 0, "count"); break;
			case 'R': rate_limit = number(optarg, 1000000, 0, "rate"); break;
			case 'p': router_priority = (int)number(optarg, 255, 0, "priority"); break;
			case 'v': verbose = true; break;
			default: usage(); return opt == 'h' ? EXIT_SUCCESS : EXIT_FAILURE;
		}
	}

	/* An address plan that does not fit the header would make libcsp shift
	 * by a negative amount. Refuse it here. */
	if (csp_conf.version != 1 && csp_conf.version != 2) {
		fprintf(stderr, "cspd: CSP version must be 1 or 2\n");
		return EXIT_FAILURE;
	}
	unsigned int host_bits = csp_id_get_host_bits();
	if (!bus_mask_set) {
		bus_mask = host_bits - 4;
	}
	if (!gnd_mask_set) {
		gnd_mask = host_bits - 4;
	}
	if (bus_mask > host_bits || gnd_mask > host_bits || bus_addr > csp_id_get_max_nodeid() ||
		gnd_addr > csp_id_get_max_nodeid()) {
		fprintf(stderr, "cspd: CSP version %u has %u address bits, addresses up to %u\n", csp_conf.version, host_bits,
				csp_id_get_max_nodeid());
		return EXIT_FAILURE;
	}

	/* A ceiling for an address no node can have would protect nothing. */
	for (unsigned int i = 0; i < ceiling_count; i++) {
		unsigned int shift = host_bits - bus_mask;
		unsigned int addr = ceilings[i].addr;
		if (addr == bus_addr || (addr >> shift) != (bus_addr >> shift)) {
			fprintf(stderr, "cspd: -C %u: not an address a node on bus %u/%u can have\n", ceilings[i].addr, bus_addr, bus_mask);
			return EXIT_FAILURE;
		}
	}

	/* Taken by task_signals(). Threads made from here on inherit the mask. */
	sigset_t signals;
	sigemptyset(&signals);
	sigaddset(&signals, SIGTERM);
	sigaddset(&signals, SIGINT);
	pthread_sigmask(SIG_BLOCK, &signals, NULL);

	/* Events go to the QNX system log: slog2info -b cspd */
	slog2_buffer_set_config_t log_config = {
		.buffer_set_name = "cspd",
		.num_buffers = 1,
		.verbosity_level = SLOG2_INFO,
		.buffer_config = {{.buffer_name = "events", .num_pages = 4}},
	};
	slog2_buffer_t log_buffer;
	if (slog2_register(&log_config, &log_buffer, 0) == 0) {
		slog2_set_default_buffer(log_buffer);
	} else {
		perror("cspd: slog2_register");
	}

	started = time(NULL);
	csp_init();
	bus_mtu = CSP_BUFFER_SIZE + (size_t)csp_id_get_header_size();

	bus_iface.addr = (uint16_t)bus_addr;
	bus_iface.netmask = (uint16_t)bus_mask;
	csp_iflist_add(&bus_iface);

	static csp_iface_t udp_iface;
	static csp_if_udp_conf_t udp_conf;
	if (udp_host != NULL) {
		udp_conf.host = strdup(udp_host);
		udp_conf.lport = (int)udp_lport;
		udp_conf.rport = (int)udp_rport;
		udp_iface.addr = (uint16_t)gnd_addr;
		udp_iface.netmask = (uint16_t)gnd_mask;
		udp_iface.is_default = 1;
		csp_if_udp_init(&udp_iface, &udp_conf);

		/* libcsp opens the socket on a thread of its own. Wait for it
		 * here, because after the privileges go below there may be no
		 * right left to open one, and libcsp would not say so. */
		for (int i = 0; i < 200 && udp_conf.sockfd == 0; i++) {
			usleep(10000);
		}
		/* libcsp stores the descriptor before it binds it. */
		struct sockaddr_in bound = {0};
		for (int i = 0; i < 100 && udp_conf.sockfd > 0; i++) {
			socklen_t bound_len = sizeof(bound);
			if (getsockname(udp_conf.sockfd, (struct sockaddr *)&bound, &bound_len) == 0 &&
				ntohs(bound.sin_port) == udp_lport) {
				break;
			}
			usleep(10000);
		}
		if (udp_conf.sockfd <= 0 || ntohs(bound.sin_port) != udp_lport) {
			fprintf(stderr, "cspd: cannot open UDP port %u for the ground link\n", udp_lport);
			return EXIT_FAILURE;
		}
	}

	/* Resource manager */
	dispatch_t * dpp = dispatch_create();
	if (dpp == NULL) {
		perror("cspd: dispatch_create");
		return EXIT_FAILURE;
	}

	static resmgr_connect_funcs_t connect_funcs;
	static resmgr_io_funcs_t io_funcs;
	iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
	io_funcs.read = io_read;
	io_funcs.write = io_write;
	io_funcs.devctl = io_devctl;
	io_funcs.unblock = io_unblock;
	io_funcs.close_dup = io_close_dup;
	io_funcs.notify = io_notify;
	io_funcs.close_ocb = io_close_ocb;

	static iofunc_funcs_t ocb_funcs = {.nfuncs = _IOFUNC_NFUNCS, .ocb_calloc = ocb_calloc, .ocb_free = ocb_free};
	static iofunc_mount_t mount = {.funcs = &ocb_funcs};

	static struct cspd_attr attrs[DEV_COUNT];
	static const char * const names[DEV_COUNT] = {"bus", "nodes", "stats", "tap"};
	const mode_t modes[DEV_COUNT] = {S_IFCHR | bus_mode, S_IFREG | 0444, S_IFREG | 0444, S_IFCHR | tap_mode};

	resmgr_attr_t resmgr_attr = {.nparts_max = 1, .msg_max_size = 2048};

	for (int i = 0; i < DEV_COUNT; i++) {
		char path[PATH_MAX];
		snprintf(path, sizeof(path), "%s/%s", dir, names[i]);

		iofunc_attr_init(&attrs[i].hdr, modes[i], NULL, NULL);
		attrs[i].hdr.mount = &mount;
		attrs[i].kind = i;
		if (drop) {
			attrs[i].hdr.uid = uid;
			attrs[i].hdr.gid = gid;
		}

		/* Like resmgr_attach(), but lets a system security policy set the
		 * owner and permissions of the path when one is loaded. */
		if (secpol_resmgr_attach(NULL, dpp, &resmgr_attr, path, _FTYPE_ANY, 0, &connect_funcs, &io_funcs,
								 (struct _iofunc_attr *)&attrs[i], NULL) == -1) {
			fprintf(stderr, "cspd: cannot attach %s: %s\n", path, strerror(errno));
			return EXIT_FAILURE;
		}
	}

	/* The paths are registered. Nothing from here on needs privilege, so
	 * give it all up, in each of the three forms QNX has it.
	 *
	 * 1. User. */
	if (drop && (setgroups(0, NULL) != 0 || setgid(gid) != 0 || setuid(uid) != 0)) {
		perror("cspd: cannot give up root");
		return EXIT_FAILURE;
	}
	if (drop && (getuid() == 0 || geteuid() == 0)) {
		fprintf(stderr, "cspd: still root after giving it up\n");
		return EXIT_FAILURE;
	}

	/* 2. Security type. Under a security policy, privileges belong to the
	 *    type, not to the user. Started as cspd_t, this moves to cspd_t__run,
	 *    which the policy in policy/cspd.secpol gives nothing at all. With
	 *    no policy loaded it does nothing. */
	int moved = secpol_transition_type(NULL, NULL, 0);

	/* The services make cspd a CSP node of its own. */
	start_thread(task_signals, 0);
	start_thread(task_services, router_priority);
	start_thread(task_router, router_priority);

	/* 3. Abilities. Deny every one, for root and non-root alike, and lock
	 *    that so it cannot be undone. A bug in cspd then has nothing to
	 *    work with, whatever user or type it runs as. */
	int able = procmgr_ability(0, PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK |
									  PROCMGR_AID_EOL);
	if (able != EOK) {
		fprintf(stderr, "cspd: cannot give up abilities: %s\n", strerror(able));
		return EXIT_FAILURE;
	}
	/* Proof that it took: a process with no abilities cannot create a
	 * public channel. The policy generator is the one thing that lets it. */
	int probe = ChannelCreate(0);
	bool locked = probe == -1 && errno == EPERM;
	if (probe != -1) {
		ChannelDestroy(probe);
	}
	if (moved != 0) {
		event("security type not changed (%s): no policy, or a policy without a type for a running cspd", strerror(errno));
	}
	event("abilities %s", locked ? "all denied and locked" : "NOT locked: something let cspd take one back");
	event("started: bus %u/%u at %s, uid %d%s%s", bus_addr, bus_mask, dir, (int)getuid(),
		  udp_host ? ", ground link UDP " : "", udp_host ? udp_host : "");

	dispatch_context_t * ctp = dispatch_context_alloc(dpp);
	if (ctp == NULL) {
		perror("cspd: dispatch_context_alloc");
		return EXIT_FAILURE;
	}
	while (1) {
		dispatch_context_t * next = dispatch_block(ctp);
		if (next == NULL) {
			if (errno == EINTR) {
				continue;
			}
			perror("cspd: dispatch_block");
			return EXIT_FAILURE;
		}
		ctp = next;
		dispatch_handler(ctp);
	}
}
