# libcsp-qnx

A port of [libcsp](https://github.com/libcsp/libcsp), the CubeSat Space Protocol library, to QNX 8.0.

CSP is the small network protocol that many CubeSats use to connect their onboard subsystems (power, attitude control, radio, payload) to each other and to the ground. Upstream runs on Linux, FreeRTOS and Zephyr. This repository adds QNX.

QNX is used for flight computers, and CSP is what the rest of a CubeSat speaks. Before this, libcsp did not build for QNX.

It does not stop at making it compile. On QNX the bus between processes on one computer becomes a resource manager, `cspd`, and that gives things libcsp's own local transports do not have: addresses a process cannot forge, priority that holds under load, a router that cannot be used to read memory or reboot the machine, a live tap, and a round trip about ten times quicker than through libcsp's ZeroMQ hub (162 against 1,607 microseconds at the median on four emulated CPUs, hub at default settings). All of it was measured on a QEMU guest, not flight hardware, and the logs are in `results/`. None of this is a claim about libcsp on a real bus such as CAN. It is about joining processes on one QNX computer.

**Check it in three commands** (QNX SDP 8.0 host, QNX 8.0 target with SSH):

```
./build.sh
scripts/run-on-target.sh qnxuser@<target-ip>                        # upstream unit tests and examples
scripts/test-cspd.sh qnxuser@<target-ip> x86_64 <linux-libcsp-build>  # 27 router checks, then 55 attack checks
```

**Where the QNX specific work is:** `cspd/src/cspd.c` (the resource manager), `policy/cspd.secpol`, and the table under "How this uses QNX". **Tutorial:** `codelab/`.

Started 12 December 2026 for the QNX Global Hackathon (Open-Source Contribution & Ports).

## Status

Tested on QNX 8.0.0 x86_64 (the QNX Everywhere quick start image under QEMU with KVM), built with `qcc` (GCC 12.2.0) from QNX SDP 8.0 on an Ubuntu 24.04 host.

| What | Result on QNX 8.0 x86_64 | Log |
|---|---|---|
| Upstream unit tests | 18 checks, 0 failures, 0 errors (same as Linux) | `results/qnx-x86_64/csp_tests.log` |
| Loopback server and client | 24 packets, pings answered, exit 0 | `results/qnx-x86_64/csp_server_client.log` |
| Large transfers with RDP and CRC | completed, exit 0 | `results/qnx-x86_64/csp_sfp_server_client.log` |
| File transfer sample | output file identical to input | `results/qnx-x86_64/simple-sfp-send-recv.log` |
| Linux client to QNX server, UDP | 34 of 34 pings, 34 packets | `results/qnx-x86_64/interop/udp-*` |
| QNX client to Linux server, UDP | 35 of 35 pings, 35 packets | `results/qnx-x86_64/interop/udp-*` |
| Linux client to QNX server, ZeroMQ | 32 of 32 pings, 32 packets | `results/qnx-x86_64/interop/zmq-*` |
| `cspd` router: 27 checks on the target | 27 passed, 0 failed | `results/qnx-x86_64/cspd-test.log` |
| `cspd` under attack: floods, 100,000 random operations, forged frames, memory and reboot requests | 55 passed, 0 failed, memory use unchanged | `results/qnx-x86_64/cspd-stress.log` |
| Ten minutes of the same abuse without a pause, with a priority ceiling and the reply check on: churn, floods, random operations, injected replies, management requests | 440 rounds, 22,000 of 22,000 pings between two honest nodes answered, 364,403 injected frames refused, memory use unchanged | `results/qnx-x86_64/cspd-soak.log` |
| `cspd` on a target that enforces a QNX security policy: fake router refused, unlisted programs cannot connect, router holds no abilities | 11 passed, 0 failed | `results/qnx-x86_64/cspd-secpol.log` |
| Round trip between two processes, one CPU: `cspd`, UDP loopback, ZeroMQ hub | median 21 / 195 / 1,522 microseconds | `results/qnx-x86_64/bench/bench.log` |
| The same with the CPU kept busy by lower priority work | `cspd` unchanged (20.8), UDP 357, ZeroMQ hub delivers nothing until its broker is raised by hand, then 3,918 | `results/qnx-x86_64/bench/bench.log` |
| One stock "read memory" request sent to a stock libcsp node on the ZeroMQ hub, and to the same node behind `cspd` with one rule | on the hub the node crashes; behind `cspd` it keeps running and the attempt is logged | `results/qnx-x86_64/trustcheck.log` |
| One node asks another for its free memory 200 times while a third sends answers of its own | on the hub 200 false answers believed and 0 true ones; behind `cspd -S 16` 200 true answers and 0 false | `results/qnx-x86_64/trustcheck.log` |
| Linux ground station to processes behind `cspd` | every ping answered for the router and both nodes | `results/qnx-x86_64/cspd-ground.log` |
| Demo: three subsystem processes, supervisor, Linux ground station, five faults | ran to the end, transcript saved | `results/qnx-x86_64/demo.log` |

The Linux side of every interop test is upstream libcsp, unmodified.

Enabled on QNX: the core stack (routing, RDP, SFP, CMP, HMAC, CRC32, promiscuous mode), the loopback, UDP, KISS, ZeroMQ, CAN framing and Ethernet framing interfaces, the serial (KISS) driver, and YAML configuration.

Known limits:

- **aarch64le builds but has not been run.** There is no ARM QNX target in this setup. The library, unit tests, examples, `cspd` and the tools compile and link for it (`results/qnx-aarch64le/build.txt`).
- **No CAN or raw Ethernet driver.** Upstream's drivers for those are Linux only (SocketCAN, `AF_PACKET`). The protocol layers above them are built, so a QNX driver only has to supply frames.
- **The serial driver compiles but was not exercised.** The emulator had no second serial port wired up.
- **The security policy run used a second image.** The quick start image loads no policy. The policy test ran on an image built with `mkqnximage --secpol=secure` from a policy QNX's generator wrote; `policy/cspd.secpol` is the part of it that concerns `cspd`.
- **The demo subsystems are simulated.** Their telemetry values are made up. The processes, the bus, the faults and the recovery are real.

## Build

You need QNX SDP 8.0 on a Linux x86_64 host (free for non-commercial use through [QNX Everywhere](https://www.qnx.com/getqnx)), plus `git`, `cmake` 3.20 or newer, `ninja`, `make` and `pkg-config`.

```sh
source ~/qnx800/qnxsdp-env.sh
git clone https://github.com/samadon1/libcsp-qnx && cd libcsp-qnx
./build.sh                    # x86_64
./build.sh x86_64 aarch64le   # both
```

`build.sh` fetches upstream at the pinned commit, applies `patches/`, adds the sources in `qnx/arch`, builds check, libyaml and libzmq for QNX into `build/stage`, and builds libcsp. A first run takes about a minute on eight cores. Output is in `build/qnx-<arch>/` (`libcsp.a`, `unittests/csp_tests`, `examples/`, `samples/`) and `build/cspd-<arch>/` (`cspd`, `cspnode`, `busprobe`, `csptap`, `busstress`, `libcsp_qnxbus.a`).

`CSP_NO_DEPS=1 ./build.sh` skips the three dependencies: no unit tests, ZeroMQ, YAML or benchmark, but the core library, examples and `cspd` are built.

## Run on a target

Any QNX 8.0 target with SSH works. With the QNX Everywhere QEMU quick start image:

```sh
cd ~/qnx800/images/qemu && ./unpack_qemu_image.sh && cd qemu
mkqnximage --run
```

`mkqnximage --run` opens a graphical window. On a machine with no display, let it set up the network bridge once, then start the same image without a window:

```sh
scripts/qemu-headless.sh
```

Then, with your SSH key installed for `qnxuser` on the target:

```sh
scripts/run-on-target.sh qnxuser@<target-ip>
```

This copies the build to the target, runs the unit tests and loopback examples there, and writes one log per program to `results/qnx-x86_64/`.

To talk to a Linux machine, build upstream libcsp on Linux as usual and run, for example:

```sh
# on QNX                                   # on Linux
./csp_server -u <linux-ip> -a 1            ./csp_client -u <qnx-ip> -a 2 -C 1
```

## cspd: the CSP bus as a QNX resource manager

On Linux, libcsp is usually one process, or several processes glued together with a ZeroMQ proxy. `cspd` is the QNX way to do it. It is a resource manager that owns the bus, and every subsystem is a separate process that reaches the bus through it:

```
/dev/csp/bus     open it, claim an address, then read() and write() CSP frames
/dev/csp/tap     read() every frame that crosses the bus, without being a node
/dev/csp/nodes   who is attached: address, name, pid, counters
/dev/csp/stats   interface and router counters
```

A node uses the normal libcsp API. One call replaces the usual interface setup:

```c
csp_init();
csp_qnxbus_open_and_add_interface(NULL, 17, "power", NULL);
```

What the QNX design gives processes on one machine that libcsp's ZeroMQ proxy does not:

- **A process cannot pretend to be another node.** The kernel tells `cspd` which process each message came from, so a frame whose source address is not the sender's own is refused with `EPERM` and logged. An address can be reserved for one user, and one process cannot take them all.
- **A dead process leaves the bus at once.** However a process dies, the kernel closes its connection, `cspd` gets the close, and the address is free again. No timeouts, no heartbeats.
- **Priority works, end to end.** While `cspd` switches a frame it runs at the sender's priority, by the kernel's own rule. Busy lower priority work cannot hold up an urgent frame, and no one has to tune the router. In the same test the ZeroMQ hub's broker, left at its default priority, never runs; raised by hand it works at 3.9 ms a round trip. Queues are ordered by the CSP priority field, so a critical frame goes ahead of a flood of routine ones.
- **It is fast.** A round trip between two processes takes 21 microseconds at the median on one emulated CPU, against 195 for UDP loopback and 1,522 for the ZeroMQ hub at default settings (702 over local sockets). Emulator numbers; `docs/BENCHMARKS.md` has the method.
- **The router cannot be turned against the system.** libcsp's stock service handler will read and write memory, change routes and reboot for any node that can reach it, which fits a bus where every node is trusted. `cspd` answers ping, ident, interface counters, uptime, free memory and free buffers, and nothing else. It needs root only to register `/dev/csp`, then drops to an ordinary user (`-U uid:gid`).
- **It holds no privilege.** Once its paths are registered `cspd` gives up its user, its security type and every QNX ability, and locks that. Under a security policy only the router's type may register `/dev/csp`, and only the node and tap types may connect to it. The policy was written by QNX's generator, with one edit by hand that takes abilities away, and tested enforced.
- **A node cannot answer for another.** libcsp matches a reply to a request by port alone, so on its hub a third node's answer is believed. With `-S`, `cspd` delivers a reply only if the receiver asked that sender. `docs/CSPD.md` has the limits.
- **A firewall for the bus.** `-D 19:17:11` forbids the process at address 19 from sending to port 11 of address 17. It means something here because 19 cannot pretend to be anyone else.
- **You can watch the bus without touching it.** `csptap` reads `/dev/csp/tap` and prints every frame. Who may do that is a file permission.
- **Nodes survive a router restart.** They notice the bus is gone and rejoin with the same address when it is back.
- **It is an ordinary file.** `poll()`, `select()`, `cat /dev/csp/nodes`, `slog2info`.

Frames between local nodes are switched inside `cspd`. Anything else goes to libcsp's own router inside `cspd`, which owns the links that leave the machine, so a ground station running stock libcsp on Linux can reach every process.

Try it on a target (as a user with `sudo`):

```sh
sudo ./cspd -U $(id -u):$(id -g) -u <ground-station-ip> &
./cspnode -a 17 -n power &
./cspnode -a 18 -n payload &
cat /dev/csp/nodes
./cspnode -a 19 -p 17            # ping node 17 from a third process
```

`scripts/test-cspd.sh qnxuser@<target-ip> x86_64 <linux-libcsp-build>` runs 27 checks of normal behaviour, including killing a node with `kill -9` and restarting the router under live nodes, then 55 checks that try to break it (`<linux-libcsp-build>` is a plain Linux build of upstream libcsp at the pinned commit, with `examples/csp_client` in it): floods, address grabbing, forged frames, inherited descriptors, 100,000 random operations, frames injected into another node's open requests, and the memory, route and reboot requests a stock libcsp node would obey. `cspd/test/soak-test.sh <seconds>` on the target keeps the abuse going for as long as it is told to.

`docs/CSPD.md` describes the design and what it defends against. `docs/BENCHMARKS.md` has the measurements and how to repeat them.

## Demo: a small satellite bus that survives its own faults

`demo/` puts the pieces together. On QNX: `cspd`, a supervisor, and three subsystem processes (power, attitude control, payload). On Linux: `gs`, a ground station built on upstream libcsp with no changes, talking CSP over UDP.

```sh
./build.sh x86_64 && scripts/build-ground.sh
demo/run-demo.sh qnxuser@<target-ip>
```

The script runs these steps and prints a transcript (a saved one is in `results/qnx-x86_64/demo.log`):

1. Start the bus. `/dev/csp/nodes` lists three processes.
2. The ground station scans and finds the router and all three subsystems by name.
3. Telemetry is read and commands are sent to each subsystem.
4. **The ground sends the payload a command that makes it dereference a null pointer.** The payload stops answering. Power and attitude control keep answering without a gap. The supervisor restarts the payload and it rejoins with the same address.
5. **`kill -9` on the power subsystem**, using the pid that `/dev/csp/nodes` reports. Same result.
6. **A process claims address 20 and sends a frame marked as coming from 17.** `cspd` refuses it and logs it.
7. **A hostile process asks the router to read memory, write memory, change a route and reboot**, while `csptap` watches. No reply, and the refusals are counted.
8. **The router is killed and restarted** under the running subsystems. They rejoin on their own.
9. With the supervisor's restart delay set to zero, the ground station measures how long a crashed subsystem is away.
10. The final state of `/dev/csp/nodes`, `/dev/csp/stats` and the system log.

From step 9 on the QEMU/KVM guest: the payload answered the ground again 82 to 102 ms after the crash command was sent (five runs), measured from Linux with pings every 20 ms. The system log on the target shows the new process attached 8 to 9 ms after the old one was detached. These are emulator numbers.

`demo/README.md` has the same demo as commands to type by hand in two terminals.

## How this uses QNX

| QNX specific piece | Where |
|---|---|
| Built with `qcc` through CMake toolchain files for `gcc_ntox86_64` and `gcc_ntoaarch64le` | `qnx/cmake/` |
| Free memory from the process manager (`stat("/proc")`), reboot through `sysmgr_reboot()`, power off through the `shutdown` utility | `qnx/arch/csp_system.c` |
| Byte order functions from `<net/netbyte.h>`, since QNX has no `<endian.h>` | `qnx/arch/include/endian.h` |
| Numeric baud rates through QNX `termios` | `patches/0003-*` |
| Sockets from `libsocket`, `pthread_timedjoin()` | `patches/0002-*`, `patches/0004-*` |
| Dependencies built from the `qnx-ports` recipes | `scripts/build-deps.sh` |
| Resource manager framework: `dispatch_*`, `iofunc_*`, custom OCB allocation, `devctl` commands | `cspd/src/cspd.c` |
| Message passing: blocked `read()` answered later with `MsgReply()`, unblock pulses, `resmgr_msgget()` | `cspd/src/cspd.c` |
| Sender identity from the kernel (`ctp->info.pid`, `ConnectClientInfo()`) for address ownership | `cspd/src/cspd.c` (`io_devctl`, `io_write`) |
| Priority inheritance across message passing: frames are switched at the sender's priority | `cspd/src/cspd.c` (`io_write`), measured in `docs/BENCHMARKS.md` |
| Kernel event trace (`tracelogger`, `traceprinter`) showing the router's thread run at the sender's priority | `results/qnx-x86_64/bench/trace.txt`, `bench/trace-summary.py` |
| `poll()` and `select()` through `iofunc_notify()` | `cspd/src/cspd.c` (`io_notify`, `node_deliver`) |
| Send timeout with `TimerTimeout()`, so a stuck server cannot hang a client | `cspd/lib/csp_if_qnxbus.c` (`qnxbus_tx`) |
| CPU pinning and priorities with `on -C`, `on -p` for the benchmark | `bench/run-bench.sh` |
| Security policy: types for the router, nodes and tap, written by `secpolgenerate` (one hand edit), enforced, tested | `policy/cspd.secpol`, `cspd/test/secpol-test.sh` |
| `secpol_transition_type()` and `procmgr_ability()` deny and lock: the router ends up with no user, type or ability to misuse | `cspd/src/cspd.c` (`main`) |
| `secpol_resmgr_attach()` so a security policy can own the mount points | `cspd/src/cspd.c` |
| `slog2` system logging | `cspd/src/cspd.c` |

`docs/PORTING.md` explains each change and why it was needed.

## Layout

This repository holds only the porting work. Upstream libcsp is fetched at the commit pinned in `UPSTREAM`, never copied in.

| Path | Contents |
|---|---|
| `build.sh` | One command build |
| `patches/` | Portability fixes applied to upstream |
| `qnx/` | QNX specific sources and toolchain files |
| `scripts/` | Dependency build and on target test runners |
| `docs/` | Porting notes, the design of `cspd`, benchmarks |
| `bench/` | The benchmark tool and script |
| `policy/` | The QNX security policy rules for the router, nodes and tap |
| `codelab/` | Tutorial: a message bus in a QNX resource manager |
| `results/` | Test logs captured on the target, and the Linux baseline |
| `cspd/` | The CSP router as a QNX resource manager, its client interface, test tools |
| `demo/` | Three simulated subsystems and a supervisor for QNX, a ground station for Linux, a scripted run |

## Upstream

- Project: https://github.com/libcsp/libcsp
- Pinned commit: see `UPSTREAM`
- Pull request adding QNX support to libcsp: https://github.com/libcsp/libcsp/pull/1062
- Pull request adding a libcsp recipe to the QNX ports collection: https://github.com/qnx-ports/build-files/pull/378 (a draft until the first one is merged)

The pull request to libcsp carries the same changes as `patches/` and `qnx/arch`, split into seven commits. Its QNX files sit inside `src/arch/posix` to match how upstream handles Cygwin. It was tested separately on Linux and on the QNX target before it was opened.

## Codelab

[`codelab/`](codelab/README.md) is a step by step tutorial that builds a small message bus as a QNX resource manager: registering a path, identifying the sender, a `read()` that blocks, the unblock handler people forget, and death notification. It is the technique `cspd` is built on, in about 140 lines. Every step was run on the target as written, including the bug in step 3, where `kill -9` does nothing (`results/qnx-x86_64/codelab.log`).

## Licence

MIT, the same as upstream. See `LICENSE`.
