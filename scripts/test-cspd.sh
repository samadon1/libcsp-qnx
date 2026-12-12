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
	{
		echo
		echo "\$ cat /dev/csp/stats      (on the target, after)"
		ssh "$T" cat /dev/csp/stats
	} >> "$G"
	cat "$G"
fi

echo
ssh "$T" "cd csp-bus && ./stress-test.sh" | tee "$OUT/cspd-stress.log"
[ "${PIPESTATUS[0]}" -eq 0 ] || status=1

ssh "$T" 'slay -f cspnode cspd > /dev/null 2>&1'
exit "$status"
