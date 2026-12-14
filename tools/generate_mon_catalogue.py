#!/usr/bin/env python3
"""
generate_mon_catalogue.py - the MON call catalogue of ndmonlib: one JSON file that lists all
268 monitor calls of the manual SINTRAN III Monitor Calls (ND-860228.2 EN) with what ndmonlib
has of each.

Read from (nothing is typed by hand into the JSON):
  metadata/calls/*.yaml        the call's manual text, its compatibility box, the calling:
                               blocks (one per CPU form) with their measured: entries, and the
                               variants: and limits: blocks (schema: NDInsight
                               Developer/MON/calls/SCHEMA-EMULATION-BLOCK.md)
  src/core/mon_registry.c      the registered status (parsed by generate_mon_status.py)
  src/handlers/mon_<oct>B_*.c  the stop-by-name sites and the variant tags /* V:<oct>B.<id> */
  src/core, src/support        variant tags outside the handler file
  docs/BUGS.md                 the M headings that name the call, open or fixed
  test/                        the names of the test functions

Written:
  metadata/mon_catalogue.json

The marks of a variant (one row per function code / device kind / named error case, per CPU
form) are:
  built     the variant row says built: and a code tag V:<oct>B.<id> is found in src/
  stops     the variant row says stops: and a code tag V:<oct>B.<id> is found in src/
  measured  the row's measured: entry names the lane-2 probe or measurement (text kept)
  tested    a test function named test_<oct>B_<id> exists in test/ and is called

--check (exit 1 on any of these):
  - metadata/mon_catalogue.json differs from what the script makes now
  - a variant row marked built or stops has no code tag, or a tag names no variant row
  - a row both built and stops, or a row with an id that is not a C name
  - a call registered MON_STATUS_VALIDATED that fails the rule in validated_problems()
    (a call goes back to VALIDATED when its tests exist and its M headings are closed)

Usage:
  python3 tools/generate_mon_catalogue.py           # write metadata/mon_catalogue.json
  python3 tools/generate_mon_catalogue.py --check   # compare, check, write nothing
"""

import json
import os
import re
import sys

import yaml

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import generate_mon_status as status_tool  # noqa: E402  (parse_registry)

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CALLS_DIR = os.path.join(REPO, "metadata", "calls")
REGISTRY = os.path.join(REPO, "src", "core", "mon_registry.c")
SRC_DIR = os.path.join(REPO, "src")
HANDLER_DIR = os.path.join(REPO, "src", "handlers")
TEST_DIR = os.path.join(REPO, "test")
BUGS = os.path.join(REPO, "docs", "BUGS.md")
JSON_OUT = os.path.join(REPO, "metadata", "mon_catalogue.json")

# The .snx door (sintranx src/subsys/snx/snx.c, step_call) refuses a call number that has no
# registry entry ("not a monitor call SINTRAN III has", door answer -1) and sends every other
# call through ndmonlib's ND-500 path (mon_dispatch). So .snx follows ND-500 for a registered
# call and refuses the others, until sintranx has per-call .snx tests.
SNX_RULE = ("follows ND-500: the .snx door (sintranx src/subsys/snx/snx.c step_call) sends a "
            "registered call through ndmonlib's ND-500 path and refuses a number with no "
            "registry entry")

TAG_RE = re.compile(r"/\*\s*V:([0-7]+B)\.([A-Za-z0-9_]+)\s*\*/")
ID_RE = re.compile(r"^[a-z0-9][a-z0-9_]*$")
TEST_DEF_RE = re.compile(r"^(?:static\s+)?(?:void|int|bool)\s+(test_[A-Za-z0-9_]+)\s*\(", re.M)
BUG_HEAD_RE = re.compile(r"^## (M\d+) - (.+)$", re.M)
OCT_TOKEN_RE = re.compile(r"(?<![0-9A-Za-z])([0-7]{1,3}B)(?![0-9A-Za-z])")


def octal_key(octal):
    return int(octal[:-1], 8)


def read_text(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def load_yamls():
    calls = {}
    names = sorted(os.listdir(CALLS_DIR))
    for name in names:
        if not name.endswith(".yaml"):
            continue
        with open(os.path.join(CALLS_DIR, name), encoding="utf-8") as f:
            doc = yaml.safe_load(f)
        doc["_file"] = "metadata/calls/" + name
        calls[str(doc["octal"])] = doc
    return calls


def load_registry():
    out = {}
    for rec in status_tool.parse_registry(read_text(REGISTRY)):
        out[rec["octal"]] = rec
    return out


def strip_comments_keep_tags(src):
    """The C text with comments removed, so a halt in a comment is not counted."""
    src = re.sub(r"/\*.*?\*/", " ", src, flags=re.S)
    return re.sub(r"//[^\n]*", " ", src)


def count_stop_sites(path):
    """The places in one handler file that stop the program by name: each call of
    mon_request_halt or mon_nd100_no_form; a call inside a helper of the same file (as the
    stop() of 200B) is counted at each call of the helper instead."""
    code = strip_comments_keep_tags(read_text(path))
    code = re.sub(r'"(?:[^"\\\n]|\\.)*"', '""', code)
    direct = re.compile(r"\b(mon_request_halt|mon_nd100_no_form)\s*\(")
    total = len(direct.findall(code))
    helpers = []
    head = re.compile(r"\n(?:static\s+)?[A-Za-z_][A-Za-z0-9_ \*]*?\b([A-Za-z_][A-Za-z0-9_]*)"
                      r"\s*\([^;{)]*\)\s*\{")
    for m in head.finditer(code):
        name = m.group(1)
        if name.startswith("mon_work_") or re.match(r"mon_[0-7]+B_", name):
            continue
        depth = 1
        i = m.end()
        while i < len(code) and depth > 0:
            if code[i] == "{":
                depth += 1
            elif code[i] == "}":
                depth -= 1
            i += 1
        inside = len(direct.findall(code[m.end():i]))
        if inside:
            helpers.append(name)
            total -= inside
    for h in helpers:
        total += len(re.findall(r"\b%s\s*\(" % re.escape(h), code)) - 1   # minus the definition
    return total


def find_handler_file(octal):
    prefix = "mon_%s_" % octal
    for name in sorted(os.listdir(HANDLER_DIR)):
        if name.startswith(prefix) and name.endswith(".c"):
            return os.path.join(HANDLER_DIR, name)
    return None


def collect_tags():
    """Every /* V:<oct>B.<id> */ in src/: {(octal, id): [file:line, ...]}."""
    tags = {}
    for root, dirs, files in os.walk(SRC_DIR):
        # folders in name order too: os.walk gives them in the file system's order, which differs
        # between machines, and the file:line lists of a tag follow it
        dirs.sort()
        files.sort()
        for name in files:
            if not (name.endswith(".c") or name.endswith(".h")):
                continue
            path = os.path.join(root, name)
            rel = os.path.relpath(path, REPO).replace(os.sep, "/")
            lineno = 0
            for line in read_text(path).splitlines():
                lineno += 1
                for m in TAG_RE.finditer(line):
                    key = (m.group(1), m.group(2))
                    tags.setdefault(key, []).append("%s:%d" % (rel, lineno))
    return tags


def collect_tests():
    """Test functions that are defined and also called (so they run)."""
    names = []
    for root, dirs, files in os.walk(TEST_DIR):
        dirs.sort()
        files.sort()
        for name in files:
            if not name.endswith(".c"):
                continue
            src = read_text(os.path.join(root, name))
            for m in TEST_DEF_RE.finditer(src):
                fn = m.group(1)
                if len(re.findall(r"\b%s\s*\(" % re.escape(fn), src)) >= 2 and fn not in names:
                    names.append(fn)
    names.sort()
    return names


def tests_naming_call(tests, octal):
    """Tests whose name holds the call number as a whole part: test_1B, test_m18_1B_62B_..."""
    out = []
    pat = re.compile(r"(?:^|_)%s(?:_|$)" % re.escape(octal))
    for t in tests:
        if pat.search(t[len("test"):]):
            out.append(t)
    return out


def collect_bugs():
    """{octal: [{id, title, state}]} from the M headings of docs/BUGS.md. A heading belongs to
    every call number it names. state: 'open' when the heading's last bracket says open (also
    'part open', 'parts open'), 'fixed' when it says fixed or closed and not open."""
    out = {}
    for m in BUG_HEAD_RE.finditer(read_text(BUGS)):
        bug_id, title = m.group(1), m.group(2).strip()
        brackets = re.findall(r"\(([^()]*)\)", title)
        tail = brackets[-1].lower() if brackets else ""
        if "open" in tail:
            state = "open"
        elif "fixed" in tail or "closed" in tail:
            state = "fixed"
        else:
            state = "not stated"
        seen = []
        for tok in OCT_TOKEN_RE.findall(title):
            if tok not in seen:
                seen.append(tok)
                out.setdefault(tok, []).append({"id": bug_id, "title": title, "state": state})
    return out


def manual_limits(doc):
    comp = doc.get("compatibility") or {}
    box = comp.get("manual_box") or {}
    return {
        "nd100": comp.get("nd100"),
        "nd500": comp.get("nd500"),
        "user_programs": comp.get("user_programs"),
        "rt_programs": comp.get("rt_programs"),
        "system_programs": comp.get("system_programs"),
        "box": {"machines": box.get("machines"), "users": box.get("users"),
                "programs": box.get("programs")},
    }


def calling_form(doc, cpu):
    calling = doc.get("calling") or {}
    form = calling.get(cpu)
    if not isinstance(form, dict):
        return {"has_form": False, "available": None, "measured": [], "note": None}
    measured = []
    for m in form.get("measured") or []:
        if isinstance(m, dict):
            measured.append({"what": m.get("what"), "evidence": m.get("evidence")})
    return {"has_form": True, "available": form.get("available"), "measured": measured,
            "note": form.get("note")}


def mark_text(value):
    """A mark given in the YAML as text (evidence) or false/none."""
    if value is None or value is False or value == "":
        return None
    return str(value)


def build_variants(octal, doc, tags, tests, problems):
    rows = doc.get("variants")
    if rows is None:
        return None
    out = []
    seen = []
    for row in rows:
        vid = str(row.get("id", ""))
        if not ID_RE.match(vid):
            problems.append("%s: variant id '%s' is not a lower-case C name" % (octal, vid))
        if vid in seen:
            problems.append("%s: variant id '%s' is listed twice" % (octal, vid))
        seen.append(vid)
        built = mark_text(row.get("built"))
        stops = mark_text(row.get("stops"))
        measured = mark_text(row.get("measured"))
        where = tags.get((octal, vid), [])
        if built and stops:
            problems.append("%s.%s: marked both built and stops" % (octal, vid))
        if (built or stops) and not where:
            problems.append("%s.%s: marked %s but no code tag /* V:%s.%s */ in src/"
                            % (octal, vid, "built" if built else "stops", octal, vid))
        if where and not (built or stops):
            problems.append("%s.%s: code tag at %s but the row is marked neither built nor stops"
                            % (octal, vid, where[0]))
        test_name = "test_%s_%s" % (octal, vid)
        out.append({
            "id": vid,
            "cpu": row.get("cpu"),
            "what": row.get("what"),
            "built": built,
            "stops": stops,
            "measured": measured,
            "tested": test_name if test_name in tests else None,
            "tags": where,
            "note": row.get("note"),
        })
    for (t_oct, t_id), where in sorted(tags.items()):
        if t_oct == octal and t_id not in seen:
            problems.append("%s: code tag V:%s.%s at %s names no variant row"
                            % (octal, octal, t_id, where[0]))
    return out


def variant_summary(variants):
    if variants is None:
        return None
    s = {"rows": len(variants), "built": 0, "stops": 0, "measured": 0, "tested": 0}
    for v in variants:
        for k in ("built", "stops", "measured", "tested"):
            if v[k]:
                s[k] += 1
    return s


def call_state(reg):
    if reg is None:
        return "not started"
    return {"VALIDATED": "validated", "IN_PROGRESS": "in progress",
            "NOT_IMPLEMENTED": "stub"}.get(reg["registry_status"], reg["registry_status"].lower())


def validated_problems(entry):
    """The rule for a call registered MON_STATUS_VALIDATED (owner 2026-12-05: the hand-set
    status is checked by the script). It must have:
      - at least one test function whose name holds the call number;
      - no open M heading in docs/BUGS.md that names the call;
      - when it has a variant list: no row that is neither built nor stops."""
    out = []
    if entry["registry"]["status"] != "VALIDATED":
        return out
    if not entry["tests"]:
        out.append("registered VALIDATED, but no test function names %s" % entry["octal"])
    open_bugs = []
    for b in entry["bugs"]:
        if b["state"] == "open":
            open_bugs.append(b["id"])
    if open_bugs:
        out.append("registered VALIDATED, but BUGS.md has open %s" % ", ".join(open_bugs))
    if entry["variants"] is not None:
        for v in entry["variants"]:
            if not v["built"] and not v["stops"]:
                out.append("registered VALIDATED, but variant %s is not built" % v["id"])
    return out


def complexity(entry, doc):
    """A plain size of a call for the book's 'most complex' list: parameters + calling forms
    measured + variant rows + stop sites + BUGS headings."""
    n = len(doc.get("parameters") or [])
    n += len(entry["forms"]["nd100"]["measured"]) + len(entry["forms"]["nd500"]["measured"])
    n += len(entry["variants"] or [])
    n += entry["stop_sites"]
    n += len(entry["bugs"])
    return n


def build():
    yamls = load_yamls()
    registry = load_registry()
    tags = collect_tags()
    tests = collect_tests()
    bugs = collect_bugs()
    problems = []

    entries = []
    octals = sorted(yamls.keys(), key=octal_key)
    for octal in octals:
        doc = yamls[octal]
        reg = registry.get(octal)
        hfile = find_handler_file(octal)
        params = []
        for p in doc.get("parameters") or []:
            params.append({"name": p.get("name"), "type": p.get("type"), "io": p.get("io"),
                           "description": p.get("description")})
        changes = []
        for c in doc.get("changes") or []:
            if isinstance(c, dict):
                changes.append({"date": str(c.get("date", "")), "what": c.get("what") or c.get("change") or c.get("summary"),
                                "by": c.get("by")})
            else:
                changes.append({"date": "", "what": str(c), "by": None})
        limits = doc.get("limits") or {}
        nd100 = calling_form(doc, "nd100")
        nd500 = calling_form(doc, "nd500")
        entry = {
            "octal": octal,
            "decimal": octal_key(octal),
            "name": doc.get("name"),
            "short_names": doc.get("short_names") or [],
            "description": doc.get("description"),
            "parameters": params,
            "yaml": doc["_file"],
            "registry": {
                "registered": reg is not None,
                "status": reg["registry_status"] if reg else None,
                "handler": reg["handler"] if reg else None,
            },
            "state": call_state(reg),
            "handler_file": os.path.relpath(hfile, REPO).replace(os.sep, "/") if hfile else None,
            "stop_sites": count_stop_sites(hfile) if hfile else 0,
            "forms": {
                "nd100": nd100,
                "nd500": nd500,
                "snx": SNX_RULE if reg is not None else "refused: no registry entry (the .snx door answers -1)",
            },
            "no_nd100_form": not nd100["has_form"],
            "limits": {
                "manual": manual_limits(doc),
                "ndmonlib": limits.get("ndmonlib") or [],
                "shell_mode_only": limits.get("shell_mode_only"),
            },
            "bugs": bugs.get(octal, []),
            "tests": tests_naming_call(tests, octal),
            "variants": build_variants(octal, doc, tags, tests, problems),
            "changes": changes,
        }
        entry["variant_summary"] = variant_summary(entry["variants"])
        entry["validated_problems"] = validated_problems(entry)
        entry["complexity"] = complexity(entry, doc)
        entries.append(entry)

    for (t_oct, t_id), where in sorted(tags.items()):
        if t_oct not in yamls:
            problems.append("code tag V:%s.%s at %s names no call" % (t_oct, t_id, where[0]))

    return entries, problems


def statistics(entries):
    st = {"calls": len(entries), "registered": 0, "not_started": 0,
          "state": {"validated": 0, "in progress": 0, "stub": 0, "not started": 0},
          "with_variants": 0, "validated_mismatches": 0, "open_bugs": 0}
    cpus = {}
    for cpu in ("nd100", "nd500", "snx"):
        cpus[cpu] = {"calls_with_form": 0, "calls_running": 0, "variant_rows": 0,
                     "built": 0, "stops": 0, "measured": 0, "tested": 0}
    for e in entries:
        st["state"][e["state"]] = st["state"].get(e["state"], 0) + 1
        if e["registry"]["registered"]:
            st["registered"] += 1
        else:
            st["not_started"] += 1
        if e["variants"] is not None:
            st["with_variants"] += 1
        if e["validated_problems"]:
            st["validated_mismatches"] += 1
        for b in e["bugs"]:
            if b["state"] == "open":
                st["open_bugs"] += 1
                break
        running = e["state"] in ("validated", "in progress")
        if e["forms"]["nd100"]["has_form"]:
            cpus["nd100"]["calls_with_form"] += 1
            if running:
                cpus["nd100"]["calls_running"] += 1
        if e["registry"]["registered"]:
            # an ND-500 program reaches every registered call through mon_dispatch
            cpus["nd500"]["calls_with_form"] += 1
            cpus["snx"]["calls_with_form"] += 1
            if running:
                cpus["nd500"]["calls_running"] += 1
                cpus["snx"]["calls_running"] += 1
        for v in e["variants"] or []:
            forms = v["cpu"] if isinstance(v["cpu"], list) else [v["cpu"]]
            for cpu in forms:
                targets = [cpu]
                if cpu == "nd500":
                    targets.append("snx")
                for t in targets:
                    if t not in cpus:
                        continue
                    cpus[t]["variant_rows"] += 1
                    for k in ("built", "stops", "measured", "tested"):
                        if v[k] and not (t == "snx" and k in ("measured", "tested")):
                            cpus[t][k] += 1
    st["cpu"] = cpus
    order = sorted(entries, key=lambda e: (-e["complexity"], e["decimal"]))
    st["most_complex"] = [{"octal": e["octal"], "name": e["name"], "score": e["complexity"]}
                          for e in order[:10]]
    return st


def make_document():
    entries, problems = build()
    doc = {
        "generator": "tools/generate_mon_catalogue.py",
        "manual": "SINTRAN III Monitor Calls (ND-860228.2 EN)",
        "statistics": statistics(entries),
        "calls": entries,
    }
    return doc, problems


def dump(doc):
    return json.dumps(doc, indent=1, ensure_ascii=False) + "\n"


def main():
    doc, problems = make_document()
    text = dump(doc)
    mismatches = []
    for e in doc["calls"]:
        for p in e["validated_problems"]:
            mismatches.append("%s %s: %s" % (e["octal"], e["name"], p))
    if "--check" in sys.argv:
        bad = 0
        old = read_text(JSON_OUT) if os.path.exists(JSON_OUT) else ""
        if old != text:
            print("FAIL: metadata/mon_catalogue.json is not what the script makes; "
                  "run python3 tools/generate_mon_catalogue.py and commit it")
            bad = 1
        for p in problems:
            print("FAIL: " + p)
            bad = 1
        for m in mismatches:
            print("FAIL: validated mismatch: " + m)
            bad = 1
        if not bad:
            st = doc["statistics"]
            print("OK: %d calls, %d registered, %d with variant lists, no mismatch"
                  % (st["calls"], st["registered"], st["with_variants"]))
        return bad
    with open(JSON_OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    st = doc["statistics"]
    print("Wrote metadata/mon_catalogue.json: %d calls (%d registered, %d not started)"
          % (st["calls"], st["registered"], st["not_started"]))
    for p in problems:
        print("PROBLEM: " + p)
    for m in mismatches:
        print("VALIDATED MISMATCH: " + m)
    return 0


if __name__ == "__main__":
    sys.exit(main())
