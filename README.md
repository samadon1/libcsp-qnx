# libcsp-qnx

A port of [libcsp](https://github.com/libcsp/libcsp), the CubeSat Space Protocol library, to QNX 8.0.

CSP is the small network protocol that many CubeSats use to connect their onboard subsystems (power, attitude control, radio, payload) to each other and to the ground. Upstream runs on Linux, FreeRTOS and Zephyr. This repository adds QNX.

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

The Linux side of every interop test is upstream libcsp, unmodified.

Enabled on QNX: the core stack (routing, RDP, SFP, CMP, HMAC, CRC32, promiscuous mode), the loopback, UDP, KISS, ZeroMQ, CAN framing and Ethernet framing interfaces, the serial (KISS) driver, and YAML configuration.

Known limits:

- **aarch64le builds but has not been run.** There is no ARM QNX target in this setup. The library, unit tests and examples compile and link for it.
- **No CAN or raw Ethernet driver.** Upstream's drivers for those are Linux only (SocketCAN, `AF_PACKET`). The protocol layers above them are built, so a QNX driver only has to supply frames.
- **The serial driver compiles but was not exercised.** The emulator had no second serial port wired up.
- `cspd` and the demo described under Layout do not exist yet.

## Build

You need QNX SDP 8.0 on a Linux x86_64 host (free for non-commercial use through [QNX Everywhere](https://www.qnx.com/getqnx)), plus `git`, `cmake` 3.20 or newer, `ninja`, `make` and `pkg-config`.

```sh
source ~/qnx800/qnxsdp-env.sh
git clone https://github.com/samadon1/libcsp-qnx && cd libcsp-qnx
./build.sh                    # x86_64
./build.sh x86_64 aarch64le   # both
```

`build.sh` fetches upstream at the pinned commit, applies `patches/`, adds the sources in `qnx/arch`, builds check, libyaml and libzmq for QNX into `build/stage`, and builds libcsp. A first run takes about a minute on eight cores. Output is in `build/qnx-<arch>/`: `libcsp.a`, `unittests/csp_tests`, `examples/` and `samples/`.

`CSP_NO_DEPS=1 ./build.sh` skips the three dependencies and builds the core library and examples only.

## Run on a target

Any QNX 8.0 target with SSH works. With the QNX Everywhere QEMU quick start image:

```sh
cd ~/qnx800/images/qemu && ./unpack_qemu_image.sh && cd qemu
mkqnximage --run
```

`mkqnximage --run` opens a graphical window. On a machine with no display, run QEMU directly on the unpacked image (the bridge `br0` is created by `mkqnximage` on first use):

```sh
qemu-system-x86_64 -smp 4 --enable-kvm --cpu host -m 4G \
  -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
  -netdev bridge,br=br0,id=net0 -device virtio-net-pci,netdev=net0 \
  -kernel output/ifs.bin -serial file:output/qemu.out \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -display none -vga none -monitor none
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

## How this uses QNX

| QNX specific piece | Where |
|---|---|
| Built with `qcc` through CMake toolchain files for `gcc_ntox86_64` and `gcc_ntoaarch64le` | `qnx/cmake/` |
| Free memory from the process manager (`stat("/proc")`), reboot through `sysmgr_reboot()`, power off through the `shutdown` utility | `qnx/arch/csp_system.c` |
| Byte order functions from `<net/netbyte.h>`, since QNX has no `<endian.h>` | `qnx/arch/include/endian.h` |
| Numeric baud rates through QNX `termios` | `patches/0003-*` |
| Sockets from `libsocket`, `pthread_timedjoin()` | `patches/0002-*`, `patches/0004-*` |
| Dependencies built from the `qnx-ports` recipes | `scripts/build-deps.sh` |

`docs/PORTING.md` explains each change and why it was needed.

## Layout

This repository holds only the porting work. Upstream libcsp is fetched at the commit pinned in `UPSTREAM`, never copied in.

| Path | Contents |
|---|---|
| `build.sh` | One command build |
| `patches/` | Portability fixes applied to upstream |
| `qnx/` | QNX specific sources and toolchain files |
| `scripts/` | Dependency build and on target test runner |
| `docs/` | Porting notes |
| `results/` | Test logs captured on the target, and the Linux baseline |
| `cspd/`, `demo/` | Planned: a CSP router as a QNX resource manager, and a small bus demo |

## Upstream

- Project: https://github.com/libcsp/libcsp
- Pinned commit: see `UPSTREAM`

## Licence

MIT, the same as upstream. See `LICENSE`.
