#!/usr/bin/env python3
"""Track upstream fixes we depend on (public GitHub API, no auth; 60 requests/hour).

RadioLib #1968 (LR11x0::getFrequencyError, commit 85ca30e on master, 2026-12-10):
  stage 1: a RadioLib release contains the commit
  stage 2: MeshCore main/dev pin a RadioLib version that contains it
MeshCore #3741 (clock never moves back at boot = our fork 3b996dd4): merged?
MeshCore #4081 (our frequency-error feature request, filed 2026-12-11): comments / state reported.
  Related, reported for context: #3631 (same change + ACL login timestamps), #3534 (ignore future lastmod), #3061 (drop bootstrap).
MeshSyd protocol extensions (docs/PROTOCOL_EXTENSIONS.md): MeshCore main/dev checked for code collisions and
  look-alike features (read sync, memory stats, room posts / telemetry console commands), plus an issue/PR search.
  Lines starting "EXT !" need a look: switch to upstream's version if it does the same job.
Prints one line per item; exit code 0 once everything tracked has landed, 1 otherwise.
"""
import json, re, sys, urllib.parse, urllib.request

FIX = "85ca30e5dddcc5c40eaaf778050408bf9e52107d"


def get(url, raw=False):
    req = urllib.request.Request(url, headers={"User-Agent": "upstream-watch"})
    with urllib.request.urlopen(req, timeout=20) as r:
        data = r.read().decode()
    return data if raw else json.loads(data)


def contains(ref):
    """True if RadioLib `ref` (tag/branch) includes the fix commit."""
    st = get(f"https://api.github.com/repos/jgromes/RadioLib/compare/{FIX}...{ref}")["status"]
    return st in ("ahead", "identical")


releases = [r["tag_name"] for r in get("https://api.github.com/repos/jgromes/RadioLib/releases?per_page=3")
            if not r["draft"]]
fixed = [t for t in releases if contains(t)]
print(f"RadioLib latest release {releases[0]}; releases with the fix: {', '.join(fixed) or 'none yet'}")

done = bool(fixed)
for branch in ("main", "dev"):
    ini = get(f"https://raw.githubusercontent.com/meshcore-dev/MeshCore/{branch}/platformio.ini", raw=True)
    m = re.search(r"jgromes/RadioLib\s*@\s*(\S+)", ini)
    pin = m.group(1) if m else "?"
    ok = pin in fixed or (pin.lstrip("^~") in fixed)
    if not ok and m and not re.match(r"^[\^~]?\d", pin):  # git ref / branch pin
        try:
            ok = contains(pin.split("#")[-1])
        except Exception:
            pass
    done = done and ok
    print(f"MeshCore {branch}: RadioLib @ {pin} -> {'HAS the fix' if ok else 'not yet'}")


def pr(n):
    d = get(f"https://api.github.com/repos/meshcore-dev/MeshCore/pulls/{n}")
    state = f"MERGED {d['merged_at'][:10]} into {d['base']['ref']}" if d["merged_at"] else d["state"]
    return bool(d["merged_at"]), f"#{n} {state}: {d['title']}"

ok, line = pr(3741)
done = done and ok
print("MeshCore " + line)
d = get("https://api.github.com/repos/meshcore-dev/MeshCore/issues/4081")
print(f"MeshCore #4081 (FEI request) {d['state']}, {d['comments']} comments, updated {d['updated_at'][:10]}")
for n in (3631, 3534, 3061):
    print("  related " + pr(n)[1])


# ---- MeshSyd protocol extensions vs upstream (docs/PROTOCOL_EXTENSIONS.md)
OURS = {0xC0: "CMD_MESHSYD_READ", 0xC1: "PUSH_CODE_MESHSYD_READ", 0xC2: "MESHSYD_CMD_BLE_STREAM",
        0xC3: "PUSH_CODE_MESHSYD_SENT"}
RAW = "https://raw.githubusercontent.com/meshcore-dev/MeshCore/{}/examples/{}"
for branch in ("main", "dev"):
    try:
        comp = get(RAW.format(branch, "companion_radio/MyMesh.cpp"), raw=True)
        defs = re.findall(r"#define\s+((?:CMD|PUSH_CODE|RESP_CODE)_\w+)\s+(0x[0-9A-Fa-f]+|\d+)", comp)
        notes = []
        for name, v in defs:
            if int(v, 0) in OURS: notes.append(f"{name}={v} collides with our {OURS[int(v, 0)]}")
            if re.search(r"READ|UNREAD|SEEN", name) and not re.search(r"THREAD|_READY", name):
                notes.append(f"{name}: read sync?")
        stats = {n: int(v, 0) for n, v in re.findall(r"#define\s+(STATS_TYPE_\w+)\s+(0x[0-9A-Fa-f]+|\d+)", comp)}
        for n, v in stats.items():
            if v == 0x80: notes.append(f"{n}=0x80 collides with STATS_TYPE_MESHSYD_MEM")
            elif v > 2: notes.append(f"new stats type {n}={v}")
        if re.search(r"getFreeHeap|heap_caps|freeMemory|getFreeMemory", comp): notes.append("companion reports memory?")
        room = get(RAW.format(branch, "simple_room_server/MyMesh.cpp"), raw=True)
        if re.search(r'"posts', room): notes.append("room server has a 'posts' console command")
        sensor = get(RAW.format(branch, "simple_sensor/SensorMesh.cpp"), raw=True)
        if re.search(r'"telemetry', sensor): notes.append("sensor has a 'telemetry' console command")
        print(f"EXT {'!' if notes else 'ok'} MeshCore {branch}: " + ("; ".join(notes) if notes else "no overlap with our extensions"))
    except Exception as e:
        print(f"EXT ? MeshCore {branch}: check failed ({e})")

SEEN = {3421, 1487, 3214, 3955, 11, 4051, 1885, 3705, 1677, 4073, 3803, 3670, 3520, 1572, 1223, 3776, 3558, 1450, 1353}   # reviewed 2026-12-15, unrelated (not overlapping): add them here to keep the output short
for q in ('"mark as read"', "unread sync", "read status companion", "free heap", "memory stats",
          "BLE MTU fragment", "BLE MTU 23", "sent messages sync", "multiple apps sent message"):
    try:
        r = get("https://api.github.com/search/issues?per_page=5&sort=updated&q=" +
                urllib.parse.quote(f"repo:meshcore-dev/MeshCore {q}"))
        hits = [f"#{i['number']} {i['title'][:60]} ({i['state']}, {i['updated_at'][:10]})"
                for i in r.get("items", []) if i["number"] not in SEEN]
        print(f"EXT search {q}: " + ("; ".join(hits) if hits else "nothing"))
    except Exception as e:
        print(f"EXT search {q}: failed ({e})")

sys.exit(0 if done else 1)
