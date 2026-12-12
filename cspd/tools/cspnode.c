/*
 * cspnode: a minimal CSP node on the cspd bus. It answers the standard CSP
 * services (ping, ident, uptime, memory) and can ping another node.
 *
 *   cspnode -a 17 -n power                 serve until killed
 *   cspnode -a 18 -n payload -p 17 -c 5    ping node 17 five times, then exit
 *   cspnode -a 19 -p 17 -c 1000 -q         same, print only the timing summary
 */

#include <csp/csp.h>
#include <csp/csp_cmp.h>
#include <arpa/inet.h>
#include <csp/interfaces/csp_if_qnxbus.h>

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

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

int main(int argc, char * argv[]) {

	const char * path = NULL;
	const char * name = "node";
	int addr = -1, target = -1, count = 5, size = 32, quiet = 0, linger = 0, attack = 0, memfree = 0, opt;

	while ((opt = getopt(argc, argv, "a:n:p:c:s:d:x:kmqh")) != -1) {
		switch (opt) {
			case 'a': addr = atoi(optarg); break;
			case 'n': name = optarg; break;
			case 'p': target = atoi(optarg); break;
			case 'c': count = atoi(optarg); break;
			case 's': size = atoi(optarg); break;
			case 'd': path = optarg; break;
			case 'q': quiet = 1; break;
			case 'x': linger = atoi(optarg); break;
			case 'k': attack = 1; break;
			case 'm': memfree = 1; break;
			default:
				fprintf(stderr, "cspnode -a addr [-n name] [-p target [-c count] [-s size] [-q]] [-d bus-device]\n");
				return opt == 'h' ? 0 : 2;
		}
	}
	if (addr < 0) {
		fprintf(stderr, "cspnode: -a addr is required\n");
		return 2;
	}

	csp_conf.hostname = name;
	csp_conf.model = "cspnode";
	csp_init();

	csp_iface_t * bus = NULL;
	int ret = csp_qnxbus_open_and_add_interface(path, (uint16_t)addr, name, &bus);
	if (ret != CSP_ERR_NONE) {
		fprintf(stderr, "cspnode: cannot join the bus as %d: %s\n", addr,
				ret == CSP_ERR_USED ? "address already in use" : ret == CSP_ERR_INVAL ? "address not on this bus" : "bus not available");
		return 1;
	}

	pthread_t tid;
	pthread_create(&tid, NULL, task_services, NULL);
	pthread_create(&tid, NULL, task_router, NULL);

	if (target < 0) {
		printf("node %d (%s) on the bus, pid %d\n", addr, name, (int)getpid());
		fflush(stdout);
		pause();
		return 0;
	}

	if (memfree) {
		uint32_t bytes = 0;
		int res = csp_get_memfree((uint16_t)target, 500, &bytes);
		printf("free memory reported by node %d: %s%u bytes\n", target, res == CSP_ERR_NONE ? "" : "no reply, ", bytes);
	}

	if (attack) {
		/* What a hostile node would try against a stock libcsp node: read
		 * memory at address 0, write memory, change a route, reboot. */
		struct csp_cmp_message msg;
		memset(&msg, 0, sizeof(msg));
		msg.peek.len = 4;
		printf("memory read:  %s\n", csp_cmp_peek((uint16_t)target, 300, &msg) == CSP_ERR_NONE ? "ANSWERED" : "no reply");
		memset(&msg, 0, sizeof(msg));
		msg.poke.len = 4;
		printf("memory write: %s\n", csp_cmp_poke((uint16_t)target, 300, &msg) == CSP_ERR_NONE ? "ANSWERED" : "no reply");
		memset(&msg, 0, sizeof(msg));
		msg.route_set_v2.dest_node = htons(1);
		msg.route_set_v2.next_hop_via = htons(17);
		msg.route_set_v2.netmask = htons(14);
		strcpy(msg.route_set_v2.interface, "BUS");
		printf("route change: %s\n", csp_cmp_route_set_v2((uint16_t)target, 300, &msg) == CSP_ERR_NONE ? "ANSWERED" : "no reply");
		csp_reboot((uint16_t)target);
		csp_shutdown((uint16_t)target);
		printf("reboot and shutdown requests sent\n");
		usleep(300000);
	}

	/* csp_ping() reports whole milliseconds, so time the round trip here. */
	int ok = 0, not_sent = 0;
	double min = 0, max = 0, sum = 0;
	for (int i = 0; i < count; i++) {
		struct timespec t0, t1;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		int ms = csp_ping((uint16_t)target, 1000, (unsigned int)size, CSP_O_NONE);
		clock_gettime(CLOCK_MONOTONIC, &t1);
		if (ms >= 0) {
			double us = (t1.tv_sec - t0.tv_sec) * 1e6 + (t1.tv_nsec - t0.tv_nsec) / 1e3;
			if (ok == 0 || us < min) min = us;
			if (us > max) max = us;
			sum += us;
			ok++;
			if (!quiet) printf("ping %d -> %d: reply in %.0f us\n", addr, target, us);
		} else {
			/* Failing on the spot (no buffer, no connection, or a frame
			 * that is not the echo arriving first) is a different failure
			 * from a reply that never came. */
			double waited_ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
			if (waited_ms < 500) {
				not_sent++;
			}
			if (!quiet) printf("ping %d -> %d: %s\n", addr, target, waited_ms < 500 ? "failed at once" : "no reply");
		}
		fflush(stdout);
		if (!quiet) usleep(100000);
	}
	if (ok > 0) {
		printf("round trip min %.0f us, mean %.0f us, max %.0f us (%d byte payload)\n", min, sum / ok, max, size);
	}
	printf("%d of %d pings answered\n", ok, count);
	if (not_sent > 0) {
		printf("%d failed at once: refused inside this node, or something that was not the echo came back first\n",
			   not_sent);
	}
	fflush(stdout);

	/* Leave the bus the tidy way, then show that the address is free while
	 * this process is still alive. */
	if (linger > 0) {
		csp_qnxbus_close(bus);
		printf("left the bus\n");
		fflush(stdout);
		sleep((unsigned int)linger);
	}
	return ok == count ? 0 : 1;
}
