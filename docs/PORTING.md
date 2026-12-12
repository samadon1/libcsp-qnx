# Porting notes: libcsp on QNX 8.0

libcsp is written against POSIX, and QNX is a POSIX system, so most of the library compiled untouched. This file lists what did not, in the order it came up. Each item names the patch or file that fixes it.

All of it was found by building with `qcc` from QNX SDP 8.0 and running on QNX 8.0.0 x86_64.

## 1. The build did not know QNX exists

Upstream's `CMakeLists.txt` accepts Linux, Cygwin, and the bare metal systems FreeRTOS and Zephyr. With `CMAKE_SYSTEM_NAME` set to `QNX` no architecture layer was selected and nothing useful was built.

Fix: treat QNX as a POSIX system and give it its own directory, `src/arch/qnx`, which reuses the POSIX queue, semaphore, clock and time sources unchanged and replaces only the system hooks. The upstream pull request places the same file under `src/arch/posix` instead, to match how upstream handles Cygwin. (`patches/0001`, `qnx/arch/CMakeLists.txt`)

## 2. The host's libraries leaked into the cross build

Upstream finds libzmq, libyaml, libsocketcan and check with pkg-config. When cross compiling on Linux, pkg-config happily reported the host's copies. The build then pulled in `/usr/include/x86_64-linux-gnu` and failed on glibc's `features.h`.

Fix: the toolchain files point pkg-config at the QNX side only, either the SDK or a staging directory given in `QNX_STAGE`. (`qnx/cmake/`)

Two related upstream assumptions showed up once the dependencies lived outside `/usr`:

- Libraries were linked by bare name (`${LIBZMQ_LIBRARIES}`), which only works when they sit on the default linker path. Now linked by full path (`${LIBZMQ_LINK_LIBRARIES}`).
- The unit tests never added check's include directory.

Both are fixed in `patches/0002`. They are not QNX specific and would affect any build with dependencies in a non default prefix.

## 3. No `<endian.h>`

Seventeen source files include `<endian.h>` for `htobe16()`, `be32toh()` and friends. QNX 8.0 has no such header. The same functions are declared in `<net/netbyte.h>`.

Fix: a one line `endian.h` in `qnx/arch/include` that includes `<net/netbyte.h>`, on the include path for QNX builds only. No upstream source file changes.

## 4. System hooks used Linux calls

`src/arch/posix/csp_system.c` uses `sysinfo()`, `reboot()` and `linux/reboot.h`. `qnx/arch/csp_system.c` replaces it:

- **Free memory.** On QNX the size of `/proc` is the free system RAM, so `stat("/proc")` is enough. Checked on the target against `pidin info`: 3853 MB from `stat` against 3844 MB reported a moment later.
- **Reboot.** `sysmgr_reboot()`. It needs the `PROCMGR_AID_REBOOT` ability. A node running as an ordinary user ignores CSP reboot requests, which was visible in the interop tests: the upstream client sends a reboot request every cycle and the QNX server, running as `qnxuser`, kept running.
- **Power off.** QNX has no libc call for this. The hook starts the `shutdown` utility with `-b`.

## 5. Serial speeds

`usart_posix.c` maps a baud rate to a `Bxxx` constant and lists rates up to 4,000,000. QNX defines the constants only up to `B115200`, so the file did not compile. On QNX `speed_t` is the rate itself, so the port passes the number straight through. That also means any speed the serial driver supports can be requested. (`patches/0003`)

## 6. Linux only drivers

- `eth_linux.c` (raw Ethernet through `AF_PACKET`) was compiled for every POSIX system. It is now built on Linux only.
- `can_socketcan.c` is only built when libsocketcan is found, which it never is on QNX.

The CAN and Ethernet framing layers above them (`csp_if_can.c`, `csp_if_eth.c`) are portable and are built. (`patches/0002`)

## 7. Sockets live in `libsocket`

The UDP interface needs `-lsocket` on QNX. (`patches/0002`)

## 8. Examples

- `pthread_timedjoin_np()` is a GNU name. QNX has the same function as `pthread_timedjoin()`.
- Two examples that need SocketCAN or ZeroMQ were built unconditionally. They are now built only when the library is present.
- `simple-sfp-send-recv` passed `argv[1]` to `fopen()` without checking `argc`. glibc tolerates the null pointer and prints an error. QNX's C library does not, and the program crashed. It now prints a usage line.

All in `patches/0004`. The last two are upstream bugs that Linux hides.

## 9. Dependencies

- **check** and **libyaml** build with the recipes in `qnx-ports/build-files`. The libyaml recipe installs no pkg-config file, so `scripts/build-deps.sh` writes one.
- **libzmq 4.3.5.** The recipe in upstream libzmq (`build_qnx`) links `libbsd`, which QNX 8.0 does not have. Building directly with CMake works with `-DWITH_LIBBSD=OFF`, `-D_QNX_SOURCE` (libzmq compiles as strict C++11, which hides `sockaddr_in6`, `clock_gettime()` and recursive mutexes on QNX) and `-lsocket`. It falls back to `poll()` since QNX has neither epoll nor kqueue.

## What was not needed

The POSIX threads, semaphores, condition variable queue, monotonic clock and `nanosleep` code all worked on QNX without changes, and the 18 upstream unit checks passed the first time they ran.
