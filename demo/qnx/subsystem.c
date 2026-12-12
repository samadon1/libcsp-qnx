/*
 * subsystem: one simulated satellite subsystem, as its own QNX process on
 * the cspd bus. The values are made up. The plumbing is real.
 *
 *   subsystem -r eps      power system, address 17
 *   subsystem -r adcs     attitude control, address 18
 *   subsystem -r payload  camera payload, address 19
 *
 * Port 10 returns a line of telemetry. Port 11 takes a text command.
 * Every subsystem accepts "crash", which dereferences a null pointer, so a
 * software fault can be triggered from the ground.
 */

#include <csp/csp.h>
#include <csp/csp_cmp.h>
#include <csp/interfaces/csp_if_qnxbus.h>

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../demo.h"

static struct timespec t_start;
static int heater, images, pointing_sun;

static double uptime(void) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec - t_start.tv_sec) + (now.tv_nsec - t_start.tv_nsec) / 1e9;
}

static void eps_telemetry(char * out, size_t max) {
	double t = uptime();
	int sun = fmod(t, 90.0) < 60.0;
	snprintf(out, max, "up=%.0fs vbat=%.2fV ibat=%+.2fA soc=%.0f%% %s heater=%s",
			 t, 7.6 + 0.4 * sin(t / 14.0), sun ? 0.42 : -0.31 - 0.2 * heater, 78.0 + 6.0 * sin(t / 14.0),
			 sun ? "sunlit" : "eclipse", heater ? "on" : "off");
}

static void eps_command(const char * cmd, char * out, size_t max) {
	if (strcmp(cmd, "heater on") == 0 || strcmp(cmd, "heater off") == 0) {
		heater = cmd[8] == 'n';
		snprintf(out, max, "ok heater %s", heater ? "on" : "off");
	} else {
		snprintf(out, max, "unknown command (eps: heater on, heater off, crash)");
	}
}

static void adcs_telemetry(char * out, size_t max) {
	double t = uptime();
	snprintf(out, max, "up=%.0fs mode=%s err=%.2fdeg rate=[%+.3f %+.3f %+.3f]deg/s",
			 t, pointing_sun ? "sun" : "nadir", 0.15 + 0.1 * fabs(sin(t / 7.0)),
			 0.02 * sin(t / 5.0), 0.02 * cos(t / 6.0), 0.01 * sin(t / 9.0));
}

static void adcs_command(const char * cmd, char * out, size_t max) {
	if (strcmp(cmd, "point sun") == 0 || strcmp(cmd, "point nadir") == 0) {
		pointing_sun = cmd[6] == 's';
		snprintf(out, max, "ok pointing %s", pointing_sun ? "sun" : "nadir");
	} else {
		snprintf(out, max, "unknown command (adcs: point sun, point nadir, crash)");
	}
}

static void payload_telemetry(char * out, size_t max) {
	double t = uptime();
	snprintf(out, max, "up=%.0fs images=%d temp=%.1fC state=idle", t, images, 21.0 + 2.0 * sin(t / 20.0));
}

static void payload_command(const char * cmd, char * out, size_t max) {
	if (strcmp(cmd, "capture") == 0) {
		images++;
		snprintf(out, max, "ok image %d stored", images);
	} else {
		snprintf(out, max, "unknown command (payload: capture, crash)");
	}
}

static const struct role {
	const char * name;
	uint16_t addr;
	void (*telemetry)(char *, size_t);
	void (*command)(const char *, char *, size_t);
} roles[] = {
	{"eps", DEMO_ADDR_EPS, eps_telemetry, eps_command},
	{"adcs", DEMO_ADDR_ADCS, adcs_telemetry, adcs_command},
	{"payload", DEMO_ADDR_PAYLOAD, payload_telemetry, payload_command},
};

static void * task_router(void * param) {
	(void)param;
	while (1) {
		csp_route_work();
	}
	return NULL;
}

int main(int argc, char * argv[]) {

	const struct role * role = NULL;
	int opt;

	while ((opt = getopt(argc, argv, "r:")) != -1) {
		for (size_t i = 0; opt == 'r' && i < sizeof(roles) / sizeof(roles[0]); i++) {
			if (strcmp(optarg, roles[i].name) == 0) {
				role = &roles[i];
			}
		}
	}
	if (role == NULL) {
		fprintf(stderr, "subsystem -r eps|adcs|payload\n");
		return 2;
	}

	clock_gettime(CLOCK_MONOTONIC, &t_start);
	csp_conf.hostname = role->name;
	csp_conf.model = "demo subsystem";
	csp_init();

	/* Wait for the bus: the subsystem may be started before cspd is up. */
	int ret;
	while ((ret = csp_qnxbus_open_and_add_interface(NULL, role->addr, role->name, NULL)) == CSP_ERR_DRIVER) {
		usleep(200000);
	}
	if (ret != CSP_ERR_NONE) {
		fprintf(stderr, "%s: cannot claim address %u on the bus\n", role->name, role->addr);
		return 1;
	}

	pthread_t tid;
	pthread_create(&tid, NULL, task_router, NULL);

	/* One connectionless socket for the standard services and our two ports. */
	static csp_socket_t sock = {.opts = CSP_SO_CONN_LESS};
	for (uint8_t port = CSP_CMP; port <= CSP_UPTIME; port++) {
		csp_bind(&sock, port);
	}
	csp_bind(&sock, DEMO_PORT_TELEMETRY);
	csp_bind(&sock, DEMO_PORT_COMMAND);

	while (1) {
		csp_packet_t * packet = csp_recvfrom(&sock, 10000);
		if (packet == NULL) {
			continue;
		}

		char * text = (char *)packet->data;
		size_t max = sizeof(packet->data);

		switch (packet->id.dport) {
			case DEMO_PORT_TELEMETRY:
				role->telemetry(text, max);
				break;
			case DEMO_PORT_COMMAND: {
				char cmd[64];
				size_t n = packet->length < sizeof(cmd) - 1 ? packet->length : sizeof(cmd) - 1;
				memcpy(cmd, packet->data, n);
				cmd[n] = '\0';
				if (strcmp(cmd, "crash") == 0) {
					*(volatile int *)0 = 1; /* the software fault */
				}
				role->command(cmd, text, max);
				break;
			}
			default:
				/* Ping, ident, uptime and the like. Not the stock handler's
				 * memory access, route changes or reboot: see cspd.c. */
				if (packet->id.dport == CSP_REBOOT || packet->id.dport == CSP_PS ||
					(packet->id.dport == CSP_CMP && (packet->length < 2 || packet->data[1] != CSP_CMP_IDENT))) {
					csp_buffer_free(packet);
				} else {
					csp_service_handler(packet);
				}
				continue;
		}

		packet->length = (uint16_t)strlen(text);
		csp_sendto_reply(packet, packet, CSP_O_SAME);
	}
}
