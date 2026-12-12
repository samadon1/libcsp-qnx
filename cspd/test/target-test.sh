#!/bin/bash
# Runs on the QNX target, in a directory holding cspd, cspnode and busprobe.
# Exercises cspd and prints one PASS or FAIL line per check.
#
#   ./target-test.sh [ground-station-ip]
#
# cspd needs root to register /dev/csp, then gives it up (-U).

cd "$(dirname "$0")" || exit 2
GROUND=${1:-172.31.1.1}
ID="$(id -u):$(id -g)"
pass=0; fail=0

ok()   { echo "PASS  $1"; pass=$((pass + 1)); }
bad()  { echo "FAIL  $1"; [ -n "${2:-}" ] && printf '%s\n' "$2" | sed 's/^/        /'; fail=$((fail + 1)); }
# expect <description> <text that must appear> <command...>
expect() {
	local desc=$1 want=$2; shift 2
	local out; out=$("$@" 2>&1)
	if echo "$out" | grep -q -- "$want"; then ok "$desc"; else bad "$desc" "$out"; fi
}
start_cspd() {
	# The log is ours on purpose: only cspd itself needs root.
	# shellcheck disable=SC2024
	sudo -n ./cspd -v -U "$ID" -u "$GROUND" -o 30:0 >> cspd.log 2>&1 &
	for _ in 1 2 3 4 5 6 7 8 9 10; do [ -e /dev/csp/bus ] && return 0; sleep 0.2; done
	return 1
}
stop_all() { slay -f cspnode busstress cspd > /dev/null 2>&1; sleep 0.3; }

stop_all; rm -f cspd.log
uname -a
echo

echo "== start"
if start_cspd; then ok "cspd registers /dev/csp/bus"; else bad "cspd registers /dev/csp/bus" "$(cat cspd.log)"; exit 1; fi
expect "cspd gave up root after registering" "uid $(id -u)" cat cspd.log
expect "/dev/csp/nodes and /dev/csp/stats exist" "stats" ls /dev/csp
expect "/dev/csp/stats lists the bus and the ground link" "UDP" cat /dev/csp/stats

echo "== nodes"
./cspnode -a 17 -n power > node17.log 2>&1 &
./cspnode -a 18 -n payload > node18.log 2>&1 &
PAYLOAD=$!
sleep 0.5
expect "node 17 attached" "^17 .*power" cat /dev/csp/nodes
expect "node 18 attached" "^18 .*payload" cat /dev/csp/nodes
expect "node to node ping through cspd (19 to 17)" "20 of 20 pings answered" ./cspnode -a 19 -n test -p 17 -c 20 -q
expect "node pings cspd itself (19 to 16)" "20 of 20 pings answered" ./cspnode -a 19 -n test -p 16 -c 20 -q
expect "cspd answers a free memory request after giving up its privileges" "node 16: [1-9][0-9]* bytes" ./cspnode -a 19 -n test -p 16 -c 1 -m -q
expect "200 byte payload" "20 of 20 pings answered" ./cspnode -a 19 -n test -p 18 -c 20 -s 200 -q

echo "== what cspd refuses"
expect "second process cannot take address 17" "Address already in use" ./busprobe attach 17
expect "address outside the bus subnet is refused" "attach as 40: [A-Z]" ./busprobe attach 40
expect "the router's own address is refused" "attach as 16: [A-Z]" ./busprobe attach 16
expect "an address reserved for another user is refused (-o 30:0)" "attach as 30: Permission denied" ./busprobe attach 30
expect "write before attaching is refused" "write before attach: [A-Z]" ./busprobe raw
out=$(./busprobe spoof 20 17 2>&1)
if echo "$out" | grep -q "source 17 sent by node 20: Operation not permitted" && echo "$out" | grep -q "source 20 sent by node 20: accepted"; then
	ok "node 20 cannot send a frame that claims to come from node 17"
else
	bad "node 20 cannot send a frame that claims to come from node 17" "$out"
fi
expect "the refusal is logged" "refused frame" cat cspd.log

echo "== a node dies"
kill -9 $PAYLOAD
wait $PAYLOAD 2> /dev/null
sleep 0.3
if grep -q "^18 " /dev/csp/nodes; then bad "address 18 released after kill -9" "$(cat /dev/csp/nodes)"; else ok "address 18 released after kill -9"; fi
expect "cspd logged the detach" "node 18 (payload) detached" cat cspd.log
expect "pings to the dead node go unanswered" "0 of 2 pings answered" ./cspnode -a 19 -n test -p 18 -c 2 -q
expect "the rest of the bus still answers" "20 of 20 pings answered" ./cspnode -a 19 -n test -p 17 -c 20 -q
./cspnode -a 18 -n payload > node18.log 2>&1 &
sleep 0.5
expect "restarted node rejoins with the same address" "20 of 20 pings answered" ./cspnode -a 19 -n test -p 18 -c 20 -q

echo "== cspd restarts"
slay -f cspd > /dev/null 2>&1
sleep 0.5
if [ -e /dev/csp/bus ]; then bad "/dev/csp is gone while cspd is down"; else ok "/dev/csp is gone while cspd is down"; fi
start_cspd
sleep 1
expect "node 17 rejoined on its own" "^17 .*power" cat /dev/csp/nodes
expect "node 18 rejoined on its own" "^18 .*payload" cat /dev/csp/nodes
expect "traffic flows again" "20 of 20 pings answered" ./cspnode -a 19 -n test -p 17 -c 20 -q

echo "== system log"
expect "events are in the QNX system log (slog2info)" "attached" sudo -n slog2info -b cspd

echo "== round trip time, node to node through cspd (1000 pings)"
./cspnode -a 19 -n test -p 17 -c 1000 -q

echo
echo "== /dev/csp/nodes"; cat /dev/csp/nodes
echo "== /dev/csp/stats"; cat /dev/csp/stats
echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
