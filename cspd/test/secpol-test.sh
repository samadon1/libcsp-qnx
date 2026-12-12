#!/bin/sh
# Runs on a QNX target that enforces a security policy containing the
# rules in policy/cspd.secpol. docs/CSPD.md says how to build that image.
# Run as root from the directory holding cspd, cspnode, csptap and busprobe.

pass=0
fail=0
# within <seconds> <command...>: its output, and it is stopped if it is still
# running then, so that a check which should be refused cannot hang the test.
within() {
	limit=$1
	shift
	"$@" > within.out 2>&1 &
	wpid=$!
	(sleep "$limit"; kill $wpid 2> /dev/null) > /dev/null 2>&1 &
	wait $wpid 2> /dev/null
	cat within.out
}

expect() {
	what=$1
	pattern=$2
	shift 2
	out=$("$@" 2>&1)
	if echo "$out" | grep -q -e "$pattern"; then
		pass=$((pass + 1))
		echo "PASS  $what"
	else
		fail=$((fail + 1))
		echo "FAIL  $what"
		echo "$out" | head -5
	fi
}

uname -a
echo "policy in force: $(secpol -Q)"
echo

echo "== only the type cspd_t may register /dev/csp"
expect "a router started under a node's type cannot start" "Operation not permitted" within 3 on -T cspnode_t ./cspd -v

echo "== the real router, started as cspd_t"
on -T cspd_t ./cspd -v -U 1000:1000 -u 127.0.0.1 > cspd.log 2>&1 &
sleep 1
expect "it starts, with its UDP ground link open" "started: bus.*ground link UDP" cat cspd.log
expect "it has given up every ability" "abilities all denied and locked" cat cspd.log
expect "it now runs under a type the policy grants nothing" "cspd_t__run" pidin -F "%N %_" -p cspd

echo "== nodes, started as cspnode_t and as an ordinary user"
on -T cspnode_t -u 1000:1000 ./cspnode -a 17 -n power > /dev/null 2>&1 &
sleep 0.5
expect "a node reaches another node" "5 of 5 pings answered" on -T cspnode_t -u 1000:1000 ./cspnode -a 19 -n test -p 17 -c 5 -q
expect "a node reaches the router" "5 of 5 pings answered" on -T cspnode_t -u 1000:1000 ./cspnode -a 19 -n test -p 16 -c 5 -q
expect "the router still answers a free memory request" "node 16: [1-9][0-9]* bytes" on -T cspnode_t -u 1000:1000 ./cspnode -a 19 -n test -p 16 -c 1 -m -q
expect "a forged source address is still refused" "source 17 sent by node 20: Operation not permitted" on -T cspnode_t -u 1000:1000 ./busprobe spoof 20 17

echo "== the tap, started as csptap_t"
on -T csptap_t -u 0:1000 ./csptap -c 2 > tap.out 2>&1 &
tap=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q "tap readers 1," /dev/csp/stats && break; sleep 0.2; done
on -T cspnode_t -u 1000:1000 ./cspnode -a 19 -n test -p 17 -c 1 -q > /dev/null
(sleep 3; kill $tap 2> /dev/null) > /dev/null 2>&1 &
wait $tap 2> /dev/null
expect "it sees the traffic" "19:.*> *17:1" cat tap.out

echo "== a type the policy does not list for the router"
expect "it cannot open the bus, whatever user it runs as" "Operation not permitted" on -T cspd_t ./busprobe spoof 21 17
expect "it cannot open the tap" "Operation not permitted" within 3 on -T cspd_t ./csptap -c 1

slay -f cspnode > /dev/null 2>&1
slay -f cspd > /dev/null 2>&1
echo
echo "$pass passed, $fail failed"
[ "$fail" = 0 ]
