#!/usr/bin/env python3
"""Draws the figures in docs/img.  Usage: make_figures.py <output-dir>

One style for all four: white ground, ink lines, square corners, monospace
for names that exist in the code.  Blue marks the cspd path, red a refusal
or a failure, grey everything that is only context.
"""
import math, os, sys

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
INK, SEC, MUTE, HAIR, FILL = "#16191d", "#57606a", "#8c959f", "#d0d7de", "#f6f8fa"
BLUE, BLUE_L = "#0b5fd3", "#e7f0fd"
RED, RED_L = "#c62828", "#fdecea"
AMBER, AMBER_L = "#8a5a00", "#fff4d4"
SANS = "-apple-system, 'Segoe UI', Helvetica, Arial, sans-serif"
MONO = "ui-monospace, SFMono-Regular, Menlo, Consolas, monospace"
COL = {"ink": INK, "blue": BLUE, "red": RED, "grey": MUTE}


class Fig:
    def __init__(s, w, h, title, sub):
        s.w, s.h, s.b = w, h, []
        s.b.append(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" font-family="{SANS}">')
        marks = "".join(
            f'<marker id="a{n}" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="8" markerHeight="8" '
            f'markerUnits="userSpaceOnUse" orient="auto-start-reverse"><path d="M1 1.5L9 5L1 8.5z" fill="{c}"/></marker>'
            for n, c in COL.items())
        hatch = (f'<pattern id="hatch" width="6" height="6" patternUnits="userSpaceOnUse" patternTransform="rotate(45)">'
                 f'<rect width="6" height="6" fill="#fff"/><line x1="0" y1="0" x2="0" y2="6" stroke="{MUTE}" stroke-width="1.2"/></pattern>')
        s.b.append(f"<defs>{marks}{hatch}</defs>")
        s.b.append(f'<rect x=".5" y=".5" width="{w-1}" height="{h-1}" rx="6" fill="#fff" stroke="{HAIR}"/>')
        s.t(32, 38, title, 17, INK, 650)
        s.t(32, 60, sub, 13, SEC)

    def t(s, x, y, txt, size=13, fill=INK, weight=400, anchor="start", mono=False):
        fam = f' font-family="{MONO}"' if mono else ""
        txt = txt.replace("&", "&amp;").replace("<", "&lt;")
        s.b.append(f'<text x="{x}" y="{y}" font-size="{size}" fill="{fill}" font-weight="{weight}" text-anchor="{anchor}"{fam}>{txt}</text>')

    def cap(s, x, y, txt, fill=SEC, anchor="start"):
        s.b.append(f'<text x="{x}" y="{y}" font-size="10.5" fill="{fill}" font-weight="650" letter-spacing=".08em" text-anchor="{anchor}">{txt}</text>')

    def box(s, x, y, w, h, fill="#fff", stroke=INK, sw=1.2, rx=3, dash=""):
        d = f' stroke-dasharray="{dash}"' if dash else ""
        s.b.append(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{rx}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}"{d}/>')

    def path(s, pts, col="ink", sw=1.4, dash="", end=True, start=False):
        d = "M" + " L".join(f"{x} {y}" for x, y in pts)
        ds = f' stroke-dasharray="{dash}"' if dash else ""
        m = (f' marker-end="url(#a{col})"' if end else "") + (f' marker-start="url(#a{col})"' if start else "")
        s.b.append(f'<path d="{d}" fill="none" stroke="{COL[col]}" stroke-width="{sw}"{ds}{m}/>')

    def num(s, cx, cy, n, col=INK):
        s.b.append(f'<circle cx="{cx}" cy="{cy}" r="9.5" fill="{col}"/>')
        s.t(cx, cy + 4.2, str(n), 11.5, "#fff", 700, "middle")

    def cross(s, cx, cy, r=8):
        s.b.append(f'<circle cx="{cx}" cy="{cy}" r="{r}" fill="{RED}"/><path d="M{cx-3.2} {cy-3.2}L{cx+3.2} {cy+3.2}M{cx+3.2} {cy-3.2}L{cx-3.2} {cy+3.2}" stroke="#fff" stroke-width="1.8" stroke-linecap="round"/>')

    def raw(s, x):
        s.b.append(x)

    def save(s, name):
        s.b.append("</svg>")
        open(os.path.join(OUT, name), "w").write("\n".join(s.b) + "\n")


def stack(f, x, y, w, layers, size=11):
    """A small protocol stack, top layer first."""
    for i, (txt, mono, fill) in enumerate(layers):
        f.box(x, y + i * 24, w, 24, fill, HAIR, 1, 0)
        f.t(x + w / 2, y + i * 24 + 16, txt, size, INK if fill != FILL else SEC, 400, "middle", mono)


# ------------------------------------------------------------ 1. architecture
f = Fig(1200, 620, "How the pieces fit",
        "Each subsystem is its own process. Every CSP frame crosses the kernel as one message to cspd.")
f.box(32, 84, 868, 396, "#fff", MUTE, 1, 4, "6 4")
f.cap(46, 106, "QNX 8.0 TARGET")
f.box(960, 84, 208, 396, "#fff", MUTE, 1, 4, "6 4")
f.cap(974, 106, "LINUX HOST")

BASE = 320          # every process sits on this line, the kernel is below it
# the tap reader
f.box(56, BASE - 132, 112, 132, "#fff", MUTE, 1.2)
f.t(68, BASE - 108, "csptap", 14, INK, 650, mono=True)
f.t(68, BASE - 90, "no address", 12, SEC)
stack(f, 64, BASE - 32, 96, [("read() only", True, FILL)])

# subsystem processes
for x, name, addr in ((192, "power", 17), (332, "attitude", 18), (472, "payload", 19)):
    f.box(x, BASE - 132, 124, 132)
    f.t(x + 12, BASE - 108, name, 14, INK, 650, mono=True)
    f.t(x + 12, BASE - 90, f"address {addr}", 12, SEC)
    stack(f, x + 8, BASE - 80, 108, [("subsystem code", False, "#fff"), ("libcsp", True, "#fff"), ("csp_if_qnxbus", True, BLUE_L)])

# cspd
f.box(636, BASE - 180, 240, 180, "#fff", BLUE, 1.8)
f.t(648, BASE - 156, "cspd", 15, INK, 700, mono=True)
f.t(866, BASE - 156, "resource manager", 12, SEC, anchor="end")
for i, (p, d) in enumerate((("/dev/csp/bus", "frames, read and write"), ("/dev/csp/tap", "every frame, read"),
                            ("/dev/csp/nodes", "who is attached"), ("/dev/csp/stats", "counters"))):
    y = BASE - 144 + i * 28
    f.box(644, y, 224, 24, BLUE_L, "#b6d0f5", 1, 2)
    f.t(652, y + 16, p, 11.5, INK, 600, mono=True)
    f.t(862, y + 16, d, 11, SEC, anchor="end")
f.box(644, BASE - 30, 224, 24, "#fff", HAIR, 1, 2)
f.t(652, BASE - 14, "libcsp router", 11.5, INK, 400)
f.t(862, BASE - 14, "UDP", 11.5, INK, 600, "end", True)

# kernel band and the message path through it
K = BASE + 40
f.box(56, K, 820, 96, FILL, INK, 1.2)
f.t(68, K + 82, "QNX microkernel", 13, INK, 650)
f.t(182, K + 82, "synchronous message passing: MsgSend, MsgReceive, MsgReply", 12, SEC)
f.path([(254, K + 28), (770, K + 28)], "blue", 1.6, end=False)
for x in (254, 394, 534):
    f.path([(x, K + 28), (x, BASE + 2)], "blue", 1.6)
    f.raw(f'<circle cx="{x}" cy="{K + 28}" r="2.6" fill="{BLUE}"/>')
f.path([(770, K + 28), (770, BASE + 2)], "blue", 1.6)
f.t(602, K + 20, "write()  read()", 11.5, BLUE, 600, "middle", True)
f.path([(700, BASE + 2), (700, K + 50), (112, K + 50), (112, BASE + 2)], "grey", 1.3, "4 3")
f.t(126, K + 44, "a copy of every frame", 11.5, SEC)

# ground station
f.box(980, BASE - 132, 168, 132)
f.t(992, BASE - 108, "gs", 14, INK, 650, mono=True)
f.t(992, BASE - 90, "ground station", 12, SEC)
stack(f, 988, BASE - 80, 152, [("ground software", False, "#fff"), ("libcsp, unmodified", False, "#fff"), ("UDP", True, FILL)])
f.path([(877, BASE - 18), (987, BASE - 18)], "ink", 1.4, start=True)
f.t(930, BASE - 26, "CSP/UDP", 11, INK, 600, "middle")

# numbered notes
f.num(270, BASE + 21, 1); f.num(786, BASE + 21, 2); f.num(582, BASE - 108, 3)
for i, (head, l1, l2) in enumerate((
        ("Identity", "The kernel tells cspd which process sent each", "message. A forged source address gets EPERM."),
        ("Priority", "cspd handles each message at its sender's", "priority, so lower priority work cannot delay it."),
        ("Death", "When a process dies the kernel closes its", "connection, and its address is free at once."))):
    x = 32 + i * 388
    f.num(x + 10, 520, i + 1)
    f.t(x + 28, 525, head, 13.5, INK, 650)
    f.t(x + 28, 546, l1, 12.5, SEC)
    f.t(x + 28, 564, l2, 12.5, SEC)
f.t(32, 598, "Figure 1. The bus on one QNX machine, and the link that leaves it.", 11.5, MUTE)
f.save("architecture.svg")


# ------------------------------------------------------------ 2. scheduling timeline
f = Fig(1200, 574, "Who gets the CPU when a frame is sent",
        "One CPU. Work at priority 20 never yields. Node A, at priority 30, sends a frame to node B. Time runs left to right, not to scale.")
X0, LANE = 250, 34


def lanes(y, title, names):
    f.t(32, y - 12, title, 14, INK, 650)
    f.raw(f'<line x1="32" y1="{y}" x2="950" y2="{y}" stroke="{HAIR}"/>')
    for i, (name, pr) in enumerate(names):
        ly = y + i * LANE
        f.raw(f'<line x1="32" y1="{ly + LANE}" x2="950" y2="{ly + LANE}" stroke="{HAIR}"/>')
        f.t(32, ly + 22, name, 12.5, INK, 600, mono=True)
        f.t(236, ly + 22, pr, 11.5, SEC, anchor="end")
    f.raw(f'<line x1="{X0}" y1="{y}" x2="{X0}" y2="{y + len(names) * LANE}" stroke="{INK}" stroke-width="1.2"/>')


def run(y, lane, a, b, fill, stroke, label="", ink=INK):
    ly = y + lane * LANE + 7
    f.box(X0 + a, ly, b - a, 20, fill, stroke, 1.1, 2)
    if label:
        f.t(X0 + (a + b) / 2, ly + 14, label, 11, ink, 600, "middle")


def wait(y, lane, a, b, label):
    ly = y + lane * LANE + 17
    f.raw(f'<line x1="{X0 + a}" y1="{ly}" x2="{X0 + b}" y2="{ly}" stroke="{MUTE}" stroke-width="1.2" stroke-dasharray="2 4"/>')
    f.t(X0 + a + 10, ly - 6, label, 11, SEC)


# --- hub
Y = 122
lanes(Y, "libcsp's ZeroMQ hub", (("node A", "priority 30"), ("node B", "priority 30"), ("busy work", "priority 20"), ("zmq broker", "priority 10")))
run(Y, 2, 0, 110, AMBER_L, "#d9a520")
run(Y, 0, 110, 170, "#fff", INK, "send")
run(Y, 2, 170, 700, AMBER_L, "#d9a520", "runs for the rest of the test", AMBER)
wait(Y, 0, 170, 700, "blocked, waiting for the reply")
wait(Y, 1, 0, 700, "blocked, waiting for a frame")
f.raw(f'<rect x="{X0 + 170}" y="{Y + 3 * LANE + 7}" width="530" height="20" rx="2" fill="url(#hatch)" stroke="{MUTE}" stroke-width="1.1"/>')
f.raw(f'<rect x="{X0 + 330}" y="{Y + 3 * LANE + 9}" width="210" height="16" fill="#fff"/>')
f.t(X0 + 435, Y + 3 * LANE + 21, "holds the frame, ready, never runs", 11, INK, 600, "middle")
f.path([(X0 + 170, Y + 27), (X0 + 170, Y + 3 * LANE + 7)], "red", 1.3)
f.t(X0 + 162, Y + 3 * LANE + 2, "frame", 10.5, RED, 600, "end")
f.box(970, Y, 198, 4 * LANE, RED_L, RED_L, 0, 3)
f.t(984, Y + 30, "0 of 25", 20, RED, 700)
f.t(984, Y + 52, "pings answered", 12.5, INK)
f.t(984, Y + 82, "The broker has to be raised", 11.5, SEC)
f.t(984, Y + 98, "above the busy work by hand.", 11.5, SEC)

# --- cspd
Y = 322
lanes(Y, "cspd on QNX", (("node A", "priority 30"), ("node B", "priority 30"), ("cspd", "priority 10, runs at 30"), ("busy work", "priority 20")))
run(Y, 3, 0, 110, AMBER_L, "#d9a520")
run(Y, 0, 110, 170, "#fff", INK, "send")
run(Y, 2, 170, 240, BLUE, BLUE, "switch", "#fff")
run(Y, 1, 240, 310, "#fff", INK, "reply")
run(Y, 2, 310, 380, BLUE, BLUE, "switch", "#fff")
run(Y, 0, 380, 440, "#fff", INK, "done")
run(Y, 3, 440, 700, AMBER_L, "#d9a520", "resumes", AMBER)
wait(Y, 1, 0, 240, "blocked, waiting for a frame")
for x, a, b in ((170, 0, 2), (240, 2, 1), (310, 1, 2), (380, 2, 0)):
    ya, yb = Y + a * LANE + 17, Y + b * LANE + 17
    f.path([(X0 + x, ya + (10 if b > a else -10)), (X0 + x, yb + (-10 if b > a else 10))], "blue", 1.3)
f.raw(f'<path d="M{X0 + 110} {Y + 4 * LANE + 14}v6h330v-6" fill="none" stroke="{INK}" stroke-width="1.1"/>')
f.t(X0 + 275, Y + 4 * LANE + 38, "one round trip", 11.5, SEC, anchor="middle")
f.path([(X0 + 600, Y + 4 * LANE + 20), (X0 + 700, Y + 4 * LANE + 20)], "grey", 1.1)
f.t(X0 + 592, Y + 4 * LANE + 24, "time", 11, SEC, anchor="end")
f.t(X0 + 452, Y + 2 * LANE + 21, "the kernel lends cspd the sender's priority", 11.5, BLUE, 600)
f.box(970, Y, 198, 4 * LANE, BLUE_L, BLUE_L, 0, 3)
f.t(984, Y + 30, "20.8 µs", 20, BLUE, 700)
f.t(984, Y + 52, "median round trip, 0 lost", 12.5, INK)
f.t(984, Y + 82, "21.0 µs on an idle machine.", 11.5, SEC)
f.t(984, Y + 98, "Nothing was configured.", 11.5, SEC)
f.t(32, 552, "Figure 2. Measured on the QNX 8.0 quick start image under QEMU. Log: results/qnx-x86_64/bench/bench.log", 11.5, MUTE)
f.save("priority.svg")


# ------------------------------------------------------------ 3. forged answer, as sequences
f = Fig(1200, 600, "Who answered the question",
        "Node 17 asks node 18 for its free memory, 200 times. Node 23, which nobody asked, sends answers of its own.")


def seq(x0, title, sub, router, good):
    f.t(x0, 104, title, 14, INK, 650, mono=good)
    f.t(x0, 123, sub, 12.5, SEC)
    xs = {"17": x0 + 60, "r": x0 + 220, "18": x0 + 380, "23": x0 + 490}
    for k, lab, w in (("17", "node 17", 92), ("r", router, 92), ("18", "node 18", 92), ("23", "node 23", 92)):
        x = xs[k]
        stroke = BLUE if (k == "r" and good) else (RED if k == "23" else INK)
        f.box(x - w / 2, 146, w, 30, BLUE_L if (k == "r" and good) else ("#fff"), stroke, 1.3)
        f.t(x, 166, lab, 12.5, INK, 650, "middle", True)
        f.raw(f'<line x1="{x}" y1="176" x2="{x}" y2="468" stroke="{MUTE}" stroke-width="1" stroke-dasharray="3 4"/>')
    for k, wd in (("17", 34), ("18", 62), ("23", 50)):
        f.raw(f'<rect x="{xs[k] - wd / 2}" y="184" width="{wd}" height="14" fill="#fff"/>')
    f.t(xs["17"], 194, "asks", 11, SEC, anchor="middle")
    f.t(xs["18"], 194, "was asked", 11, SEC, anchor="middle")
    f.t(xs["23"], 194, "was not", 11, RED, 600, "middle")
    return xs


def msg(xa, xb, y, col, label, dash="", below=""):
    f.path([(xa, y), (xb, y)], col, 1.4, dash)
    f.t((xa + xb) / 2, y - 7, label, 11.5, COL[col] if col != "ink" else INK, 600 if col != "grey" else 400, "middle")
    if below:
        f.t((xa + xb) / 2, y + 16, below, 11, SEC, anchor="middle")


# hub
x0 = 32
xs = seq(x0, "libcsp's ZeroMQ hub", "A reply is matched to its request by port number alone.", "hub", False)
msg(xs["17"], xs["r"], 226, "ink", "free memory?")
msg(xs["r"], xs["18"], 244, "ink", "")
msg(xs["23"], xs["r"], 300, "red", "")
f.t((xs["r"] + xs["18"]) / 2, 293, "to 17's reply port", 11.5, RED, 600, "middle")
msg(xs["r"], xs["17"], 318, "red", "12345", below="taken as node 18's answer")
msg(xs["18"], xs["r"], 396, "grey", "true answer", "5 3")
msg(xs["r"], xs["17"], 414, "grey", "", "5 3", below="arrives after, not used")
f.box(x0, 492, 548, 56, RED_L, RED_L, 0, 3)
f.t(x0 + 16, 517, "197 of 200", 18, RED, 700)
f.t(x0 + 118, 517, "answers believed were node 23's", 13, INK)
f.t(x0 + 16, 537, "Node 23 used its own address and an ordinary send. 3 true answers got through.", 11.5, SEC)

# cspd
x0 = 620
xs = seq(x0, "cspd -S 16", "The router knows who sent each frame, and whom node 17 asked.", "cspd", True)
msg(xs["17"], xs["r"], 226, "ink", "free memory?")
msg(xs["r"], xs["18"], 244, "ink", "")
f.t(xs["r"] + 10, 266, "notes: 17 asked 18", 11, BLUE, 600)
msg(xs["23"], xs["r"] + 10, 300, "red", "")
f.t((xs["r"] + xs["18"]) / 2, 293, "to 17's reply port", 11.5, RED, 600, "middle")
f.cross(xs["r"], 300)
msg(xs["r"] + 10, xs["23"], 324, "red", "", "5 3")
f.t((xs["18"] + xs["23"]) / 2, 342, "EACCES", 11.5, RED, 600, "middle", True)
f.t(xs["r"] + 12, 342, "refused, counted, logged", 11, SEC)
msg(xs["18"], xs["r"], 396, "blue", "true answer")
msg(xs["r"], xs["17"], 414, "blue", "", below="delivered")
f.box(x0, 492, 548, 56, BLUE_L, BLUE_L, 0, 3)
f.t(x0 + 16, 517, "200 of 200", 18, BLUE, 700)
f.t(x0 + 118, 517, "answers were true", 13, INK)
f.t(x0 + 16, 537, "The reply check is opt in and has limits, listed in docs/CSPD.md.", 11.5, SEC)
f.t(32, 578, "Figure 3. Log: results/qnx-x86_64/trustcheck.log", 11.5, MUTE)
f.save("forged-answer.svg")


# ------------------------------------------------------------ 4. latency, log scale
f = Fig(1200, 412, "Round trip between two processes",
        "Median, microseconds, log scale. 64 byte payload, one emulated CPU, the same libcsp and the same test program on every row.")
AX0, AX1, LO, HI = 330, 1010, 10, 10000


def px(v):
    return AX0 + (math.log10(v) - math.log10(LO)) / (math.log10(HI) - math.log10(LO)) * (AX1 - AX0)


TOP, ROW = 112, 56
rows = (("cspd", "QNX messages", 21, 20.8, True),
        ("UDP loopback", "libcsp's UDP interface", 195, 357, False),
        ("ZeroMQ hub, tuned", "local sockets, broker raised by hand", 702, 3638, False),
        ("ZeroMQ hub", "libcsp's stock proxy, default settings", 1522, None, False))
for v in (10, 100, 1000, 10000):
    f.raw(f'<line x1="{px(v):.1f}" y1="{TOP - 14}" x2="{px(v):.1f}" y2="{TOP + len(rows) * ROW - 10}" stroke="{HAIR}"/>')
    f.t(px(v), TOP + len(rows) * ROW + 8, f"{v:,}", 11.5, SEC, anchor="middle")
for d in (1, 2, 3):
    for m in (2, 5):
        v = m * 10 ** d
        f.raw(f'<line x1="{px(v):.1f}" y1="{TOP - 14}" x2="{px(v):.1f}" y2="{TOP + len(rows) * ROW - 10}" stroke="#eaeef2"/>')
f.t(AX1 + 34, TOP + len(rows) * ROW + 8, "µs", 11.5, SEC)
for i, (name, note, quiet, busy, ours) in enumerate(rows):
    y = TOP + i * ROW + 14
    col = BLUE if ours else INK
    if i:
        f.raw(f'<line x1="32" y1="{y - 22}" x2="{AX0 - 24}" y2="{y - 22}" stroke="#eaeef2"/>')
    f.t(32, y + 1, name, 13.5, INK, 650)
    f.t(32, y + 18, note, 11.5, SEC)
    xq = px(quiet)
    if busy is not None:
        xb = px(busy)
        if abs(xb - xq) > 14:
            f.raw(f'<line x1="{xq:.1f}" y1="{y}" x2="{xb:.1f}" y2="{y}" stroke="{col}" stroke-width="1.4"/>')
        f.raw(f'<circle cx="{xb:.1f}" cy="{y}" r="6" fill="{col}"/>')
    else:
        f.raw(f'<line x1="{xq:.1f}" y1="{y}" x2="{AX1}" y2="{y}" stroke="{RED}" stroke-width="1.4" stroke-dasharray="4 4"/>')
        f.cross(AX1, y)
        f.t(AX1 + 16, y + 4, "nothing delivered", 12, RED, 650)
    f.raw(f'<circle cx="{xq:.1f}" cy="{y}" r="5.3" fill="#fff" stroke="{col}" stroke-width="1.8"/>')
    if busy is not None and abs(px(busy) - xq) <= 14:
        f.raw(f'<circle cx="{xq:.1f}" cy="{y}" r="2.6" fill="{col}"/>')
    if busy is None:
        f.t(xq, y - 12, f"{quiet:,}", 12, INK, 600, "middle")
    elif abs(px(busy) - xq) <= 14:
        f.t(xq + 14, y + 4, f"{quiet} quiet, {busy} busy", 12, INK, 600)
    else:
        f.t(xq, y - 12, f"{quiet:,}", 12, INK, 600, "middle")
        f.t(px(busy), y - 12, f"{busy:,}", 12, INK, 600, "middle")
# legend
ly = 376
f.raw(f'<circle cx="38" cy="{ly}" r="5.3" fill="#fff" stroke="{INK}" stroke-width="1.8"/>')
f.t(52, ly + 4, "quiet machine", 12, INK)
f.raw(f'<circle cx="160" cy="{ly}" r="6" fill="{INK}"/>')
f.t(174, ly + 4, "CPU kept busy by lower priority work", 12, INK)
f.t(1168, ly + 4, "Figure 4. QNX 8.0 quick start image under QEMU. Log: results/qnx-x86_64/bench/bench.log", 11.5, MUTE, anchor="end")
f.save("latency.svg")
