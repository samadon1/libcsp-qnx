# libcsp on QNX 8.0

[libcsp](https://github.com/libcsp/libcsp) is the CubeSat Space Protocol library: the small network stack many satellites use to connect power, attitude control, radio and payload to each other and to the ground. It ran on Linux, FreeRTOS and Zephyr. This repository ports it to QNX 8.0, and then uses QNX to do one thing the library leaves open, which is joining separate processes on one computer.

That second part is `cspd`, a CSP router built as a QNX resource manager. Each subsystem is its own process, each frame is one QNX message, and the kernel supplies what a socket proxy cannot know.

![How the pieces fit: subsystem processes, cspd, the ground link, and what the kernel adds](docs/img/architecture.svg)

## What it gives you

| | With libcsp's ZeroMQ hub | With `cspd` on QNX |
|---|---|---|
| **Who sent this frame?** | Whatever the header says | The kernel says, so a forged source address is refused |
| **A process dies** | Nobody is told | Its address is free at once, and it can rejoin |
| **The CPU is busy** | The broker waits its turn, and frames wait with it | The router runs at the sender's priority |
| **A node floods the bus** | First come, first served | Urgent frames go first, and a node can be capped |
| **A node answers for another** | Believed | Refused with `-S` |
| **A node asks another to read memory or reboot** | A stock node obeys | The router never does, and one rule shields the nodes behind it |

The comparison is with libcsp's own way of joining local processes, on one emulated machine. It is not a claim about libcsp on a real bus such as CAN.

## Measured

![Round trip times through cspd, UDP loopback and the ZeroMQ hub, on a quiet and a busy CPU](docs/img/latency.svg)

The busy case is the one that matters for flight software. Nothing was tuned to get it: on QNX a server runs at the priority of whoever is calling it.

![Why the hub stalls on a busy CPU and cspd does not](docs/img/priority.svg)

The router also closes a gap in how libcsp matches replies, which a soak test turned up.

![A third node answers for another on the hub, and is refused by cspd](docs/img/forged-answer.svg)

| Test on a QNX 8.0 target | Result |
|---|---|
| Upstream unit tests | 18 checks, 0 failures, the same as on Linux |
| Linux and QNX nodes over UDP, both directions, and over ZeroMQ | every ping answered |
| Router behaviour, including `kill -9` on a node and a router restart | 27 of 27 |
| Attempts to break the router | 55 of 55, memory use unchanged |
| Ten minutes of that without a pause | 22,000 of 22,000 honest pings answered |
| Under an enforced QNX security policy | 11 of 11 |

[`docs/RESULTS.md`](docs/RESULTS.md) has every row with its log, and [`docs/BENCHMARKS.md`](docs/BENCHMARKS.md) has the method. All figures come from the QNX quick start image under QEMU, so read them as comparisons, not as hardware timings.

## Check it yourself

You need QNX SDP 8.0 on a Linux x86_64 host (free through [QNX Everywhere](https://www.qnx.com/getqnx)), `git`, `cmake`, `ninja`, `make`, `pkg-config`, and a QNX 8.0 target you can reach over SSH.

```sh
source ~/qnx800/qnxsdp-env.sh
git clone https://github.com/samadon1/libcsp-qnx && cd libcsp-qnx
./build.sh                                           # about a minute; add aarch64le for ARM
scripts/run-on-target.sh qnxuser@<target-ip>         # upstream unit tests and examples
scripts/test-cspd.sh qnxuser@<target-ip> x86_64 <linux-libcsp-build>   # router and attack checks
```

`<linux-libcsp-build>` is a plain Linux build of upstream libcsp, used as the ground station. Each script prints PASS or FAIL lines and rewrites the logs in `results/`. No target yet? `mkqnximage --run` in the SDK's QEMU image folder gives you one, and `scripts/qemu-headless.sh` starts it without a window.

## Use the bus

```sh
sudo ./cspd -U $(id -u):$(id -g) -u <ground-station-ip> &
./cspnode -a 17 -n power &
./cspnode -a 18 -n payload &
cat /dev/csp/nodes
./cspnode -a 19 -p 17            # ping node 17 from a third process
./csptap                         # watch every frame, without being a node
```

A program joins with the normal libcsp API and one extra call:

```c
csp_init();
csp_qnxbus_open_and_add_interface(NULL, 17, "power", NULL);
```

[`docs/CSPD.md`](docs/CSPD.md) covers the design, every option, what the router defends against and where it stops.

## Demo

Three subsystem processes and a supervisor run on QNX behind `cspd`. A ground station on Linux, built on unmodified libcsp, reads telemetry and sends commands. Then the script breaks things: a null pointer in the payload, `kill -9` on the power system, a forged frame, a node asking the router to read memory and reboot, and the router itself killed and restarted. The rest of the bus answers throughout, and what died comes back with its address.

```sh
scripts/build-ground.sh
demo/run-demo.sh qnxuser@<target-ip>
```

A saved transcript is in `results/qnx-x86_64/demo.log`, and [`demo/README.md`](demo/README.md) has the same steps to type by hand.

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

## Limits

- Tested under QEMU only. aarch64le compiles and links but has not been run.
- No CAN or raw Ethernet driver for QNX yet. The framing layers above them are built.
- The security policy test ran on a second image built to enforce one, because the quick start image loads none.
- The reply check (`-S`) is opt in and has limits, listed in `docs/CSPD.md`.
- The demo's telemetry values are made up. The processes, the bus, the faults and the recovery are real.

## Layout

This repository holds only the porting work. Upstream libcsp is fetched at the commit pinned in `UPSTREAM`, never copied in.

| Path | Contents |
|---|---|
| `build.sh` | One command build |
| `patches/` | Portability fixes applied to upstream |
| `qnx/` | QNX specific sources and toolchain files |
| `scripts/` | Dependency build and on target test runners |
| `docs/` | Results, the design of `cspd`, benchmarks, porting notes, figures |
| `bench/` | The benchmark tool and script |
| `policy/` | The QNX security policy rules for the router, nodes and tap |
| `codelab/` | Tutorial: a message bus in a QNX resource manager |
| `results/` | Test logs captured on the target, and the Linux baseline |
| `cspd/` | The CSP router as a QNX resource manager, its client interface, test tools |
| `demo/` | Three simulated subsystems and a supervisor for QNX, a ground station for Linux, a scripted run |

## Upstream

- Pull request adding QNX support to libcsp: https://github.com/libcsp/libcsp/pull/1062
- Pull request adding a libcsp recipe to the QNX ports collection: https://github.com/qnx-ports/build-files/pull/378 (a draft until the first is merged)

Upstream is fetched at the commit pinned in `UPSTREAM` and never copied in. The pull request carries the same changes as `patches/` and `qnx/arch`.

## Codelab

[`codelab/`](codelab/README.md) builds the technique behind `cspd` in five steps and about 140 lines: register a path, identify the sender, block a `read()`, release blocked clients, and learn when a client dies. Step 3 contains the bug nearly everyone writes first, shown and then fixed.

## Licence

MIT, the same as upstream. See `LICENSE`. Started 12 December 2026 for the QNX Global Hackathon (Open-Source Contribution & Ports).
