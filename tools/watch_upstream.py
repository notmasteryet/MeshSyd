#!/usr/bin/env python3
"""Track upstream fixes we depend on (public GitHub API, no auth; 60 requests/hour).

RadioLib #1968 (LR11x0::getFrequencyError, commit 85ca30e on master, 2026-12-10):
  stage 1: a RadioLib release contains the commit
  stage 2: MeshCore main/dev pin a RadioLib version that contains it
MeshCore #3741 (clock never moves back at boot = our fork 3b996dd4): merged?
MeshCore #4081 (our frequency-error feature request, filed 2026-12-11): comments / state reported.
  Related, reported for context: #3631 (same change + ACL login timestamps), #3534 (ignore future lastmod), #3061 (drop bootstrap).
Prints one line per item; exit code 0 once everything tracked has landed, 1 otherwise.
"""
import json, re, sys, urllib.request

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

sys.exit(0 if done else 1)
