# Demo by hand

Two terminals. One on the QNX target (the satellite), one on the Linux host (the ground). `demo/run-demo.sh` does all of this for you; these are the same steps typed out.

Build first, on the Linux host:

```sh
source ~/qnx800/qnxsdp-env.sh
./build.sh x86_64
scripts/build-ground.sh
scp build/cspd-x86_64/{cspd,busprobe} build/cspd-x86_64/demo/{satsup,subsystem} qnxuser@<target-ip>:sat/
```

## Satellite terminal (QNX)

```sh
cd ~/sat
sudo ./cspd -v -U $(id -u):$(id -g) -u <linux-host-ip> &     # the bus
./satsup -d 2000 . &                                         # starts eps, adcs, payload
ls -l /dev/csp
cat /dev/csp/nodes
```

## Ground terminal (Linux)

```sh
alias gs="build/ground/gs <target-ip>"
gs scan                      # who is up there
gs tlm eps                   # one line of telemetry
gs cmd eps heater on
gs cmd adcs point sun
gs cmd payload capture
gs watch                     # live view, leave it running (Ctrl-C to stop)
```

## Faults to inject while `gs watch` runs

From a second ground terminal, crash the payload with a command:

```sh
gs cmd payload crash
```

`payload` shows NO REPLY for about two seconds while `eps` and `adcs` carry on, then returns with `up=0s`.

On the satellite terminal:

```sh
kill -9 $(awk '$2 == "eps" { print $3 }' /dev/csp/nodes)     # kill the power subsystem
./busprobe spoof 20 17                                       # try to send as node 17
slay cspd                                                    # kill the router itself
sudo ./cspd -v -U $(id -u):$(id -g) -u <linux-host-ip> &     # bring it back, nodes rejoin
cat /dev/csp/nodes
cat /dev/csp/stats
sudo slog2info -b cspd
```

## What each program is

| Program | Runs on | What it is |
|---|---|---|
| `cspd` | QNX | The bus. See `docs/CSPD.md`. |
| `subsystem -r eps\|adcs\|payload` | QNX | One simulated subsystem per process. Port 10 returns telemetry, port 11 takes commands. |
| `satsup` | QNX | Starts the three subsystems and restarts any that dies. `-d` sets the restart delay in ms. |
| `busprobe` | QNX | Pokes `/dev/csp/bus` without libcsp to show what `cspd` refuses. |
| `gs` | Linux | Ground station on upstream libcsp. |

Addresses: ground 1, router 16, eps 17, adcs 18, payload 19.
