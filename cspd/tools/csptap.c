/*
 * csptap: prints every frame that crosses the bus, live. Like candump for a
 * CAN bus, but nothing on the bus has to change or even know: it reads
 * /dev/csp/tap, which cspd serves to whoever the file permissions allow.
 *
 *   csptap [-d tap-device] [-c count] [-x]
 *
 *   -c count   stop after this many frames
 *   -x         also print the payload in hex
 */

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char * argv[]) {

	const char * path = "/dev/csp/tap";
	long count = -1;
	int hex = 0, opt;

	while ((opt = getopt(argc, argv, "d:c:xh")) != -1) {
		switch (opt) {
			case 'd': path = optarg; break;
			case 'c': count = atol(optarg); break;
			case 'x': hex = 1; break;
			default:
				fprintf(stderr, "csptap [-d tap-device] [-c count] [-x]\n");
				return opt == 'h' ? 0 : 2;
		}
	}

	int fd = open(path, O_RDONLY);
	if (fd < 0) {
		perror(path);
		return 1;
	}

	static const char * const prio_name[4] = {"crit", "high", "norm", "low"};
	uint8_t frame[2048];
	struct timespec start;
	clock_gettime(CLOCK_MONOTONIC, &start);

	while (count != 0) {
		ssize_t len = read(fd, frame, sizeof(frame));
		if (len < 0) {
			perror("read");
			return 1;
		}
		if (len < 6) {
			continue;
		}
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		double t = (double)(now.tv_sec - start.tv_sec) + (double)(now.tv_nsec - start.tv_nsec) / 1e9;

		/* CSP version 2 header: 2 bits priority, 14 destination, 14 source,
		 * 6 destination port, 6 source port, 6 flags. */
		uint64_t id = 0;
		for (int i = 0; i < 6; i++) {
			id = (id << 8) | frame[i];
		}
		unsigned prio = (unsigned)(id >> 46) & 3, dst = (unsigned)(id >> 32) & 0x3fff, src = (unsigned)(id >> 18) & 0x3fff;
		unsigned dport = (unsigned)(id >> 12) & 0x3f, sport = (unsigned)(id >> 6) & 0x3f, flags = (unsigned)id & 0x3f;

		printf("%10.6f  %5u:%-2u > %5u:%-2u  %-4s  flags %02x  %3zd bytes", t, src, sport, dst, dport, prio_name[prio], flags,
			   len - 6);
		if (hex) {
			printf(" ");
			for (ssize_t i = 6; i < len; i++) {
				printf(" %02x", frame[i]);
			}
		}
		printf("\n");
		fflush(stdout);
		if (count > 0) {
			count--;
		}
	}
	return 0;
}
