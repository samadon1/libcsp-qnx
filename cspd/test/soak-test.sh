#!/bin/bash
# shellcheck disable=SC2317  # the check functions are called by name through check()
# Runs on the QNX target, in the directory stress-test.sh uses. Keeps a cspd
# under mixed abuse for a long time and watches whether it leaks, slows down
# or stops answering.
#
#   ./soak-test.sh [seconds]     default 600

cd "$(dirname "$0")" || exit 2
ID="$(id -u):$(id -g)"
SECONDS_TO_RUN=${1:-600}
memory() { pidin -p cspd mem 2> /dev/null | awk '$2 == 1 { print $(NF-2), $(NF-1), $NF; exit }'; }

slay -f cspnode busstress csptap cspd > /dev/null 2>&1
sudo -n slay -f cspd > /dev/null 2>&1
sleep 0.4
uname -a
# shellcheck disable=SC2024
sudo -n ./cspd -U "$ID" -o 30:0 -D 20:18:9 -C 24:3 -S 16 > soak-cspd.log 2>&1 &
for _ in 1 2 3 4 5 6 7 8 9 10; do [ -e /dev/csp/bus ] && break; sleep 0.2; done
./cspnode -a 21 -n steady > /dev/null 2>&1 &
sleep 0.5
pid=$(pidin -p cspd -F "%a" | sed -n 2p | tr -d ' ')
first=$(memory)
echo "cspd pid $pid, memory at the start: $first"

start=$(perl -e 'print time')
round=0; asked=0; answered=0; rasked=0; ranswered=0; worst=""
while [ $(($(perl -e 'print time') - start)) -lt "$SECONDS_TO_RUN" ]; do
	round=$((round + 1))
	# Things that should leave nothing behind, all at once. Floods go at a
	# node that never reads, at the router, off the bus, and to everybody
	# from a node whose priority ceiling is "low" (-C 24:3).
	pids=""
	./busstress churn 17 500 > /dev/null & pids="$pids $!"
	./busstress churn 18 500 > /dev/null & pids="$pids $!"
	./busstress fuzz 19 5000 "$round" > /dev/null & pids="$pids $!"
	./busstress flood 20 25 5000 > /dev/null & pids="$pids $!"
	./busstress flood 20 1 2000 > /dev/null 2>&1 & pids="$pids $!"
	./busstress flood 22 16 5000 > /dev/null & pids="$pids $!"
	./busstress flood 24 16383 2000 > /dev/null & pids="$pids $!"
	./busstress stall 25 1 > /dev/null & pids="$pids $!"
	./csptap -c 200 > /dev/null 2>&1 &
	tap=$!
	./busstress inject 27 26 1000000 > /dev/null &
	inject=$!
	./cspnode -a 23 -n attacker -p 16 -c 2 -k -q > /dev/null 2>&1 & pids="$pids $!"
	# Meanwhile an honest node pings another and the router.
	out=$(./cspnode -a 26 -n check -p 21 -c 50 -q 2>&1 | grep "pings answered")
	got=${out%% of*}; asked=$((asked + 50)); answered=$((answered + ${got:-0}))
	out=$(./cspnode -a 26 -n check -p 16 -c 50 -q 2>&1 | grep "pings answered")
	got=${out%% of*}; rasked=$((rasked + 50)); ranswered=$((ranswered + ${got:-0}))
	kill $inject 2> /dev/null
	wait $inject 2> /dev/null
	# shellcheck disable=SC2086
	wait $pids
	kill $tap 2> /dev/null
	wait $tap 2> /dev/null
	if [ $((round % 10)) = 0 ]; then
		m=$(memory)
		echo "round $round, $(($(perl -e 'print time') - start)) s: memory $m, node pings answered $answered of $asked, $(grep -c '^[0-9]' /dev/csp/nodes) node(s) attached"
		[ "$m" != "$first" ] && worst=$m
	fi
done

sleep 1
last=$(memory)
echo
echo "rounds: $round"
echo "pings from one honest node to another during the abuse: $answered of $asked answered"
echo "pings to the router itself while it was being flooded:  $ranswered of $rasked answered (it sheds load from local nodes to keep buffers for the outside links)"
echo "cspd memory at the start: $first"
echo "cspd memory at the end:   $last"
grep -e "free buffers" -e "refused" -e "pushed" /dev/csp/stats
unasked=$(sed -n 's/.*not asked for \([0-9]*\),.*/\1/p' /dev/csp/stats)
fail=0
check() { # <description> <command...>
	local desc=$1; shift
	if "$@"; then echo "PASS  $desc"; else echo "FAIL  $desc"; fail=1; fi
}
same_pid() { [ "$(pidin -p cspd -F "%a" | sed -n 2p | tr -d ' ')" = "$pid" ]; }
all_answered() { [ "$answered" = "$asked" ]; }
steady_memory() { [ -n "$first" ] && [ "$first" = "$last" ] && [ -z "$worst" ]; }
buffers_back() { grep -q "free buffers 15" /dev/csp/stats; }
one_node() { [ "$(grep -c '^[0-9]' /dev/csp/nodes)" = 1 ]; }
check "cspd is the same process as at the start" same_pid
check "every ping was answered ($answered of $asked)" all_answered
check "memory use never changed (${worst:-$last})" steady_memory
check "every libcsp buffer is back" buffers_back
check "no address was left behind" one_node
injected() { [ "${unasked:-0}" -gt 1000 ]; }
check "frames injected at the honest node's reply ports were refused all along (${unasked:-0})" injected
slay -f cspnode busstress csptap cspd > /dev/null 2>&1
exit $fail
