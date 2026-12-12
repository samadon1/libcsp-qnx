/* Steps 4 and 5: let blocked readers go, and notice when a client leaves. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#define MSG_MAX     256
#define MAX_WAITERS 16

static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t io_funcs;
static iofunc_attr_t attr;

/* Clients that are blocked in read(), waiting for the next message. */
static struct waiter {
	rcvid_t rcvid;   /* 0 = slot free */
	size_t max;      /* size of the client's buffer */
	int scoid;       /* which client: its connection to us ... */
	int coid;        /* ... and its file descriptor */
	pid_t pid;
} waiters[MAX_WAITERS];

static int io_read(resmgr_context_t * ctp, io_read_t * msg, iofunc_ocb_t * ocb) {

	int status = iofunc_read_verify(ctp, msg, ocb, NULL);
	if (status != EOK) {
		return status;
	}

	for (int i = 0; i < MAX_WAITERS; i++) {
		if (waiters[i].rcvid == 0) {
			/* Remember who is waiting and do NOT reply. The client stays
			 * blocked in read() until some later MsgReply(). */
			waiters[i].rcvid = ctp->rcvid;
			waiters[i].max = _IO_READ_GET_NBYTES(msg);
			waiters[i].scoid = ctp->info.scoid;
			waiters[i].coid = ctp->info.coid;
			waiters[i].pid = ctp->info.pid;
			return _RESMGR_NOREPLY;
		}
	}
	return EAGAIN;   /* too many readers */
}

static int io_write(resmgr_context_t * ctp, io_write_t * msg, iofunc_ocb_t * ocb) {

	int status = iofunc_write_verify(ctp, msg, ocb, NULL);
	if (status != EOK) {
		return status;
	}

	size_t len = _IO_WRITE_GET_NBYTES(msg);
	if (len > MSG_MAX) {
		return EMSGSIZE;
	}

	char text[MSG_MAX];
	if (resmgr_msgget(ctp, text, len, sizeof(msg->i)) != (ssize_t)len) {
		return EIO;
	}

	/* Finish the read() of everyone who is waiting. */
	int delivered = 0;
	for (int i = 0; i < MAX_WAITERS; i++) {
		if (waiters[i].rcvid != 0) {
			size_t n = len < waiters[i].max ? len : waiters[i].max;
			MsgReply(waiters[i].rcvid, (long)n, text, n);   /* n is what read() returns */
			waiters[i].rcvid = 0;
			delivered++;
		}
	}
	printf("mbus: pid %d wrote %zu bytes, delivered to %d reader(s)\n", (int)ctp->info.pid, len, delivered);
	fflush(stdout);

	_IO_SET_WRITE_NBYTES(ctp, len);
	return _RESMGR_NPARTS(0);
}

/* Step 4. A blocked client got a signal, or is being killed. The kernel will
 * not let it go until we answer, so find its read() and fail it. */
static int io_unblock(resmgr_context_t * ctp, io_pulse_t * msg, iofunc_ocb_t * ocb) {

	int status = iofunc_unblock_default(ctp, msg, ocb);
	if (status != _RESMGR_DEFAULT) {
		return status;
	}

	for (int i = 0; i < MAX_WAITERS; i++) {
		if (waiters[i].rcvid != 0 && waiters[i].scoid == ctp->info.scoid && waiters[i].coid == ctp->info.coid) {
			printf("mbus: pid %d interrupted while waiting, releasing it\n", (int)waiters[i].pid);
			fflush(stdout);
			MsgError(waiters[i].rcvid, EINTR);   /* its read() returns -1, errno EINTR */
			waiters[i].rcvid = 0;
		}
	}
	return _RESMGR_NOREPLY;
}

/* Step 5. The last descriptor of an open() was closed. This also runs when
 * the client dies: the kernel closes a dead process's descriptors for it. */
static int io_close_ocb(resmgr_context_t * ctp, void * reserved, iofunc_ocb_t * ocb) {
	printf("mbus: pid %d closed its connection\n", (int)ctp->info.pid);
	fflush(stdout);
	return iofunc_close_ocb_default(ctp, reserved, ocb);
}

int main(void) {

	dispatch_t * dpp = dispatch_create();
	if (dpp == NULL) {
		perror("dispatch_create");
		return EXIT_FAILURE;
	}

	iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
	io_funcs.read = io_read;
	io_funcs.write = io_write;
	io_funcs.unblock = io_unblock;
	io_funcs.close_ocb = io_close_ocb;
	iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);

	resmgr_attr_t resmgr_attr = {.nparts_max = 1, .msg_max_size = 2048};
	if (resmgr_attach(dpp, &resmgr_attr, "/dev/mbus", _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr) == -1) {
		fprintf(stderr, "resmgr_attach: %s (are you root?)\n", strerror(errno));
		return EXIT_FAILURE;
	}

	printf("mbus: /dev/mbus is ready\n");
	fflush(stdout);

	dispatch_context_t * ctp = dispatch_context_alloc(dpp);
	while (1) {
		ctp = dispatch_block(ctp);
		dispatch_handler(ctp);
	}
}
