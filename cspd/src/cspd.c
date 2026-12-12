/*
 * cspd: the CSP bus as a QNX resource manager.
 *
 *   /dev/csp/bus     join the bus, then read() and write() CSP frames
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
 */

struct cspd_attr;
struct cspd_ocb;
#define IOFUNC_ATTR_T struct cspd_attr
#define IOFUNC_OCB_T  struct cspd_ocb

#include <csp/csp.h>
#include <csp/csp_id.h>
#include <csp/csp_iflist.h>
#include <csp/csp_interface.h>
#include <csp/interfaces/csp_if_qnxbus.h>
#include <csp/interfaces/csp_if_udp.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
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
#include <sys/resmgr.h>
#include <sys/slog2.h>
#include <sys/stat.h>
#include <secpol/secpol.h>

#define MAX_NODES   32
#define QUEUE_LEN   16
#define FRAME_MAX   (CSP_BUFFER_SIZE + CSP_PACKET_PADDING_BYTES)
#define TEXT_MAX    8192

enum { DEV_BUS, DEV_NODES, DEV_STATS };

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

	/* Frames waiting for a read() */
	uint8_t frame[QUEUE_LEN][FRAME_MAX];
	uint16_t frame_len[QUEUE_LEN];
	unsigned int head;
	unsigned int count;

	uint32_t from_node;     /* frames accepted from the process */
	uint32_t to_node;       /* frames handed to the process */
	uint32_t drop_full;     /* dropped, process not reading fast enough */
	uint32_t drop_spoof;    /* refused, source address not its own */
} node_t;

struct cspd_ocb {
	iofunc_ocb_t hdr;
	node_t * node;          /* bus: set once the client has attached */
	char * text;            /* nodes, stats: snapshot taken at open() */
	size_t text_len;
};

static node_t nodes[MAX_NODES];
static pthread_mutex_t nodes_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t stat_attach, stat_detach, stat_noroute, stat_switched;
static time_t started;
static bool verbose;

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

	if (node->reader != 0) {
		/* A read() is blocked waiting: answer it now. */
		size_t n = len < node->reader_max ? len : node->reader_max;
		rcvid_t rcvid = node->reader;
		node->reader = 0;
		if (MsgReply(rcvid, (long)n, frame, n) == 0) {
			node->to_node++;
		}
		return;
	}

	if (node->count == QUEUE_LEN) {
		node->drop_full++;
		return;
	}

	unsigned int slot = (node->head + node->count) % QUEUE_LEN;
	memcpy(node->frame[slot], frame, len);
	node->frame_len[slot] = (uint16_t)len;
	node->count++;
}

/* Hands a frame to the local node it is addressed to, or to every local node
 * for a broadcast. Returns false if nobody here has that address. */
static bool bus_deliver(csp_packet_t * packet, const node_t * except) {

	bool delivered = false;

	if (csp_id_is_broadcast(packet->id.dst, &bus_iface)) {
		for (int i = 0; i < MAX_NODES; i++) {
			if (nodes[i].used && &nodes[i] != except) {
				node_deliver(&nodes[i], packet->frame_begin, packet->frame_length);
			}
		}
		return true;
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
	(void)from_me;

	csp_id_prepend(packet);

	pthread_mutex_lock(&nodes_lock);
	if (!bus_deliver(packet, NULL)) {
		stat_noroute++;
	}
	pthread_mutex_unlock(&nodes_lock);

	csp_buffer_free(packet);
	return CSP_ERR_NONE;
}

/* ---- text files ---- */

static size_t text_nodes(char * out, size_t max) {

	size_t n = 0;
	time_t now = time(NULL);

	n += snprintf(out + n, max - n, "%-5s %-15s %-8s %-7s %-9s %-9s %-7s %-7s %s\n",
				  "ADDR", "NAME", "PID", "UP(s)", "FROM", "TO", "QUEUED", "DROP", "SPOOF");
	pthread_mutex_lock(&nodes_lock);
	for (int i = 0; i < MAX_NODES && n < max; i++) {
		const node_t * node = &nodes[i];
		if (!node->used) {
			continue;
		}
		n += snprintf(out + n, max - n, "%-5u %-15s %-8d %-7ld %-9u %-9u %-7u %-7u %u\n",
					  node->addr, node->name, (int)node->pid, (long)(now - node->since),
					  node->from_node, node->to_node, node->count, node->drop_full, node->drop_spoof);
	}
	pthread_mutex_unlock(&nodes_lock);

	return n < max ? n : max;
}

static size_t text_stats(char * out, size_t max) {

	size_t n = 0;

	n += snprintf(out + n, max - n, "router address %u/%u, CSP version %u, up %ld s\n",
				  bus_iface.addr, bus_iface.netmask, csp_conf.version, (long)(time(NULL) - started));
	n += snprintf(out + n, max - n, "attached %u, detached %u, switched %u, no such node %u, free buffers %d\n\n",
				  stat_attach, stat_detach, stat_switched, stat_noroute, csp_buffer_remaining());
	n += snprintf(out + n, max - n, "%-8s %-9s %-9s %-9s %-8s %-8s %-7s %-10s %s\n",
				  "IFACE", "ADDR", "TX", "RX", "TXERR", "RXERR", "DROP", "TXBYTES", "RXBYTES");
	for (csp_iface_t * ifc = csp_iflist_get(); ifc != NULL && n < max; ifc = ifc->next) {
		char addr[16];
		snprintf(addr, sizeof(addr), "%u/%u", ifc->addr, ifc->netmask);
		n += snprintf(out + n, max - n, "%-8s %-9s %-9u %-9u %-8u %-8u %-7u %-10u %u\n",
					  ifc->name, addr, ifc->tx, ifc->rx, ifc->tx_error, ifc->rx_error,
					  ifc->drop, ifc->txbytes, ifc->rxbytes);
	}

	return n < max ? n : max;
}

/* ---- resource manager handlers ---- */

static struct cspd_ocb * ocb_calloc(resmgr_context_t * ctp, struct cspd_attr * attr) {

	(void)ctp;

	struct cspd_ocb * ocb = calloc(1, sizeof(*ocb));
	if (ocb == NULL) {
		return NULL;
	}

	if (attr->kind != DEV_BUS) {
		ocb->text = malloc(TEXT_MAX);
		if (ocb->text == NULL) {
			free(ocb);
			return NULL;
		}
		ocb->text_len = (attr->kind == DEV_NODES) ? text_nodes(ocb->text, TEXT_MAX) : text_stats(ocb->text, TEXT_MAX);
	}
	return ocb;
}

static void ocb_free(struct cspd_ocb * ocb) {
	free(ocb->text);
	free(ocb);
}

static int io_read(resmgr_context_t * ctp, io_read_t * msg, struct cspd_ocb * ocb) {

	int status = iofunc_read_verify(ctp, msg, &ocb->hdr, NULL);
	if (status != EOK) {
		return status;
	}
	if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
		return ENOSYS;
	}

	size_t want = _IO_READ_GET_NBYTES(msg);

	if (ocb->hdr.attr->kind != DEV_BUS) {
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

	pthread_mutex_lock(&nodes_lock);
	if (node->count > 0) {
		size_t len = node->frame_len[node->head];
		size_t n = len < want ? len : want;
		MsgReply(ctp->rcvid, (long)n, node->frame[node->head], n);
		node->head = (node->head + 1) % QUEUE_LEN;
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

	size_t len = _IO_WRITE_GET_NBYTES(msg);
	if (len > FRAME_MAX) {
		return EMSGSIZE;
	}

	csp_packet_t * packet = csp_buffer_get(0);
	if (packet == NULL) {
		return ENOBUFS;
	}

	int header_size = csp_id_setup_rx(packet);
	if (len < (size_t)header_size || len > sizeof(packet->data) + header_size ||
		resmgr_msgget(ctp, packet->frame_begin, len, sizeof(msg->i)) != (ssize_t)len) {
		csp_buffer_free(packet);
		return EINVAL;
	}
	packet->frame_length = (uint16_t)len;
	if (csp_id_strip(packet) != 0) {
		csp_buffer_free(packet);
		return EINVAL;
	}

	/* The kernel told us which connection this came from, so the source
	 * address in the frame has to be the one that connection claimed. */
	if (packet->id.src != node->addr) {
		node->drop_spoof++;
		event("refused frame from pid %d (%s): source %u is not its address %u",
			  (int)node->pid, node->name, packet->id.src, node->addr);
		csp_buffer_free(packet);
		return EPERM;
	}
	node->from_node++;

	bool is_broadcast = csp_id_is_broadcast(packet->id.dst, &bus_iface);
	bool local = false;
	if (is_broadcast || csp_iflist_is_within_subnet(packet->id.dst, &bus_iface)) {
		csp_id_prepend(packet);
		pthread_mutex_lock(&nodes_lock);
		local = bus_deliver(packet, node);
		if (local) {
			stat_switched++;
		}
		pthread_mutex_unlock(&nodes_lock);
	}

	if (!local || is_broadcast) {
		/* For cspd itself or for somewhere off this machine. */
		csp_qfifo_write(packet, &bus_iface, NULL);
	} else {
		csp_buffer_free(packet);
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

	void * data = _DEVCTL_DATA(msg->i);
	size_t nbytes = msg->i.nbytes;

	switch (msg->i.dcmd) {

		case DCMD_CSP_INFO: {
			if (nbytes < sizeof(csp_qnxbus_info_t)) {
				return EINVAL;
			}
			csp_qnxbus_info_t info = {
				.router_addr = bus_iface.addr,
				.netmask = bus_iface.netmask,
				.mtu = FRAME_MAX,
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

			csp_qnxbus_attach_t req;
			memcpy(&req, data, sizeof(req));
			req.name[sizeof(req.name) - 1] = '\0';

			if (!csp_iflist_is_within_subnet(req.addr, &bus_iface) || req.addr == bus_iface.addr ||
				csp_id_is_broadcast(req.addr, &bus_iface)) {
				return EADDRNOTAVAIL;
			}

			pthread_mutex_lock(&nodes_lock);
			node_t * node = NULL;
			if (node_find(req.addr) != NULL) {
				status = EADDRINUSE;
			} else {
				status = ENOSPC;
				for (int i = 0; i < MAX_NODES; i++) {
					if (!nodes[i].used) {
						node = &nodes[i];
						memset(node, 0, sizeof(*node));
						node->used = true;
						node->addr = req.addr;
						node->pid = ctp->info.pid;
						node->since = time(NULL);
						memcpy(node->name, req.name, sizeof(node->name));
						stat_attach++;
						status = EOK;
						break;
					}
				}
			}
			pthread_mutex_unlock(&nodes_lock);

			if (status != EOK) {
				event("refused attach of pid %d as %u (%s): %s", (int)ctp->info.pid, req.addr, req.name, strerror(status));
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
		if (node->reader != 0 && (node->reader == ctp->rcvid ||
								  (node->reader_scoid == ctp->info.scoid && node->reader_coid == ctp->info.coid))) {
			rcvid_t rcvid = node->reader;
			node->reader = 0;
			MsgError(rcvid, EINTR);
		}
		pthread_mutex_unlock(&nodes_lock);
	}
	return _RESMGR_NOREPLY;
}

/* Last descriptor closed. This also runs when the process dies, however it
 * dies: the kernel closes its connections for it. */
static int io_close_ocb(resmgr_context_t * ctp, void * reserved, struct cspd_ocb * ocb) {

	node_t * node = ocb->node;
	if (node != NULL) {
		pthread_mutex_lock(&nodes_lock);
		uint16_t addr = node->addr;
		pid_t pid = node->pid;
		char name[CSP_QNXBUS_NAME_MAX];
		memcpy(name, node->name, sizeof(name));
		node->used = false;
		node->reader = 0;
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

/* Answers the standard CSP services: ping, ident, uptime, memory, buffers.
 * A connectionless socket takes each request as it arrives, so one slow
 * client never holds up the next. It is bound to the service ports only:
 * bound to every port it would also swallow the replies to our own requests. */
static void * task_services(void * param) {

	(void)param;
	static csp_socket_t sock = {.opts = CSP_SO_CONN_LESS};

	for (uint8_t port = CSP_CMP; port <= CSP_UPTIME; port++) {
		csp_bind(&sock, port);
	}

	while (1) {
		csp_packet_t * packet = csp_recvfrom(&sock, 10000);
		if (packet != NULL) {
			csp_service_handler(packet);
		}
	}
	return NULL;
}

static void start_thread(void * (*fn)(void *)) {
	pthread_attr_t attr;
	pthread_t tid;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	if (pthread_create(&tid, &attr, fn, NULL) != 0) {
		perror("cspd: pthread_create");
		exit(EXIT_FAILURE);
	}
	pthread_attr_destroy(&attr);
}

static void usage(void) {
	fprintf(stderr,
			"cspd [options]\n"
			"  -a addr      address of cspd on the bus (default 16)\n"
			"  -m bits      network bits of the bus subnet (default 10: 16 addresses)\n"
			"  -u host      link to a ground station over UDP at this IP address\n"
			"  -l port      local UDP port (default 1501)\n"
			"  -r port      ground station UDP port (default 1500)\n"
			"  -g addr      address of cspd on the ground link (default 2)\n"
			"  -n bits      network bits of the ground link subnet (default 10)\n"
			"  -d dir       where to appear in the path space (default /dev/csp)\n"
			"  -U uid:gid   after start, give up root and run as this user and group\n"
			"  -M mode      permissions of the bus device, octal (default 660)\n"
			"  -V version   CSP header version, 1 or 2 (default 2)\n"
			"  -v           also print events to stderr\n");
}

int main(int argc, char * argv[]) {

	const char * dir = "/dev/csp";
	const char * udp_host = NULL;
	unsigned int bus_addr = 16, bus_mask = 10, gnd_addr = 2, gnd_mask = 10;
	unsigned int uid = 0, gid = 0;
	int udp_lport = 1501, udp_rport = 1500; /* the ports upstream's examples use */
	bool drop = false;
	mode_t bus_mode = 0660;
	int opt;

	csp_conf.version = 2;
	csp_conf.hostname = "cspd";
	csp_conf.model = "QNX CSP router";
	csp_conf.revision = "0.1";

	while ((opt = getopt(argc, argv, "a:m:u:l:r:g:n:d:U:M:V:vh")) != -1) {
		switch (opt) {
			case 'a': bus_addr = strtoul(optarg, NULL, 0); break;
			case 'm': bus_mask = strtoul(optarg, NULL, 0); break;
			case 'u': udp_host = optarg; break;
			case 'l': udp_lport = atoi(optarg); break;
			case 'r': udp_rport = atoi(optarg); break;
			case 'g': gnd_addr = strtoul(optarg, NULL, 0); break;
			case 'n': gnd_mask = strtoul(optarg, NULL, 0); break;
			case 'd': dir = optarg; break;
			case 'U':
				if (sscanf(optarg, "%u:%u", &uid, &gid) != 2) {
					usage();
					return EXIT_FAILURE;
				}
				drop = true;
				break;
			case 'M': bus_mode = (mode_t)strtoul(optarg, NULL, 8); break;
			case 'V': csp_conf.version = (uint8_t)atoi(optarg); break;
			case 'v': verbose = true; break;
			default: usage(); return opt == 'h' ? EXIT_SUCCESS : EXIT_FAILURE;
		}
	}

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

	bus_iface.addr = (uint16_t)bus_addr;
	bus_iface.netmask = (uint16_t)bus_mask;
	csp_iflist_add(&bus_iface);

	static csp_iface_t udp_iface;
	static csp_if_udp_conf_t udp_conf;
	if (udp_host != NULL) {
		udp_conf.host = strdup(udp_host);
		udp_conf.lport = udp_lport;
		udp_conf.rport = udp_rport;
		udp_iface.addr = (uint16_t)gnd_addr;
		udp_iface.netmask = (uint16_t)gnd_mask;
		udp_iface.is_default = 1;
		csp_if_udp_init(&udp_iface, &udp_conf);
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
	io_funcs.close_ocb = io_close_ocb;

	static iofunc_funcs_t ocb_funcs = {.nfuncs = _IOFUNC_NFUNCS, .ocb_calloc = ocb_calloc, .ocb_free = ocb_free};
	static iofunc_mount_t mount = {.funcs = &ocb_funcs};

	static struct cspd_attr attrs[3];
	static const char * const names[3] = {"bus", "nodes", "stats"};
	const mode_t modes[3] = {S_IFCHR | bus_mode, S_IFREG | 0444, S_IFREG | 0444};

	resmgr_attr_t resmgr_attr = {.nparts_max = 1, .msg_max_size = 2048};

	for (int i = 0; i < 3; i++) {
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

	/* The paths are registered. Root is not needed past this point. */
	if (drop && (setgid(gid) != 0 || setuid(uid) != 0)) {
		perror("cspd: cannot give up root");
		return EXIT_FAILURE;
	}

	/* The services make cspd a CSP node of its own. */
	start_thread(task_services);
	start_thread(task_router);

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
