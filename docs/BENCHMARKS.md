# Benchmarks: the QNX bus against libcsp's own ways of joining processes

Stock libcsp gives several processes on one machine two ways to talk: its ZeroMQ hub interface with the `zmqproxy` broker, or its UDP interface on the loopback address (two nodes only, one interface per peer). This project adds a third, `cspd`. This page measures all three with the same program, the same libcsp commit and the same CSP calls, on the same QNX machine.

**Read this first.** The machine is the QNX Everywhere quick start image under QEMU with KVM, 4 virtual CPUs, on a cloud VM (Intel Xeon, `n2-standard-8`). An emulator adds its own delays, most visibly when an idle virtual CPU has to be woken. Absolute times on real hardware will differ. What carries over is the shape: which transport keeps working under load and which does not, and by how much they differ.

## Method

`bench/cspbench.c` runs as two processes. One echoes. The other sends a request with `csp_sendto()`, waits for the reply with `csp_recvfrom()` and records the time for the round trip with `CLOCK_MONOTONIC`. After 500 warm up round trips, every sample is kept, sorted, and reported as minimum, median (p50), p90, p99, p99.9 and maximum. A round trip with no reply in 200 ms counts as lost.

`bench/run-bench.sh` runs the parts below on the target. Brokers (`cspd`, `zmqproxy`) are started at the normal priority, 10, as on a system nobody has tuned. Parts that need contention pin every process involved to CPU 0 with `on -C 0`, so the result does not depend on how many spare CPUs the emulator has.

- `zmq`: upstream `examples/zmqproxy`, unmodified, with libcsp's `csp_if_zmqhub`, default settings, libzmq 4.3.5 over TCP on localhost.
- `udp`: libcsp's `csp_if_udp` between two ports on 127.0.0.1.
- `bus`: `cspd` and `csp_if_qnxbus`.

Raw output: `results/qnx-x86_64/bench/bench.log` and `bench.csv`. The log is three runs of the script joined (part 1 and 1b, part 2, parts 3 to 5), because a round trip that never returns makes a run slow and the tool learned to give up early between them.

## 1. Quiet machine

50,000 round trips per line. Times in microseconds.

| Transport | Payload | p50 | p99 | p99.9 | max | Round trips/s |
|---|---|---|---|---|---|---|
| cspd | 8 B | 165 | 564 | 705 | 851 | 5,285 |
| cspd | 64 B | 166 | 557 | 684 | 1,135 | 5,266 |
| cspd | 250 B | 162 | 537 | 676 | 879 | 5,421 |
| UDP loopback | 8 B | 316 | 803 | 941 | 1,256 | 3,004 |
| UDP loopback | 64 B | 327 | 857 | 1,020 | 1,296 | 2,902 |
| UDP loopback | 250 B | 317 | 794 | 944 | 3,332 | 3,013 |
| ZeroMQ hub | 8 B | 1,581 | 2,572 | 3,005 | 6,208 | 622 |
| ZeroMQ hub | 64 B | 1,598 | 2,579 | 2,971 | 3,643 | 616 |
| ZeroMQ hub | 250 B | 1,608 | 2,585 | 3,029 | 3,843 | 612 |

`cspd` is about twice as quick as UDP and about ten times as quick as the hub, at every payload size. Payload size hardly matters for any of them at CSP's frame sizes.

The gap between `cspd`'s minimum (20) and its median (165) is the emulator waking idle CPUs: the six threads involved land on different virtual CPUs. Part 1b removes that.

### 1b. The same, on one CPU

10,000 round trips, 64 byte payload.

| Transport | min | p50 | p99 | max | Round trips/s |
|---|---|---|---|---|---|
| cspd | 20.8 | 21.3 | 175 | 645 | 36,222 |
| UDP loopback | 36.4 | 199 | 818 | 2,637 | 3,456 |
| ZeroMQ hub | 1,004 | 1,516 | 2,226 | 8,144 | 649 |

A round trip through `cspd` is four kernel message passes and two trips through each node's CSP stack, and the median is 21 microseconds.

## 2. The CPU is busy with something of middling importance

One CPU. A process at priority 20 uses all of it. The two nodes run at priority 30, so by rights they should not notice. 10,000 round trips, 64 bytes.

| Transport | p50 | p99 | max | Lost |
|---|---|---|---|---|
| cspd | 21.4 | 179 | 294 | 0 |
| UDP loopback | 390 | 1,133 | 1,844 | 0 |
| ZeroMQ hub, broker as started | nothing arrives | | | all |
| ZeroMQ hub, broker raised to priority 30 by hand | 4,090 | 6,025 | 8,049 | 0 |

This is priority inversion. The hub's broker is a process with its own priority. Started normally it sits below the priority 20 work and never runs, so two priority 30 nodes cannot exchange a single frame. Someone has to know to raise the broker, and then it runs at that priority for every sender, urgent or not.

`cspd` was started at priority 10 too. It needs no tuning because of how QNX message passing works: while a server handles a message it runs at the sender's priority. The system shows it happening (`results/qnx-x86_64/bench/inherit.txt`):

```
$ pidin -p cspd -F "%N %I %p %J"     (idle, as started: priority 10)
cspd               17563679-01  10r RECEIVE

$ pidin -p cspd -F "%N %I %p %J"     (while two priority 30 nodes exchange frames through it)
cspd               17563679-01  30r RUNNING
```

The numbers for `cspd` are the same as on the quiet CPU in part 1b.

## 3. Unimportant nodes flood the bus

One CPU. Three nodes at priority 9 send 200 byte frames to a fourth as fast as they can. The two measured nodes run at priority 30. 10,000 round trips, 64 bytes.

| Transport | p50 | p99 | max | Lost |
|---|---|---|---|---|
| cspd | 21.0 | 178 | 324 | 0 of 10,000 |
| ZeroMQ hub | 179,258 | | 195,400 | 300 of 330, then stopped |

Through `cspd` the flood is invisible to the important traffic. Each flooding `write()` is handled at priority 9, and a priority 30 `write()` goes ahead of it. Through the hub the broker serves whatever arrives in the order it arrives. Nine round trips in ten were lost and the rest took about 180 milliseconds.

## 4. One thread less per node

libcsp passes every received frame from the interface's receive thread to a router thread. `csp_qnxbus_route_inline()` lets the receive thread route it instead. 50,000 round trips, 64 bytes.

| | p50 | p99 | Round trips/s |
|---|---|---|---|
| cspd, router thread, 4 CPUs | 166 | 557 | 5,266 |
| cspd, inline, 4 CPUs | 125 | 486 | 6,232 |
| cspd, router thread, one CPU | 21.3 | 175 | 36,222 |
| cspd, inline, one CPU | 17.9 | 161 | 43,556 |

About a fifth more round trips a second, and a median 16% to 25% lower.

## 5. An urgent frame behind a flood at the same node

Not pinned. Three nodes flood the echo node itself with low priority frames, faster than it can read them, so its queue is always full. A fourth node pings it. Up to 2,000 round trips, 64 bytes.

| Transport | CSP priority of the pings | Answered | p50 | max |
|---|---|---|---|---|
| cspd | low, like the flood | 84 of 384, then stopped | 786 | 1,520 |
| cspd | critical | 2,000 of 2,000 | 227 | 888 |
| ZeroMQ hub | low | none | | |
| ZeroMQ hub | critical | none | | |

The two `cspd` rows are the same test with one header field changed. With the flood's own priority the pings are dropped with the rest. Marked critical, every one is delivered: `cspd`'s queue for each node is ordered by CSP priority, and when it is full an urgent frame pushes out the least urgent one.

Through the hub the priority field makes no difference, because nothing reads it. The flooded node also ran out of libcsp buffers: its interface printed `Failed to get csp_buffer` 332,978 times during the run.

## What is and is not claimed

- These are emulator measurements on one machine. No claim is made about absolute latency on flight hardware.
- The ZeroMQ numbers are for the stock broker and interface with default settings under QNX's network stack in this emulator. Tuning ZeroMQ, or running it on Linux, would improve part 1. It would not change parts 2, 3 and 5, which come from how a broker process is scheduled and from a first come first served queue.
- UDP was left out of parts 3 and 5 because libcsp's UDP interface joins exactly two nodes.
- `cspd` protects traffic by priority only as far as its own queues. Inside a node, libcsp's queues are first come first served.

## Run it

```sh
./build.sh x86_64
# on the target, in one directory: build/bench-x86_64/cspbench, build/cspd-x86_64/cspd,
# build/qnx-x86_64/examples/zmqproxy, bench/run-bench.sh, and lib/ with libzmq.so.5
./run-bench.sh 50000              # everything, about 25 minutes
PARTS="2 3" ./run-bench.sh 50000  # only those parts
PARTS=demo ./run-bench.sh         # the heart of part 2 in about 15 seconds
```
