# libcsp-qnx

A port of [libcsp](https://github.com/libcsp/libcsp), the CubeSat Space Protocol library, to QNX 8.0.

CSP is the small network protocol that many CubeSats use to connect their onboard subsystems (power, attitude control, radio, payload) to each other and to the ground. Upstream runs on Linux, FreeRTOS and Zephyr. This repository adds QNX.

## Status

Work in progress. Started 12 December 2026 for the QNX Global Hackathon (Open-Source Contribution & Ports).

What works today, on QNX 8.0.0 x86_64 running under QEMU with KVM, built with `qcc` (GCC 12.2.0) from QNX SDP 8.0 on Ubuntu 24.04:

- The core library builds as `libcsp.a` with the loopback, KISS, CAN framing, Ethernet framing and UDP interfaces.
- `examples/csp_arch` runs to completion.
- `examples/csp_server_client -T 5` runs to completion: 24 packets received by the server, pings answered over loopback, exit status 0.

Logs are in `results/qnx-x86_64/`. The same programs on Linux are in `results/linux-baseline/`.

Not done yet:

- The upstream unit tests have not been run on QNX (they need the `check` library built for QNX).
- The ZeroMQ and YAML features are not enabled.
- No aarch64 build yet.
- Two examples that use `pthread_timedjoin_np()` and the Linux SocketCAN examples do not build.
- No traffic between a QNX node and a Linux node yet.
- `cspd` and the demo do not exist yet.

## Layout

This repository holds only the porting work. Upstream libcsp is fetched at the commit pinned in `UPSTREAM`, never copied in.

| Path | Contents |
|---|---|
| `patches/` | Portability fixes applied to upstream |
| `qnx/` | QNX specific sources, toolchain files and driver glue |
| `cspd/` | CSP router written as a QNX resource manager |
| `demo/` | A small satellite bus on QNX talking to a ground station on Linux |
| `docs/` | Porting notes |
| `results/` | Test logs and measurements captured on the target |

## Upstream

- Project: https://github.com/libcsp/libcsp
- Pinned commit: see `UPSTREAM`

## Licence

MIT, the same as upstream. See `LICENSE`.
