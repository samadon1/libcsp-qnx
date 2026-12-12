# Benchmarks: the QNX bus against libcsp's own ways of joining processes

Stock libcsp gives several processes on one machine two ways to talk: its ZeroMQ hub interface with the `zmqproxy` broker, or its UDP interface on the loopback address (two nodes only, one interface per peer). This project adds a third, `cspd`. This page measures all three with the same program, the same libcsp commit and the same CSP calls, on the same QNX machine.

**Read this first.** The machine is the QNX Everywhere quick start image under QEMU with KVM, 4 virtual CPUs, on a cloud VM (Intel Xeon, `n2-standard-8`). An emulator adds its own delays, most visibly when an idle virtual CPU has to be woken. Absolute times on real hardware will differ. What carries over is the shape: which transport keeps working under load and which does not, and by how much they differ.

## Method

`bench/cspbench.c` runs as two processes. One echoes. The other sends a request with `csp_sendto()`, waits for the reply with `csp_recvfrom()` and records the time for the round trip with `CLOCK_MONOTONIC`. After 500 warm up round trips (50 in part 5), every sample is kept, sorted, and reported as minimum, median (p50), p90, p99, p99.9 and maximum. A round trip with no reply in 200 ms counts as unanswered, and the tool says how many of those replies turned up later, so that late and never are not confused. Times are reported for the answered ones only. Round trips a second counts answered ones. Flooding nodes print how many frames they handed to the transport, since that is not the same for every transport.

`bench/run-bench.sh` runs the parts below on the target. Brokers (`cspd`, `zmqproxy`) are started at the normal priority, 10, as on a system nobody has tuned. Parts that need contention pin every process involved to CPU 0 with `on -C 0`, so the result does not depend on how many spare CPUs the emulator has.

- `zmq`: upstream `examples/zmqproxy`, unmodified, with libcsp's `csp_if_zmqhub`, default settings, libzmq 4.3.5 over TCP on localhost.
- `udp`: libcsp's `csp_if_udp` between two ports on 127.0.0.1.
- `bus`: `cspd` and `csp_if_qnxbus`.

Raw output: `results/qnx-x86_64/bench/bench.log` and `bench.csv`, from one run of the script. Parts 1c and 5b were added afterwards and run on their own. libcsp's ZeroMQ interface prints a line each time it has no buffer for an arriving frame; those lines are taken out of the log and counted at its end.

## 1. Quiet machine

100,000 round trips per line. Times in microseconds.

| Transport | Payload | p50 | p99 | p99.9 | max | Round trips/s |
|---|---|---|---|---|---|---|
| cspd | 8 B | 165 | 554 | 701 | 979 | 5,297 |
| cspd | 64 B | 162 | 558 | 700 | 958 | 5,339 |
| cspd | 250 B | 161 | 558 | 709 | 1,098 | 5,360 |
| UDP loopback | 8 B | 325 | 803 | 952 | 1,883 | 2,949 |
| UDP loopback | 64 B | 337 | 847 | 1,023 | 1,383 | 2,858 |
| UDP loopback | 250 B | 329 | 820 | 975 | 1,306 | 2,919 |
| ZeroMQ hub | 8 B | 1,590 | 2,670 | 3,165 | 4,292 | 616 |
| ZeroMQ hub | 64 B | 1,607 | 2,656 | 3,131 | 4,462 | 611 |
| ZeroMQ hub | 250 B | 1,584 | 2,564 | 2,955 | 4,027 | 621 |

`cspd` is about twice as quick as UDP and about ten times as quick as the hub, at every payload size. Payload size hardly matters for any of them at CSP's frame sizes.

The gap between `cspd`'s minimum (20) and its median (165) is the emulator waking idle CPUs: the six threads involved land on different virtual CPUs. Part 1b removes that.

### 1b. The same, on one CPU

20,000 round trips, 64 byte payload.

| Transport | min | p50 | p99 | max | Round trips/s |
|---|---|---|---|---|---|
| cspd | 20.7 | 21.0 | 176 | 360 | 36,074 |
| UDP loopback | 35.7 | 195 | 782 | 2,236 | 3,505 |
| ZeroMQ hub | 975 | 1,522 | 2,046 | 4,408 | 650 |

A round trip through `cspd` is four kernel message passes and two trips through each node's CSP stack, and the median is 21 microseconds.

### 1c. The hub given its best chance

The rows above are the hub as libcsp ships it. Two things an integrator could change without touching code: use ZeroMQ's local sockets (`ipc://`) instead of TCP, and raise the broker to the priority of the nodes. 20,000 round trips, 64 bytes.

| | Hub as shipped | Hub over `ipc://` | cspd |
|---|---|---|---|
| Quiet, 4 CPUs, p50 | 1,607 | 1,345 | 162 |
| One CPU, p50 | 1,522 | 702 | 21.0 |
| One CPU busy at priority 20, broker raised to 30 by hand, p50 | 3,918 | 3,638 | 20.8 (not raised) |

Local sockets halve the hub's time on one CPU. `cspd` is still 8 times quicker on the quiet machine and over 30 times on one CPU. Deeper ZeroMQ tuning (socket options, I/O threads) was not tried.

## 2. The CPU is busy with something of middling importance

One CPU. A process at priority 20 uses all of it. The two nodes run at priority 30, so by rights they should not notice. 20,000 round trips, 64 bytes.

| Transport | p50 | p99 | max | Unanswered |
|---|---|---|---|---|
| cspd | 20.8 | 176 | 367 | 0 |
| UDP loopback | 357 | 1,029 | 1,405 | 0 |
| ZeroMQ hub, broker as started | nothing arrives | | | all |
| ZeroMQ hub, broker raised to priority 30 by hand | 3,918 | 5,757 | 7,847 | 0 |

This is priority inversion. The hub's broker is a process with its own priority. Started normally it sits below the priority 20 work and never runs, so two priority 30 nodes cannot exchange a single frame. Someone has to know to raise the broker, and then it runs at that priority for every sender, urgent or not.

`cspd` was started at priority 10 too. It needs no tuning because of how QNX message passing works: while a server handles a message it runs at the sender's priority. The system shows it happening (`results/qnx-x86_64/bench/inherit.txt`, a `pidin` listing taken by hand before and during a run; thread 1 is shown, thread 2 only waits for signals):

```
$ pidin -p cspd -F "%N %I %p %J"     (idle, as started: priority 10)
cspd               17563679-01  10r RECEIVE

$ pidin -p cspd -F "%N %I %p %J"     (while two priority 30 nodes exchange frames through it)
cspd               17563679-01  30r RUNNING
```

The kernel's own trace says the same (`results/qnx-x86_64/bench/trace.txt`, recorded with `tracelogger`, summarised by `bench/trace-summary.py`). During the trace `cspd`'s dispatch thread was scheduled 110 times, every time at priority 30, never at the 10 it was started with. It held the CPU for a median of 2.4 microseconds each time: that is the router's whole share of carrying a frame.

The numbers for `cspd` are the same as on the quiet CPU in part 1b.

## 3. Unimportant nodes flood the bus

One CPU. Three nodes at priority 9 send 200 byte frames to a fourth as fast as they can. The two measured nodes run at priority 30. 20,000 round trips, 64 bytes.

| Transport | p50 | p99 | max | Answered within 200 ms |
|---|---|---|---|---|
| cspd | 21.4 | 173 | 310 | 20,000 of 20,000 |
| ZeroMQ hub | 186,245 | 200,317 | 200,549 | 141 of 441, then stopped |

Through `cspd` the flood is invisible to the important traffic. Each flooding `write()` is handled at priority 9, and a priority 30 `write()` goes ahead of it. Meanwhile the three flooders still got 17,000 frames a second each through.

Through the hub a round trip took about 190 milliseconds, against 1.5 on the quiet CPU. Nothing was lost: 299 of the 300 unanswered replies arrived after the 200 ms limit. The flooders hardly ran at all (about 50 frames each in three minutes), so this is not the weight of the flood. It is three more processes at a low priority sharing the hub with the important ones, and the hub's own threads having no way to know whose work matters. I did not take it further than that.

## 4. One thread less per node

libcsp passes every received frame from the interface's receive thread to a router thread. `csp_qnxbus_route_inline()` lets the receive thread route it instead. 100,000 round trips, 64 bytes. The router thread rows are from parts 1 and 1b.

| | p50 | p99 | Round trips/s |
|---|---|---|---|
| cspd, router thread, 4 CPUs | 162 | 558 | 5,339 |
| cspd, inline, 4 CPUs | 117 | 475 | 6,441 |
| cspd, router thread, one CPU | 21.0 | 176 | 36,074 |
| cspd, inline, one CPU | 17.9 | 194 | 43,236 |

About a fifth more round trips a second, and a median 15% to 28% lower. It is for connectionless traffic only; `docs/CSPD.md` says why.

## 5. An urgent frame behind a flood at the same node

Not pinned. Three nodes flood the echo node itself with low priority frames, faster than it can read them, so its queue is always full. A fourth node pings it. Up to 4,000 round trips, 64 bytes.

| Transport | Flood, frames a second from each of three nodes | CSP priority of the pings | Answered | p50 | p99.9 |
|---|---|---|---|---|---|
| cspd | 25,600 (all it lets them send) | low, like the flood | 88 of 388, then stopped | 715 | 1,445 |
| cspd | 23,800 | critical | 4,000 of 4,000 | 217 | 853 |
| ZeroMQ hub | 270,000 (as fast as they go) | low | none | | |
| ZeroMQ hub | 270,000 | critical | none | | |
| ZeroMQ hub, part 5b | 25,000 (held to what cspd carried) | low | none | | |
| ZeroMQ hub, part 5b | 25,000 | critical | none | | |
| ZeroMQ hub, part 5b | 2,000 | low | 4,000 of 4,000 | 1,389 | 2,618 |
| ZeroMQ hub, part 5b | 2,000 | critical | 4,000 of 4,000 | 1,419 | 2,585 |

The two `cspd` rows are the same test with one header field changed. With the flood's own priority the pings are dropped with the rest, and none of the unanswered ones turned up late. Marked critical, every one is delivered: `cspd`'s queue for each node is ordered by CSP priority, and when it is full an urgent frame pushes out the least urgent one. One critical round trip took 11 ms; the rest were under 1 ms.

The flood is not the same load on both transports when left alone. A `write()` to `cspd` returns when `cspd` has taken the frame, which holds a flooder to what the router can switch. A send to the hub returns at once. Part 5b therefore runs the hub again with each flooder held to 25,000 frames a second, the rate `cspd` carried. The result is the same: nothing gets through at either priority, and the hub's nodes report having no buffer for an arriving frame more than a hundred thousand times. A paced flooder spins between frames to hit its rate, so each of the three also keeps one of the four CPUs busy. At 2,000 frames a second, a load the hub can carry, everything gets through, and the priority field makes no difference in either case, because nothing in the hub reads it.

## What is and is not claimed

- These are emulator measurements on one machine. No claim is made about absolute latency on flight hardware.
- The ZeroMQ numbers are for the stock broker and interface with default settings under QNX's network stack in this emulator, except in part 1c. Deeper tuning, or running it on Linux, would improve part 1 further. It would not change parts 2, 3 and 5, which come from how a broker process is scheduled and from a first come first served queue.
- UDP was left out of parts 3 and 5 because libcsp's UDP interface joins exactly two nodes.
- `cspd` protects traffic by priority only as far as its own queues. Inside a node, libcsp's queues are first come first served.

## Run it

```sh
./build.sh x86_64
# on the target, in one directory: build/bench-x86_64/cspbench, build/cspd-x86_64/cspd,
# build/qnx-x86_64/examples/zmqproxy, bench/run-bench.sh, and lib/ with libzmq.so.5
./run-bench.sh 100000             # everything, about 25 minutes
PARTS="2 3" ./run-bench.sh 100000 # only those parts
PARTS=5b FLOOD_RATE=25000 ./run-bench.sh 100000   # the hub under a flood of a fixed rate
PARTS=demo ./run-bench.sh         # the heart of part 2 in about 15 seconds
```
