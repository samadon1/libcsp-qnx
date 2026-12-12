/*
 * gs: a small ground station for the demo. Runs on Linux against upstream
 * libcsp, with no changes, and talks to the satellite over CSP on UDP.
 *
 *   gs <satellite-ip> scan
 *   gs <satellite-ip> watch [seconds]
 *   gs <satellite-ip> ping <node> [count]
 *   gs <satellite-ip> tlm <node>
 *   gs <satellite-ip> cmd <node> <command words...>
 *   gs <satellite-ip> recover <node>     crash it, time how long until it answers again
 *
 * <node> is an address or one of: cspd eps adcs payload.
 */

#include <csp/csp.h>
#include <csp/csp_cmp.h>
#include <csp/interfaces/csp_if_udp.h>

#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../demo.h"

#define TIMEOUT_MS 300

static const struct {
	const char * name;
	uint16_t addr;
} nodes[] = {
	{"cspd", DEMO_ADDR_ROUTER},
	{"eps", DEMO_ADDR_EPS},
	{"adcs", DEMO_ADDR_ADCS},
	{"payload", DEMO_ADDR_PAYLOAD},
};
#define NNODES (sizeof(nodes) / sizeof(nodes[0]))

static void * task_router(void * param) {
	(void)param;
	while (1) {
		csp_route_work();
	}
	return NULL;
}

static int node_addr(const char * arg) {
	for (size_t i = 0; i < NNODES; i++) {
		if (strcmp(arg, nodes[i].name) == 0) {
			return nodes[i].addr;
		}
	}
	return atoi(arg);
}

/* Round trip in milliseconds, or a negative number if there was no reply. */
static double ping_ms_t(uint16_t node, uint32_t timeout_ms) {
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	int ret = csp_ping(node, timeout_ms, 16, CSP_O_NONE);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	if (ret < 0) {
		return -1.0;
	}
	return (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
}

static double ping_ms(uint16_t node) {
	return ping_ms_t(node, TIMEOUT_MS);
}

/* Sends text to a port and collects the text answer. Returns its length, 0 if none. */
static int ask(uint16_t node, uint8_t port, const char * out, char * in, size_t max) {
	char reply[CSP_BUFFER_SIZE + 1];
	int len = csp_transaction_w_opts(CSP_PRIO_NORM, node, port, TIMEOUT_MS, out, (int)strlen(out), reply, -1, CSP_O_NONE);
	if (len <= 0) {
		in[0] = '\0';
		return 0;
	}
	if ((size_t)len >= max) {
		len = (int)max - 1;
	}
	memcpy(in, reply, (size_t)len);
	in[len] = '\0';
	return len;
}

static void clock_text(char * out, size_t max) {
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	struct tm tm;
	localtime_r(&now.tv_sec, &tm);
	snprintf(out, max, "%02d:%02d:%02d.%d", tm.tm_hour, tm.tm_min, tm.tm_sec, (int)(now.tv_nsec / 100000000));
}

static void watch(int seconds) {
	int tty = isatty(STDOUT_FILENO);
	time_t end = time(NULL) + seconds;

	while (seconds <= 0 || time(NULL) < end) {
		char when[32], line[NNODES][400];
		clock_text(when, sizeof(when));

		for (size_t i = 0; i < NNODES; i++) {
			char text[CSP_BUFFER_SIZE + 1];
			double ms = ping_ms(nodes[i].addr);
			if (ms < 0) {
				snprintf(line[i], sizeof(line[i]), "%-8s %3u  NO REPLY", nodes[i].name, nodes[i].addr);
				continue;
			}
			if (nodes[i].addr == DEMO_ADDR_ROUTER) {
				uint32_t up = 0;
				csp_get_uptime(nodes[i].addr, TIMEOUT_MS, &up);
				snprintf(text, sizeof(text), "system up=%us (the router)", up);
			} else if (ask(nodes[i].addr, DEMO_PORT_TELEMETRY, "?", text, sizeof(text)) == 0) {
				snprintf(text, sizeof(text), "(no telemetry)");
			}
			snprintf(line[i], sizeof(line[i]), "%-8s %3u  %5.2f ms  %s", nodes[i].name, nodes[i].addr, ms, text);
		}

		if (tty) {
			printf("\033[H\033[2J");
		}
		printf("ground station  %s\n", when);
		for (size_t i = 0; i < NNODES; i++) {
			printf("  %s\n", line[i]);
		}
		if (!tty) {
			printf("\n");
		}
		fflush(stdout);
		usleep(500000);
	}
}

int main(int argc, char * argv[]) {

	if (argc < 3) {
		fprintf(stderr, "gs <satellite-ip> scan | watch [seconds] | ping <node> [count] | tlm <node> | cmd <node> <command...> | recover <node>\n");
		return 2;
	}

	csp_conf.hostname = "ground";
	csp_conf.model = "demo ground station";
	csp_init();

	static csp_iface_t iface;
	static csp_if_udp_conf_t udp = {.lport = 1500, .rport = 1501};
	udp.host = argv[1];
	iface.addr = DEMO_ADDR_GROUND;
	iface.is_default = 1;
	/* libcsp announces the UDP link on stdout. Keep our output clean. */
	fflush(stdout);
	int saved = dup(STDOUT_FILENO), quiet = open("/dev/null", O_WRONLY);
	dup2(quiet, STDOUT_FILENO);
	csp_if_udp_init(&iface, &udp);
	fflush(stdout);
	dup2(saved, STDOUT_FILENO);
	close(saved);
	close(quiet);

	pthread_t tid;
	pthread_create(&tid, NULL, task_router, NULL);
	usleep(100000);

	const char * verb = argv[2];

	if (strcmp(verb, "watch") == 0) {
		watch(argc > 3 ? atoi(argv[3]) : 0);
		return 0;
	}

	if (strcmp(verb, "scan") == 0) {
		for (uint16_t addr = DEMO_ADDR_ROUTER; addr < DEMO_ADDR_ROUTER + 8; addr++) {
			double ms = ping_ms(addr);
			if (ms < 0) {
				continue;
			}
			struct csp_cmp_message msg = {0};
			csp_cmp_ident(addr, TIMEOUT_MS, &msg);
			printf("%3u  %-10s %-18s %5.2f ms\n", addr, msg.ident.hostname, msg.ident.model, ms);
		}
		return 0;
	}

	if (argc < 4) {
		return 2;
	}
	uint16_t node = (uint16_t)node_addr(argv[3]);

	if (strcmp(verb, "ping") == 0) {
		int count = argc > 4 ? atoi(argv[4]) : 5, ok = 0;
		for (int i = 0; i < count; i++) {
			double ms = ping_ms(node);
			if (ms < 0) {
				printf("node %u: no reply\n", node);
			} else {
				printf("node %u: reply in %.2f ms\n", node, ms);
				ok++;
			}
			usleep(200000);
		}
		return ok == count ? 0 : 1;
	}

	char text[CSP_BUFFER_SIZE + 1];

	if (strcmp(verb, "recover") == 0) {
		struct timespec t0, t1;
		csp_packet_t * packet = csp_buffer_get(0);
		memcpy(packet->data, "crash", 5);
		packet->length = 5;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		csp_sendto(CSP_PRIO_NORM, node, DEMO_PORT_COMMAND, 30, CSP_O_NONE, packet);
		int tries = 0;
		while (ping_ms_t(node, 20) < 0 && ++tries < 500) {
		}
		clock_gettime(CLOCK_MONOTONIC, &t1);
		if (tries >= 500) {
			printf("node %u did not come back\n", node);
			return 1;
		}
		printf("node %u answered again %.0f ms after the crash command was sent (%d pings went unanswered)\n", node,
			   (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6, tries);
		return 0;
	}

	if (strcmp(verb, "tlm") == 0) {
		if (ask(node, DEMO_PORT_TELEMETRY, "?", text, sizeof(text)) == 0) {
			printf("node %u: no reply\n", node);
			return 1;
		}
		printf("%s\n", text);
		return 0;
	}

	if (strcmp(verb, "cmd") == 0 && argc > 4) {
		char cmd[128] = "";
		for (int i = 4; i < argc; i++) {
			strncat(cmd, argv[i], sizeof(cmd) - strlen(cmd) - 2);
			if (i + 1 < argc) {
				strcat(cmd, " ");
			}
		}
		if (ask(node, DEMO_PORT_COMMAND, cmd, text, sizeof(text)) == 0) {
			printf("node %u: no reply to \"%s\"\n", node, cmd);
			return 1;
		}
		printf("%s\n", text);
		return 0;
	}

	return 2;
}
