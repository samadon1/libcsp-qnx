/*
 * busprobe: pokes /dev/csp/bus directly, without libcsp, to show what cspd
 * refuses. Used by the test script.
 *
 *   busprobe attach <addr>            try to claim an address, print the result
 *   busprobe spoof <addr> <fake-src>  claim <addr>, then send a frame that
 *                                     says it comes from <fake-src>
 *   busprobe raw                      write without attaching first
 */

#include <csp/interfaces/csp_if_qnxbus.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* CSP version 2 header: 2 bits priority, 14 destination, 14 source,
 * 6 destination port, 6 source port, 6 flags. Big endian, 6 bytes. */
static void header_v2(uint8_t * out, unsigned dst, unsigned src) {
	uint64_t id = ((uint64_t)2 << 46) | ((uint64_t)dst << 32) | ((uint64_t)src << 18) | ((uint64_t)1 << 12) | ((uint64_t)20 << 6);
	for (int i = 0; i < 6; i++) {
		out[i] = (uint8_t)(id >> (8 * (5 - i)));
	}
}

int main(int argc, char * argv[]) {

	if (argc < 2) {
		fprintf(stderr, "busprobe attach <addr> | spoof <addr> <fake-src> | raw\n");
		return 2;
	}

	int fd = open(CSP_QNXBUS_DEFAULT_PATH, O_RDWR);
	if (fd < 0) {
		printf("open: %s\n", strerror(errno));
		return 1;
	}

	uint8_t frame[16] = {0};

	if (strcmp(argv[1], "raw") == 0) {
		header_v2(frame, 16, 17);
		ssize_t n = write(fd, frame, sizeof(frame));
		printf("write before attach: %s\n", n < 0 ? strerror(errno) : "accepted");
		return n < 0 ? 1 : 0;
	}

	if (argc < 3) {
		return 2;
	}
	csp_qnxbus_attach_t req = {.addr = (uint16_t)atoi(argv[2])};
	strcpy(req.name, "probe");
	int ret = devctl(fd, DCMD_CSP_ATTACH, &req, sizeof(req), NULL);
	printf("attach as %u: %s\n", req.addr, ret == EOK ? "accepted" : strerror(ret));
	if (ret != EOK || strcmp(argv[1], "spoof") != 0 || argc < 4) {
		return ret == EOK ? 0 : 1;
	}

	header_v2(frame, 16, (unsigned)atoi(argv[3]));
	ssize_t n = write(fd, frame, sizeof(frame));
	printf("frame with source %s sent by node %u: %s\n", argv[3], req.addr, n < 0 ? strerror(errno) : "accepted");
	header_v2(frame, 16, req.addr);
	n = write(fd, frame, sizeof(frame));
	printf("frame with source %u sent by node %u: %s\n", req.addr, req.addr, n < 0 ? strerror(errno) : "accepted");
	return 0;
}
