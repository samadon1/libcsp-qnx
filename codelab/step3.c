/* Step 3: read() that blocks until somebody writes. Has a bug: see step 4. */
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

int main(void) {

	dispatch_t * dpp = dispatch_create();
	if (dpp == NULL) {
		perror("dispatch_create");
		return EXIT_FAILURE;
	}

	iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
	io_funcs.read = io_read;
	io_funcs.write = io_write;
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
