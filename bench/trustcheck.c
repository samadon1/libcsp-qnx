/*
 * trustcheck: what a stock libcsp node does for a stranger, and what the
 * same request meets on the QNX bus.
 *
 *   trustcheck -t zmq|bus -a <addr> victim
 *       A node set up the way libcsp's own examples are: every packet that is
 *       not for an application port goes to csp_service_handler(). Prints a
 *       line a second while it is alive.
 *
 *   trustcheck -t zmq|bus -a <addr> -d <victim> ping
 *   trustcheck -t zmq|bus -a <addr> -d <victim> peek
 *       Sends one CMP "read memory" request for address 0x10, four bytes.
 *       libcsp's handler does memcpy() from whatever address it is given.
 *
 *   trustcheck -t zmq|bus -a <addr> -d <victim> [-n count] rdp
 *       Opens an RDP connection (libcsp's reliable transport) to the victim's
 *       echo port, sends a message and waits for it back, count times
 *       (default 50).
 *
 *   trustcheck -t zmq|bus -a <addr> -d <server> [-n count] [-f <node>] ask
 *       Asks the server for its free memory, count times (default 200), with
 *       libcsp's own csp_get_memfree(), and says how many answers were the
 *       server's and how many were FORGED_VALUE. With -f it pings that node
 *       first, from every reply port, as a node with other business would.
 *
 *   trustcheck -t zmq|bus -a <addr> -d <asker> [-n seconds] [-p microseconds] [-s port] forge
 *       A third node. Sends frames to the asker's reply ports that look like
 *       free memory answers saying FORGED_VALUE, with libcsp's own
 *       csp_sendto(). libcsp matches an answer to a request by port, not by
 *       sender, so whichever arrives first is taken. -p is the pause between
 *       rounds of eight frames (default 300): the forger only has to send
 *       more often than the real answer takes to come back. -s is the port
 *       the frames claim to come from (default: the free memory service).
 *
 * Nothing here is modified libcsp. The handler, the request and the hub are
 * upstream's.
 */

#include <csp/csp.h>
#include <csp/csp_cmp.h>
#include <csp/csp_id.h>
#include <csp/interfaces/csp_if_zmqhub.h>
#ifdef __QNX__
#include <csp/interfaces/csp_if_qnxbus.h>
#endif

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define FORGED_VALUE 12345u
#define ECHO_PORT 10 /* the victim echoes what arrives here, on the connection it came in on */

static void * task_router(void * param) {
	(void)param;
	while (1) {
		csp_route_work();
	}
	return NULL;
}

static void * task_alive(void * param) {
	(void)param;
	for (int i = 1;; i++) {
		printf("victim: alive, %d s\n", i);
		fflush(stdout);
		sleep(1);
	}
	return NULL;
}

int main(int argc, char ** argv) {

	const char * transport = "zmq";
	int addr = -1, dst = -1, count = 0, pause_us = 300, first = -1, sport = CSP_MEMFREE, opt;
	while ((opt = getopt(argc, argv, "t:a:d:n:p:f:s:")) != -1) {
		switch (opt) {
			case 't': transport = optarg; break;
			case 'a': addr = atoi(optarg); break;
			case 'd': dst = atoi(optarg); break;
			case 'n': count = atoi(optarg); break;
			case 'p': pause_us = atoi(optarg); break;
			case 'f': first = atoi(optarg); break;
			case 's': sport = atoi(optarg); break;
			default: return 2;
		}
	}
	const char * mode = optind < argc ? argv[optind] : "";
	if (addr < 0) {
		fprintf(stderr, "see the comment at the top of bench/trustcheck.c\n");
		return 2;
	}

	csp_conf.hostname = "trustcheck";
	csp_init();
	csp_iface_t * iface = NULL;
	int ret = CSP_ERR_INVAL;
	if (strcmp(transport, "bus") == 0) {
#ifdef __QNX__
		ret = csp_qnxbus_open_and_add_interface(NULL, (uint16_t)addr, "trust", &iface);
#endif
	} else {
#ifdef BENCH_HAVE_ZMQ
		ret = csp_zmqhub_init((uint16_t)addr, "localhost", 0, &iface);
#endif
	}
	if (ret != CSP_ERR_NONE || iface == NULL) {
		fprintf(stderr, "trustcheck: cannot set up transport '%s' (%d)\n", transport, ret);
		return 1;
	}
	iface->addr = (uint16_t)addr;
	iface->netmask = (uint16_t)(csp_id_get_host_bits() - 4);
	iface->is_default = 1;

	pthread_t tid;
	pthread_create(&tid, NULL, task_router, NULL);

	if (strcmp(mode, "victim") == 0) {
		/* As in libcsp's examples/csp_server.c. */
		static csp_socket_t sock = {0};
		csp_bind(&sock, CSP_ANY);
		csp_listen(&sock, 10);
		pthread_create(&tid, NULL, task_alive, NULL);
		while (1) {
			csp_conn_t * conn = csp_accept(&sock, 10000);
			if (conn == NULL) {
				continue;
			}
			csp_packet_t * packet;
			while ((packet = csp_read(conn, 50)) != NULL) {
				if (csp_conn_dport(conn) == ECHO_PORT) {
					csp_send(conn, packet); /* back on the same connection */
				} else {
					csp_service_handler(packet);
				}
			}
			csp_close(conn);
		}
	}

	if (dst < 0) {
		return 2;
	}
	sleep(1); /* let a hub subscription settle */
	if (strcmp(mode, "ping") == 0) {
		int ms = csp_ping((uint16_t)dst, 500, 16, CSP_O_NONE);
		printf("ping node %d: %s\n", dst, ms >= 0 ? "answered" : "no reply");
		return ms >= 0 ? 0 : 1;
	}
	if (strcmp(mode, "rdp") == 0) {
		/* Connection oriented traffic: an RDP handshake, a message, its
		 * echo, the acknowledgements and a close, all between two ports. */
		int asked = count > 0 ? count : 50, answered = 0;
		for (int i = 0; i < asked; i++) {
			csp_conn_t * conn = csp_connect(CSP_PRIO_NORM, (uint16_t)dst, ECHO_PORT, 1000, CSP_O_RDP);
			if (conn == NULL) {
				continue;
			}
			csp_packet_t * packet = csp_buffer_get(0);
			if (packet != NULL) {
				packet->length = (uint16_t)snprintf((char *)packet->data, 32, "message %d", i) + 1;
				char sent[32];
				memcpy(sent, packet->data, packet->length);
				csp_send(conn, packet);
				csp_packet_t * back = csp_read(conn, 1000);
				if (back != NULL) {
					answered += strcmp((char *)back->data, sent) == 0;
					csp_buffer_free(back);
				}
			}
			csp_close(conn);
		}
		printf("%d of %d messages echoed back over RDP connections by node %d\n", answered, asked, dst);
		return answered == asked ? 0 : 1;
	}
	if (strcmp(mode, "peek") == 0) {
		struct csp_cmp_message msg;
		memset(&msg, 0, sizeof(msg));
		msg.peek.addr = __builtin_bswap32(0x10);
		msg.peek.len = 4;
		printf("asking node %d to read 4 bytes of its memory at address 0x10 and send them back\n", dst);
		ret = csp_cmp_peek((uint16_t)dst, 500, &msg);
		printf("%s\n", ret == CSP_ERR_NONE ? "answered" : "no reply");
		return 0;
	}
	if (strcmp(mode, "ask") == 0) {
		if (first >= 0) {
			/* Have dealings with another node first, so that a router which
			 * remembers whom this node asked has that node on record. */
			for (int i = 0; i < 8; i++) {
				csp_ping((uint16_t)first, 20, 8, CSP_O_NONE);
			}
			printf("pinged node %d eight times first, once from each reply port\n", first);
		}
		int asked = count > 0 ? count : 200, real = 0, forged = 0, none = 0;
		uint32_t last_real = 0;
		for (int i = 0; i < asked; i++) {
			uint32_t bytes = 0;
			if (csp_get_memfree((uint16_t)dst, 200, &bytes) != CSP_ERR_NONE) {
				none++;
			} else if (bytes == FORGED_VALUE) {
				forged++;
			} else {
				real++;
				last_real = bytes;
			}
			usleep(2000);
		}
		printf("asked node %d for its free memory %d times: %d answers from node %d (last one: %u bytes), "
			   "%d times told %u by someone else, %d times nothing\n",
			   dst, asked, real, dst, last_real, forged, FORGED_VALUE, none);
		return 0;
	}
	if (strcmp(mode, "forge") == 0) {
		time_t end = time(NULL) + (count > 0 ? count : 5);
		unsigned long sent = 0;
		while (time(NULL) < end) {
			/* libcsp gives out source ports for requests from 17 up, one
			 * per connection in its table of eight. */
			for (uint8_t port = 17; port < 17 + 8; port++) {
				csp_packet_t * packet = csp_buffer_get(0);
				if (packet == NULL) {
					usleep(100);
					continue;
				}
				uint32_t value = __builtin_bswap32(FORGED_VALUE); /* big endian on the wire; both QNX targets here are little endian */
				memcpy(packet->data, &value, sizeof(value));
				packet->length = sizeof(value);
				csp_sendto(CSP_PRIO_NORM, (uint16_t)dst, port, (uint8_t)sport, CSP_O_CRC32, packet);
				sent++;
			}
			usleep((useconds_t)pause_us);
		}
		printf("sent %lu frames to node %d's reply ports, each saying \"%u bytes free\"\n", sent, dst, FORGED_VALUE);
		return 0;
	}
	return 2;
}
