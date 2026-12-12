# cspd design

`cspd` puts the CSP bus behind a QNX resource manager. This note explains how it works, why it is built this way, and what it adds for processes sharing one QNX machine.

## The problem

A satellite's onboard software is a set of subsystems: power, attitude control, radio, payload. libcsp lets them talk, but it does not say how they share a machine. The common answers on Linux are to link everything into one process, where one bad pointer takes the whole bus down, or to run separate processes joined by a ZeroMQ proxy, where any process can send as any address and a crashed process is only noticed when it stops answering.

QNX already has the right tool. A resource manager is a process that owns a name in the path space and answers `open`, `read`, `write` and `devctl` messages for it. The kernel carries those messages, knows who sent each one, runs the manager at the sender's priority while it handles them, and tells the manager when a client goes away.

## Shape

```
  power (pid A)      attitude (pid B)     payload (pid C)      csptap
   libcsp             libcsp               libcsp                 |
   QNXBUS iface       QNXBUS iface         QNXBUS iface           | read()
       |                  |                    |                  |
       +----- MsgSend: write() / read() -------+                  |
                          |                                       |
                   /dev/csp/bus                             /dev/csp/tap
        +---------------------------------------------------------------+
        | cspd                                                          |
        |  node table: address -> process                               |
        |  switch for local frames, priority queue per node             |
        |  libcsp router  -> UDP / ZMQ / KISS -> ground                 |
        +---------------------------------------------------------------+
```

Each node links libcsp and one extra file, `csp_if_qnxbus.c`, which is an ordinary libcsp interface. Its transmit function is a `write()` of one frame. Its receive thread sits in `read()`, which returns one frame. Application code uses `csp_connect`, `csp_send`, `csp_ping` and the rest as usual.

| Path | What it is |
|---|---|
| `/dev/csp/bus` | join, then `read()` and `write()` frames. Supports `poll()` and `select()`. |
| `/dev/csp/tap` | `read()` every frame that crosses the bus, without being a node |
| `/dev/csp/nodes` | who is attached, with per-node counters (text) |
| `/dev/csp/stats` | router and interface counters (text) |

## Joining

A node opens `/dev/csp/bus` and sends `DCMD_CSP_ATTACH` with the address it wants. `cspd` checks, in this order:

- the address is inside the bus subnet and is not the router's or the broadcast address,
- if the address was reserved with `-o addr:uid`, the caller's effective user id (asked of the kernel with `ConnectClientInfo()`) is that user,
- the address is not taken,
- the calling process does not already hold its share of addresses (one, unless `-P` says more).

The address is then recorded against the open file and the sender's process id. Both come from the kernel and not from the request.

`DCMD_CSP_INFO` returns the bus netmask, the CSP header version and the largest frame. The client library refuses to join a bus whose version or frame size differs from its own, at the first join and at every rejoin.

## Sending

`io_write` receives one frame, parses the CSP header and applies these checks:

- The caller is the process that claimed the address. A forked child or a process that was passed the descriptor gets `EPERM`.
- The source address in the frame is the address the connection claimed. A mismatch is refused with `EPERM`, counted and logged. This is only possible because the kernel identifies the connection. A proxy on a socket has no such knowledge.
- With `-R`, the node is inside its sending rate. Over it, `EAGAIN`, and the refusal is counted against the sender.
- With `-S`, a frame to another node's reply port is an answer that node asked this one for (see "Answers nobody asked for").
- No `-D src:dst:port` rule forbids it. `-D 19:17:11` says the process holding address 19 may not send to port 11 of address 17, whatever it claims to be, because it cannot claim to be anyone else. A broadcast is no way round a rule: it is delivered to everyone except the receivers a rule protects. The same rules apply to frames arriving from outside links and to `cspd`'s own services. Refused frames get `EACCES` and are counted. Rules look at one frame at a time and one direction, so a reply is matched on its own addresses and port.

A frame that is refused for any of these reasons leaves no trace on the tap or in the sender's counters.

If the destination is another local node the frame is handed to it directly, in the sender's own time slice and at the sender's priority. Otherwise it goes to libcsp's router inside `cspd`, which delivers it to `cspd`'s own services or forwards it out of an external interface. A destination on the bus that nobody holds gets `EHOSTUNREACH` at once, where a socket bus would let the sender wait for a timeout.

Frames between local nodes do not touch libcsp's buffer pool (15 buffers by default). Frames for the router may use it only while more than four buffers are free, so local nodes cannot starve the outside links.

## Receiving

`io_read` returns a queued frame if there is one. If not, it stores the receive id and returns without replying, which leaves the client blocked. When a frame for that node arrives, the switch calls `MsgReply()` on the stored id and the client's `read()` returns. No polling and no wakeup latency beyond the kernel's own.

A read must have room for the largest frame. A smaller one is refused with `EMSGSIZE`: a frame that is cut short would look valid to the reader.

If a client blocked in `read()` receives a signal, the kernel sends an unblock pulse. `io_unblock` drops the stored receive id and fails the read with `EINTR`.

## Priority, end to end

A CSP header carries a two bit priority. Stock libcsp writes it and reads it back, and its ZeroMQ proxy prints it. Between processes on one machine nothing acts on it: the hub and libcsp's queues are first come first served. (On CAN the priority is part of the frame identifier, so the bus itself honours it.) Here two things do.

**The kernel.** A QNX server thread takes on the priority of the client whose message it is handling. `cspd` switches a local frame inside the sender's `write()`, so a frame from a priority 30 thread is switched at priority 30, ahead of anything lower, with no configuration. A broker process on a socket runs at whatever priority it was started with, and if busier work sits between it and its clients the clients wait: see `docs/BENCHMARKS.md`, part 2, where the ZeroMQ hub delivers nothing at all.

**The queue.** Each node has a queue of 16 frames for the moments it is not blocked in `read()`. It is ordered by CSP priority, then age. When it is full, a more urgent frame pushes out the least urgent one, and a frame that is no more urgent than anything queued is dropped. A flood of routine telemetry cannot keep a critical command from a slow subsystem. Since the priority of a frame is whatever its sender wrote, `-C 19:2` gives address 19 a ceiling: anything it marks more urgent than 2 is carried as 2, and counted. Drops are counted against that node alone, so a stuck subsystem cannot exhaust shared buffers.

## Watching the bus

`/dev/csp/tap` gives each reader a copy of every frame the switch handles: node to node, node to the outside, and outside to node. A reader of the tap is not a node, has no address and cannot send. Up to four can read at once. A reader's queue is in bus order, whatever the priorities, and it is taken at the first `read()` or `poll()`, so opening the file without reading it costs nothing. Who may open it is a file permission (`-T`, default owner and group only) or a security policy rule, which is the difference from promiscuous mode on a shared socket: there, anyone on the bus can listen.

`csptap` prints the frames:

```
  0.438386     17:20 >    19:9   norm  flags 00   32 bytes
```

## Leaving

`io_close_ocb` runs when the last descriptor closes. That includes every way a process can die, because the kernel closes a dead process's connections. The handler frees the address and logs the event. In the tests the address of a process killed with `kill -9` is free by the time the test looks, and the rest of the bus keeps answering throughout.

A node can also leave without exiting, with `csp_qnxbus_close()`.

## If cspd itself dies

Nodes see their `read()` fail, close the descriptor and retry the open and attach every 200 ms. When `cspd` is back they rejoin with their old addresses and traffic resumes. Frames sent in the gap are lost, which CSP's reliable transport (RDP) is there to cover.

While `cspd` is away the client library holds no descriptor at all, under a lock that senders share. A frame can therefore never be written into some other file that happened to get the old descriptor number. A send to a `cspd` that is stopped or stuck gives up after one second.

## What cspd defends against

libcsp is designed for a bus where every node is trusted, which is a reasonable choice for a closed satellite network, and its maintainers have said so when asked (for example in [issue 949](https://github.com/libcsp/libcsp/issues/949)). `cspd` makes a different choice for a computer that also runs code its builder did not write. A payload computer running third party code, or a subsystem with a memory bug, is on the bus too.

| A local process tries to | Stock libcsp node or ZeroMQ hub | cspd |
|---|---|---|
| send with another node's source address | accepted: a proxy cannot tell who sent a frame | `EPERM`, counted, logged |
| take an address that is in use, or reserved for another user | no notion of ownership | `EADDRINUSE`, `EACCES` |
| take every address on the bus | n/a | one per process (`EMLINK`) |
| use an address through an inherited descriptor | n/a | `EPERM` |
| read the router's memory (CMP peek) | answered | no reply, counted |
| write the router's memory (CMP poke) | done | no reply, counted |
| change the router's routes, set its clock | done | no reply, counted |
| reboot or shut down the machine through the router | done if the node runs as root | port not served, and `cspd` is not root |
| exhaust the buffer pool | pool is shared by everything in the process | local traffic does not use the pool |
| flood a node | frames queue or drop first come first served | drops are per node, urgent frames go first, optional rate limit |
| mark its own flood critical to jump every queue | priority is not looked at | `-C` gives an address a ceiling; more urgent frames are carried at the ceiling |
| send to a node or port it has no business with | accepted | `EACCES` with a `-D` rule |
| answer a request that another node made | accepted: a reply is matched by port, not by sender | `EACCES` with `-S`, for a node that was not asked (limits below) |
| flood the log | n/a | ten refusals a second are logged, the rest counted |
| send malformed or oversized frames | parsed from a byte stream | the kernel gives the true length, `EINVAL` or `EMSGSIZE` |
| listen to everyone's traffic | any subscriber can | a file permission, or a policy rule |
| pose as the router | start a broker on the same port | the policy lets one type register `/dev/csp` |
| take over the router through a bug in it | gets what the process has, often root | no user, type or ability left to use |

The "stock" column is not a guess for the management requests. `bench/run-trustcheck.sh` sets up a node the way libcsp's own examples do, on libcsp's ZeroMQ hub, and has another node send it one stock "read memory" request for an address that is not mapped. The node dies of a segmentation fault (`results/qnx-x86_64/trustcheck.log`). That is the handler doing what it was written to do: `memcpy()` from the address it was given. The same node behind `cspd` started with `-D '*:18:0'` never sees the frame, keeps running, and `cspd` logs who tried.

`cspd` protects itself from these requests always. It protects the nodes behind it only where a `-D` rule says so, because a node may have a real use for them.

### Answers nobody asked for (`-S`)

The soak test found this one. An honest node pinging another lost roughly one ping in eight in my trial runs while a third node flooded the bus, although `cspd` had delivered everything. The cause is in how libcsp finds the connection for an incoming frame: for a connection the node opened itself, only the destination port has to match (`csp_conn_find_existing()` says so in its comment, and gives the reason: answers to a broadcast come from anyone). A node's requests go out from ports 17 and up, so a frame sent to one of those ports is taken as the answer to whatever request is using it, whoever sent it. A ping then fails, because what came back is not the echo.

For other requests it is worse than failing, because the false answer is believed. `bench/run-trustcheck.sh` (parts 3 to 5, log in `results/qnx-x86_64/trustcheck.log`) has node 17 ask node 18 for its free memory 200 times with libcsp's own `csp_get_memfree()`, while node 23 sends frames saying "12345 bytes free" to node 17's reply ports with libcsp's own `csp_sendto()`:

| Where | Answers from node 18 | Told 12345 by node 23 | Nothing |
|---|---|---|---|
| libcsp's ZeroMQ hub | 3 | 197 | 0 |
| `cspd` with its defaults | 0 | 200 | 0 |
| `cspd -S 16` | 200 | 0 | 0 |

It is a race, and the forger wins it by sending more often than the real answer takes to come back: a round of eight frames every two milliseconds or so on the hub, faster behind `cspd` where answers come back sooner. Other runs gave 196 to 200 false answers in the first two rows, and always 200 true ones in the third. When I let the forger go at full speed on the hub, some runs ended with no answers of any kind reaching node 17, which is the hub being overloaded and not this weakness, so the script paces it.

libcsp could compare the sender's address too, but on a shared hub an address is whatever the sender writes in the header, so that would only move the problem. The router is the one place that knows who sent a frame. With `-S 16`, `cspd` treats ports above 16 as reply ports (16 is libcsp's default for the highest port a node can bind). When a node sends from one of its reply ports, `cspd` notes whom it asked and on which ports. A frame to a reply port is delivered only if it comes from the node that was asked, from the port that was asked, and goes to the port the request came from. Everything else is refused with `EACCES`, counted, and logged with the sender's name. In the stress test a node under this attack completes 7 to 13 pings of 200 without `-S` and 200 of 200 with it.

The check has to leave real traffic alone. Part 7 of the same script opens 50 RDP connections (libcsp's reliable transport: handshake, data, acknowledgements, close) through `cspd -S 16` while the third node keeps injecting, and all 50 messages are echoed back. `scripts/test-cspd.sh` pings a Linux ground station from a node behind `cspd -S 16`, so the answer has to come back in through the UDP link: 20 of 20.

It is off unless asked for, because it has to know where the nodes' reply ports start, and it has limits:

- `cspd` keeps one entry for each reply port of each node, sixteen at most. libcsp as shipped uses eight. A request to someone new from the same port replaces the entry, so a node that was asked earlier loses its right to answer there.
- That replacement happens when the new request reaches `cspd`, and the node's own libcsp starts accepting frames on the port an instant before. A node that was asked earlier and is sending all the time can land one frame in that gap. Part 6 of `bench/run-trustcheck.sh` sets this up: it lets 1 or 2 false answers in of 200, where the first version of the check let in all 200.
- An entry does not expire by time. A node that was asked keeps its right to answer on that port until the port is used for something else, or until its address changes hands, when every entry naming it is dropped.
- A request sent by broadcast may be answered by anyone.
- A program that uses one reply port to talk to several nodes at once (libcsp's connectionless `csp_sendto()` with a source port above 16) would get answers from the last one only.
- A frame from an outside link that claims an address on this bus is refused, with or without `-S`. Beyond that, a frame from outside is only as trustworthy as its link.

`cspd/test/stress-test.sh` does all of this to a running `cspd`, with 100,000 random writes, reads and devctls on top, and checks that the other nodes get every ping answered throughout and that `cspd`'s memory use has not changed. `cspd/test/soak-test.sh` keeps the abuse up for as long as it is told to (ten minutes for the log in `results/`), with a priority ceiling and the reply check on, and checks the same things at the end, and that the frames injected at the honest node's reply ports were refused.

## Privilege

QNX has three kinds of privilege, and `cspd` gives up all three once its paths are registered.

1. **User.** It drops its supplementary groups and switches to the uid and gid given with `-U`.
2. **Security type.** It calls `secpol_transition_type()`. Under a security policy that moves it from the type it was started with (`cspd_t`) to `cspd_t__run`, which the policy grants nothing.
3. **Abilities.** It calls `procmgr_ability()` to deny every ability, for root and non-root alike, and locks that. It then proves it to itself by trying to create a public channel, which a process with no abilities cannot do, and logs `abilities all denied and locked`.

The third works with or without `-U` and with or without a policy. A bug in `cspd` that an attacker can steer has no privilege to borrow. Tried on the target with a root process after the same call: switching user and creating a public channel both fail with `EPERM`.

## Under a security policy

File permissions say which user may open `/dev/csp/bus`. A QNX security policy says which programs may, whatever user they run as, and which program may be the router at all. `policy/cspd.secpol` has the rules:

- only the type `cspd_t` may register `/dev/csp/*`, so nothing else can pose as the router, before it starts or after it dies
- only `cspnode_t` and `csptap_t` may open a connection to it
- `cspd_t__run` is allowed nothing

`cspd/test/secpol-test.sh` checks this on a target that enforces the policy (`results/qnx-x86_64/cspd-secpol.log`, 11 of 11). A copy of `cspd` started under a node's type is refused by the kernel before it can register anything. A process of a type not on the list gets `Operation not permitted` from `open()`, as root.

The rules were not written by hand. QNX's policy generator wrote them by watching the programs run:

```
mkqnximage --type=qemu --secpol=develop --build     # boot it, run cspd, nodes and csptap with on -T <type>
cat /dev/secpolgenerate/policy > policy.txt         # on the target: everything that was needed, and no more
mkqnximage --type=qemu --secpol=secure --policy=policy.txt --build
```

`policy/qemu-image.secpol` is the whole file the test ran under. The one change by hand was to empty `cspd_t__run`. The generator grants what it sees a program ask for, and `cspd`'s own test of its ability lock is such a request. Under the generator `cspd` therefore logs `abilities NOT locked`, which is true there and nowhere else.

The paths are registered with `secpol_resmgr_attach()`, so a policy can also set their owner and permissions. That part has not been tried.

## Threads

- The main thread runs the resource manager loop. All of `open`, `read`, `write`, `devctl`, `poll`, unblock and close are handled here, one at a time, at the priority of whoever asked.
- A router thread runs `csp_route_work()`.
- A service thread answers CSP ping, ident, interface counters, uptime, memory and buffer requests addressed to `cspd`.
- A signal thread logs `SIGTERM` and `SIGINT` and exits.
- External interfaces bring their own receive threads (one for UDP).

The node table is shared between these and guarded by one mutex. `-p` gives the router and service threads a fixed priority.

## One thread less per node

libcsp hands every received frame from the interface's receive thread to a router thread. For a node whose only interface is the bus that hand-over buys nothing. `csp_qnxbus_route_inline()` makes the receive thread do the routing itself, and the application does not start a router thread. See part 4 of the benchmarks for what it saves.

It is for nodes that use connectionless CSP. libcsp's routing step is also what runs the timers of its reliable transport (RDP), so in this mode retransmissions and connection timeouts happen only when a frame arrives. Sends to the loopback address are not supported in this mode either.

## Limits

- 32 nodes, 16 queued frames per node, 4 tap readers. All compile time constants.
- One `read()` at a time per node.
- If a process forks and the parent dies while the child still holds the descriptor, the address stays taken until the child closes it or exits. The child cannot use it. The client library opens the bus close-on-exec, so this takes a deliberate `fork()` without `exec()`.
- Broadcast frames from a node go to every other local node and to `cspd`, but are not forwarded off the machine by the switch.
- `csptap` decodes the version 2 header only.
- Frames from the outside links are not authenticated by `cspd`. That is the job of CSP's HMAC and of the link.
