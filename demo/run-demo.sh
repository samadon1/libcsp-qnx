#!/bin/bash
# Runs the whole demo and prints a transcript.
#
#   demo/run-demo.sh <user@target>
#
# Needs: ./build.sh x86_64 and scripts/build-ground.sh already run, a QNX 8.0
# target reachable by SSH key, password free sudo for that user on the target.
#
# shellcheck disable=SC2029  # commands are meant to expand here and run there
#
# Satellite side (QNX): cspd, a supervisor, and three subsystem processes.
# Ground side (this Linux host): gs, built on upstream libcsp without changes.
set -uo pipefail

T=${1:?usage: run-demo.sh <user@target>}
A=${2:-x86_64}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=$ROOT/build/cspd-$A
IP=$(ssh -G "$T" | awk '$1 == "hostname" { print $2 }')
HOST_IP=$(ssh "$T" 'echo $SSH_CLIENT' | cut -d' ' -f1)
GS="$ROOT/build/ground/gs $IP"

step()   { echo; echo "### $*"; }
ground() { echo "ground\$ gs $*"; $GS "$@"; }
sat()    { echo "qnx\$ $*"; ssh "$T" "cd sat && $*"; }
quiet()  { ssh "$T" "cd sat && $*"; }

ssh "$T" 'slay -f satsup subsystem cspnode cspd > /dev/null 2>&1; rm -rf sat; mkdir -p sat'
scp -q "$B/cspd" "$B/busprobe" "$B/csptap" "$B/cspnode" "$B/demo/satsup" "$B/demo/subsystem" "$T":sat/

echo "Satellite: $(ssh "$T" uname -a)"
echo "Ground:    $(uname -sr), upstream libcsp, unmodified"

step "1. Start the bus: the router, then a supervisor that starts three subsystems"
echo "qnx\$ sudo ./cspd -v -U \$(id -u):\$(id -g) -u $HOST_IP &"
quiet "(sudo -n ./cspd -v -U \$(id -u):\$(id -g) -u $HOST_IP > cspd.log 2>&1 &); sleep 0.5"
echo "qnx\$ ./satsup -d 2000 . &"
quiet "(./satsup -d 2000 . > satsup.log 2>&1 &); sleep 1"
sat "ls -l /dev/csp"
sat "cat /dev/csp/nodes"

step "2. The ground station finds every process on the bus"
ground scan

step "3. Telemetry and commands"
ground tlm eps
ground cmd eps heater on
ground tlm eps
ground cmd adcs point sun
ground cmd payload capture
ground cmd payload capture
ground tlm payload

step "4. A software fault: the ground sends the payload a command that makes it crash"
ground watch 1 | head -6
ground cmd payload crash
ground watch 4
sat "cat satsup.log"
sat "grep payload cspd.log"

step "5. An operator kills the power subsystem with kill -9"
echo "qnx\$ kill -9 \$(awk '\$2 == \"eps\" { print \$3 }' /dev/csp/nodes)      # the pid comes from the bus itself"
quiet "kill -9 \$(awk '\$2 == \"eps\" { print \$3 }' /dev/csp/nodes); sleep 0.2"
sat "cat /dev/csp/nodes"
ground watch 3

step "6. A process tries to send a frame as another node"
sat "./busprobe spoof 20 17"
sat "grep refused cspd.log"

step "7. A hostile process asks the router to read its memory, write it, change its routes and reboot, while the tap watches"
echo "qnx\$ ./csptap -c 8 &"
echo "qnx\$ ./cspnode -a 23 -n attacker -p 16 -c 3 -k -q"
quiet "(./csptap -c 8 > tap.out 2>&1 &); for i in 1 2 3 4 5 6 7 8 9 10; do grep -q 'tap readers 1,' /dev/csp/stats && break; sleep 0.2; done; ./cspnode -a 23 -n attacker -p 16 -c 3 -k -q; sleep 0.5; cat tap.out"
sat "grep 'service requests refused' /dev/csp/stats"

step "8. The router itself is restarted under the running subsystems"
quiet "slay -f cspd > /dev/null 2>&1; sleep 0.3"
echo "qnx\$ slay cspd; ls /dev/csp"
quiet "ls /dev/csp 2>&1"
ground watch 1 | head -6
quiet "(sudo -n ./cspd -v -U \$(id -u):\$(id -g) -u $HOST_IP >> cspd.log 2>&1 &); sleep 1.5"
echo "qnx\$ sudo ./cspd ... &"
sat "cat /dev/csp/nodes"
ground watch 1 | head -6

step "9. How fast can a crashed subsystem be back? Supervisor restart delay set to 0"
quiet "slay -f satsup > /dev/null 2>&1; sleep 0.5; slay -f subsystem > /dev/null 2>&1; (./satsup -d 0 . > satsup0.log 2>&1 &); sleep 1.5"
for _ in 1 2 3 4 5; do ground recover payload; sleep 0.5; done

step "10. State at the end"
sat "cat /dev/csp/nodes"
sat "cat /dev/csp/stats"
sat "sudo slog2info -b cspd | tail -6"

ssh "$T" 'slay -f satsup > /dev/null 2>&1; sleep 0.3; slay -f subsystem cspd > /dev/null 2>&1' || true
