/* Step 2: handle write(), and see who is writing. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>

#define MSG_MAX 256

static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t io_funcs;
static iofunc_attr_t attr;

static int io_write(resmgr_context_t * ctp, io_write_t * msg, iofunc_ocb_t * ocb) {

	/* Was the file opened for writing? */
	int status = iofunc_write_verify(ctp, msg, ocb, NULL);
	if (status != EOK) {
		return status;
	}

	size_t len = _IO_WRITE_GET_NBYTES(msg);
	if (len > MSG_MAX) {
		return EMSGSIZE;
	}

	/* The data follows the write header in the client's message. */
	char text[MSG_MAX + 1];
	if (resmgr_msgget(ctp, text, len, sizeof(msg->i)) != (ssize_t)len) {
		return EIO;
	}
	text[len] = '\0';

	/* ctp->info was filled in by the kernel, not by the client. */
	printf("mbus: pid %d wrote %zu bytes: %s", (int)ctp->info.pid, len, text);
	fflush(stdout);

	_IO_SET_WRITE_NBYTES(ctp, len);   /* what write() returns to the client */
	return _RESMGR_NPARTS(0);
}

int main(void) {

	dispatch_t * dpp = dispatch_create();
	if (dpp == NULL) {
		perror("dispatch_create");
		return EXIT_FAILURE;
	}

	iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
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
