# Codelab: a message bus in a QNX resource manager

**What you will build:** `/dev/mbus`, a device where `cat /dev/mbus` waits for messages and `echo hello > /dev/mbus` sends one to everybody waiting. About 140 lines of C.

**What you will learn:** the four things that make a QNX resource manager more than a file:

1. how a process puts a name in the path space,
2. how the server knows *who* is talking to it without being told,
3. how to make `read()` block until there is something to return,
4. what you owe a client that is blocked on you, and how the server learns that a client has died.

Step 3 has a bug that almost everyone writes the first time. You will see it happen, then fix it in step 4.

**Time:** 30 to 45 minutes. **Level:** you can read C and have used `open`, `read` and `write`.

The output shown below comes from running these programs on QNX 8.0.0 x86_64 (the QNX Everywhere quick start image under QEMU). The finished code for each step is in this folder: `step1.c`, `step2.c`, `step3.c`, `mbus.c`.

## Before you start

You need:

- QNX SDP 8.0 on a Linux host. It is free for non-commercial use through [QNX Everywhere](https://www.qnx.com/getqnx).
- A QNX 8.0 target you can reach with `ssh`. The QEMU quick start image is fine; "Run on a target" in the top level README says how to start it. The examples use the user `qnxuser`, who has `sudo` on that image.

Build all four programs on the host and copy them over:

```sh
source ~/qnx800/qnxsdp-env.sh
cd codelab
./build.sh                         # or: ./build.sh aarch64le
scp step1 step2 step3 mbus qnxuser@<target-ip>:
```

`build.sh` is one line per program: `qcc -Vgcc_ntox86_64 -Wall -Wextra -o step1 step1.c`.

Open two terminals on the target. Call them **server** and **client**.

## The idea in one paragraph

On QNX, `open`, `read`, `write` and the rest are not system calls into a big kernel. The C library turns each one into a **message** and sends it to whichever process owns that path. That process is a *resource manager*. The kernel only carries the message there and the reply back. So a device driver, a file system and the thing you are about to write are all the same kind of program: an ordinary process in a loop, receiving messages and replying.

A client that has sent a message is blocked until the server replies. Hold on to that sentence. Steps 3 and 4 are built on it.

## Step 1: put a name in the path space

Open `step1.c`. The whole program is this:

```c
dispatch_t * dpp = dispatch_create();

iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);

resmgr_attr_t resmgr_attr = {.nparts_max = 1, .msg_max_size = 2048};
resmgr_attach(dpp, &resmgr_attr, "/dev/mbus", _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr);

dispatch_context_t * ctp = dispatch_context_alloc(dpp);
while (1) {
	ctp = dispatch_block(ctp);   /* wait for a message from any client */
	dispatch_handler(ctp);       /* call the handler for it */
}
```

Three pieces:

- `iofunc_func_init()` fills two tables with default handlers, one for messages that carry a path (`open`) and one for messages on an open file (`read`, `write`, `stat`, `close` and so on). The defaults already behave like a polite, empty device.
- `iofunc_attr_init()` describes the "file": a character device with mode 0666.
- `resmgr_attach()` asks the process manager to send every message for `/dev/mbus` to us.

Then the loop: block for a message, handle it, repeat.

**Server terminal:**

```
$ sudo ./step1
mbus: /dev/mbus is ready
```

It needs `sudo` because adding names to the path space is a privilege (`PROCMGR_AID_PATHSPACE`), which root has.

**Client terminal:**

```
$ ls -l /dev/mbus
crw-rw-rw-  1 root root 0,   1 2026-12-12 14:01 /dev/mbus
$ echo hello > /dev/mbus
$ cat /dev/mbus
$
```

`ls` works because the default handlers answer `stat`. `echo` succeeds and the text goes nowhere. `cat` gets end of file at once. You have a device that does nothing, correctly.

Stop the server with Ctrl-C and run `ls /dev/mbus` again: *No such file or directory*. The name lives exactly as long as the process behind it.

## Step 2: handle `write()` and see who is writing

`step2.c` replaces one entry in the table:

```c
io_funcs.write = io_write;
```

and adds the handler:

```c
static int io_write(resmgr_context_t * ctp, io_write_t * msg, iofunc_ocb_t * ocb) {

	int status = iofunc_write_verify(ctp, msg, ocb, NULL);   /* opened for writing? */
	if (status != EOK) {
		return status;
	}

	size_t len = _IO_WRITE_GET_NBYTES(msg);
	if (len > MSG_MAX) {
		return EMSGSIZE;
	}

	char text[MSG_MAX + 1];
	if (resmgr_msgget(ctp, text, len, sizeof(msg->i)) != (ssize_t)len) {
		return EIO;
	}
	text[len] = '\0';

	printf("mbus: pid %d wrote %zu bytes: %s", (int)ctp->info.pid, len, text);

	_IO_SET_WRITE_NBYTES(ctp, len);   /* what write() returns to the client */
	return _RESMGR_NPARTS(0);
}
```

Things to notice:

- A handler returns an `errno` value to fail the call, or `_RESMGR_NPARTS(n)` to reply with success. The library sends the reply for you.
- The client's message is a small header (`msg->i`) followed by the bytes. `resmgr_msgget()` copies the bytes out, starting just after the header.
- **`ctp->info.pid` was filled in by the kernel.** The client did not send it and cannot fake it. The same structure has the client's node, channel and connection ids.

**Server:** `sudo ./step2`

**Client:**

```
$ echo "my shell is pid $$"
my shell is pid 21651481
$ echo hello > /dev/mbus
$ echo second message > /dev/mbus
```

**Server prints:**

```
mbus: pid 21651481 wrote 6 bytes: hello
mbus: pid 21651481 wrote 15 bytes: second message
```

This is the property a socket does not give you for free. Every message arrives with the sender's identity attached by the kernel. A server can decide what each client may do without any login step.

## Step 3: make `read()` wait

Now the bus part: a reader should sleep until somebody writes.

Remember: a client is blocked until the server replies. So to make `read()` wait, **do not reply**. Write down who is waiting and reply later.

`step3.c` keeps a small table of waiting clients:

```c
static struct waiter {
	rcvid_t rcvid;   /* 0 = slot free */
	size_t max;      /* size of the client's buffer */
} waiters[MAX_WAITERS];
```

The `rcvid` (receive id) is the handle for one received message. It is what you reply to.

```c
static int io_read(resmgr_context_t * ctp, io_read_t * msg, iofunc_ocb_t * ocb) {
	...
	for (int i = 0; i < MAX_WAITERS; i++) {
		if (waiters[i].rcvid == 0) {
			waiters[i].rcvid = ctp->rcvid;
			waiters[i].max = _IO_READ_GET_NBYTES(msg);
			return _RESMGR_NOREPLY;       /* leave the client blocked */
		}
	}
	return EAGAIN;
}
```

`_RESMGR_NOREPLY` tells the library "I will answer this one myself, later". The server goes back to its loop and serves other clients. The reader stays asleep in the kernel, costing nothing.

The write handler finishes the job:

```c
for (int i = 0; i < MAX_WAITERS; i++) {
	if (waiters[i].rcvid != 0) {
		size_t n = len < waiters[i].max ? len : waiters[i].max;
		MsgReply(waiters[i].rcvid, (long)n, text, n);   /* n is what read() returns */
		waiters[i].rcvid = 0;
	}
}
```

`MsgReply()` copies the bytes straight into the reader's buffer and wakes it. The second argument becomes the return value of its `read()`.

**Server:** `sudo ./step3`

**Client:**

```
$ cat /dev/mbus &
$ echo hello > /dev/mbus
hello
$ echo again > /dev/mbus
again
```

**Server prints:**

```
mbus: pid 21651481 wrote 6 bytes, delivered to 1 reader(s)
mbus: pid 21651481 wrote 6 bytes, delivered to 1 reader(s)
```

It works. `cat` prints each message and goes back to waiting, because after each `read()` returns it calls `read()` again.

### Now break it

Look at the reader:

```
$ pidin -p cat
     pid tid name               prio STATE       Blocked
21823519   1 proc/boot/cat       10r REPLY       21815326
```

`REPLY 21815326` means: blocked, waiting for a reply from process 21815326. That is our server.

Kill it:

```
$ kill 21823519
$ pidin -p cat
21823519   1 proc/boot/cat       10r REPLY       21815326
$ kill -9 21823519
$ pidin -p cat
21823519   1 proc/boot/cat       10r REPLY       21815326
```

**Still there. Even after `kill -9`.**

This is not a kernel bug. It is a promise the kernel keeps for servers. A server may be halfway through an operation for that client, so the kernel does not tear the client away. It sends the server a small notice, an *unblock pulse*, that says "your client wants out", and then waits for the server to reply. The default handler knows nothing about the readers we parked, so nobody replies. So the client waits forever, or until the server exits.

Stop the server (Ctrl-C). The `cat` finally dies.

If you take one thing from this codelab: **the moment you return `_RESMGR_NOREPLY`, you owe that client an unblock handler.**

## Step 4: let blocked clients go

`mbus.c` adds the handler. First the table remembers a little more about each waiter, so we can find it again:

```c
waiters[i].scoid = ctp->info.scoid;   /* which client: its connection to us ... */
waiters[i].coid = ctp->info.coid;     /* ... and its file descriptor */
waiters[i].pid = ctp->info.pid;
```

Then:

```c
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
```

and `io_funcs.unblock = io_unblock;` in `main()`.

`MsgError()` is a reply that makes the client's call fail with the given `errno`. The client's `read()` returns, the pending signal is delivered, and the process ends.

Because the server handles one message at a time, there is no race between this handler and `io_write`: either the write already replied and cleared the slot, or we clear it here.

## Step 5: know when a client is gone

One more handler, also in `mbus.c`:

```c
static int io_close_ocb(resmgr_context_t * ctp, void * reserved, iofunc_ocb_t * ocb) {
	printf("mbus: pid %d closed its connection\n", (int)ctp->info.pid);
	return iofunc_close_ocb_default(ctp, reserved, ocb);
}
```

It runs when the last descriptor from an `open()` is closed. The useful part: when a process dies, for any reason, the kernel closes its descriptors, so **this handler is also your death notice**. No heartbeat, no timeout. If your server keeps anything per client, this is where you release it.

**Server:** `sudo ./mbus`

**Client:** start two readers, send one message, then kill both readers, one gently and one not:

```
$ cat /dev/mbus > r1.out &
$ cat /dev/mbus > r2.out &
$ echo hello > /dev/mbus
$ cat r1.out r2.out
hello
hello
$ kill 22163487
$ kill -9 22171680
$ pidin -p cat
     pid tid name               prio STATE       Blocked
$ echo nobody > /dev/mbus
```

**Server prints:**

```
mbus: /dev/mbus is ready
mbus: pid 22134809 wrote 6 bytes, delivered to 2 reader(s)
mbus: pid 22134809 closed its connection
mbus: pid 22163487 interrupted while waiting, releasing it
mbus: pid 22163487 closed its connection
mbus: pid 22171680 interrupted while waiting, releasing it
mbus: pid 22171680 closed its connection
mbus: pid 22134809 wrote 7 bytes, delivered to 0 reader(s)
mbus: pid 22134809 closed its connection
```

Read it line by line. One write woke two readers. Each `echo` is an open, a write and a close, and the server saw the close. Each killed reader was released (step 4) and then its connection was closed by the kernel (step 5), `kill -9` included.

## What you have, and what it is missing

In about 140 lines you have a server that is found by name, knows each sender's identity, blocks readers at no cost, releases them when asked, and is told when they die. Those are the parts that are hard to get right over sockets.

It is still a toy:

- A reader only gets messages that arrive while it is blocked in `read()`. Anything written in between is missed. A real bus keeps a queue per reader.
- Per-reader state is found by searching a table. The framework lets you extend the per-open structure (the OCB) and hang your state there.
- It runs as root for its whole life. A real server registers its name and then drops to an ordinary user.
- It has no `devctl()` commands, so everything has to fit `read` and `write`.

All four are done in `cspd`, the CSP router in this repository, which is this codelab grown up: [`cspd/src/cspd.c`](../cspd/src/cspd.c), with the design in [`docs/CSPD.md`](../docs/CSPD.md). Reading it after this codelab is a good next step. Look for `ocb_calloc`, `io_devctl`, the per-node frame queue in `node_deliver`, and the `-U` option.

## Reference

| You want to | Use |
|---|---|
| Register a path | `resmgr_attach()` (or `secpol_resmgr_attach()` under a security policy) |
| Start from sane handlers | `iofunc_func_init()`, `iofunc_attr_init()` |
| Fail a call | return an `errno` value from the handler |
| Reply with data | fill `ctp->iov`, return `_RESMGR_NPARTS(n)` |
| Reply later | return `_RESMGR_NOREPLY`, keep `ctp->rcvid`, call `MsgReply()` or `MsgError()` |
| Read the client's data | `resmgr_msgget()` |
| Know the sender | `ctp->info.pid`, `.scoid`, `.coid` |
| Release a signalled client | `io_funcs.unblock` |
| Learn that a client left or died | `io_funcs.close_ocb` |
| See what a process is blocked on | `pidin -p <name>` |
