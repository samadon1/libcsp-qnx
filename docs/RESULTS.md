# Results

Every row points at a log captured on the target. Tested on QNX 8.0.0 x86_64 (the QNX Everywhere quick start image under QEMU with KVM), built with `qcc` (GCC 12.2.0) from QNX SDP 8.0 on an Ubuntu 24.04 host.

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
| One node asks another for its free memory 200 times while a third sends answers of its own | on the hub 197 false answers believed and 3 true ones; behind `cspd -S 16` 200 true answers and 0 false | `results/qnx-x86_64/trustcheck.log` |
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
