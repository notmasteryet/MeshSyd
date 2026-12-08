#!/usr/bin/env python3
"""Bring upstream MeshCore's examples/companion_radio changes into companion/ (MeshSyd's copy).

companion/UPSTREAM_BASE holds the upstream commit companion/ is based on. This takes upstream's diff of
examples/companion_radio from that commit to <ref> and applies it to companion/ with a 3-way merge (the base
files were imported unchanged, so git finds the common ancestor). Conflicts are left as conflict markers to
resolve here, like a rebase; then commit (UPSTREAM_BASE is updated).

  python3 tools/sync_companion.py                 # to upstream main (fetched into the meshcore/ submodule)
  python3 tools/sync_companion.py <ref> --check   # only report what would happen
Options: --repo PATH (a MeshCore clone that has the commits; default meshcore/),
         --fetch URL (default https://github.com/meshcore-dev/MeshCore, branch main; skipped with --no-fetch).
"""
import argparse, os, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIR = "examples/companion_radio"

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
a = p.parse_args()

base_file = os.path.join(ROOT, "companion", "UPSTREAM_BASE")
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
patch = git("diff", "--binary", base, new, "--", DIR, cwd=a.repo).stdout
args = ["apply", "-3", "-p3", "--directory=companion"]
if a.check:
    r = git("apply", "--check", "-p3", "--directory=companion", input=patch, check=False)
    print("applies cleanly" if r.returncode == 0 else "needs a 3-way merge (conflicts possible):\n" + r.stderr)
    sys.exit(0)
r = git(*args, input=patch, check=False)
print(r.stdout + r.stderr)
open(base_file, "w").write(new + "\n")
print(f"UPSTREAM_BASE -> {new}")
if r.returncode:
    sys.exit("conflicts: resolve the <<<<<<< markers in companion/, build, then commit")
print("applied; build and test, then commit")
