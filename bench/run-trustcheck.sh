#!/bin/bash
# Runs on the QNX target, in the directory run-bench.sh uses, with trustcheck
# added. Sends the same CMP "read memory" request to a stock libcsp node on
# libcsp's ZeroMQ hub, then to the same node behind cspd with one rule.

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
