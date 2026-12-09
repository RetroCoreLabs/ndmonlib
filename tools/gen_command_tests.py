#!/usr/bin/env python3
"""gen_command_tests.py - (re)writes test/commands/commands.json, the data of the per-command test
(test/unit/test_sintran_commands.c; sintranx src/tests/test_commands_console.py runs the same data
at its console).

One entry per command: every command of metadata/sintran_commands.txt (HELP,,, on lane 2) and every
command of nd100x docs/SINTRAN-Commands.md (the help file of the nd100x glass terminal, View -> Help).
The text fields are copied from the sources, never written by hand:
  help_list   metadata/sintran_commands.txt: whether HELP,,, listed it, and its mark (-, RT, SYSTEM)
  help_file   nd100x docs/SINTRAN-Commands.md: the group, description, format, parameters and rules
              as written there
  manual      NDInsight Reference-Manuals ND-60.128.5 (SINTRAN III Reference Manual): the page,
              format, parameter table (with the "default = ..." text of each) and rules
  enabled     whether ndmonlib's @-prompt list has a row for it (the names printed by
              test_sintran_commands --rows); the test checks this field against the list again
The hand-kept fields are taken over from the file as it is: questions, refusals, abbreviation,
cases, differences, notes. Each of those names its source (a lane-2 measurement in nd-lang
docs/measurements, or an existing lane-2 test). See test/commands/README.md.

Usage: gen_command_tests.py <ndmonlib> <nd100x SINTRAN-Commands.md> <ND-60.128.5 .md> <rows file>
"""
import json
import os
import re
import sys

HAND = ("questions", "refusals", "abbreviation", "cases", "differences", "notes")


def help_list(path):
    out = []
    for line in open(path, encoding="utf-8"):
        if line.startswith("#") or not line.strip():
            continue
        name, mark = line.split()[:2]
        out.append((name, mark))
    return out


def help_file(path):
    """The sections of the help file: name -> dict, grouped by its level-2 headings."""
    groups = {"Commands": "sintran", "Sintran-Service-Program": "service-program",
              "ND-500 Monitor commands": "nd500-monitor"}
    group = None
    entries = {}
    cur = None
    part = None
    in_index = True
    for line in open(path, encoding="utf-8"):
        line = line.rstrip("\n")
        if line.startswith("## "):
            title = line[3:].strip()
            if title == "Commands":
                in_index = False
            group = None if in_index else groups.get(title)
            cur = None
            continue
        if in_index or group is None:
            continue
        if line.startswith("### "):
            cur = {"group": group, "description": "", "format": "", "parameters": [], "rules": []}
            entries.setdefault(line[4:].strip(), cur)
            part = None
            continue
        if cur is None:
            continue
        m = re.match(r"\*\*(\w[\w ]*):\*\*\s*(.*)", line)
        if m:
            part = m.group(1).lower()
            rest = m.group(2).strip()
            if part == "description":
                cur["description"] = rest
            elif part == "format":
                cur["format"] = rest.strip("`")
            continue
        if line.startswith("- ") and part == "parameters":
            cur["parameters"].append(line[2:].strip())
        elif line.startswith("- ") and part == "rules":
            cur["rules"].append(line[2:].strip())
    return entries


def manual(path, names):
    """The command pages of ND-60.128.5: name -> dict. A page runs from its heading (level 1 to 3)
    to the next heading that is one all-capital word."""
    lines = open(path, encoding="utf-8").read().split("\n")
    page = None
    starts = []
    pages = []
    for i, line in enumerate(lines):
        m = re.match(r"## Page (\d+)", line)
        if m:
            page = int(m.group(1))
        pages.append(page)
        m = re.match(r"#{1,3} ([@a]?)([A-Z][A-Z0-9-]*)\s*$", line)
        if m:
            # any heading that is one all-capital word ends the page before it; it starts a command
            # page when, with or without the OCR'd @ (also read as a), it is one of the names
            word = m.group(1) + m.group(2)
            name = word if word in names else (m.group(2) if m.group(2) in names else None)
            starts.append((i, name))
    out = {}
    for k, (i, name) in enumerate(starts):
        if name is None:
            continue
        end = starts[k + 1][0] if k + 1 < len(starts) else len(lines)
        body = [l for l in lines[i + 1:end]
                if not re.match(r"#+ (SINTRAN III|Page )", l, re.I) and l.strip() != "---"]
        e = {"page": pages[i], "format": "", "parameters": [], "rules": []}
        part = None
        for l in body:
            s = l.strip()
            # a part starts at "**Format:**" or at a heading "## Format:" (the OCR wrote both)
            m = re.match(r"(?:\*\*|#+ )(\w[\w ]*):(?:\*\*)?\s*(.*)", s)
            if m:
                part = m.group(1).lower()
                if part == "format" and m.group(2).strip():
                    e["format"] = m.group(2).strip().strip("`")
                continue
            if part == "format" and not e["format"] and s:
                e["format"] = s.strip("`")
            elif part == "parameters" and s.startswith("|") and not re.match(r"^\|[\s|:-]*\|$", s):
                cells = [c.strip() for c in s.strip("|").split("|")]
                if cells and cells[0].lower() == "parameter":
                    continue
                text = " ".join(cells[1:])
                d = re.search(r"default\s*=\s*([^).;]*)", text, re.I)
                e["parameters"].append({"name": cells[0].strip("`"), "text": text,
                                        "default": d.group(1).strip() if d else ""})
            elif part == "rules" and re.match(r"\d+\.", s):
                e["rules"].append(s)
        if name not in out:
            out[name] = e
    return out


def main():
    nd, help_md, manual_md, rows_file = sys.argv[1:5]
    target = os.path.join(nd, "test/commands/commands.json")
    old = {}
    if os.path.exists(target):
        for e in json.load(open(target, encoding="utf-8"))["commands"]:
            old[e["name"]] = e
    listed = help_list(os.path.join(nd, "metadata/sintran_commands.txt"))
    marks = dict(listed)
    hf = help_file(help_md)
    rows = set(open(rows_file, encoding="utf-8").read().split())
    names = [n for n, _ in listed] + [n for n in hf if n not in marks]
    # only @-prompt commands are looked for in the manual (the help file's service-program and
    # ND-500 monitor names would match headings of other pages)
    man = manual(manual_md, set(n for n in names if n in marks or hf[n]["group"] == "sintran"))
    out = []
    for n in names:
        e = {"name": n,
             "group": hf[n]["group"] if n in hf else "sintran",
             "help_list": {"listed": n in marks, "mark": marks.get(n, "")},
             "enabled": n in rows,
             "help_file": ({k: v for k, v in hf[n].items() if k != "group"} if n in hf else None),
             "manual": man.get(n)}
        prev = old.get(n, {})
        for k in HAND:
            e[k] = prev.get(k, "" if k == "abbreviation" else [])
        out.append(e)
    doc = {"about": "One entry per SINTRAN III command; written by tools/gen_command_tests.py, "
                    "the hand-kept fields are described in test/commands/README.md",
           "commands": out}
    with open(target, "w", encoding="utf-8") as f:
        json.dump(doc, f, indent=1, ensure_ascii=False)
        f.write("\n")
    listed_n = sum(1 for e in out if e["help_list"]["listed"])
    en = sum(1 for e in out if e["enabled"] and e["help_list"]["listed"])
    print(f"{len(out)} entries, {listed_n} in HELP,,, ({en} enabled), "
          f"{sum(1 for e in out if e['manual'])} with a manual page, "
          f"{sum(1 for e in out if e['help_file'])} in the help file")


if __name__ == "__main__":
    main()
