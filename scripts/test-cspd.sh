#!/bin/bash
# Tests cspd on a running QNX 8.0 target, then tests the ground link from this
# Linux host if an upstream libcsp build for Linux is given.
#
#   scripts/test-cspd.sh <user@target> [arch] [linux-libcsp-build-dir]
#
# The target user needs key based SSH and password free sudo (the QNX
# Everywhere quick start image gives qnxuser both). cspd is left stopped.
# shellcheck disable=SC2029  # commands are meant to expand here and run there
set -uo pipefail

T=${1:?usage: test-cspd.sh <user@target> [arch] [linux-libcsp-build-dir]}
A=${2:-x86_64}
LINUX=${3:-}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=$ROOT/build/cspd-$A
OUT=$ROOT/results/qnx-$A
TARGET_IP=$(ssh -G "$T" | awk '$1 == "hostname" { print $2 }')
mkdir -p "$OUT"

ssh "$T" 'mkdir -p csp-bus'
scp -q "$B/cspd" "$B/cspnode" "$B/busprobe" "$B/busstress" "$B/csptap" "$ROOT/cspd/test/target-test.sh" \
	"$ROOT/cspd/test/stress-test.sh" "$T":csp-bus/

HOST_IP=$(ssh "$T" 'echo $SSH_CLIENT' | cut -d' ' -f1)
ssh "$T" "cd csp-bus && ./target-test.sh $HOST_IP" | tee "$OUT/cspd-test.log"
status=${PIPESTATUS[0]}

if [ -n "$LINUX" ]; then
	G=$OUT/cspd-ground.log
	{
		echo "Ground station: upstream libcsp csp_client on $(uname -sr), unmodified, over UDP"
		echo "Target: $(ssh "$T" uname -a)"
	} > "$G"
	for dst in 16 17 18; do
		{
			echo
			echo "\$ csp_client -u <target> -a 1 -C $dst -T 4      (16 is cspd, 17 and 18 are processes behind it)"
		} >> "$G"
		timeout 10 "$LINUX/examples/csp_client" -u "$TARGET_IP" -a 1 -C "$dst" -T 4 > "$OUT/.ground.tmp" 2>&1 || status=1
		grep -E "successfully|failed|rror" "$OUT/.ground.tmp" >> "$G" || status=1
		grep -q "pinged the server 0 times" "$OUT/.ground.tmp" && status=1
		sent=$(grep -c "^Ping address" "$OUT/.ground.tmp")
		lost=$(grep -c "^Ping address.*result -" "$OUT/.ground.tmp")
		echo "pings sent in the 4 seconds: $sent, unanswered: $lost" >> "$G"
		[ "$lost" = 0 ] || status=1
	done
	rm -f "$OUT/.ground.tmp"

	# A datagram from outside that claims to come from node 18, for node 17.
	# CSP version 2 header: priority 2, destination 14, source 14, ports 6 and
	# 6, flags 6 bits. cspd must not pass it on: bus addresses belong to
	# local processes.
	if command -v python3 > /dev/null; then
		python3 -c 'import socket, sys
header = (2 << 46) | (17 << 32) | (18 << 18) | (10 << 12) | (20 << 6)
socket.socket(socket.AF_INET, socket.SOCK_DGRAM).sendto(header.to_bytes(6, "big") + b"forged", (sys.argv[1], 1501))' "$TARGET_IP"
		sleep 0.5
		{
			echo
			echo "one UDP datagram sent from this host claiming to be node 18, addressed to node 17:"
			ssh "$T" 'grep "from outside" /dev/csp/stats'
		} >> "$G"
		grep -q "frames from outside claiming a bus address 1$" "$G" || status=1
	fi
	{
		echo
		echo "\$ cat /dev/csp/stats      (on the target, after)"
		ssh "$T" cat /dev/csp/stats
	} >> "$G"

	# The other direction, with the reply check on: a node behind cspd asks
	# the ground station, and the answer has to come back in through the link.
	# upstream's csp_server listens where its csp_client sends, hence -l and -r.
	ssh "$T" 'slay -f cspnode > /dev/null 2>&1; sudo -n slay -f cspd > /dev/null 2>&1; sleep 0.3
		cd csp-bus && (sudo -n ./cspd -U "$(id -u):$(id -g)" -S 16 -u '"$HOST_IP"' -l 1500 -r 1501 > /dev/null 2>&1 &)
		for i in 1 2 3 4 5 6 7 8 9 10; do [ -e /dev/csp/bus ] && break; sleep 0.2; done'
	timeout 12 "$LINUX/examples/csp_server" -u "$TARGET_IP" -a 1 -T 8 > /dev/null 2>&1 &
	server=$!
	sleep 1
	{
		echo
		echo "\$ csp_server -u <target> -a 1      (on Linux; cspd restarted with -S 16)"
		echo "\$ cspnode -a 19 -p 1 -c 20 -q        (on the target: a node behind cspd pings the ground station)"
		ssh "$T" 'cd csp-bus && ./cspnode -a 19 -n asker -p 1 -c 20 -q 2>&1 | tail -1; grep "not asked for" /dev/csp/stats'
	} >> "$G"
	grep -q "^20 of 20 pings answered" "$G" || status=1
	ssh "$T" 'sudo -n slay -f cspd > /dev/null 2>&1'
	wait $server 2> /dev/null
	cat "$G"
fi

echo
ssh "$T" "cd csp-bus && ./stress-test.sh" | tee "$OUT/cspd-stress.log"
[ "${PIPESTATUS[0]}" -eq 0 ] || status=1

ssh "$T" 'slay -f cspnode cspd > /dev/null 2>&1'
exit "$status"
