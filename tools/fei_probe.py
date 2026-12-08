#!/usr/bin/env python3
"""LR1121 frequency-error probe (firmware: MeshCore fork tag meshsyd-fei-probe, built with -D MESHSYD_FEI_PROBE;
see docs/LR11XX_FEI.md).

capture: log both receivers' USB serial side by side (no TX; just listening)
  python3 tools/fei_probe.py capture --lr /dev/cu.usbserial-1410 --sx /dev/cu.usbmodem14101 --out DIR
analyze: match packets by hash; for every LR1121 register word and bit field, correlate with the SX1262 FEI
  python3 tools/fei_probe.py analyze DIR
"""
import argparse, math, os, re, sys, threading, time

def capture(a):
    import serial
    os.makedirs(a.out, exist_ok=True)
    def run(port, name):
        s = serial.Serial()
        s.port, s.baudrate, s.timeout = port, 115200, 1
        s.dtr = False; s.rts = False          # the CYD resets when DTR/RTS toggle on open
        s.open()
        with open(os.path.join(a.out, name + ".log"), "a", buffering=1) as f:
            while True:
                line = s.readline().decode(errors="replace").rstrip()
                if line: f.write(f"{time.time():.3f} {line}\n")
    for port, name in ((a.lr, "lr1121"), (a.sx, "sx1262")):
        threading.Thread(target=run, args=(port, name), daemon=True).start()
    print("capturing; Ctrl-C to stop")
    try:
        while True:
            time.sleep(30)
            n = {}
            for name in ("lr1121", "sx1262"):
                p = os.path.join(a.out, name + ".log")
                n[name] = sum(1 for l in open(p) if " FEI " in l) if os.path.exists(p) else 0
            print(time.strftime("%H:%M:%S"), "packets:", n, flush=True)
    except KeyboardInterrupt:
        pass

FEI = re.compile(r" FEI ([0-9a-f]{8}) len=(\d+) fei=(\S+) rssi=(\S+) snr=(\S+)")
REG = re.compile(r" REG ([0-9a-f]{8})((?: [0-9a-f]{6}=[0-9a-f]{8})+)")

def pearson(x, y):
    n = len(x); mx = sum(x) / n; my = sum(y) / n
    sx = math.sqrt(sum((v - mx) ** 2 for v in x)); sy = math.sqrt(sum((v - my) ** 2 for v in y))
    if sx == 0 or sy == 0: return 0.0
    return sum((a - mx) * (b - my) for a, b in zip(x, y)) / (sx * sy)

def analyze(a):
    sx = {}
    for l in open(os.path.join(a.dir, "sx1262.log")):
        m = FEI.search(l)
        if m and m.group(3) != "nan": sx[m.group(1)] = float(m.group(3))
    # LR1121: the register state after each packet (changed words carry the previous values forward)
    state, seq = {}, []
    lr_lines = open(os.path.join(a.dir, "lr1121.log")).read().splitlines()
    regs_of = {}
    for l in lr_lines:
        m = REG.search(l)
        if m:
            d = regs_of.setdefault(m.group(1), {})
            for kv in m.group(2).split():
                k, v = kv.split("="); d[int(k, 16)] = int(v, 16)
        m = FEI.search(l)
        if m:
            h = m.group(1)
            state.update(regs_of.pop(h, {}))
            if h in sx: seq.append((dict(state), sx[h]))
    print(f"SX1262 packets with FEI: {len(sx)}; matched with LR1121: {len(seq)}")
    if len(seq) < 10: print("need more matched packets"); return
    fei = [f for _, f in seq]
    print(f"SX1262 FEI range: {min(fei):.0f} .. {max(fei):.0f} Hz")
    res = []
    for addr in sorted(seq[-1][0]):
        vals = [s.get(addr, 0) for s, _ in seq]
        if len(set(vals)) < 3: continue
        for width in (8, 12, 16, 20, 24, 32):
            for shift in range(0, 33 - width, 4):
                mask = (1 << width) - 1
                for signed in (False, True):
                    xs = []
                    for v in vals:
                        x = (v >> shift) & mask
                        if signed and x & (1 << (width - 1)): x -= 1 << width
                        xs.append(x)
                    if len(set(xs)) < 3: continue
                    r = pearson(xs, fei)
                    res.append((abs(r), r, addr, width, shift, signed))
    res.sort(reverse=True)
    print("best candidates (|r| near 1 = follows the SX1262 FEI):")
    for ar, r, addr, width, shift, signed in res[:a.top]:
        print(f"  r={r:+.3f}  0x00{addr:06X} bits {shift}..{shift + width - 1} {'signed' if signed else 'unsigned'}")

p = argparse.ArgumentParser()
sp = p.add_subparsers(dest="cmd", required=True)
c = sp.add_parser("capture"); c.add_argument("--lr", required=True); c.add_argument("--sx", required=True); c.add_argument("--out", required=True)
n = sp.add_parser("analyze"); n.add_argument("dir"); n.add_argument("--top", type=int, default=15)
a = p.parse_args()
capture(a) if a.cmd == "capture" else analyze(a)
