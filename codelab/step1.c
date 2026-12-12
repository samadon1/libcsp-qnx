/* Step 1: put a name in the path space. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>

static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t io_funcs;
static iofunc_attr_t attr;

int main(void) {

	dispatch_t * dpp = dispatch_create();
	if (dpp == NULL) {
		perror("dispatch_create");
		return EXIT_FAILURE;
	}

	/* Start from handlers that already behave like a well mannered device. */
	iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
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
		ctp = dispatch_block(ctp);   /* wait for a message from any client */
		dispatch_handler(ctp);       /* call the handler for it */
	}
}
