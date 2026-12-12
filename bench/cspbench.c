/*
 * cspbench: measures CSP round trips between processes on one machine, over
 * any of the three ways libcsp can join them:
 *
 *   -t bus            cspd, the QNX resource manager (this project)
 *   -t zmq            libcsp's ZeroMQ hub interface, through zmqproxy
 *   -t zmqipc         the same over local (ipc://) sockets instead of TCP:
 *                     zmqproxy -s ipc:///tmp/cspbench-in -p ipc:///tmp/cspbench-out
 *   -t udp:LP:RP      libcsp's UDP interface on 127.0.0.1 (two nodes only)
 *
 * The same program, the same libcsp and the same CSP calls are used for all
 * three, so the only thing that differs is the transport.
 *
 *   cspbench -t T -a ADDR echo
 *   cspbench -t T -a ADDR ping  -d DST [-n count] [-s bytes] [-w warmup] [-i gap-us] [-o file.csv]
 *   cspbench -t T -a ADDR flood -d DST [-s bytes] [-T seconds] [-i gap-us]
 *   cspbench hog [-T seconds]
 *
 *   -P prio     QNX thread priority for every thread of this process
 *   -c 0..3     CSP packet priority (0 critical, 1 high, 2 normal, 3 low)
 *   -I          bus only: route on the receive thread, no router thread
 */

#include <csp/csp.h>
#include <csp/csp_id.h>
#include <csp/interfaces/csp_if_udp.h>
#ifdef BENCH_HAVE_ZMQ
#include <csp/interfaces/csp_if_zmqhub.h>
#endif
#ifdef __QNX__
#include <csp/interfaces/csp_if_qnxbus.h>
#endif

#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>

/* libcsp only lets ports up to 16 be bound by default. */
#define PORT_ECHO  10
#define PORT_REPLY 11
#define TIMEOUT_MS 200

static uint64_t now_ns(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static void * task_router(void * param) {
	(void)param;
	while (1) {
		csp_route_work();
	}
	return NULL;
}

static int compare_u32(const void * a, const void * b) {
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return x < y ? -1 : x > y;
}

static double percentile(const uint32_t * sorted, size_t n, double p) {
	size_t i = (size_t)(p / 100.0 * (double)(n - 1) + 0.5);
	return sorted[i < n ? i : n - 1] / 1000.0;
}

static int run_hog(int seconds) {
	uint64_t end = now_ns() + (uint64_t)seconds * 1000000000u;
	volatile uint64_t x = 0;
	while (now_ns() < end) {
		for (int i = 0; i < 100000; i++) {
			x += (uint64_t)i;
		}
	}
	return 0;
}

static int run_echo(void) {
	static csp_socket_t sock = {.opts = CSP_SO_CONN_LESS};
	if (csp_bind(&sock, PORT_ECHO) != CSP_ERR_NONE) {
		return 1;
	}
	printf("echo ready\n");
	fflush(stdout);
	while (1) {
		csp_packet_t * packet = csp_recvfrom(&sock, 10000);
		if (packet != NULL) {
			csp_sendto_reply(packet, packet, CSP_O_SAME);
		}
	}
	return 0;
}

static volatile sig_atomic_t stop_flood;
static long flood_rate; /* frames a second, 0 for as fast as it goes */

static void on_term(int sig) {
	(void)sig;
	stop_flood = 1;
}

static int run_flood(unsigned addr, unsigned dst, int size, int seconds, int gap_us, long rate, uint8_t prio) {
	uint64_t start = now_ns();
	uint64_t end = start + (uint64_t)seconds * 1000000000u;
	unsigned long sent = 0, nobuf = 0;
	signal(SIGTERM, on_term); /* so that the rate is reported when the test ends */
	while (now_ns() < end && !stop_flood) {
		csp_packet_t * packet = csp_buffer_get(0);
		if (packet == NULL) {
			nobuf++;
			usleep(100);
			continue;
		}
		memset(packet->data, 0x5a, (size_t)size);
		packet->length = (uint16_t)size;
		csp_sendto(prio, (uint16_t)dst, PORT_ECHO + 2, PORT_REPLY + 2, CSP_O_NONE, packet);
		sent++;
		if (gap_us > 0) {
			usleep((useconds_t)gap_us);
		}
		/* A fixed rate, so that two transports can be given the same load. */
		if (rate > 0) {
			/* Sleep until this frame's slot, so that the flood is frames
			 * a second and not also a busy CPU. */
			uint64_t slot = start + (uint64_t)((double)sent * 1e9 / (double)rate);
			struct timespec until = {.tv_sec = (time_t)(slot / 1000000000u), .tv_nsec = (long)(slot % 1000000000u)};
			while (!stop_flood && clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &until, NULL) == EINTR) {
			}
		}
	}
	double took = (double)(now_ns() - start) / 1e9;
	fprintf(stderr, "      flood from node %u: %lu frames handed to the transport in %.1f s, %.0f a second\n", addr, sent, took,
		   took > 0 ? (double)sent / took : 0.0);
	(void)nobuf;
	return 0;
}

static int run_ping(unsigned dst, long count, long warmup, int size, int gap_us, uint8_t prio, const char * csv,
					const char * label) {

	static csp_socket_t sock = {.opts = CSP_SO_CONN_LESS};
	if (csp_bind(&sock, PORT_REPLY) != CSP_ERR_NONE) {
		return 1;
	}

	uint32_t * sample = malloc((size_t)count * sizeof(*sample));
	if (sample == NULL) {
		return 1;
	}
	long got = 0, lost = 0, late = 0;
	int ever = 0, silent = 0;
	uint64_t started = 0;

	for (long i = -warmup; i < count; i++) {
		csp_packet_t * packet = csp_buffer_get(0);
		if (packet == NULL) {
			usleep(1000);
			i--;
			continue;
		}
		if (i == 0) {
			started = now_ns();
		}
		memset(packet->data, 0xa5, (size_t)size);
		memcpy(packet->data, &i, sizeof(i) < (size_t)size ? sizeof(i) : (size_t)size);
		packet->length = (uint16_t)size;

		uint64_t t0 = now_ns();
		csp_sendto(prio, (uint16_t)dst, PORT_ECHO, PORT_REPLY, CSP_O_NONE, packet);

		/* One deadline per request. A reply to an earlier request that we
		 * gave up on is counted as late, not as lost for good. */
		csp_packet_t * reply = NULL;
		long seq = -1;
		uint64_t t1;
		while (1) {
			t1 = now_ns();
			uint64_t waited_ms = (t1 - t0) / 1000000u;
			if (waited_ms >= TIMEOUT_MS) {
				reply = NULL;
				break;
			}
			reply = csp_recvfrom(&sock, (uint32_t)(TIMEOUT_MS - waited_ms));
			t1 = now_ns();
			if (reply == NULL) {
				break;
			}
			memcpy(&seq, reply->data, sizeof(seq) < reply->length ? sizeof(seq) : reply->length);
			csp_buffer_free(reply);
			if (seq == i || (size_t)size < sizeof(seq)) {
				break;
			}
			if (i >= 0 && seq >= 0) {
				late++;
			}
		}

		if (reply != NULL) {
			ever = 1;
		} else if (!ever && ++silent == 25) {
			/* Nothing is getting through at all. Each further try would
			 * cost another timeout and say the same. */
			count = silent;
			got = 0;
			break;
		}
		if (i < 0) {
			continue;
		}
		if (reply == NULL) {
			lost++;
			if (lost == 300) {
				/* Far too little is getting through. Report what there is. */
				count = i + 1;
				break;
			}
		} else {
			uint64_t d = t1 - t0;
			sample[got++] = d > 0xffffffffu ? 0xffffffffu : (uint32_t)d;
		}
		if (gap_us > 0) {
			usleep((useconds_t)gap_us);
		}
	}
	double elapsed = (double)(now_ns() - started) / 1e9;

	if (got == 0) {
		printf("%-22s %4d B  no reply to any of the first %ld round trips (200 ms each), gave up\n", label, size, count);
		if (csv != NULL) {
			FILE * f = fopen(csv, "a");
			if (f != NULL) {
				fprintf(f, "%s,%d,0,%ld,,,,,,,,0\n", label, size, count);
				fclose(f);
			}
		}
		return 1;
	}
	qsort(sample, (size_t)got, sizeof(*sample), compare_u32);
	double sum = 0;
	for (long i = 0; i < got; i++) {
		sum += sample[i];
	}
	size_t n = (size_t)got;
	if (lost > 0) {
		printf("%-22s %4d B  %ld of %ld round trips got no reply within %d ms%s; %ld of those replies came later. Times below are for the rest.\n",
			   label, size, lost, got + lost, TIMEOUT_MS, lost >= 300 ? " (stopped there)" : "", late);
	}
	printf("%-22s %4d B  n %-7ld lost %-5ld min %7.1f  p50 %7.1f  p90 %7.1f  p99 %7.1f  p99.9 %8.1f  max %9.1f  mean %7.1f us  %7.0f rt/s\n",
		   label, size, got, lost, sample[0] / 1000.0, percentile(sample, n, 50), percentile(sample, n, 90),
		   percentile(sample, n, 99), percentile(sample, n, 99.9), sample[n - 1] / 1000.0, sum / (double)n / 1000.0,
		   (double)got / elapsed);

	if (csv != NULL) {
		FILE * f = fopen(csv, "a");
		if (f != NULL) {
			fprintf(f, "%s,%d,%ld,%ld,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.0f\n", label, size, got, lost, sample[0] / 1000.0,
					percentile(sample, n, 50), percentile(sample, n, 90), percentile(sample, n, 99),
					percentile(sample, n, 99.9), sample[n - 1] / 1000.0, sum / (double)n / 1000.0, (double)got / elapsed);
			fclose(f);
		}
	}
	free(sample);
	return lost == 0 ? 0 : 3;
}

int main(int argc, char * argv[]) {

	const char * transport = "bus";
	const char * csv = NULL;
	const char * label = NULL;
	int addr = -1, dst = -1, size = 32, gap_us = 0, seconds = 5, thread_prio = 0, csp_prio = CSP_PRIO_NORM, route_inline = 0, opt;
	long count = 10000, warmup = 500;

	while ((opt = getopt(argc, argv, "t:a:d:n:s:w:i:o:T:P:c:l:Ihr:")) != -1) {
		switch (opt) {
			case 't': transport = optarg; break;
			case 'a': addr = atoi(optarg); break;
			case 'd': dst = atoi(optarg); break;
			case 'n': count = atol(optarg); break;
			case 's': size = atoi(optarg); break;
			case 'w': warmup = atol(optarg); break;
			case 'i': gap_us = atoi(optarg); break;
			case 'r': flood_rate = atol(optarg); break;
			case 'o': csv = optarg; break;
			case 'T': seconds = atoi(optarg); break;
			case 'P': thread_prio = atoi(optarg); break;
			case 'c': csp_prio = atoi(optarg); break;
			case 'l': label = optarg; break;
			case 'I': route_inline = 1; break;
			default:
				fprintf(stderr, "see the comment at the top of bench/cspbench.c\n");
				return 2;
		}
	}
	const char * mode = optind < argc ? argv[optind] : "";

	if (thread_prio > 0) {
		struct sched_param param = {.sched_priority = thread_prio};
		if (pthread_setschedparam(pthread_self(), SCHED_RR, &param) != 0) {
			fprintf(stderr, "cspbench: cannot run at priority %d\n", thread_prio);
			return 1;
		}
	}
	if (strcmp(mode, "hog") == 0) {
		return run_hog(seconds);
	}
	if (addr < 0 || size < 1 || size > CSP_BUFFER_SIZE || csp_prio < 0 || csp_prio > 3 || count < 1) {
		fprintf(stderr, "cspbench: need -a addr, 1 <= size <= %d, 0 <= -c <= 3\n", CSP_BUFFER_SIZE);
		return 2;
	}

	csp_conf.hostname = "cspbench";
	csp_init();

	csp_iface_t * iface = NULL;
	int ret = CSP_ERR_INVAL;
	if (strcmp(transport, "bus") == 0) {
#ifdef __QNX__
		ret = csp_qnxbus_open_and_add_interface(NULL, (uint16_t)addr, "bench", &iface);
#endif
	} else if (strcmp(transport, "zmqipc") == 0) {
#ifdef BENCH_HAVE_ZMQ
		ret = csp_zmqhub_init_w_endpoints((uint16_t)addr, "ipc:///tmp/cspbench-in", "ipc:///tmp/cspbench-out", 0, &iface);
#endif
	} else if (strcmp(transport, "zmq") == 0) {
#ifdef BENCH_HAVE_ZMQ
		ret = csp_zmqhub_init((uint16_t)addr, "localhost", 0, &iface);
#endif
	} else if (strncmp(transport, "udp:", 4) == 0) {
		static csp_iface_t udp;
		static csp_if_udp_conf_t conf = {.host = "127.0.0.1"};
		if (sscanf(transport, "udp:%d:%d", &conf.lport, &conf.rport) == 2) {
			udp.addr = (uint16_t)addr;
			csp_if_udp_init(&udp, &conf);
			iface = &udp;
			ret = CSP_ERR_NONE;
		}
	}
	if (ret != CSP_ERR_NONE || iface == NULL) {
		fprintf(stderr, "cspbench: cannot set up transport '%s' (%d)\n", transport, ret);
		return 1;
	}
	iface->addr = (uint16_t)addr;
	iface->netmask = (uint16_t)(csp_id_get_host_bits() - 4);
	iface->is_default = 1;

	pthread_t tid;
#ifdef __QNX__
	if (route_inline && csp_qnxbus_route_inline(iface, 1) != CSP_ERR_NONE) {
		fprintf(stderr, "cspbench: -I needs -t bus\n");
		return 2;
	}
#endif
	if (!route_inline) {
		pthread_create(&tid, NULL, task_router, NULL); /* inherits this thread's priority */
	}
	usleep(300000);                                 /* let a ZeroMQ subscription settle */

	if (strcmp(mode, "echo") == 0) {
		return run_echo();
	}
	if (dst < 0) {
		fprintf(stderr, "cspbench: need -d dst\n");
		return 2;
	}
	if (strcmp(mode, "flood") == 0) {
		return run_flood((unsigned)addr, (unsigned)dst, size, seconds, gap_us, flood_rate, (uint8_t)csp_prio);
	}
	if (strcmp(mode, "ping") == 0) {
		return run_ping((unsigned)dst, count, warmup, size, gap_us, (uint8_t)csp_prio, csv, label ? label : transport);
	}
	fprintf(stderr, "cspbench: mode is echo, ping, flood or hog\n");
	return 2;
}
