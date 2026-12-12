#!/usr/bin/env python3
"""Summarise a QNX kernel trace of cspd under load.

On the target, with cspd pinned to CPU 0 and two nodes exchanging frames:
    tracelogger -w -n 4 -f /tmp/csp.kev
On the host:
    traceprinter -f csp.kev > csp-trace.txt
    bench/trace-summary.py csp-trace.txt <pid of cspd>

Prints the priorities the kernel ran cspd's dispatch thread (thread 1) at,
and how long the thread held the CPU each time it was scheduled.
"""
import collections
import re
import statistics
import sys

path, pid = sys.argv[1], sys.argv[2]
hz = None
started = None
held = []
priorities = collections.Counter()
running = re.compile(r"t:0x([0-9a-f]+) CPU:00 THREAD +:THRUNNING +pid:(\d+) tid:(\d+) priority:(\d+)")
for line in open(path):
    if "TRACE_CYCLES_PER_SEC" in line:
        hz = int(line.split("::")[1])
    m = running.match(line)
    if not m:
        continue
    t = int(m.group(1), 16)
    if started is not None:
        held.append((t - started) / hz * 1e6)
        started = None
    if m.group(2) == pid and m.group(3) == "1":
        started = t
        priorities[int(m.group(4))] += 1
held.sort()
print("cspd's dispatch thread was scheduled %d times, at priority: %s"
      % (sum(priorities.values()), ", ".join("%d (%d times)" % kv for kv in sorted(priorities.items()))))
print("CPU time it held each time, microseconds: median %.2f, p99 %.2f, max %.2f"
      % (statistics.median(held), held[int(len(held) * 0.99)], held[-1]))
