#!/usr/bin/env python3
"""Draws the figures in docs/img. One style for all of them."""
import sys, os
OUT = sys.argv[1]
INK, SEC, HAIR, SURF, CARD = "#1b1f23", "#5f6770", "#d5d9de", "#f7f8f9", "#ffffff"
BLUE, BLUE_L = "#1f6fd0", "#e6f0fc"
RED, RED_L = "#d23b3c", "#fdeceb"
GREY, GREY_L = "#8a929b", "#eef0f2"
AMBER_L, AMBER = "#fff3d6", "#9a6a00"
FONT = "Inter, -apple-system, 'Segoe UI', Helvetica, Arial, sans-serif"
MONO = "ui-monospace, 'SF Mono', Menlo, Consolas, monospace"

class Fig:
    def __init__(s, w, h, title, sub):
        s.w, s.h, s.b = w, h, []
        s.b.append(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" font-family="{FONT}">')
        s.b.append('<defs>' + ''.join(
            f'<marker id="a{n}" viewBox="0 0 10 10" refX="8.5" refY="5" markerWidth="7" markerHeight="7" orient="auto-start-reverse"><path d="M0 0L10 5L0 10z" fill="{c}"/></marker>'
            for n, c in (("ink", INK), ("blue", BLUE), ("red", RED), ("grey", GREY))) +
            f'<pattern id="hatch" width="7" height="7" patternUnits="userSpaceOnUse" patternTransform="rotate(45)"><rect width="7" height="7" fill="{GREY_L}"/><line x1="0" y1="0" x2="0" y2="7" stroke="{GREY}" stroke-width="1.6" opacity=".55"/></pattern>'
            '</defs>')
        s.b.append(f'<rect width="{w}" height="{h}" rx="14" fill="{SURF}"/>')
        s.t(40, 52, title, 23, INK, 700)
        s.t(40, 80, sub, 15, SEC)
    def t(s, x, y, txt, size=14, fill=INK, weight=400, anchor="start", mono=False, extra=""):
        fam = f' font-family="{MONO}"' if mono else ""
        txt = txt.replace("&", "&amp;").replace("<", "&lt;")
        s.b.append(f'<text x="{x}" y="{y}" font-size="{size}" fill="{fill}" font-weight="{weight}" text-anchor="{anchor}"{fam} {extra}>{txt}</text>')
    def box(s, x, y, w, h, fill=CARD, stroke=HAIR, sw=1.5, rx=8, dash=""):
        d = f' stroke-dasharray="{dash}"' if dash else ""
        s.b.append(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{rx}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}"{d}/>')
    def line(s, x1, y1, x2, y2, col="ink", sw=1.8, dash="", head=True, both=False):
        c = {"ink": INK, "blue": BLUE, "red": RED, "grey": GREY}[col]
        d = f' stroke-dasharray="{dash}"' if dash else ""
        m = f' marker-end="url(#a{col})"' if head else ""
        m += f' marker-start="url(#a{col})"' if both else ""
        s.b.append(f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" stroke="{c}" stroke-width="{sw}"{d}{m}/>')
    def path(s, d, col="ink", sw=1.8, dash="", head=True):
        c = {"ink": INK, "blue": BLUE, "red": RED, "grey": GREY}[col]
        ds = f' stroke-dasharray="{dash}"' if dash else ""
        m = f' marker-end="url(#a{col})"' if head else ""
        s.b.append(f'<path d="{d}" fill="none" stroke="{c}" stroke-width="{sw}"{ds}{m}/>')
    def pill(s, x, y, txt, fill, ink, size=12.5, pad=10, weight=600):
        w = len(txt) * size * 0.56 + 2 * pad
        s.b.append(f'<rect x="{x}" y="{y - size - 4}" width="{w:.0f}" height="{size + 11}" rx="{(size + 11) / 2}" fill="{fill}"/>')
        s.t(x + pad, y, txt, size, ink, weight)
        return w
    def cross(s, cx, cy, r=11):
        s.b.append(f'<circle cx="{cx}" cy="{cy}" r="{r}" fill="{RED}"/><path d="M{cx-4.5} {cy-4.5}L{cx+4.5} {cy+4.5}M{cx+4.5} {cy-4.5}L{cx-4.5} {cy+4.5}" stroke="#fff" stroke-width="2.4" stroke-linecap="round"/>')
    def tick(s, cx, cy, r=11):
        s.b.append(f'<circle cx="{cx}" cy="{cy}" r="{r}" fill="{BLUE}"/><path d="M{cx-5} {cy}L{cx-1.5} {cy+4}L{cx+5.5} {cy-4}" fill="none" stroke="#fff" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/>')
    def raw(s, x): s.b.append(x)
    def save(s, name):
        s.b.append('</svg>')
        open(os.path.join(OUT, name), "w").write("\n".join(s.b) + "\n")

# ---------------------------------------------------------------- 1. architecture
f = Fig(1200, 640, "One process per subsystem, one router, and the kernel in between",
        "Every CSP frame is one QNX message. The kernel adds what a socket cannot carry.")
# subsystem processes
names = [("Power", "address 17"), ("Attitude", "address 18"), ("Payload", "address 19")]
for i, (n, a) in enumerate(names):
    y = 150 + i * 96
    f.box(48, y, 210, 70)
    f.t(68, y + 30, n, 17, INK, 650)
    f.t(68, y + 52, f"its own process · {a}", 13, SEC)
    f.line(258, y + 35, 446, 282 if i == 1 else (y + 35 + (22 if i == 0 else -22) + (40 if i == 0 else -40)), "blue", both=True)
f.t(292, 176, "write()  read()", 13, BLUE, 600, mono=True)
f.t(292, 404, "one message per frame", 13, SEC)
# cspd
f.box(450, 150, 330, 262, BLUE_L, BLUE, 2)
f.t(474, 186, "cspd", 22, INK, 700, mono=True)
f.t(474, 210, "CSP router, a QNX resource manager", 13.5, SEC)
for i, (p, d) in enumerate([("/dev/csp/bus", "frames in and out"), ("/dev/csp/tap", "every frame, read only"),
                            ("/dev/csp/nodes", "who is on the bus"), ("/dev/csp/stats", "counters, as text")]):
    y = 232 + i * 42
    f.box(474, y, 282, 32, CARD, "#b9d2f2", 1.2, 6)
    f.t(486, y + 21, p, 13, INK, 600, mono=True)
    f.t(746, y + 21, d, 12, SEC, anchor="end")
# ground
f.box(942, 232, 210, 100)
f.t(962, 264, "Ground station", 17, INK, 650)
f.t(962, 286, "Linux, stock libcsp", 13, SEC)
f.t(962, 306, "unmodified", 13, SEC)
f.line(780, 282, 938, 282, "ink", both=True)
f.t(859, 270, "UDP link", 13, INK, 600, anchor="middle")
# tap reader
f.box(942, 150, 210, 54, CARD, HAIR, 1.5, 8, "5 4")
f.t(962, 174, "csptap", 14, INK, 600, mono=True)
f.t(962, 192, "watches, cannot send", 12.5, SEC)
f.line(942, 177, 786, 177, "grey", 1.4, "5 4", head=False)
f.t(864, 168, "reads the tap", 12, SEC, anchor="middle")
# kernel band
f.box(48, 470, 1104, 122, "#1b1f23", "#1b1f23", 0, 10)
f.t(72, 506, "QNX microkernel", 17, "#ffffff", 700)
f.t(72, 528, "message passing", 13, "#aab3bd")
items = [("Identity", "tells cspd which process sent", "each message, so an address", "cannot be forged"),
         ("Priority", "runs cspd at the sender's priority", "for that message, so busy work", "cannot hold a frame up"),
         ("Death", "closes a dead process's", "connection, so its address", "is free at once")]
for i, (h, l1, l2, l3) in enumerate(items):
    x = 300 + i * 290
    f.raw(f'<rect x="{x}" y="488" width="3" height="86" fill="{BLUE}"/>')
    f.t(x + 16, 506, h, 15, "#ffffff", 650)
    for j, l in enumerate((l1, l2, l3)):
        f.t(x + 16, 528 + j * 18, l, 12.8, "#c9d0d8")
for x in (352, 615):
    f.line(x, 470, x, 420, "blue", 1.6, "3 4")
f.save("architecture.svg")

# ---------------------------------------------------------------- 2. priority under load
f = Fig(1200, 600, "A busy CPU, and two ways to carry an urgent frame",
        "One CPU, kept busy by work at priority 20. Two nodes at priority 30 exchange frames. Emulated QNX 8.0.")
def panel(x, title, tag, good):
    f.box(x, 108, 540, 452, CARD, HAIR, 1.5, 10)
    f.t(x + 24, 144, title, 18, INK, 700)
    f.t(x + 24, 166, tag, 13, SEC)
    for i, (lab, y) in enumerate((("priority 30", 210), ("priority 20", 300), ("priority 10", 390))):
        f.t(x + 24, y + 28, lab, 12.5, SEC)
        f.raw(f'<line x1="{x+110}" y1="{y+54}" x2="{x+516}" y2="{y+54}" stroke="{HAIR}" stroke-width="1"/>')
    return x
x = panel(40, "libcsp's ZeroMQ hub", "The broker is an ordinary process at the default priority.", False)
f.box(x + 118, 216, 96, 36, GREY_L, GREY, 1.4, 6); f.t(x + 166, 239, "Node A", 13, INK, 600, "middle")
f.box(x + 412, 216, 96, 36, GREY_L, GREY, 1.4, 6); f.t(x + 460, 239, "Node B", 13, INK, 600, "middle")
f.box(x + 118, 306, 390, 36, AMBER_L, "#e2b84a", 1.4, 6); f.t(x + 313, 329, "busy work, never yields", 13, AMBER, 600, "middle")
f.raw(f'<rect x="{x+252}" y="396" width="122" height="36" rx="6" fill="url(#hatch)" stroke="{GREY}" stroke-width="1.4"/>')
f.t(x + 313, 419, "broker", 13, INK, 600, "middle")
f.path(f"M {x+166} 252 L {x+166} 414 L {x+246} 414", "red", 1.8)
f.cross(x + 313, 372)
f.t(x + 332, 377, "waits behind the busy work", 12.5, RED, 600)
f.path(f"M {x+378} 414 L {x+460} 414 L {x+460} 258", "grey", 1.6, "4 4")
f.box(x + 24, 478, 492, 58, RED_L, RED_L, 0, 8)
f.t(x + 44, 503, "No frame delivered", 16, RED, 700)
f.t(x + 44, 523, "0 replies in 25 tries, until someone raises the broker by hand", 12.5, INK)
x = panel(620, "cspd on QNX", "The router has no priority of its own to get wrong.", True)
f.box(x + 118, 216, 96, 36, BLUE_L, BLUE, 1.4, 6); f.t(x + 166, 239, "Node A", 13, INK, 600, "middle")
f.box(x + 252, 216, 122, 36, BLUE, BLUE, 1.4, 6); f.t(x + 313, 239, "cspd, at 30", 13, "#fff", 650, "middle")
f.box(x + 412, 216, 96, 36, BLUE_L, BLUE, 1.4, 6); f.t(x + 460, 239, "Node B", 13, INK, 600, "middle")
f.line(x + 216, 234, x + 248, 234, "blue", 1.8)
f.line(x + 376, 234, x + 408, 234, "blue", 1.8)
f.box(x + 118, 306, 390, 36, AMBER_L, "#e2b84a", 1.4, 6); f.t(x + 313, 329, "busy work, never yields", 13, AMBER, 600, "middle")
f.raw(f'<rect x="{x+252}" y="396" width="122" height="36" rx="6" fill="none" stroke="{GREY}" stroke-width="1.3" stroke-dasharray="4 4"/>')
f.t(x + 313, 419, "cspd, idle at 10", 12.5, SEC, 500, "middle")
f.path(f"M {x+313} 396 L {x+313} 258", "blue", 1.6, "3 4")
f.t(x + 322, 366, "the kernel lifts it to the", 12.5, BLUE, 600)
f.t(x + 322, 383, "sender's priority", 12.5, BLUE, 600)
f.box(x + 24, 478, 492, 58, BLUE_L, BLUE_L, 0, 8)
f.t(x + 44, 503, "20.8 µs median, nothing lost", 16, BLUE, 700)
f.t(x + 44, 523, "the same as on an idle machine (21.0 µs), with nothing configured", 12.5, INK)
f.save("priority.svg")

# ---------------------------------------------------------------- 3. forged answer
f = Fig(1200, 560, "Who answered the question?",
        "Node 17 asks node 18 how much memory it has free. Node 23 sends answers of its own. 200 questions.")
def trio(x, title, tag):
    f.box(x, 108, 540, 412, CARD, HAIR, 1.5, 10)
    f.t(x + 24, 144, title, 18, INK, 700)
    f.t(x + 24, 166, tag, 13, SEC)
    f.box(x + 24, 220, 120, 60); f.t(x + 84, 246, "Node 17", 15, INK, 650, "middle"); f.t(x + 84, 266, "asks", 12.5, SEC, anchor="middle")
    f.box(x + 396, 196, 120, 54); f.t(x + 456, 220, "Node 18", 15, INK, 650, "middle"); f.t(x + 456, 238, "was asked", 12.5, SEC, anchor="middle")
    f.box(x + 396, 300, 120, 54, RED_L, RED, 1.5); f.t(x + 456, 324, "Node 23", 15, INK, 650, "middle"); f.t(x + 456, 342, "was not", 12.5, RED, 600, "middle")
x = 40
trio(x, "libcsp's ZeroMQ hub", "A reply is matched to a request by port alone.")
f.box(x + 222, 196, 96, 158, GREY_L, GREY, 1.4); f.t(x + 270, 280, "hub", 14, INK, 600, "middle")
f.line(x + 146, 236, x + 218, 236, "ink", 1.6); f.line(x + 320, 216, x + 392, 216, "ink", 1.6)
f.line(x + 392, 234, x + 320, 234, "grey", 1.6, "4 4"); 
f.line(x + 392, 327, x + 320, 327, "red", 2)
f.line(x + 218, 262, x + 146, 262, "red", 2)
f.t(x + 182, 228, "free?", 12, SEC, anchor="middle"); f.t(x + 182, 280, "12345", 12, RED, 600, "middle", True)
f.box(x + 24, 424, 492, 72, RED_L, RED_L, 0, 8)
f.t(x + 44, 453, "197 false answers believed", 17, RED, 700)
f.t(x + 44, 476, "3 true answers. Node 23 used its own address and an ordinary send.", 12.5, INK)
x = 620
trio(x, "cspd -S 16", "The router knows who sent each frame, and whom node 17 asked.")
f.box(x + 222, 196, 96, 158, BLUE_L, BLUE, 2); f.t(x + 270, 280, "cspd", 15, INK, 700, "middle", True)
f.line(x + 146, 236, x + 218, 236, "ink", 1.6); f.line(x + 320, 216, x + 392, 216, "ink", 1.6)
f.line(x + 392, 234, x + 320, 234, "blue", 2)
f.line(x + 218, 262, x + 146, 262, "blue", 2)
f.line(x + 392, 327, x + 336, 327, "red", 2)
f.cross(x + 320, 327)
f.t(x + 270, 380, "EACCES", 12.5, RED, 700, "middle", True)
f.t(x + 270, 397, "17 did not ask 23", 12, RED, 600, "middle")
f.t(x + 182, 228, "free?", 12, SEC, anchor="middle"); f.t(x + 182, 280, "true", 12, BLUE, 600, "middle")
f.box(x + 24, 424, 492, 72, BLUE_L, BLUE_L, 0, 8)
f.t(x + 44, 453, "200 true answers of 200", 17, BLUE, 700)
f.t(x + 44, 476, "Every frame from node 23 refused, counted and logged with its name.", 12.5, INK)
f.save("forged-answer.svg")

# ---------------------------------------------------------------- 4. latency chart
f = Fig(1200, 520, "Round trip between two processes",
        "Median, microseconds, 64 byte payload, one emulated CPU. Same libcsp, same test program, three transports.")
def bars(x, title, rows, scale, note):
    f.t(x, 136, title, 16, INK, 700)
    f.t(x, 157, note, 12.5, SEC)
    for i, (lab, val, txt, col, lcol) in enumerate(rows):
        y = 190 + i * 78
        f.t(x + 10, y + 16, lab, 14, INK, 600)
        if val is None:
            f.raw(f'<rect x="{x}" y="{y+28}" width="{460}" height="22" rx="4" fill="none" stroke="{RED}" stroke-width="1.3" stroke-dasharray="4 4"/>')
            f.cross(x + 16, y + 39, 8)
            f.t(x + 32, y + 44, txt, 13, RED, 650)
        else:
            w = max(4, val * scale)
            f.raw(f'<path d="M{x} {y+28}h{w-4:.1f}a4 4 0 0 1 4 4v14a4 4 0 0 1 -4 4h-{w-4:.1f}z" fill="{col}"/>')
            f.t(x + w + 10, y + 44, txt, 14, INK, 650)
    f.raw(f'<line x1="{x}" y1="182" x2="{x}" y2="{190+3*78-18}" stroke="{INK}" stroke-width="1.2"/>')
s = 400 / 1522
bars(60, "Quiet machine", [("cspd", 21.0, "21", BLUE, BLUE), ("UDP loopback", 195, "195", GREY, GREY), ("ZeroMQ hub", 1522, "1,522", GREY, GREY)], s,
     "36,000 round trips a second through cspd")
bars(650, "CPU kept busy by lower priority work", [("cspd", 20.8, "20.8", BLUE, BLUE), ("UDP loopback", 357, "357", GREY, GREY), ("ZeroMQ hub", None, "nothing delivered", RED, RED)], s,
     "same scale as the left panel")
f.t(60, 478, "The hub is libcsp's stock proxy at default settings. Over local sockets with its broker raised by hand it reaches 702 quiet and 3,638 busy. Figures from results/qnx-x86_64/bench/bench.log.", 12.5, SEC)
f.save("latency.svg")
print("ok")
