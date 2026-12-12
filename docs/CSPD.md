# cspd design

`cspd` puts the CSP bus behind a QNX resource manager. This note explains how it works and why it is built this way.

## The problem

A satellite's onboard software is a set of subsystems: power, attitude control, radio, payload. libcsp lets them talk, but it does not say how they share a machine. The common answers on Linux are to link everything into one process, where one bad pointer takes the whole bus down, or to run separate processes joined by a ZeroMQ proxy, where any process can send as any address and a crashed process is only noticed when it stops answering.

QNX already has the right tool. A resource manager is a process that owns a name in the path space and answers `open`, `read`, `write` and `devctl` messages for it. The kernel carries those messages, knows who sent each one, and tells the manager when a client goes away.

## Shape

```
  power (pid A)      attitude (pid B)     payload (pid C)
   libcsp             libcsp               libcsp
   QNXBUS iface       QNXBUS iface         QNXBUS iface
       |                  |                    |
       +----- MsgSend: write() / read() -------+
                          |
                   /dev/csp/bus
        +-----------------------------------+
        | cspd                              |
        |  node table: address -> connection|
        |  switch for local frames          |
        |  libcsp router  -> UDP / ZMQ / KISS -> ground
        +-----------------------------------+
```

Each node links libcsp and one extra file, `csp_if_qnxbus.c`, which is an ordinary libcsp interface. Its transmit function is a `write()` of one frame. Its receive thread sits in `read()`, which returns one frame. Application code uses `csp_connect`, `csp_send`, `csp_ping` and the rest as usual.

## Joining

A node opens `/dev/csp/bus` and sends `DCMD_CSP_ATTACH` with the address it wants. `cspd` checks that the address is inside the bus subnet, is not its own and is not taken, then records it against that open file (its OCB) together with the sender's pid, which comes from the kernel and not from the request.

`DCMD_CSP_INFO` returns the bus netmask and CSP version so a node does not have to be configured with them.

## Sending

`io_write` receives one frame. It parses the CSP header and compares the source address with the address the connection claimed. A mismatch is refused with `EPERM`, counted and logged. This check is only possible because the kernel identifies the connection. A proxy on a socket has no such knowledge.

If the destination is another local node the frame is handed to it directly. Otherwise it goes into libcsp's router queue inside `cspd`, which delivers it to `cspd`'s own services or forwards it out of an external interface.

## Receiving

`io_read` returns a queued frame if there is one. If not, it stores the receive id and returns without replying, which leaves the client blocked. When a frame for that node arrives, the switch calls `MsgReply()` on the stored id and the client's `read()` returns. No polling and no wakeup latency beyond the kernel's own.

Each node has a queue of 16 frames for the moments it is not blocked in `read()`. If it falls further behind, frames are dropped and counted against that node alone, so a stuck subsystem cannot exhaust shared buffers.

If a client blocked in `read()` receives a signal, the kernel sends an unblock pulse. `io_unblock` drops the stored receive id and fails the read with `EINTR`.

## Leaving

`io_close_ocb` runs when the last descriptor closes. That includes every way a process can die, because the kernel closes a dead process's connections. The handler frees the address and logs the event. In the tests the address of a process killed with `kill -9` is free by the time the test looks, 0.3 seconds later, and the rest of the bus keeps answering throughout.

## If cspd itself dies

Nodes see their `read()` fail, close the descriptor and retry the open and attach every 200 ms. When `cspd` is back they rejoin with their old addresses and traffic resumes. Frames sent in the gap are lost, which CSP's reliable transport (RDP) is there to cover.

## Privilege

Registering a path needs root (or the `PROCMGR_AID_PATHSPACE` ability). `cspd` registers its three paths, then switches to the uid and gid given with `-U` and never needs root again. One consequence: a CSP reboot request sent to the router does nothing, because an ordinary user cannot reboot the system.

The paths are registered with `secpol_resmgr_attach()`. Under a QNX security policy the policy file can set the owner and permissions of `/dev/csp/*`. Without one it behaves like `resmgr_attach()`, which is the only way it has been run so far.

## Threads

- The main thread runs the resource manager loop. All of `open`, `read`, `write`, `devctl`, unblock and close are handled here, one at a time.
- A router thread runs `csp_route_work()`.
- A service thread answers CSP ping, ident, uptime, memory and buffer requests addressed to `cspd`.
- External interfaces bring their own receive threads (one for UDP).

The node table is shared between the main thread and the router thread and guarded by one mutex.

## Limits

- 32 nodes, 16 queued frames per node. Both are compile time constants.
- One `read()` at a time per node.
- No `select()`/`poll()` support on the bus device yet, so a node needs a thread blocked in `read()`. The supplied interface does that.
- Broadcast frames from a node go to every other local node and to `cspd`, but are not forwarded off the machine by the switch.
