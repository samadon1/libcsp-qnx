#!/bin/bash
# Runs on the QNX target, in a directory holding cspbench, zmqproxy, cspd and
# the ZeroMQ library (lib/). Compares CSP round trips between two processes
# over cspd, over libcsp's ZeroMQ hub and over libcsp's UDP interface.
#
#   ./run-bench.sh [samples-per-point] [csv-file]
#
# Parts 2 and 3 put everything on CPU 0, where the contest is, and leave the
# other CPUs to the rest of the system. Brokers are started at the normal
# priority, 10, as they would be on a real system.
#
# 1. quiet machine, four payload sizes
# 2. one CPU, kept busy by work of middling priority, the two nodes above it
# 3. one CPU, three low priority nodes flooding a fourth

cd "$(dirname "$0")" || exit 2
N=${1:-100000}
CSV=${2:-bench.csv}
export LD_LIBRARY_PATH=$PWD/lib
ID="$(id -u):$(id -g)"
PIN=""   # "-C 0" in parts 2 and 3

quiet() { slay -f cspbench zmqproxy cspd > /dev/null 2>&1; sleep 0.4; }
# shellcheck disable=SC2086
transport_up() { # <bus|zmq|udp> [priority of the broker]
	case $1 in
		bus) # shellcheck disable=SC2024
			sudo -n on -p 10 $PIN ./cspd -U "$ID" > cspd.log 2>&1 &
			for _ in 1 2 3 4 5 6 7 8 9 10; do [ -e /dev/csp/bus ] && break; sleep 0.2; done ;;
		zmq) on -p "${2:-10}" $PIN ./zmqproxy > /dev/null 2>&1 &
			sleep 0.5 ;;
	esac
}
args() { # <bus|zmq|udp> <a|b>   transport options for node a (client) or b (echo)
	case $1 in
		udp) if [ "$2" = a ]; then echo "-t udp:5001:5002"; else echo "-t udp:5002:5001"; fi ;;
		*) echo "-t $1" ;;
	esac
}
# shellcheck disable=SC2086
# pair <transport> <label> <thread-priority or 0> <samples> <size> [broker priority]
pair() {
	local t=$1 label=$2 prio=$3 n=$4 size=$5 P="-P 10"
	[ "$prio" -gt 0 ] && P="-P $prio"
	transport_up "$t" "${6:-}"
	# shellcheck disable=SC2046,SC2086
	on $PIN ./cspbench $(args "$t" b) -a 18 $P echo > /dev/null 2>&1 &
	sleep 0.6
	# shellcheck disable=SC2046,SC2086
	on $PIN ./cspbench $(args "$t" a) -a 17 $P -d 18 -n "$n" -s "$size" -l "$label" -o "$CSV" ping
}

quiet; rm -f "$CSV"
echo "label,bytes,samples,lost,min_us,p50_us,p90_us,p99_us,p999_us,max_us,mean_us,roundtrips_per_s" > "$CSV"
uname -a
echo "$N round trips per line in part 1, a fifth of that in parts 2 and 3. Times in microseconds."
echo

echo "== 1. quiet machine"
for t in bus zmq udp; do
	for size in 8 64 128 250; do
		pair $t "$t quiet" 0 "$N" $size; quiet
	done
done

echo
PIN="-C 0"
SHORT=$((N / 5))
echo "== 1b. one CPU, otherwise quiet (the baseline for parts 2 and 3)"
for t in bus zmq udp; do
	pair $t "$t one CPU" 0 "$SHORT" 64; quiet
done

echo
echo "== 2. one CPU, busy at priority 20, both nodes at priority 30"
for t in bus zmq udp; do
	on $PIN ./cspbench -P 20 -T 300 hog &
	sleep 0.3
	pair $t "$t busy" 30 "$SHORT" 64
	quiet
done
on $PIN ./cspbench -P 20 -T 300 hog &
sleep 0.3
pair zmq "zmq busy, proxy at 30" 30 "$SHORT" 64 30
quiet

echo
echo "== 3. one CPU, three nodes at priority 9 flooding a fourth, both measured nodes at priority 30"
for t in bus zmq; do
	transport_up $t
	on $PIN ./cspbench -t $t -a 22 -P 10 echo > /dev/null 2>&1 &
	for a in 19 20 21; do on $PIN ./cspbench -t $t -a $a -P 9 -d 22 -s 200 -T 300 flood > /dev/null 2>&1 & done
	sleep 0.5
	on $PIN ./cspbench -t $t -a 18 -P 30 echo > /dev/null 2>&1 &
	sleep 0.6
	on $PIN ./cspbench -t $t -a 17 -P 30 -d 18 -n "$SHORT" -s 64 -l "$t flooded" -o "$CSV" ping
	quiet
done
