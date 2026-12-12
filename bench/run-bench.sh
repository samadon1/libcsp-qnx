#!/bin/bash
# shellcheck disable=SC2086  # $PIN and $t are meant to split, or to vanish when empty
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
# 1.  quiet machine, four payload sizes
# 1b. the same on one CPU (the baseline for 2 and 3)
# 1c. the ZeroMQ hub tuned: ipc sockets, broker at the nodes' priority (PARTS=1c)
# 2.  one CPU, kept busy by work of middling priority, the two nodes above it
# 3.  one CPU, three low priority nodes flooding a fourth
# 4.  cspd with routing on the receive thread (csp_qnxbus_route_inline)
# 5.  the measured node itself flooded with low priority frames
# 5b. the hub again with the flood held to a fixed rate (PARTS=5b, FLOOD_RATE=n)
#
# PARTS="4 5" ./run-bench.sh ... runs only those parts.
# PARTS=demo ./run-bench.sh     is a 15 second version of part 2.

cd "$(dirname "$0")" || exit 2
N=${1:-100000}
CSV=${2:-bench.csv}
PARTS=" ${PARTS:-1 1b 2 3 4 5} "
want() { case $PARTS in *" $1 "*) return 0 ;; esac; return 1; }
export LD_LIBRARY_PATH=$PWD/lib
ID="$(id -u):$(id -g)"
PIN=""   # "-C 0" in parts 2 and 3

# What the flooding nodes managed, and how often the flooded node had no buffer.
floods() {
	grep -h "flood from" flood.*.out
	n=$(cat flood.*.out echo.out 2> /dev/null | grep -c "Failed to get csp_buffer")
	[ "$n" -gt 0 ] && echo "      the flooded node had no buffer for an arriving frame $n times"
	rm -f flood.*.out echo.out
}
quiet() { slay -f cspbench zmqproxy cspd > /dev/null 2>&1; sudo -n slay -f cspd > /dev/null 2>&1; sleep 0.6; }
# shellcheck disable=SC2086
transport_up() { # <bus|zmq|udp> [priority of the broker]
	case $1 in
		bus) # shellcheck disable=SC2024
			sudo -n on -p 10 $PIN ./cspd -U "$ID" > cspd.log 2>&1 &
			for _ in 1 2 3 4 5 6 7 8 9 10; do [ -e /dev/csp/bus ] && break; sleep 0.2; done ;;
		zmq) on -p "${2:-10}" $PIN ./zmqproxy > /dev/null 2>&1 &
			sleep 0.5 ;;
		zmqipc) rm -f /tmp/cspbench-in /tmp/cspbench-out
			on -p "${2:-10}" $PIN ./zmqproxy -s ipc:///tmp/cspbench-in -p ipc:///tmp/cspbench-out > /dev/null 2>&1 &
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
	if [ -n "${HOG:-}" ]; then
		# Only now, so that the broker has had the CPU to start up.
		on $PIN ./cspbench -P 20 -T 300 hog &
		sleep 0.3
	fi
	# shellcheck disable=SC2046,SC2086
	# Started at its own priority: launched at the shell's, it would sit
	# behind the load before it could raise itself.
	on -p "${P#-P }" $PIN ./cspbench $(args "$t" a) -a 17 $P -d 18 -n "$n" -s "$size" -l "$label" -o "$CSV" ping
}

quiet
[ -f "$CSV" ] || echo "label,bytes,samples,lost,min_us,p50_us,p90_us,p99_us,p999_us,max_us,mean_us,roundtrips_per_s" >> "$CSV"
uname -a
if want demo; then
	echo "2000 round trips per line. Times in microseconds."
else
	echo "$N round trips per line in part 1, a fifth of that in parts 2 and 3. Times in microseconds."
fi
echo

SHORT=$((N / 5))

if want 1; then
echo "== 1. quiet machine"
for t in bus zmq udp; do
	for size in 8 64 128 250; do
		pair $t "$t quiet" 0 "$N" $size; quiet
	done
done
echo
fi

if want 1b; then
PIN="-C 0"
echo "== 1b. one CPU, otherwise quiet (the baseline for parts 2 and 3)"
for t in bus zmq udp; do
	pair $t "$t one CPU" 0 "$SHORT" 64; quiet
done
echo
fi

if want 2; then
PIN="-C 0"
echo "== 2. one CPU, busy at priority 20, both nodes at priority 30"
HOG=1
for t in bus zmq udp; do
	pair $t "$t busy" 30 "$SHORT" 64
	quiet
done
pair zmq "zmq busy, proxy at 30" 30 "$SHORT" 64 30
quiet
HOG=""
echo
fi

if want demo; then
# The heart of part 2 in about 15 seconds, for showing to people.
PIN="-C 0"
echo "== one CPU, busy at priority 20, both nodes at priority 30"
HOG=1
for t in bus zmq udp; do
	pair $t "$t busy" 30 2000 64
	quiet
done
HOG=""
echo
fi

if want 1c; then
echo "== 1c. the hub given its best chance: local sockets instead of TCP, and the broker raised to the nodes' priority"
PIN=""
pair zmqipc "zmq ipc quiet" 0 "$SHORT" 64; quiet
PIN="-C 0"
pair zmqipc "zmq ipc one CPU" 0 "$SHORT" 64; quiet
HOG=1 pair zmqipc "zmq ipc busy, proxy at 30" 30 "$SHORT" 64 30; quiet
PIN=""
echo
fi

if want 3; then
PIN="-C 0"
echo "== 3. one CPU, three nodes at priority 9 flooding a fourth, both measured nodes at priority 30"
for t in bus zmq; do
	transport_up $t
	on $PIN ./cspbench -t $t -a 22 -P 10 echo > echo.out 2>&1 &
	for a in 19 20 21; do on $PIN ./cspbench -t $t -a $a -P 9 -d 22 -s 200 -T 300 flood > /dev/null 2> flood.$a.out & done
	sleep 0.5
	on $PIN ./cspbench -t $t -a 18 -P 30 echo > /dev/null 2>&1 &
	sleep 0.6
	on -p 30 $PIN ./cspbench -t $t -a 17 -P 30 -d 18 -n "$SHORT" -s 64 -l "$t flooded" -o "$CSV" ping
	quiet; floods
done
echo
fi

if want 4; then
echo "== 4. cspd, frames routed on the receive thread instead of a router thread"
for pin in "" "-C 0"; do
	PIN=$pin
	transport_up bus
	on $PIN ./cspbench -t bus -a 18 -I echo > /dev/null 2>&1 &
	sleep 0.6
	on $PIN ./cspbench -t bus -a 17 -I -d 18 -n "$N" -s 64 -l "bus inline${pin:+ one CPU}" -o "$CSV" ping
	quiet
done
echo
fi

# flooded_node <list of transports> <extra flood options>
flooded_node() {
	local list=$1 rate=$2 t c label
	for t in $list; do
		for c in 3 0; do
			transport_up $t
			./cspbench -t $t -a 18 echo > echo.out 2>&1 &
			sleep 0.6
			for a in 19 20 21; do ./cspbench -t $t -a $a -c 3 -d 18 -s 200 -T 300 $rate flood > /dev/null 2> flood.$a.out & done
			sleep 1
			if [ $c = 0 ]; then label="$t${rate:+ paced}, pings critical"; else label="$t${rate:+ paced}, pings low like the flood"; fi
			./cspbench -t $t -a 17 -c $c -d 18 -n "$FEW" -w 50 -s 64 -l "$label" -o "$CSV" ping
			quiet; floods
		done
	done
}
PIN=""
FEW=$((N / 25))
if want 5; then
	echo "== 5. the echo node itself flooded with low priority frames by three nodes"
	echo "      (a lost round trip costs the 200 ms timeout, so fewer samples: $FEW)"
	flooded_node "bus zmq" ""
	echo
fi
if want 5b; then
	# The hub again, with the flood held to what cspd let through in part 5.
	echo "== 5b. the same through the hub, each flooding node held to ${FLOOD_RATE:-25000} frames a second"
	echo "      (a lost round trip costs the 200 ms timeout, so fewer samples: $FEW)"
	flooded_node "zmq" "-r ${FLOOD_RATE:-25000}"
fi
