#!/usr/bin/env python3
"""
import_mon_calls.py - copy the per-call MON YAML files from NDInsight into
metadata/calls/.

The YAML files (one per MON call, extracted from the manual SINTRAN III
Monitor Calls, ND-860228.2 EN, plus an optional `emulation:` research block)
live in the NDInsight repo at Developer/MON/calls/. The documentation site
(tools/generate_mon_site.py) is built by GitHub Actions, which cannot see
NDInsight, so the files are copied into this repo.

Absolute host paths inside the files are rewritten while copying, so no
machine-specific path is committed:
  $NDINSIGHT_DIR/X          -> "NDInsight/X"      (path inside NDInsight)
  <any root>/NDInsight/X    -> "NDInsight/X"      (the same, written elsewhere)
  <any root>/repos/nd500x/X -> "nd500x/X"         (path inside nd500x)
  <any root>/repos/nd500x   -> "nd500x"
  <any root>/ND/500/X       -> "ND-archive/500/X" (Ronny's ND archive)
The labels contain no ": " so unquoted YAML values stay valid. Any other
absolute path left after that, or a file that no longer parses, is an error
and nothing is written.

File names: NDInsight spells four calls in capitals (135B_WAITFORRESTART,
151B_GETRTADDRESS, 155B_GRAPHICFUNCTION, 161B_INSTRING) where this repo has
135B_WaitForRestart and so on. Names are matched without regard to case, and a
file this repo already has keeps the name it has here, so one spelling stays
per call. Two NDInsight files whose names differ only in case are an error.

Usage:
  NDINSIGHT_DIR=<NDInsight repo root> python3 tools/import_mon_calls.py [--dry-run | --check]

  --dry-run   say what would be written, renamed and removed; write nothing
  --check     write nothing; exit 1 when the two copies differ (a file would be
              written or removed), naming each file; exit 0 when they are equal

The two copies are edited in the same round: a fact added to one copy only is
lost the next time the import runs. Run --check before the import, and never
run the import over uncommitted YAML in either repo.
"""

import glob
import os
import re
import sys

import yaml

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(REPO, "metadata", "calls")
SRC_REL = os.path.join("Developer", "MON", "calls")

# No machine path is written here: the NDInsight prefix is the NDINSIGHT_DIR
# value, the others are matched by the repo or folder name after any root.
ABS = r"(?<![\w.])/[^\s'\"]*?"          # an absolute path, up to the name below
REWRITES = [
    # NDInsight paths written on another machine than this one (CI checks out
    # NDInsight elsewhere), matched by the repo name like nd500x below.
    (re.compile(ABS + r"/NDInsight/"), "NDInsight/"),
    (re.compile(ABS + r"/repos/nd500x/"), "nd500x/"),
    (re.compile(ABS + r"/repos/nd500x\b"), "nd500x"),
    (re.compile(ABS + r"/ND/500/"), "ND-archive/500/"),
]
# Anything that still looks like an absolute path: "/word/word" after a space,
# quote or bracket, or a drive letter.
LEFTOVER = re.compile(r"((^|[\s'\"(=])/[A-Za-z]+/[A-Za-z]|\b[A-Z]:\\)")


def main():
    check = "--check" in sys.argv[1:]
    dry_run = check or "--dry-run" in sys.argv[1:]
    root = os.environ.get("NDINSIGHT_DIR")
    if not root:
        print("ERROR: set NDINSIGHT_DIR to the root of the NDInsight repo")
        return 1
    ndinsight = re.compile(re.escape(os.path.abspath(root).rstrip("/") + "/"))
    rewrites = [(ndinsight, "NDInsight/")] + REWRITES
    src_dir = os.path.join(root, SRC_REL)
    files = sorted(glob.glob(os.path.join(src_dir, "*.yaml")))
    if not files:
        print("ERROR: no .yaml files in %s" % src_dir)
        return 1

    converted = {}
    problems = []
    rewritten = 0
    for path in files:
        text = open(path, encoding="utf-8").read()
        for pattern, label in rewrites:
            text, n = pattern.subn(label, text)
            rewritten += n
        for lineno, line in enumerate(text.splitlines(), 1):
            if LEFTOVER.search(line):
                problems.append("%s:%d: %s" % (os.path.basename(path), lineno, line.strip()[:100]))
        try:
            yaml.safe_load(text)
        except yaml.YAMLError as e:
            problems.append("%s: no longer parses after rewrite: %s"
                            % (os.path.basename(path), str(e).splitlines()[0]))
        converted[os.path.basename(path)] = text

    if problems:
        print("ERROR: problems found - nothing written:")
        for p in problems:
            print("  " + p)
        return 1

    # One spelling per call: match names without regard to case and keep the
    # name this repo already has.
    seen = {}
    for name in converted:
        key = name.lower()
        if key in seen:
            print("ERROR: %s and %s differ only in case - nothing written" % (seen[key], name))
            return 1
        seen[key] = name
    existing = {}
    for old in glob.glob(os.path.join(OUT_DIR, "*.yaml")):
        existing[os.path.basename(old).lower()] = os.path.basename(old)
    out = {}
    for name, text in converted.items():
        here = existing.get(name.lower(), name)
        if here != name:
            print("keep name %s (NDInsight: %s)" % (here, name))
        out[here] = text
    removed = [n for n in sorted(existing.values()) if n not in out]

    changed = 0
    for name, text in out.items():
        path = os.path.join(OUT_DIR, name)
        old = open(path, encoding="utf-8").read() if os.path.exists(path) else None
        if old != text:
            changed += 1
            print("%s %s" % ("new" if old is None else "changed", name))
    for name in removed:
        print("remove %s (not in NDInsight)" % name)
    if check:
        if changed or removed:
            print("CHECK FAILED: %d files differ between NDInsight and metadata/calls, %d only here;"
                  " bring the older copy up to date by hand, never by running the import over newer text"
                  % (changed, len(removed)))
            return 1
        print("Check passed: the %d YAML files in metadata/calls equal NDInsight" % len(out))
        return 0
    if dry_run:
        print("Dry run: %d files would be written (%d new or changed), %d removed; nothing written"
              % (len(out), changed, len(removed)))
        return 0

    os.makedirs(OUT_DIR, exist_ok=True)
    for name in removed:
        os.remove(os.path.join(OUT_DIR, name))
    for name, text in out.items():
        with open(os.path.join(OUT_DIR, name), "w", encoding="utf-8") as f:
            f.write(text)
    print("Copied %d YAML files to %s (%d new or changed, %d removed, %d absolute paths rewritten)"
          % (len(out), os.path.relpath(OUT_DIR, REPO), changed, len(removed), rewritten))
    return 0


if __name__ == "__main__":
    sys.exit(main())
