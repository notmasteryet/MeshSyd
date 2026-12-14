#!/usr/bin/env python3
"""Bring upstream MeshCore's example firmware changes into MeshSyd's copies of it:
companion/ (examples/companion_radio) and room/ (examples/simple_room_server).

<copy>/UPSTREAM_BASE holds the upstream commit the copy is based on. This takes upstream's diff of
examples/companion_radio from that commit to <ref> and merges it into companion/ file by file (git merge-file:
upstream's old and new versions come from the MeshCore repo). Conflicts are left as conflict markers to resolve
here, like a rebase; then commit. UPSTREAM_BASE moves only when the merge was applied.

  python3 tools/sync_companion.py                 # companion/ to upstream main (fetched into meshcore/)
  python3 tools/sync_companion.py <ref> --check   # only report what would happen
  python3 tools/sync_companion.py --copy room     # room/ instead
Options: --copy companion|room, --repo PATH (a MeshCore clone that has the commits; default meshcore/),
         --fetch URL (default https://github.com/meshcore-dev/MeshCore, branch main; skipped with --no-fetch).
"""
import argparse, os, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COPIES = {"companion": "examples/companion_radio", "room": "examples/simple_room_server"}

def git(*a, cwd=ROOT, check=True, input=None):
    r = subprocess.run(["git", *a], cwd=cwd, capture_output=True, text=True, input=input)
    if check and r.returncode: sys.exit(f"git {' '.join(a)}: {r.stderr.strip()}")
    return r

p = argparse.ArgumentParser()
p.add_argument("ref", nargs="?", default="FETCH_HEAD")
p.add_argument("--repo", default=os.path.join(ROOT, "meshcore"))
p.add_argument("--fetch", default="https://github.com/meshcore-dev/MeshCore")
p.add_argument("--no-fetch", action="store_true")
p.add_argument("--check", action="store_true")
p.add_argument("--copy", choices=sorted(COPIES), default="companion")
a = p.parse_args()
COPY, DIR = a.copy, COPIES[a.copy]

base_file = os.path.join(ROOT, COPY, "UPSTREAM_BASE")
base = open(base_file).read().strip()
if a.ref == "FETCH_HEAD" and not a.no_fetch:
    print(f"fetching {a.fetch} main ...")
    git("fetch", "-q", a.fetch, "main", cwd=a.repo)
new = git("rev-parse", "--short=8", a.ref, cwd=a.repo).stdout.strip()
if git("merge-base", "--is-ancestor", base, new, cwd=a.repo, check=False).returncode:
    sys.exit(f"{new} doesn't contain the current base {base}")
log = git("log", "--oneline", f"{base}..{new}", "--", DIR, cwd=a.repo).stdout
if not log.strip():
    print(f"no upstream changes to {DIR} between {base} and {new}")
    if not a.check and base != new:
        open(base_file, "w").write(new + "\n"); print(f"UPSTREAM_BASE -> {new}")
    sys.exit(0)
print(f"upstream commits touching {DIR} ({base}..{new}):\n{log}")

# Per file, a 3-way merge with git merge-file: base = upstream at UPSTREAM_BASE, theirs = upstream at <ref>
# (both read from the MeshCore repo, so nothing has to exist in this repo's objects), ours = the copy.
names = git("diff", "--name-status", base, new, "--", DIR, cwd=a.repo).stdout.split("\n")
def blob(ref, path):
    r = git("show", f"{ref}:{path}", cwd=a.repo, check=False)
    return r.stdout if r.returncode == 0 else None
conflicts, problems, plan = [], [], []
for line in filter(None, names):
    st, path = line.split("\t")[0], line.split("\t")[-1]
    name = os.path.basename(path)
    ours_p = os.path.join(ROOT, COPY, name)
    b, t = blob(base, path), blob(new, path)
    o = open(ours_p).read() if os.path.exists(ours_p) else None
    if t is None:   # deleted upstream
        if o is None or o == b: plan.append((name, "delete", None))
        else: problems.append(f"{name}: deleted upstream but changed here; kept (decide by hand)")
        continue
    if o is None or b is None:   # new upstream (or ours missing): take theirs unless ours differs
        if o is None or o == t: plan.append((name, "write", t))
        else: problems.append(f"{name}: added upstream and exists here; kept ours (compare by hand)")
        continue
    import tempfile
    with tempfile.TemporaryDirectory() as td:
        fo, fb, ft = (os.path.join(td, x) for x in ("ours", "base", "theirs"))
        for f, c in ((fo, o), (fb, b), (ft, t)): open(f, "w").write(c)
        r = subprocess.run(["git", "merge-file", "-L", "MeshSyd", "-L", f"upstream {base}", "-L", f"upstream {new}",
                            fo, fb, ft], capture_output=True, text=True)
        if r.returncode < 0 or r.returncode > 127: problems.append(f"{name}: merge-file failed: {r.stderr.strip()}"); continue
        if r.returncode > 0: conflicts.append(f"{name}: {r.returncode} conflict(s)")
        plan.append((name, "write", open(fo).read()))
    print(f"  {name}: {'conflicts' if r.returncode > 0 else 'merged'}")

for p_ in problems: print("  !! " + p_)
if a.check:
    print("would apply" + (f"; conflicts: {', '.join(conflicts)}" if conflicts else " cleanly") +
          ("; needs attention: see !! above" if problems else ""))
    sys.exit(0)
if problems:
    sys.exit("not applied (see !! above); UPSTREAM_BASE unchanged")
for name, what, content in plan:
    path = os.path.join(ROOT, COPY, name)
    if what == "delete": os.remove(path)
    else: open(path, "w").write(content)
open(base_file, "w").write(new + "\n")
print(f"UPSTREAM_BASE -> {new}")
if conflicts:
    sys.exit("conflicts (" + ", ".join(conflicts) + "): resolve the <<<<<<< markers in " + COPY + "/, build, then commit")
print("applied; build and test, then commit")
