#!/bin/bash
# Runs on the QNX target, in the directory run-bench.sh uses, with trustcheck
# added. Parts 1 and 2 send the same CMP "read memory" request to a stock
# libcsp node on libcsp's ZeroMQ hub, then to the same node behind cspd with
# one rule. Parts 3 to 5 have one node ask another for its free memory while
# a third sends answers of its own: on the hub, behind cspd, and behind cspd
# started with -S. Part 6 is a harder case for -S, and part 7 checks that -S
# leaves RDP connections alone.

cd "$(dirname "$0")" || exit 2
export LD_LIBRARY_PATH=$PWD/lib
ID="$(id -u):$(id -g)"
quiet() { slay -f trustcheck zmqproxy cspd > /dev/null 2>&1; sudo -n slay -f cspd > /dev/null 2>&1; sleep 0.5; }
quiet
uname -a
echo

echo "== 1. A stock node on libcsp's ZeroMQ hub. Any other node sends it one frame."
./zmqproxy > /dev/null 2>&1 &
sleep 0.5
./trustcheck -t zmq -a 18 victim > victim.out 2>&1 &
sleep 1.5
./trustcheck -t zmq -a 23 -d 18 ping
./trustcheck -t zmq -a 23 -d 18 peek
sleep 1
./trustcheck -t zmq -a 23 -d 18 ping
echo "the node's own output:"
sed 's/^/    /' victim.out
if pidin ar | grep -q "[t]rustcheck -t zmq -a 18"; then echo "the node is still running"; else echo "the node is no longer running"; fi
quiet
echo

echo "== 2. The same node behind cspd started with -D '*:18:0' (nobody may send to node 18's management port)."
# shellcheck disable=SC2024
sudo -n ./cspd -v -U "$ID" -D '*:18:0' > cspd.log 2>&1 &
for _ in 1 2 3 4 5 6 7 8 9 10; do [ -e /dev/csp/bus ] && break; sleep 0.2; done
./trustcheck -t bus -a 18 victim > victim.out 2>&1 &
sleep 1.5
./trustcheck -t bus -a 23 -d 18 ping
./trustcheck -t bus -a 23 -d 18 peek
sleep 1
./trustcheck -t bus -a 23 -d 18 ping
echo "the node's own output:"
sed 's/^/    /' victim.out
if pidin ar | grep -q "[t]rustcheck -t bus -a 18"; then echo "the node is still running"; else echo "the node is no longer running"; fi
echo "cspd's log:"
grep "refused" cspd.log | sed 's/^/    /'
quiet
echo

# forged <transport> <pause> <part>: node 17 asks node 18, node 23 answers for it,
# sending a round of eight frames and then pausing that many microseconds.
forged() {
	./trustcheck -t "$1" -a 18 victim > victim.out 2>&1 &
	sleep 1.5
	echo "nobody interfering:"
	./trustcheck -t "$1" -a 17 -d 18 -n 20 ask | sed 's/^/    /'
	./trustcheck -t "$1" -a 23 -d 17 -n 8 -p "$2" forge > forge.out 2>&1 &
	forger=$!
	sleep 1.5
	echo "while node 23 sends its own answers to node 17:"
	./trustcheck -t "$1" -a 17 -d 18 ask | tee "part$3.out" | sed 's/^/    /'
	wait $forger
	sed 's/^/    /' forge.out | grep -v "Failed to get csp_buffer"
}

echo "== 3. Forged answers on libcsp's ZeroMQ hub. Node 17 asks node 18 how much memory it has free."
./zmqproxy > /dev/null 2>&1 &
sleep 0.5
# A round trip through the hub takes over a millisecond, so the forger can
# go slowly. Faster, and the hub itself falls over, which is a different test.
forged zmq 1000 3
quiet
echo

echo "== 4. The same behind cspd with its defaults."
# shellcheck disable=SC2024
sudo -n ./cspd -U "$ID" > cspd.log 2>&1 &
for _ in 1 2 3 4 5 6 7 8 9 10; do [ -e /dev/csp/bus ] && break; sleep 0.2; done
forged bus 300 4
quiet
echo

echo "== 5. The same behind cspd started with -S 16 (a reply port takes only what its node asked for)."
# shellcheck disable=SC2024
sudo -n ./cspd -U "$ID" -S 16 > cspd.log 2>&1 &
for _ in 1 2 3 4 5 6 7 8 9 10; do [ -e /dev/csp/bus ] && break; sleep 0.2; done
forged bus 300 5
grep "not asked for" /dev/csp/stats | sed 's/^ */cspd counted: /'
quiet
echo

echo "== 6. With -S 16 again, but node 17 has pinged node 23 before, and node 23 answers from the ping port."
# shellcheck disable=SC2024
sudo -n ./cspd -U "$ID" -S 16 > cspd.log 2>&1 &
for _ in 1 2 3 4 5 6 7 8 9 10; do [ -e /dev/csp/bus ] && break; sleep 0.2; done
./trustcheck -t bus -a 18 victim > victim.out 2>&1 &
./trustcheck -t bus -a 23 -d 17 -n 10 -p 300 -s 1 forge > forge.out 2>&1 &
forger=$!
sleep 2
./trustcheck -t bus -a 17 -d 18 -f 23 ask | tee part6.out | sed 's/^/    /'
wait $forger
sed 's/^/    /' forge.out
grep "not asked for" /dev/csp/stats | sed 's/^ */cspd counted: /'
quiet

echo

echo "== 7. The reply check must not get in the way: RDP connections through cspd -S 16, with node 23 still injecting."
# shellcheck disable=SC2024
sudo -n ./cspd -U "$ID" -S 16 > cspd.log 2>&1 &
for _ in 1 2 3 4 5 6 7 8 9 10; do [ -e /dev/csp/bus ] && break; sleep 0.2; done
./trustcheck -t bus -a 18 victim > victim.out 2>&1 &
./trustcheck -t bus -a 23 -d 17 -n 6 -p 300 -s 1 forge > forge.out 2>&1 &
forger=$!
sleep 2
./trustcheck -t bus -a 17 -d 18 rdp | tee part7.out | sed 's/^/    /'
wait $forger
quiet

# The parts that are about cspd have a right answer.
status=0
grep -q "^50 of 50 messages echoed back over RDP" part7.out || { echo "FAIL  part 7: the reply check broke RDP connections"; status=1; }
grep -q "200 answers from node 18" part5.out || { echo "FAIL  part 5: a false answer got through -S"; status=1; }
# In part 6 node 23 can win once on each of the eight reply ports: in the
# instant after node 17 opens a new request there and before that request
# reaches cspd, which is when cspd learns the port has a new use.
false6=$(sed -n 's/.* \([0-9]*\) times told .*/\1/p' part6.out)
if [ -z "$false6" ] || [ "$false6" -gt 8 ]; then
	echo "FAIL  part 6: a node asked earlier could still answer for another ($false6 times)"
	status=1
fi
[ $status = 0 ] && echo "PASS  with -S: every answer was the real one in part 5, and all but $false6 (at most 8 possible) in part 6"
exit $status
