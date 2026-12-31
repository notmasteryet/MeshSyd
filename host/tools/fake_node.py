#!/usr/bin/env python3
"""Fake MeshCore companion node on a pseudo-terminal, for running meshsyd-desktop / meshsyd-cli
without hardware (demos, screenshots, UI work). Prints the pty path, then serves until killed.

  python3 host/tools/fake_node.py            # prints e.g. /dev/ttys012
  host/build/meshsyd-desktop /dev/ttys012
  python3 host/tools/fake_node.py --tcp 5000 # like a WiFi companion; Android emulator: 10.0.2.2:5000
  python3 host/tools/fake_node.py --burst 300   # also queue 300 Public messages (history overflow tests)
  python3 host/tools/fake_node.py --tcp 5000 --repeater   # a repeater's USB console instead (repeater mode)
  python3 host/tools/fake_node.py --tcp 5000 --repeater --room   # a room server's (room/ firmware: "posts")

Serves: device query, app start, contacts, channels, queued messages, time, radio stats, battery,
DM sends (ACKed after ~1.2 s), channel sends, adverts, reset path. Frame layouts follow
meshcore/examples/companion_radio/MyMesh.cpp."""
import hashlib, os, pty, select, socket, struct, sys, time, tty, random

def s(b, n): b = b.encode()[:n]; return b + bytes(n - len(b))
NOW = int(time.time())
SCOPE = [b""]

def pub(first): return bytes((first + i) & 0xFF for i in range(32))
CONTACTS = [  # (pub, type, path_len, name, last_advert)
    (pub(0x10), 1, 0xFF, "Alice", NOW - 300),
    (pub(0x20), 1, 2,    "Bob",   NOW - 3600),
    (pub(0x30), 2, 1,    "Ridge Repeater", NOW - 120),
    (pub(0x40), 3, 0xFF, "OKC Room", NOW - 7200),
    (pub(0x50), 1, 0,    "Carol", NOW - 60),
    (pub(0x60), 4, 1,    "Field Sensor", NOW - 900),   # a sensor node (sensor list/set, telemetry)
]
if "--contacts" in sys.argv:   # test: N more contacts, every third a repeater (long lists)
    for k in range(int(sys.argv[sys.argv.index("--contacts") + 1])):
        CONTACTS.append((hashlib.sha256(b"extra%d" % k).digest(), 2 if k % 3 == 0 else 1, 0xFF, "Extra %03d" % (k + 1), NOW - 8000 - k * 60))
CHANNELS = {0: ("Public", bytes.fromhex("8b3387e9c5cdea6ac9e5edbaa115cd72")),
            1: ("#okc", bytes(range(16))),
            2: ("#mysens", hashlib.sha256(b"#mysens").digest()[:16])}   # real hashtag channel: MQTT feed tests
QUEUE = [  # pending messages for CMD_SYNC_NEXT_MESSAGE
    bytes([17, 28, 0, 0, 0, 3, 0]) + struct.pack("<I", NOW - 900) + b"Dave: anyone on 910.525 tonight?",
    bytes([16, 36, 0, 0]) + pub(0x10)[:6] + bytes([0xFF, 0]) + struct.pack("<I", NOW - 600) + b"Hi! Got your advert from the ridge",
    bytes([17, 20, 0, 0, 1, 2, 0]) + struct.pack("<I", NOW - 240) + b"Erin: net check-in at 8pm",
    bytes([16, 40, 0, 0]) + pub(0x50)[:6] + bytes([0xFF, 0]) + struct.pack("<I", NOW - 30) + b"Lunch at noon?",
]

if "--burst" in sys.argv:   # test: N more channel messages on Public (ring overflow / archive)
    for k in range(int(sys.argv[sys.argv.index("--burst") + 1])):
        QUEUE.append(bytes([17, 28, 0, 0, 0, 1, 0]) + struct.pack("<I", NOW - 100 + k // 10) + f"Zed: burst {k + 1}".encode())

def overheard():
    """PUSH_LOG_RX_DATA frames: [0x88, snr*4, rssi] + raw packet (header, path_len, path, payload)."""
    def rx(snr, rssi, hdr, path, payload, plen=None):
        return bytes([0x88, snr * 4 & 0xFF, rssi & 0xFF, hdr, len(path) if plen is None else plen]) + path + payload
    def advert(key, ts, flags, name):
        return key + struct.pack("<I", ts) + bytes(64) + bytes([flags]) + name
    t = int(time.time())
    adv_new = advert(pub(0x60), t - 5, 0x82, b"Hilltop RPT")     # unknown repeater, named
    adv_bob = advert(pub(0x20), t - 3, 0x81, b"Bob")              # a contact
    flood_adv, direct_trace = (1 | 4 << 2), (2 | 9 << 2)
    tr = struct.pack("<II", 0x5150AA01, 0) + bytes([0]) + bytes([0x30, 0x61, 0x62])   # via Ridge, then 61, 62
    return [(1.0, rx(6, -90, flood_adv, bytes([0x30, 0x44]), adv_new)),
            (1.3, rx(3, -101, flood_adv, bytes([0x30, 0x44, 0x45]), adv_new)),   # a second copy
            (1.6, rx(9, -80, flood_adv, b"", adv_bob)),
            (2.0, rx(5, -95, direct_trace, bytes([24]), tr)),                  # 1 of 3
            (2.4, rx(2, -104, direct_trace, bytes([24, 12]), tr))]             # 2 of 3

PATHS = {}   # pub -> out_path bytes, for contacts whose path was learned or reset at run time

def contact_frame(code, c):
    p, t, pl, name, adv = c
    op = PATHS.get(p, b"")
    return bytes([code]) + p + bytes([t, 0, pl]) + op + bytes(64 - len(op)) + s(name, 32) + struct.pack("<IiiI", adv, 35_470_000, -97_520_000, adv)

def set_path(prefix, path_len, path=b""):
    for i, c in enumerate(CONTACTS):
        if c[0].startswith(prefix):
            CONTACTS[i] = (c[0], c[1], path_len, c[3], int(time.time()))
            PATHS[c[0]] = path
            return c[0]
    return None

RADIO = {"freq": 910525, "bw": 62500, "sf": 7, "cr": 5, "tx": 22}
SELF = {"key": bytes(range(0x10, 0x30)) + pub(0xA0)}   # 'private' half (fake) + public key

def mqtt_copies(copies):   # test: observers reporting a trace, one more hop every 0.7 s
    import json, paho.mqtt.client as mqtt
    c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    if os.environ.get("HA_USER"): c.username_pw_set(os.environ["HA_USER"], os.environ.get("HA_PWD", ""))
    c.connect(os.environ["FAKE_TRACE_MQTT"], 1883, 30); c.loop_start()
    for k, raw in enumerate(copies):
        time.sleep(0.7)
        c.publish("meshcore/OKC/FAKETRACE/packets", json.dumps({"origin": "Obs-%d" % k, "type": "PACKET", "raw": raw.hex().upper()}))
    time.sleep(0.5); c.loop_stop()


# ---- a tiny MQTT 3.1.1 broker (FAKE_BROKER=port): the app's feed connects to 127.0.0.1:port and gets scripted
# observer reports (sent DMs, their ACKs, DMs to us: FAKE_DM_IN=secs). Accepts any login; QoS 0 only.
BROKER = []   # connected client sockets

def broker_start(port):
    import threading
    srv = socket.socket(); srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port)); srv.listen(4)
    def client(c):
        buf = b""
        while True:
            d = c.recv(4096)
            if not d: break
            buf += d
            while len(buf) >= 2:
                n, mul, i = 0, 1, 1
                while i < len(buf) and buf[i] & 0x80: n += (buf[i] & 0x7F) * mul; mul *= 128; i += 1
                if i >= len(buf): break
                n += buf[i] * mul; i += 1
                if len(buf) < i + n: break
                t, body, buf = buf[0] >> 4, buf[i:i + n], buf[i + n:]
                if t == 1: c.sendall(bytes([0x20, 2, 0, 0])); BROKER.append(c)          # CONNECT -> CONNACK
                elif t == 8: c.sendall(bytes([0x90, 3]) + body[:2] + bytes([0]))       # SUBSCRIBE -> SUBACK
                elif t == 12: c.sendall(bytes([0xD0, 0]))                              # PINGREQ -> PINGRESP
        if c in BROKER: BROKER.remove(c)
    def accept():
        while True:
            c, _ = srv.accept()
            threading.Thread(target=client, args=(c,), daemon=True).start()
    threading.Thread(target=accept, daemon=True).start()

def broker_pub(delay, origin, raw, snr, rssi, retain=False):
    import json, threading
    def go():
        js = json.dumps({"origin": origin, "type": "PACKET", "raw": raw.hex().upper(), "SNR": "%.2f" % snr, "RSSI": str(rssi)}).encode()
        topic = b"meshcore/OKC/" + origin.encode() + b"/packets"
        body = struct.pack(">H", len(topic)) + topic + js
        n, rl = len(body), b""
        while True:
            b = n % 128; n //= 128
            rl += bytes([b | (0x80 if n else 0)])
            if not n: break
        for c in list(BROKER):
            try: c.sendall(bytes([0x31 if retain else 0x30]) + rl + body)
            except OSError: pass
    threading.Timer(delay, go).start()

def broker_dm(delay, dest, src, body):   # two observers hear one DM packet: 1 hop and 2 hops
    broker_pub(delay, "Obs-North", bytes([(2 << 2) | 1, 1, 0x30]) + bytes([dest, src]) + body, 6.5, -95)
    broker_pub(delay + 0.4, "Obs-East", bytes([(2 << 2) | 1, 2, 0x30, 0x20]) + bytes([dest, src]) + body, -3.25, -112)

if os.environ.get("FAKE_BROKER"): broker_start(int(os.environ["FAKE_BROKER"]))


def handle(cmd, out, later):
    c = cmd[0]
    if os.environ.get('FAKE_NODE_LOG'): print(f'cmd {c} len {len(cmd)} path_len {cmd[34] if c == 9 and len(cmd) > 34 else "-"}', file=sys.stderr, flush=True)
    if os.environ.get('FAKE_NODE_LOG') and c == 3 and len(cmd) >= 7:   # SEND_CHANNEL_TXT_MSG [type, idx, ts4, text]
        print(f'chan idx {cmd[2]} ts {struct.unpack_from("<I", cmd, 3)[0]} text {bytes(cmd[7:]).decode("utf-8", "replace")!r}', file=sys.stderr, flush=True)
    if c == 22:   # DEVICE_QUERY
        out(bytes([13, 8, 100, 8]) + struct.pack("<I", 0) + s("3 Dec 2026", 12) + s("Fake node", 40) + s("v1.18.0", 20) + bytes([0, SELF.get("phm", 0)]))
    elif c == 1:  # APP_START
        out(bytes([5, 1, RADIO["tx"] & 255, 22]) + SELF["key"][32:] + struct.pack("<ii", 35_470_000, -97_520_000) + bytes(4)
            + struct.pack("<II", RADIO["freq"], RADIO["bw"]) + bytes([RADIO["sf"], RADIO["cr"]]) + b"Desk Pocket")
        if os.environ.get("FAKE_READ_PUSH"):   # test: "kind:idhex:secs" -> PUSH_MESHSYD_READ (read on the device)
            k, h, t = os.environ["FAKE_READ_PUSH"].split(":")
            later(float(t), bytes([0xC1, int(k)]) + bytes.fromhex(h).ljust(6, b"\0"))
        if os.environ.get("FAKE_RETAINED"):   # a broker replaying an observer's retained packet (Public): ignored
            key = CHANNELS[0][1]
            import hashlib as _h, hmac as _hm
            import subprocess
            plain = struct.pack("<I", NOW - 86400) + b"\0" + b"Old Ghost: retained from yesterday"
            plain += bytes((16 - len(plain) % 16) % 16)
            ct = subprocess.run(["openssl", "enc", "-aes-128-ecb", "-nopad", "-K", key.hex()], input=plain,
                                capture_output=True).stdout
            mac = _hm.new(key + bytes(16), ct, _h.sha256).digest()[:2]
            ch = _h.sha256(key).digest()[0]
            broker_pub(2.0, "Obs-Retained", bytes([(5 << 2) | 1, 0, ch]) + mac + ct, 3.0, -100, retain=os.environ["FAKE_RETAINED"] != "live")
        if os.environ.get("FAKE_DM_IN"):   # a DM from Carol: an observer's copy first, then our radio's, then another
            t = float(os.environ["FAKE_DM_IN"])
            broker_pub(t, "Obs-North", bytes([(2 << 2) | 1, 1, 0x30, SELF["key"][32], 0x50]) + bytes(20), 5.25, -98)
            import threading
            threading.Timer(t + 0.8, lambda: QUEUE.append(bytes([16, 32, 0, 0]) + pub(0x50)[:6] + bytes([1, 0]) +
                                                       struct.pack("<I", int(time.time())) + b"Are you on MQTT too?")).start()
            later(t + 0.9, bytes([0x83]))
            broker_pub(t + 1.6, "Obs-East", bytes([(2 << 2) | 1, 2, 0x30, 0x20, SELF["key"][32], 0x50]) + bytes(20), -1.5, -109)
        if os.environ.get("FAKE_OVERHEAR"):   # raw rx log (0x88): adverts and traces heard on the air
            for dt, p in overheard(): later(dt, p)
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
    elif c == 56 and len(cmd) > 1 and cmd[1] == 0x80:   # MeshSyd memory stats (FAKE_STOCK=1: like stock, an error)
        out(bytes([1, 2]) if os.environ.get("FAKE_STOCK") else bytes([24, 0x80]) + struct.pack("<III", 108168, 107632, 98292))
    elif c == 56: out(bytes([24, 1]) + struct.pack("<hbbII", -112 + random.randint(-2, 2), -87, 26, 12, 340))
    elif c == 20: out(bytes([12]) + struct.pack("<HII", 3980, 120, 1024))
    elif c == 40:   # custom vars: a node with a GPS (FAKE_GPS=0: off, unset: none)
        g = os.environ.get("FAKE_GPS")
        out(bytes([21]) + (f"gps:{g},gps_interval:900".encode() if g is not None else b""))
    elif c == 61 and len(cmd) >= 3 and cmd[1] == 0:   # SET_PATH_HASH_MODE
        if cmd[2] < 3: SELF["phm"] = cmd[2]; out(bytes([0]))
        else: out(bytes([1, 2]))
    elif c == 33:   # SIGN_START
        SELF["sign"] = b""; out(bytes([19, 0]) + struct.pack("<I", 8192))
    elif c == 34:   # SIGN_DATA
        SELF["sign"] = SELF.get("sign", b"") + bytes(cmd[1:]); out(bytes([0]))
    elif c == 35:   # SIGN_FINISH: not a real Ed25519 signature (the fake has no real key)
        import hashlib
        h = hashlib.sha512(SELF.get("sign", b"")).digest(); out(bytes([20]) + h)
    elif c == 41:   # SET_CUSTOM_VAR "name:value": gps on/off
        k, _, v = bytes(cmd[1:]).decode(errors="replace").partition(":")
        if k == "gps" and os.environ.get("FAKE_GPS") is not None: os.environ["FAKE_GPS"] = v; out(bytes([0]))
        else: out(bytes([1, 2]))
    elif c == 39 and len(cmd) == 4:   # self telemetry: voltage, MCU temperature, GPS (LPP, big-endian)
        lpp = bytes([1, 116]) + struct.pack(">H", 398) + bytes([1, 103]) + struct.pack(">h", 287)
        if os.environ.get("FAKE_GPS") == "1":
            b3 = lambda v: (v & 0xFFFFFF).to_bytes(3, "big")
            lpp += bytes([1, 136]) + b3(round(35.4676 * 1e4)) + b3(round(-97.5164 * 1e4)) + b3(36550)
        out(bytes([0x8B, 0]) + SELF["key"][32:38] + lpp)
    elif c == 2:  # SEND_TXT_MSG: [2, type, attempt, ts(4), pub prefix(6), text]
        ack = random.getrandbits(32)
        prefix = cmd[7:13]
        k = next((c for c in CONTACTS if c[0].startswith(prefix)), None)
        flood = k is not None and k[2] == 0xFF
        out(bytes([6, 1 if flood else 0]) + struct.pack("<II", ack, 2500))
        if cmd[1] == 1 and prefix == pub(0x60)[:6]:   # CLI to the sensor: its reply, a TXT_TYPE_CLI_DATA message
            txt = cmd[13:].decode(errors="replace")
            rep = sensor_cmd(txt)
            if rep is None: rep = repeater_cmd(txt) if txt.startswith(("get ", "ver", "clock")) else "Unknown command"
            QUEUE.append(bytes([16, 30, 0, 0]) + prefix + bytes([1, 1]) + struct.pack("<I", int(time.time())) + rep.encode()[:160])
            later(2.2 if "read" in txt else 1.2, bytes([0x83]))   # PUSH_MSG_WAITING
            return
        if os.environ.get("FAKE_BROKER"):   # observers hear our DM, then its ACK (direct, plain crc)
            broker_dm(0.5, prefix[0], SELF["key"][32], bytes(random.getrandbits(8) for _ in range(22)))
            broker_pub(1.5, "Obs-North", bytes([(3 << 2) | 2, 0]) + struct.pack("<I", ack), 7.0, -93)
        if os.environ.get("FAKE_NO_ACK"): return   # our radio never hears the ACK (only the observers do)
        if flood:   # like a real node: the ACK comes back with a path (2 hops: Ridge Repeater, then 0x20…)
            p = set_path(prefix, 2, bytes([0x30, 0x20]))
            later(1.1, bytes([0x81]) + p)
        later(1.2, bytes([0x82]) + struct.pack("<II", ack, 1180))
    elif c == 0xC0 and len(cmd) >= 8:   # MESHSYD_READ: the app read a conversation (MeshSyd firmware clears its unread)
        print("read: %s %s" % ("channel" if cmd[1] else "contact", cmd[2:8].hex()), file=sys.stderr, flush=True)
        out(bytes([0]))
    elif c == 13:  # RESET_PATH
        set_path(bytes(cmd[1:33]), 0xFF); out(bytes([0]))
    elif c in (3, 7, 8, 9, 15, 38): out(bytes([0]))   # 38: SET_OTHER_PARAMS (telemetry sharing)
    elif c == 26:  # SEND_LOGIN -> RESP_SENT, then PUSH_LOGIN_SUCCESS (admin)
        out(bytes([6, 1]) + struct.pack("<II", random.getrandbits(32), 4000))
        later(1.0, bytes([0x85, 1]) + bytes(cmd[1:7]) + struct.pack("<I", NOW) + bytes([3, 1]))
        if bytes(cmd[1:7]) == pub(0x40)[:6]:   # the room: then the posts we missed (TXT_SIGNED_PLAIN: author's key prefix first)
            for dt, who, txt in ((5400, pub(0x10)[:4], b"Room is up again after the storm"),
                                 (3000, bytes.fromhex("9A8B7C6D"), b"Anyone near the lake with a solar node?"),
                                 (900, pub(0x50)[:4], b"Net check-in at 8 tonight, room or Public")):
                QUEUE.append(bytes([16, 30, 0, 0]) + pub(0x40)[:6] + bytes([1, 2]) + struct.pack("<I", NOW - dt) + who + txt)
            later(1.5, bytes([0x83]))   # PUSH_MSG_WAITING
            # later, the unknown author's advert (not added as a contact: PUSH_NEW_ADVERT): names their post
            later(4.0, contact_frame(0x8A, (bytes.fromhex("9A8B7C6D") + bytes(28), 1, 0xFF, "Dana", NOW)))
    elif c == 50:  # SEND_BINARY_REQ: neighbours (0x06) -> PUSH_BINARY_RESPONSE
        tag = random.getrandbits(32)
        out(bytes([6, 1]) + struct.pack("<II", tag, 4000))
        if len(cmd) > 33 and cmd[33] == 0x06:
            nb = [(pub(0x20), 300, 34), (pub(0x50), 45, 10), (pub(0x77), 4000, -38), (pub(0x88), 90000, -60),
                  (pub(0x91), 600, 12), (pub(0xA3), 7200, -20)]
            nb.sort(key=lambda x: -x[2])
            r = cmd[33:]   # [0x06, ver, count, offset16, order, prefix_len, rnd4]; list is already strongest first
            cnt, off, plen = (r[2], struct.unpack("<H", r[3:5])[0], min(r[6], 32)) if len(r) >= 7 else (len(nb), 0, 6)
            sel = []
            for k, a, sn in nb[off:off + cnt]:
                if (len(sel) + 1) * (plen + 5) > 130: break   # the repeater's 130-byte results buffer
                sel.append((k, a, sn))
            body = struct.pack("<HH", len(nb), len(sel)) + b"".join(k[:plen] + struct.pack("<Ib", a, sn) for k, a, sn in sel)
            later(1.0, bytes([0x8C, 0]) + struct.pack("<I", tag) + body)
        elif len(cmd) > 33 and cmd[33] == 0x03 and bytes(cmd[1:7]) == pub(0x60)[:6]:   # the sensor's telemetry
            lpp = sensor_lpp(); lpp += bytes(-(len(lpp) + 4) % 16)
            later(1.6, bytes([0x8C, 0]) + struct.pack("<I", tag) + lpp)
        elif len(cmd) > 33 and cmd[33] == 0x03 and not os.environ.get('FAKE_TELEM_DENY'):   # telemetry (a person's ping)
            lpp = bytes([1, 116]) + struct.pack(">H", 392) + bytes([1, 103]) + struct.pack(">h", 215)   # 3.92 V, 21.5 C
            lpp += bytes([1, 136]) + (354930).to_bytes(3, 'big', signed=True) + (-974650).to_bytes(3, 'big', signed=True) + (36500).to_bytes(3, 'big', signed=True)
            lpp += bytes([2, 104, 87])   # humidity 43.5 %, channel 2
            lpp += bytes(-(len(lpp) + 4) % 16)   # zero padding, as a real node's decrypted reply (16-byte blocks)
            later(1.4, bytes([0x8C, 0]) + struct.pack("<I", tag) + lpp)
    elif c == 11:  # SET_RADIO_PARAMS [freq, bw, sf, cr, repeat]: repeat only on the allowed frequencies
        f = struct.unpack("<I", cmd[1:5])[0]
        if len(cmd) > 11 and cmd[11] and f not in (433000, 869495, 918000) and not os.environ.get('FAKE_REPEAT_OK'):
            out(bytes([1, 6]))
        else:
            RADIO.update(freq=f, bw=struct.unpack("<I", cmd[5:9])[0], sf=cmd[9], cr=cmd[10]); out(bytes([0]))
    elif c == 12:  # SET_RADIO_TX_POWER
        p = struct.unpack("<b", cmd[1:2])[0]
        if -9 <= p <= 22: RADIO["tx"] = p; out(bytes([0]))
        else: out(bytes([1, 6]))
    elif c == 23:  # EXPORT_PRIVATE_KEY (FAKE_KEY_DISABLED=1: firmware without it)
        out(bytes([15]) if os.environ.get('FAKE_KEY_DISABLED') else bytes([14]) + SELF["key"])
    elif c == 24:  # IMPORT_PRIVATE_KEY: takes any 64 bytes; the public half becomes ours
        if len(cmd) >= 65: SELF["key"] = bytes(cmd[1:65]); out(bytes([0]))
        else: out(bytes([1, 6]))
    elif c == 63:  # SET_DEFAULT_FLOOD_SCOPE [name 31, key 16] or nothing (none)
        SCOPE[0] = bytes(cmd[1:32]) if len(cmd) >= 48 else b""; out(bytes([0]))
    elif c == 64:  # GET_DEFAULT_FLOOD_SCOPE
        out(bytes([28]) + SCOPE[0])
    elif c == 36:  # SEND_TRACE_PATH [tag4, auth4, flags, path] -> RESP_SENT, then PUSH_TRACE_DATA
        out(bytes([6, 1]) + struct.pack("<II", random.getrandbits(32), 4000))
        tag, auth, flags, path = cmd[1:5], cmd[5:9], cmd[9], bytes(cmd[10:])
        hops = len(path) >> (flags & 3)
        snrs = bytes((40 - 6 * i) & 0xFF for i in range(hops))
        lost = os.environ.get("FAKE_TRACE_LOST")   # N: the trace dies after N hops (no reply)
        if lost is None:
            later(1.5, bytes([0x89, 0, len(path), flags]) + tag + auth + path + snrs + bytes([36]))
        # FAKE_TRACE_MQTT=host: publish observer copies of the trace as it goes (needs paho; HA_USER/HA_PWD)
        if os.environ.get("FAKE_TRACE_MQTT"):
            stop = min(int(lost), hops) if lost is not None else hops
            copies = [bytes([0x26, k]) + snrs[:k] + tag + auth + bytes([flags]) + path for k in range(stop + 1)]
            import threading
            threading.Thread(target=mqtt_copies, args=(copies,), daemon=True).start()
    elif c in (27,):
        out(bytes([6, 1]) + struct.pack("<II", random.getrandbits(32), 4000))
    else:
        out(bytes([1, 1]))   # ERR_UNSUPPORTED_CMD

class TcpLink:
    """One client at a time; a new connection replaces the old one (like the firmware)."""
    def __init__(self, port):
        self.srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("0.0.0.0", port)); self.srv.listen(1)
        self.conn = None
        print(f"tcp:127.0.0.1:{port}", flush=True)
    def fds(self): return [self.srv] + ([self.conn] if self.conn else [])
    def read(self, ready):
        if self.srv in ready:
            if self.conn: self.conn.close()
            self.conn, addr = self.srv.accept()
            print(f"client {addr[0]}:{addr[1]}", file=sys.stderr, flush=True)
            return None
        if self.conn and self.conn in ready:
            d = self.conn.recv(4096)
            if not d: self.conn.close(); self.conn = None; return None
            return d
        return None
    def write(self, b):
        if self.conn:
            try: self.conn.sendall(b)
            except OSError: self.conn = None

class PtyLink:
    def __init__(self):
        self.master, slave = pty.openpty()
        tty.setraw(slave)
        self.slave = slave
        print(os.ttyname(slave), flush=True)
    def fds(self): return [self.master]
    def read(self, ready):
        if self.master not in ready: return None
        try: return os.read(self.master, 4096)
        except OSError: time.sleep(0.2); return None
    def write(self, b): os.write(self.master, b)

# --repeater: a repeater's USB console instead of a companion (simple_repeater/main.cpp): every byte is echoed
# ('\n' dropped), '\r' ends a line (then '\n'), the reply comes as "  -> <reply>\r\n" (none for some commands).
RPT = {"name": "Ridge Repeater", "role": "repeater", "radio": "910.525,62.5,7,5", "tx": "22", "repeat": "on", "path.hash.mode": "0",
       "advert.interval": "120", "flood.advert.interval": "12", "lat": "35.4676", "lon": "-97.5164",
       "public.key": "C0C1C2C3C4C5C6C7C8C9CACBCCCDCECFD0D1D2D3D4D5D6D7D8D9DADBDCDDDEDF", "guest.password": "", "owner.info": ""}
RPT_T0 = time.time()
# --room (with --repeater): a room server's console, with stored posts and room/'s "posts [since]" command
ROOM = "--room" in sys.argv
SENSOR = "--sensor" in sys.argv
if SENSOR: RPT.update({"name": "Field Sensor", "role": "sensor"})
if ROOM: RPT.update({"name": "Ridge Room", "role": "room_server", "repeat": "off"})
POSTS = []   # (time, author key 8 hex, text)
if ROOM:
    t0 = int(time.time()) - 3600
    POSTS += [(t0, "A1B2C3D4", "Morning all, the ridge repeater is back up"),
              (t0 + 600, "0E0F1011", "Thanks! Reaching it from the valley now"),
              (t0 + 1800, "C0C1C2C3", "Room rules: be nice, keep it on topic"),
              (t0 + 3000, "9A8B7C6D", "Anyone heard the net check last night?")]
RPT_CLOCK_OFF = -3 * 3600
# A sensor node: its SensorManager custom vars ("sensor list/get/set") and our optional "telemetry" CLI command
# (LPP hex), on USB (--sensor) and over a login (contact "Field Sensor", pub(0x60)).
SVARS = {"gps": "0", "sample.secs": "60", "adc.scale": "1.000", "adc.offset": "0", "alert.hi": "off", "alert.lo": "off"}
for k in range(int(os.environ.get("FAKE_SENSOR_VARS", 0))): SVARS["extra.setting%d" % k] = "value%d" % k   # test: paging
def sensor_lpp():
    adc = 1.48 + random.uniform(-0.01, 0.01)
    lpp = bytes([1, 116]) + struct.pack(">H", 371) + bytes([1, 103]) + struct.pack(">h", 240)   # 3.71 V, 24.0 C
    lpp += bytes([2, 116]) + struct.pack(">H", round(adc * 100))                                  # ADC: 1.48 V
    lpp += bytes([3, 2]) + struct.pack(">h", round(adc / 0.12 * 100))                             # analog: 12.33
    lpp += bytes([4, 104, 87])                                                                    # humidity 43.5 %
    return lpp
def sensor_cmd(c):
    if c == "telemetry": return "> " + sensor_lpp().hex()
    if c.startswith("sensor list"):
        start = int(c[12:] or 0) if len(c) > 12 else 0
        items = list(SVARS.items())
        if start >= len(items): return "no custom var"
        out, i = "%d vars\n" % len(items), start
        while i < len(items):
            line = "%s=%s\n" % items[i]
            if len(out) + len(line) > 160 - 16 and i > start: break
            out += line; i += 1
        return out + "... next:%d" % i if i < len(items) else out.rstrip("\n")
    if c.startswith("sensor get "): k = c[11:]; return "> " + SVARS[k] if k in SVARS else "null"
    if c.startswith("sensor set "):
        k, _, v = c[11:].partition(" ")
        if k not in SVARS: return "can't find custom var"
        SVARS[k] = v or "null"; return "ok"
    return None

def repeater_cmd(c):
    up = int(time.time() - RPT_T0)
    if SENSOR:
        r = sensor_cmd(c)
        if r is not None: return r
    if c == "ver": return "v1.19.0 (Build: 10 Dec 2026)"
    if c == "board": return "Heltec V3"
    global RPT_CLOCK_OFF
    if c == "clock":   # starts 3 h behind; `time` sets it (forward only, as MeshCore)
        return time.strftime("%H:%M - %d/%m/%Y UTC", time.gmtime(time.time() + RPT_CLOCK_OFF))
    if c.startswith("time "):
        t = int(c[5:])
        if t < time.time() + RPT_CLOCK_OFF: return "ERR: clock cannot go backwards"
        RPT_CLOCK_OFF = t - time.time(); return "OK - clock set"
    if c == "region default": return " default scope is " + (RPT.get("region.default") or "<null>")
    if c.startswith("region default "):
        RPT["region.default"] = "" if c[15:] == "<null>" else c[15:]
        return " default scope is now " + c[15:]
    if c.startswith("get "):
        k = c[4:]
        return "> " + RPT[k] if k in RPT else "??: " + k
    if ROOM and c == "set repeat on": return "ERR - repeat now deprecated"   # simple_room_server
    if c.startswith("password "):
        if c[9:] == RPT["guest.password"]: return "Error, must differ from guest and ro passwords"
        RPT["password"] = c[9:]; return "password now: " + c[9:]
    if c.startswith("set "):
        k, _, v = c[4:].partition(" ")
        if k in RPT: RPT[k] = v; return "OK"
        return "unknown config: " + k
    if c == "stats-core": return '{"battery_mv":%d,"uptime_secs":%d,"errors":0,"queue_len":%d}' % (4012 - up // 60, up, random.randint(0, 2))
    if c == "stats-radio":
        return '{"noise_floor":%d,"last_rssi":%d,"last_snr":%.2f,"tx_air_secs":%d,"rx_air_secs":%d}' % (
            random.randint(-116, -110), random.randint(-95, -70), random.uniform(-3, 9), 40 + up // 30, 300 + up // 5)
    if c == "stats-packets":
        return '{"recv":%d,"sent":%d,"flood_tx":%d,"direct_tx":%d,"flood_rx":%d,"direct_rx":%d,"recv_errors":%d}' % (
            1200 + up, 340 + up // 4, 300 + up // 5, 40, 1100 + up, 100, 7)
    if c == "neighbors": return "A1B2C3D4:42:28\n0E0F1011:600:-12\n9A8B7C6D:3700:6"
    if ROOM and (c == "posts" or c.startswith("posts ")):
        since = int(c[6:] or 0) if c.startswith("posts ") else 0
        ps = [p for p in POSTS if p[0] > since]
        return ("".join("%d %s %s\n" % p for p in ps), "%d posts" % len(ps))
    if ROOM and c.startswith("room.post"):
        m = c[9:].strip()
        if not m: return "ERR empty message"
        POSTS.append((max(int(time.time()), POSTS[-1][0] + 1 if POSTS else 0), "C0C1C2C3", m)); return "OK"
    if c in ("advert", "advert.zerohop"): return "OK - Advert sent"
    if c == "reboot": return ""
    return "Unknown command"

def main():
    link = TcpLink(int(sys.argv[sys.argv.index("--tcp") + 1])) if "--tcp" in sys.argv else PtyLink()
    if "--repeater" in sys.argv or SENSOR:
        line = b""
        while True:
            r, _, _ = select.select(link.fds(), [], [], 0.1)
            d = link.read(r) if r else None
            for ch in (d or b""):
                if ch == 10: continue
                link.write(bytes([ch]))   # echo, as the firmware does
                if ch != 13: line += bytes([ch]); continue
                link.write(b"\n")
                cmd = line.split(b"\0")[-1].decode(errors="replace").strip()   # (junk before a NUL: binary probes)
                line = b""
                rep = repeater_cmd(cmd)
                if isinstance(rep, tuple): link.write(rep[0].encode()); rep = rep[1]   # lines printed before the reply
                if rep: link.write(b"  -> " + rep.encode() + b"\r\n")
    buf, timers = b"", []
    def out(p): link.write(b">" + struct.pack("<H", len(p)) + p)
    def later(dt, p): timers.append((time.time() + dt, p))
    next_msg = time.time() + 20
    while True:
        r, _, _ = select.select(link.fds(), [], [], 0.1)
        d = link.read(r) if r else None
        if d:
            buf += d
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
