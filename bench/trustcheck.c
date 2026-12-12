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
#include <unistd.h>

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
	int addr = -1, dst = -1, opt;
	while ((opt = getopt(argc, argv, "t:a:d:")) != -1) {
		switch (opt) {
			case 't': transport = optarg; break;
			case 'a': addr = atoi(optarg); break;
			case 'd': dst = atoi(optarg); break;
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
				csp_service_handler(packet);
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
	return 2;
}
