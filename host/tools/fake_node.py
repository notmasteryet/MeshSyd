#!/usr/bin/env python3
"""Fake MeshCore companion node on a pseudo-terminal, for running meshsyd-desktop / meshsyd-cli
without hardware (demos, screenshots, UI work). Prints the pty path, then serves until killed.

  python3 host/tools/fake_node.py            # prints e.g. /dev/ttys012
  host/build/meshsyd-desktop /dev/ttys012

Serves: device query, app start, contacts, channels, queued messages, time, radio stats, battery,
DM sends (ACKed after ~1.2 s), channel sends, adverts, reset path. Frame layouts follow
meshcore/examples/companion_radio/MyMesh.cpp."""
import os, pty, select, struct, sys, time, tty, random

def s(b, n): b = b.encode()[:n]; return b + bytes(n - len(b))
NOW = int(time.time())

def pub(first): return bytes((first + i) & 0xFF for i in range(32))
CONTACTS = [  # (pub, type, path_len, name, last_advert)
    (pub(0x10), 1, 0xFF, "Alice", NOW - 300),
    (pub(0x20), 1, 2,    "Bob",   NOW - 3600),
    (pub(0x30), 2, 1,    "Ridge Repeater", NOW - 120),
    (pub(0x40), 3, 0xFF, "OKC Room", NOW - 7200),
    (pub(0x50), 1, 0,    "Carol", NOW - 60),
]
CHANNELS = {0: ("Public", bytes.fromhex("8b3387e9c5cdea6ac9e5edbaa115cd72")),
            1: ("#okc", bytes(range(16)))}
QUEUE = [  # pending messages for CMD_SYNC_NEXT_MESSAGE
    bytes([17, 28, 0, 0, 0, 3, 0]) + struct.pack("<I", NOW - 900) + b"Dave: anyone on 910.525 tonight?",
    bytes([16, 36, 0, 0]) + pub(0x10)[:6] + bytes([0xFF, 0]) + struct.pack("<I", NOW - 600) + b"Hi! Got your advert from the ridge",
    bytes([17, 20, 0, 0, 1, 2, 0]) + struct.pack("<I", NOW - 240) + b"Erin: net check-in at 8pm",
    bytes([16, 40, 0, 0]) + pub(0x50)[:6] + bytes([0xFF, 0]) + struct.pack("<I", NOW - 30) + b"Lunch at noon?",
]

def contact_frame(code, c):
    p, t, pl, name, adv = c
    return bytes([code]) + p + bytes([t, 0, pl]) + bytes(64) + s(name, 32) + struct.pack("<IiiI", adv, 35_470_000, -97_520_000, adv)

def handle(cmd, out, later):
    c = cmd[0]
    if c == 22:   # DEVICE_QUERY
        out(bytes([13, 8, 100, 8]) + struct.pack("<I", 0) + s("3 Dec 2026", 12) + s("Fake node", 40) + s("v1.18.0", 20) + bytes(2))
    elif c == 1:  # APP_START
        out(bytes([5, 1, 22, 22]) + pub(0xA0) + struct.pack("<ii", 35_470_000, -97_520_000) + bytes(4)
            + struct.pack("<II", 910525, 62500) + bytes([7, 5]) + b"Desk Pocket")
    elif c == 4:  # GET_CONTACTS
        out(bytes([2]) + struct.pack("<I", len(CONTACTS)))
        for k in CONTACTS: out(contact_frame(3, k))
        out(bytes([4]) + struct.pack("<I", NOW))
    elif c == 31: # GET_CHANNEL
        i = cmd[1]
        if i in CHANNELS: out(bytes([18, i]) + s(CHANNELS[i][0], 32) + CHANNELS[i][1])
        else: out(bytes([1, 2]))
    elif c == 32: # SET_CHANNEL
        i, name = cmd[1], cmd[2:34].rstrip(b"\0").decode(errors="replace")
        if name: CHANNELS[i] = (name, cmd[34:50])
        else: CHANNELS.pop(i, None)
        out(bytes([0]))
    elif c == 10: # SYNC_NEXT_MESSAGE
        out(QUEUE.pop(0) if QUEUE else bytes([10]))
    elif c == 5:  out(bytes([9]) + struct.pack("<I", int(time.time())))
    elif c == 6:  out(bytes([0]))
    elif c == 56: out(bytes([24, 1]) + struct.pack("<hbbII", -112 + random.randint(-2, 2), -87, 26, 12, 340))
    elif c == 20: out(bytes([12]) + struct.pack("<HII", 3980, 120, 1024))
    elif c == 2:  # SEND_TXT_MSG
        ack = random.getrandbits(32)
        out(bytes([6, 0]) + struct.pack("<II", ack, 2500))
        later(1.2, bytes([0x82]) + struct.pack("<II", ack, 1180))
    elif c in (3, 7, 8, 9, 13, 15): out(bytes([0]))
    elif c in (26, 27, 36):
        out(bytes([6, 1]) + struct.pack("<II", random.getrandbits(32), 4000))
    else:
        out(bytes([1, 1]))   # ERR_UNSUPPORTED_CMD

def main():
    master, slave = pty.openpty()
    tty.setraw(slave)
    print(os.ttyname(slave), flush=True)
    buf, timers = b"", []
    def out(p): os.write(master, b">" + struct.pack("<H", len(p)) + p)
    def later(dt, p): timers.append((time.time() + dt, p))
    next_msg = time.time() + 20
    while True:
        r, _, _ = select.select([master], [], [], 0.1)
        if r:
            try: buf += os.read(master, 4096)
            except OSError: buf = b""; time.sleep(0.2); continue
            while True:
                i = buf.find(b"<")
                if i < 0 or len(buf) < i + 3: buf = buf[i:] if i >= 0 else b""; break
                n = struct.unpack_from("<H", buf, i + 1)[0]
                if len(buf) < i + 3 + n: buf = buf[i:]; break
                cmd, buf = buf[i + 3:i + 3 + n], buf[i + 3 + n:]
                if cmd: handle(cmd, out, later)
        now = time.time()
        for t in [t for t in timers if t[0] <= now]:
            timers.remove(t); out(t[1])
        if now >= next_msg:   # a fresh channel message now and then
            next_msg = now + 45
            QUEUE.append(bytes([17, random.randint(8, 40), 0, 0, 0, random.randint(0, 4), 0]) + struct.pack("<I", int(now))
                         + random.choice([b"Frank: signal check from the north side", b"Grace: repeater looks healthy", b"Dave: 73"]))
            out(bytes([0x83]))   # PUSH_MSG_WAITING

if __name__ == "__main__":
    try: main()
    except KeyboardInterrupt: pass
