/*
 * satsup: starts the three demo subsystems and restarts any that dies.
 *
 *   satsup [-d restart-delay-ms] [directory holding the subsystem binary]
 *
 * The delay stands in for a subsystem's start-up time, so an outage is long
 * enough to see from the ground. With -d 0 a restart is immediate.
 */

#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

extern char ** environ;

static const char * const roles[] = {"eps", "adcs", "payload"};
#define NROLES (sizeof(roles) / sizeof(roles[0]))

static pid_t pids[NROLES];
static char binary[512];
static volatile sig_atomic_t stopping;

static void stamp(void) {
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	struct tm tm;
	localtime_r(&now.tv_sec, &tm);
	printf("%02d:%02d:%02d.%03ld  ", tm.tm_hour, tm.tm_min, tm.tm_sec, now.tv_nsec / 1000000);
}

static void start(size_t i) {
	char * argv[] = {binary, "-r", (char *)roles[i], NULL};
	int ret = posix_spawn(&pids[i], binary, NULL, NULL, argv, environ);
	stamp();
	if (ret != 0) {
		printf("cannot start %s: %s\n", roles[i], strerror(ret));
		pids[i] = -1;
	} else {
		printf("started %s, pid %d\n", roles[i], (int)pids[i]);
	}
	fflush(stdout);
}

static void on_term(int sig) {
	(void)sig;
	stopping = 1;
}

int main(int argc, char * argv[]) {

	int delay_ms = 2000, opt;
	while ((opt = getopt(argc, argv, "d:")) != -1) {
		if (opt == 'd') {
			delay_ms = atoi(optarg);
		} else {
			fprintf(stderr, "satsup [-d restart-delay-ms] [directory]\n");
			return 2;
		}
	}
	snprintf(binary, sizeof(binary), "%s/subsystem", optind < argc ? argv[optind] : ".");

	struct sigaction sa = {.sa_handler = on_term};
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);

	for (size_t i = 0; i < NROLES; i++) {
		start(i);
	}

	while (!stopping) {
		int status;
		pid_t pid = waitpid(-1, &status, 0);
		if (pid < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}
		for (size_t i = 0; i < NROLES; i++) {
			if (pids[i] != pid) {
				continue;
			}
			stamp();
			if (WIFSIGNALED(status)) {
				printf("%s (pid %d) died: %s. Restarting in %d ms\n", roles[i], (int)pid, strsignal(WTERMSIG(status)), delay_ms);
			} else {
				printf("%s (pid %d) exited with status %d. Restarting in %d ms\n", roles[i], (int)pid, WEXITSTATUS(status), delay_ms);
			}
			fflush(stdout);
			usleep((useconds_t)delay_ms * 1000);
			if (!stopping) {
				start(i);
			}
		}
	}

	for (size_t i = 0; i < NROLES; i++) {
		if (pids[i] > 0) {
			kill(pids[i], SIGTERM);
		}
	}
	return 0;
}
