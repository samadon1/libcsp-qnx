/*
 * busstress: load and abuse generator for /dev/csp/bus. It talks to the
 * device directly, without libcsp, so it can do things a well behaved node
 * never would. Used by the stress part of the test script.
 *
 *   busstress fill <seconds>             claim every free address, hold them
 *   busstress churn <addr> <count>       join, send one frame, leave. Repeat.
 *   busstress flood <addr> <dst> <count> [payload-bytes]
 *                                        send frames as fast as write() allows
 *   busstress sink <addr> <seconds>      read and count frames
 *   busstress stall <addr> <seconds>     join and never read
 *   busstress fuzz <addr> <count> <seed> random frames, sizes and devctls
 *   busstress inherit <addr>             fork, let the child use the address
 *   busstress shortread <addr>           read with a buffer too small for a frame
 *   busstress poll <addr> <seconds>      wait in poll(), read when it says so
 *   busstress inject <addr> <dst> <count> send frames to dst's reply ports 17 to 24,
 *                                        as if answering requests it never made
 *   busstress prio <addr> <dst> [n]      send n (default 40) low priority frames
 *                                        to dst, then one critical one
 */

#include <csp/interfaces/csp_if_qnxbus.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <poll.h>
#include <unistd.h>
#include <sys/wait.h>

#define HEADER 6

/* CSP version 2 header: 2 bits priority, 14 destination, 14 source,
 * 6 destination port, 6 source port, 6 flags. Big endian, 6 bytes. */
static unsigned header_prio = 2;
static unsigned header_sport = 20;

/* Where the frames go: a port nothing listens on, in the range a node can
 * bind. Not a reply port: libcsp gives a frame for a reply port to whatever
 * connection of the receiver is using it. "inject" does that on purpose. */
#define DPORT 9

static void header_v2(uint8_t * out, unsigned dst, unsigned src, unsigned dport) {
	uint64_t id = ((uint64_t)header_prio << 46) | ((uint64_t)(dst & 0x3fff) << 32) | ((uint64_t)(src & 0x3fff) << 18) |
				  ((uint64_t)(dport & 0x3f) << 12) | ((uint64_t)(header_sport & 0x3f) << 6);
	for (int i = 0; i < HEADER; i++) {
		out[i] = (uint8_t)(id >> (8 * (HEADER - 1 - i)));
	}
}

static int join(unsigned addr, const char * name, int flags) {
	int fd = open(CSP_QNXBUS_DEFAULT_PATH, O_RDWR | flags);
	if (fd < 0) {
		return -errno;
	}
	csp_qnxbus_attach_t req = {.addr = (uint16_t)addr};
	strncpy(req.name, name, sizeof(req.name) - 1);
	int ret = devctl(fd, DCMD_CSP_ATTACH, &req, sizeof(req), NULL);
	if (ret != EOK) {
		close(fd);
		return -ret;
	}
	return fd;
}

static double now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static int cmd_fill(int seconds) {
	int held = 0, first_error = 0;
	for (unsigned addr = 0; addr < 64; addr++) {
		int fd = join(addr, "fill", 0);
		if (fd >= 0) {
			held++;
		} else if (addr >= 17 && addr <= 30 && first_error == 0) {
			first_error = -fd;
		}
	}
	printf("fill: one process holds %d address%s%s%s\n", held, held == 1 ? "" : "es",
		   first_error ? ", next one refused: " : "", first_error ? strerror(first_error) : "");
	fflush(stdout);
	sleep((unsigned)seconds);
	return 0;
}

static int cmd_churn(unsigned addr, int count) {
	uint8_t frame[HEADER + 8] = {0};
	int ok = 0;
	header_v2(frame, 16, addr, DPORT);
	for (int i = 0; i < count; i++) {
		int fd = join(addr, "churn", 0);
		if (fd < 0) {
			continue;
		}
		if (write(fd, frame, sizeof(frame)) == (ssize_t)sizeof(frame)) {
			ok++;
		}
		close(fd);
	}
	printf("churn: %d of %d join, send, leave cycles completed as node %u\n", ok, count, addr);
	return ok == count ? 0 : 1;
}

static int cmd_flood(unsigned addr, unsigned dst, int count, int payload) {
	uint8_t frame[HEADER + 256];
	if (payload < 0 || payload > 256) {
		payload = 32;
	}
	int fd = join(addr, "flood", 0);
	if (fd < 0) {
		printf("flood: cannot join as %u: %s\n", addr, strerror(-fd));
		return 1;
	}
	header_v2(frame, dst, addr, DPORT);
	memset(frame + HEADER, 0xa5, (size_t)payload);

	int sent = 0, refused = 0, last = 0;
	double t0 = now();
	for (int i = 0; i < count; i++) {
		if (write(fd, frame, (size_t)(HEADER + payload)) > 0) {
			sent++;
		} else {
			refused++;
			last = errno;
		}
	}
	double dt = now() - t0;
	printf("flood: %u -> %u, %d accepted, %d refused%s%s, %.0f frames/s\n", addr, dst, sent, refused,
		   refused ? ", last error: " : "", refused ? strerror(last) : "", dt > 0 ? count / dt : 0.0);
	close(fd);
	return 0;
}

static int cmd_sink(unsigned addr, int seconds, int stall) {
	uint8_t frame[512];
	int fd = join(addr, stall ? "stall" : "sink", O_NONBLOCK);
	if (fd < 0) {
		printf("sink: cannot join as %u: %s\n", addr, strerror(-fd));
		return 1;
	}
	long got = 0;
	double end = now() + seconds;
	while (now() < end) {
		if (stall) {
			usleep(100000);
			continue;
		}
		ssize_t n = read(fd, frame, sizeof(frame));
		if (n > 0) {
			got++;
		} else {
			usleep(200);
		}
	}
	printf("%s: node %u received %ld frames\n", stall ? "stall" : "sink", addr, got);
	close(fd);
	return 0;
}

static int cmd_fuzz(unsigned addr, int count, unsigned seed) {
	uint8_t buf[8192];
	int fd = join(addr, "fuzz", O_NONBLOCK);
	if (fd < 0) {
		printf("fuzz: cannot join as %u: %s\n", addr, strerror(-fd));
		return 1;
	}
	srand(seed);

	int accepted = 0, refused = 0;
	for (int i = 0; i < count; i++) {
		size_t len;
		for (size_t k = 0; k < 600; k++) {
			buf[k] = (uint8_t)rand();
		}

		switch (rand() % 10) {
			case 0: /* pure noise, any length up to twice the largest frame */
				len = (size_t)(rand() % 600);
				break;
			case 1: /* shorter than a header, including empty */
				len = (size_t)(rand() % HEADER);
				break;
			case 2: /* far too big */
				len = sizeof(buf);
				break;
			case 3: { /* devctl with a wrong size or an unknown command */
				int dcmd = (rand() % 2) ? DCMD_CSP_ATTACH : (int)__DIOTF(_DCMD_MISC, rand() % 256, buf[0]);
				int r = devctl(fd, dcmd, buf, (size_t)(rand() % 64), NULL);
				r == EOK ? accepted++ : refused++;
				continue;
			}
			case 4: /* read with odd buffer sizes */
				if (read(fd, buf, (size_t)(rand() % 16)) >= 0) {
					accepted++;
				} else {
					refused++;
				}
				continue;
			case 5: /* our own address as source, broadcast destination */
				header_v2(buf, 0x3fff, addr, (unsigned)rand());
				len = (size_t)(HEADER + rand() % 256);
				break;
			case 6: /* someone else's address as source */
				header_v2(buf, (unsigned)rand(), addr + 1, (unsigned)rand());
				len = (size_t)(HEADER + rand() % 256);
				break;
			default: /* valid source, random destination, port, flags and payload */
				header_v2(buf, (unsigned)rand(), addr, (unsigned)rand());
				buf[5] = (uint8_t)((buf[5] & 0xc0) | (rand() & 0x3f));
				len = (size_t)(HEADER + rand() % 262);
				break;
		}
		if (write(fd, buf, len) >= 0) {
			accepted++;
		} else {
			refused++;
		}
	}
	printf("fuzz: seed %u, %d operations, %d accepted, %d refused\n", seed, count, accepted, refused);
	close(fd);
	return 0;
}

static int cmd_inherit(unsigned addr) {
	uint8_t frame[HEADER + 8] = {0};
	int fd = join(addr, "parent", 0);
	if (fd < 0) {
		printf("inherit: cannot join as %u: %s\n", addr, strerror(-fd));
		return 1;
	}
	header_v2(frame, 16, addr, DPORT);
	printf("parent writes as %u: %s\n", addr, write(fd, frame, sizeof(frame)) > 0 ? "accepted" : strerror(errno));
	fflush(stdout);
	pid_t child = fork();
	if (child == 0) {
		printf("child writes as %u through the inherited descriptor: %s\n", addr,
			   write(fd, frame, sizeof(frame)) > 0 ? "ACCEPTED" : strerror(errno));
		printf("child reads through the inherited descriptor: %s\n",
			   read(fd, frame, sizeof(frame)) >= 0 ? "ACCEPTED" : strerror(errno));
		fflush(stdout);
		_exit(0);
	}
	waitpid(child, NULL, 0);
	close(fd);
	return 0;
}

static int cmd_shortread(unsigned addr) {
	uint8_t small[8];
	int fd = join(addr, "short", O_NONBLOCK);
	if (fd < 0) {
		printf("shortread: cannot join as %u: %s\n", addr, strerror(-fd));
		return 1;
	}
	printf("read with an 8 byte buffer: %s\n", read(fd, small, sizeof(small)) >= 0 ? "ACCEPTED" : strerror(errno));
	printf("read with a 0 byte buffer: %s\n", read(fd, small, 0) == 0 ? "returns 0" : strerror(errno));
	close(fd);
	return 0;
}

static int cmd_poll(unsigned addr, int seconds) {
	uint8_t frame[512];
	int fd = join(addr, "poller", O_NONBLOCK);
	if (fd < 0) {
		printf("poll: cannot join as %u: %s\n", addr, strerror(-fd));
		return 1;
	}
	long got = 0, timeouts = 0, wakeups = 0;
	double end = now();
	end += seconds;
	while (now() < end) {
		struct pollfd p = {.fd = fd, .events = POLLIN};
		int r = poll(&p, 1, 200);
		if (r == 0) {
			timeouts++;
			continue;
		}
		if (r < 0) {
			printf("poll: %s\n", strerror(errno));
			return 1;
		}
		wakeups++;
		while (read(fd, frame, sizeof(frame)) > 0) {
			got++;
		}
	}
	printf("poll: node %u, %ld frames read after %ld wakeups, %ld quiet timeouts\n", addr, got, wakeups, timeouts);
	close(fd);
	return 0;
}

/* Sends 40 low priority frames at a node that is not reading, numbered in
 * the payload, then one critical frame numbered 255. */
static int cmd_inject(unsigned addr, unsigned dst, int count) {
	uint8_t frame[HEADER + 4] = {0};
	int sent = 0, refused = 0, last = 0;
	int fd = join(addr, "inject", 0);
	if (fd < 0) {
		printf("inject: cannot join as %u: %s\n", addr, strerror(-fd));
		return 1;
	}
	header_sport = 1; /* looks like an answer from the ping service */
	for (int i = 0; i < count; i++) {
		header_v2(frame, dst, addr, 17 + (unsigned)(i % 8));
		if (write(fd, frame, sizeof(frame)) == (ssize_t)sizeof(frame)) {
			sent++;
		} else {
			refused++;
			last = errno;
		}
	}
	printf("inject: %u -> %u, %d accepted, %d refused%s%s\n", addr, dst, sent, refused, refused ? ", last error: " : "",
		   refused ? strerror(last) : "");
	close(fd);
	return 0;
}

static int cmd_prio(unsigned addr, unsigned dst, unsigned low_frames) {
	uint8_t frame[HEADER + 4] = {0};
	int fd = join(addr, "prio", 0);
	if (fd < 0) {
		printf("prio: cannot join as %u: %s\n", addr, strerror(-fd));
		return 1;
	}
	header_prio = 3;
	for (unsigned i = 0; i < low_frames; i++) {
		header_v2(frame, dst, addr, DPORT);
		frame[HEADER] = (uint8_t)i;
		(void)!write(fd, frame, sizeof(frame));
	}
	header_prio = 0;
	header_v2(frame, dst, addr, DPORT);
	frame[HEADER] = 255;
	(void)!write(fd, frame, sizeof(frame));
	close(fd);
	return 0;
}

/* Joins, waits without reading, then reads everything and prints the order. */
static int cmd_order(unsigned addr, int seconds) {
	uint8_t frame[512];
	int fd = join(addr, "order", O_NONBLOCK);
	if (fd < 0) {
		printf("order: cannot join as %u: %s\n", addr, strerror(-fd));
		return 1;
	}
	sleep((unsigned)seconds);
	printf("read order:");
	while (read(fd, frame, sizeof(frame)) > HEADER) {
		printf(" %u%s", frame[HEADER], (frame[0] >> 6) == 0 ? "(critical)" : "");
	}
	printf("\n");
	close(fd);
	return 0;
}

int main(int argc, char * argv[]) {

	if (argc >= 3 && strcmp(argv[1], "fill") == 0) {
		return cmd_fill(atoi(argv[2]));
	}
	if (argc >= 4 && strcmp(argv[1], "churn") == 0) {
		return cmd_churn((unsigned)atoi(argv[2]), atoi(argv[3]));
	}
	if (argc >= 5 && strcmp(argv[1], "flood") == 0) {
		return cmd_flood((unsigned)atoi(argv[2]), (unsigned)atoi(argv[3]), atoi(argv[4]), argc > 5 ? atoi(argv[5]) : 32);
	}
	if (argc >= 4 && (strcmp(argv[1], "sink") == 0 || strcmp(argv[1], "stall") == 0)) {
		return cmd_sink((unsigned)atoi(argv[2]), atoi(argv[3]), argv[1][1] == 't');
	}
	if (argc >= 5 && strcmp(argv[1], "fuzz") == 0) {
		return cmd_fuzz((unsigned)atoi(argv[2]), atoi(argv[3]), (unsigned)atoi(argv[4]));
	}

	if (argc >= 3 && strcmp(argv[1], "inherit") == 0) {
		return cmd_inherit((unsigned)atoi(argv[2]));
	}
	if (argc >= 4 && strcmp(argv[1], "poll") == 0) {
		return cmd_poll((unsigned)atoi(argv[2]), atoi(argv[3]));
	}
	if (argc >= 5 && strcmp(argv[1], "inject") == 0) {
		return cmd_inject((unsigned)atoi(argv[2]), (unsigned)atoi(argv[3]), atoi(argv[4]));
	}
	if (argc >= 4 && strcmp(argv[1], "prio") == 0) {
		return cmd_prio((unsigned)atoi(argv[2]), (unsigned)atoi(argv[3]), argc > 4 ? (unsigned)atoi(argv[4]) : 40);
	}
	if (argc >= 4 && strcmp(argv[1], "order") == 0) {
		return cmd_order((unsigned)atoi(argv[2]), atoi(argv[3]));
	}
	if (argc >= 3 && strcmp(argv[1], "shortread") == 0) {
		return cmd_shortread((unsigned)atoi(argv[2]));
	}

	fprintf(stderr, "busstress fill <s> | churn <addr> <n> | flood <addr> <dst> <n> [bytes] | inject <addr> <dst> <n> | sink <addr> <s> | "
					"stall <addr> <s> | fuzz <addr> <n> <seed> | inherit <addr> | shortread <addr>\n");
	return 2;
}
