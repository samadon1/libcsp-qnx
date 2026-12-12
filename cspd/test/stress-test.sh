#!/bin/bash
# shellcheck disable=SC2001  # sed is clearer than parameter expansion for indenting
# Runs on the QNX target, in a directory holding cspd, cspnode, busprobe and
# busstress. Tries to break cspd the way a faulty or hostile local process
# would, and checks that the bus keeps working for everyone else.
#
#   ./stress-test.sh

cd "$(dirname "$0")" || exit 2
ID="$(id -u):$(id -g)"
pass=0; fail=0

ok()   { echo "PASS  $1"; pass=$((pass + 1)); }
bad()  { echo "FAIL  $1"; [ -n "${2:-}" ] && printf '%s\n' "$2" | sed 's/^/        /'; fail=$((fail + 1)); }
expect() {
	local desc=$1 want=$2; shift 2
	local out; out=$("$@" 2>&1)
	if echo "$out" | grep -q -- "$want"; then ok "$desc"; else bad "$desc" "$out"; fi
}
refuse() {
	local desc=$1 unwanted=$2; shift 2
	local out; out=$("$@" 2>&1)
	if echo "$out" | grep -q -- "$unwanted"; then bad "$desc" "$out"; else ok "$desc"; fi
}
start_cspd() {
	# shellcheck disable=SC2024
	sudo -n ./cspd -U "$ID" "$@" >> cspd.log 2>&1 &
	for _ in 1 2 3 4 5 6 7 8 9 10; do [ -e /dev/csp/bus ] && return 0; sleep 0.2; done
	return 1
}
stop_all() { slay -f cspnode busstress cspd > /dev/null 2>&1; sleep 0.4; }
memory() { pidin -p cspd mem 2> /dev/null | awk '$2 == 1 { print $(NF-2), $(NF-1), $NF; exit }'; }
alive() { ./cspnode -a 22 -n check -p "$1" -c 50 -q 2>&1 | tail -1; }

stop_all; rm -f cspd.log
uname -a
echo

echo "== options that make no sense are refused at start"
for args in "-V 3" "-V 1 -m 10" "-m 15" "-a 99999" "-U 0:0" "-l 70000" "-D 20:18" "-D 20:18:200" "-D 20:18:20x" "-C 17:4" "-C 17" "-C 40:3" "-C 16:3" "-S 63" "-S x"; do
	# shellcheck disable=SC2086
	# Refused means: it has exited, and it said why itself.
	# shellcheck disable=SC2024
	sudo -n ./cspd $args -d /dev/csp-bad > badopt.out 2>&1 &
	pid=$!
	sleep 0.4
	if pidin ar | grep -q "[c]sp-bad"; then
		bad "cspd $args"; sudo -n slay -f cspd > /dev/null 2>&1
	elif grep -q "^cspd: " badopt.out; then
		ok "cspd $args is refused"
	else
		bad "cspd $args is refused" "$(cat badopt.out)"
	fi
	wait $pid 2> /dev/null
done

start_cspd || { bad "cspd starts" "$(cat cspd.log)"; exit 1; }
./cspnode -a 21 -n quiet > /dev/null 2>&1 &
sleep 0.5
before=$(memory)
echo
echo "cspd memory before: $before"

echo "== taking addresses"
expect "one process cannot take every address" "one process holds 1 address, next one refused: Too many links" ./busstress fill 0
pids=""
for a in 17 18 19 20; do ./busstress churn $a 2000 > "churn$a.out" & pids="$pids $!"; done
# shellcheck disable=SC2086
wait $pids
expect "four processes join, send and leave 2000 times each" "^4$" sh -c "cat churn17.out churn18.out churn19.out churn20.out | grep -c '2000 of 2000'"
cat churn1?.out churn20.out | sed 's/^/      /'
expect "no address is left behind" "^1$" sh -c "grep -c '^[0-9]' /dev/csp/nodes"

echo "== descriptors that are not the owner's"
out=$(./busstress inherit 17)
echo "$out" | sed 's/^/      /'
if echo "$out" | grep -q ACCEPTED; then bad "a forked child cannot use its parent's address"; else ok "a forked child cannot use its parent's address"; fi
out=$(./busstress shortread 17)
echo "$out" | sed 's/^/      /'
expect "a read too small for a frame is refused, not cut short" "8 byte buffer: Message too long" echo "$out"

echo "== floods"
./busstress sink 18 3 > sink.out & p=$!
sleep 0.3
./busstress flood 17 18 50000 | sed 's/^/      /'
wait $p; sed 's/^/      /' sink.out
expect "after a flood at a reading node, the bus answers" "50 of 50" alive 21

./busstress stall 19 4 > /dev/null & p1=$!
sleep 0.3
./busstress flood 17 19 20000 > flood.out & p2=$!
expect "during a flood at a node that never reads, others get every ping" "200 of 200" ./cspnode -a 22 -n check -p 21 -c 200 -q
wait $p1 $p2; sed 's/^/      /' flood.out

./busstress flood 17 16 50000 | sed 's/^/      /'
./busstress flood 17 1 50000 | sed 's/^/      /'
./busstress flood 17 16383 20000 | sed 's/^/      /'
./busstress flood 17 25 20000 | sed 's/^/      /'
sleep 0.5
expect "after floods at cspd, off the bus, broadcast and at nobody: nodes answer" "50 of 50" alive 21
expect "and cspd itself answers" "50 of 50" alive 16
expect "every libcsp buffer is back" "free buffers 15" cat /dev/csp/stats

./busstress flood 17 16 200000 > flood.out & p=$!
expect "during a flood at cspd, node to node traffic is untouched" "200 of 200" ./cspnode -a 22 -n check -p 21 -c 200 -q
wait $p

echo "== random input"
for seed in 1 2 3 4 5; do ./busstress fuzz 17 20000 $seed | sed 's/^/      /'; done
expect "after 100000 random writes, reads and devctls: nodes answer" "50 of 50" alive 21
expect "and cspd itself answers" "50 of 50" alive 16

echo "== requests cspd must never serve"
out=$(./cspnode -a 23 -n attacker -p 16 -c 20 -k -q 2>&1)
echo "$out" | sed 's/^/      /'
if echo "$out" | grep -q ANSWERED; then bad "memory read, memory write and route change get no reply"; else ok "memory read, memory write and route change get no reply"; fi
expect "cspd is still there after them and after reboot and shutdown requests" "20 of 20" echo "$out"
expect "the refusals are counted" "service requests refused [1-9]" cat /dev/csp/stats

echo "== urgent frames go first"
./busstress order 19 2 > order.out & p=$!
sleep 0.5
./busstress prio 17 19
wait $p; sed 's/^/      /' order.out
expect "a critical frame sent after 40 low priority ones is read first" "read order: 255(critical) 0 1 2 " cat order.out
expect "it pushed out a low priority frame, not the other way round" "pushed out by more urgent ones [1-9]" cat /dev/csp/stats

echo "== the tap takes nothing until it is read"
held=$( (exec 3< /dev/csp/tap 4< /dev/csp/tap 5< /dev/csp/tap 6< /dev/csp/tap 7< /dev/csp/tap 8< /dev/csp/tap; grep "tap readers" /dev/csp/stats) 2>&1)
expect "six descriptors held open without a read leave the tap free" "tap readers 0," echo "$held"

echo "== poll() and the tap"
./busstress poll 19 3 > poll.out & p=$!
./csptap -c 5 > tap.out 2>&1 & t=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "tap readers 1," /dev/csp/stats && break; sleep 0.2; done
sleep 0.4
./busstress flood 17 19 2000 > /dev/null
wait $p; sed 's/^/      /' poll.out
expect "a node waiting in poll() is woken and reads its frames" "poll: node 19, [1-9][0-9]* frames read" cat poll.out
wait $t; sed 's/^/      /' tap.out
expect "csptap shows the traffic without being a node" "17:.* >    19:9 " cat tap.out

echo "== leaving the bus without exiting"
./cspnode -a 24 -n leaver -p 21 -c 5 -q -x 2 > leaver.out 2>&1 & p=$!
sleep 1
expect "a node joins as 24 and pings" "node 24 (leaver) attached, pid $p\$" sudo -n slog2info -b cspd
alive_now=no; kill -0 $p 2> /dev/null && alive_now=yes
gone=yes; grep -q "^24 " /dev/csp/nodes && gone=no
expect "csp_qnxbus_close() releases the address while the process lives" "alive yes, address gone yes" echo "alive $alive_now, address gone $gone"
wait $p; expect "and the process carries on" "left the bus" cat leaver.out

echo "== memory"
after=$(memory)
echo "cspd memory after:  $after"
if [ -n "$before" ] && [ "$before" = "$after" ]; then ok "cspd memory use is unchanged"; else bad "cspd memory use is unchanged" "$before / $after"; fi
expect "log lines were held back, not written without limit" "log lines held back [1-9]" cat /dev/csp/stats
lines=$(wc -l < cspd.log)
echo "      cspd wrote $lines lines to stderr"

echo "== stopping"
cspd_pid=$(pidin -p cspd -F "%a" | sed -n 2p | tr -d ' ')
slay cspd > /dev/null 2>&1; sleep 0.5
expect "SIGTERM is logged before cspd goes" "cspd\.$cspd_pid .*stopping on signal 15" sudo -n slog2info -b cspd
slay -f cspnode > /dev/null 2>&1

echo "== traffic rules (-D 20:18:9: node 20 may not send to node 18, port 9)"
start_cspd -D 20:18:9
./busstress sink 18 3 > sink.out & p=$!
sleep 0.3
expect "the forbidden sender is refused" "0 accepted, 10 refused, last error: Permission denied" ./busstress flood 20 18 10
expect "another sender to the same place is not" "10 accepted, 0 refused" ./busstress flood 17 18 10
./busstress flood 20 16383 10 > /dev/null
./busstress flood 17 16383 10 > /dev/null
expect "the refusals are counted, the forbidden sender's broadcasts included" "refused by a rule 20," cat /dev/csp/stats
wait $p; expect "a broadcast is no way round the rule, and an allowed sender's broadcast still arrives" "received 20 frames" cat sink.out
stop_all

echo "== priority ceiling (-C 17:3: node 17 may send low priority only)"
start_cspd -C 17:3
./busstress order 19 2 > order.out & p=$!
sleep 0.3
./busstress prio 17 19 8
wait $p; sed 's/^/      /' order.out
expect "its critical frame arrives, carried as low priority, behind the eight sent before it" "read order: 0 1 2 3 4 5 6 7 255$" cat order.out
expect "the change is counted" "priority lowered 1$" cat /dev/csp/stats
stop_all

echo "== frames nobody asked for (-S 16: a reply port takes only answers to the node's own requests)"
start_cspd
./cspnode -a 21 -n quiet > /dev/null 2>&1 &
sleep 0.5
./busstress inject 20 26 200000 > inject.out & p=$!
out=$(./cspnode -a 26 -n check -p 21 -c 200 -q 2>&1)
slay -f busstress > /dev/null 2>&1; wait $p 2> /dev/null
echo "$out" | sed 's/^/      /'
if echo "$out" | grep -q "200 of 200"; then
	echo "      (without -S the injected frames did not land on an open request this time)"
else
	echo "      (without -S a third node's frames are taken for answers: this is stock libcsp behaviour)"
fi
stop_all
start_cspd -S 16
./cspnode -a 21 -n quiet > /dev/null 2>&1 &
sleep 0.5
./busstress inject 20 26 200000 > inject.out & p=$!
expect "with -S, a node pings while another injects frames at its reply ports: every ping answered" "200 of 200" ./cspnode -a 26 -n check -p 21 -c 200 -q
expect "the refusals are counted" "not asked for [1-9][0-9][0-9][0-9]*," cat /dev/csp/stats
cspd_pid=$(pidin -p cspd -F "%a" | sed -n 2p | tr -d ' ')
expect "and logged with the reason" "cspd\.$cspd_pid .*refused frame from node 20 (inject) to 26 port [0-9]*: node 26 did not ask for it" sudo -n slog2info -b cspd
wait $p; sed 's/^/      /' inject.out
expect "not one injected frame was accepted" "inject: 20 -> 26, 0 accepted" cat inject.out
expect "the router's own answers still arrive" "50 of 50" alive 16
stop_all

echo "== sending rate limit (-R 500)"
start_cspd -R 500
./busstress sink 18 2 > /dev/null & p=$!
sleep 0.3
out=$(./busstress flood 17 18 5000)
echo "      $out"
accepted=$(echo "$out" | sed 's/.*, \([0-9]*\) accepted.*/\1/')
if [ "$accepted" -gt 0 ] && [ "$accepted" -lt 600 ]; then ok "a node sending 5000 frames at once gets about its burst through ($accepted)"; else bad "rate limit" "$out"; fi
wait $p
./busstress flood 17 21 400000 > /dev/null & p=$!
sleep 0.5
expect "the sender is the one charged (LIMITED column)" "^17 .* [1-9][0-9]*$" cat /dev/csp/nodes
wait $p
stop_all

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
