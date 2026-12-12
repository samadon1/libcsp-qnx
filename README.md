# libcsp-qnx

A port of [libcsp](https://github.com/libcsp/libcsp), the CubeSat Space Protocol library, to QNX 8.0.

CSP is the small network protocol that many CubeSats use to connect their onboard subsystems (power, attitude control, radio, payload) to each other and to the ground. Upstream runs on Linux, FreeRTOS and Zephyr. This repository adds QNX.

## Status

Work in progress. Started 12 December 2026 for the QNX Global Hackathon (Open-Source Contribution & Ports).

Nothing here has been built or run on QNX yet. This section will be replaced with build steps, test results and measurements as they are produced on a QNX 8.0 target.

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
