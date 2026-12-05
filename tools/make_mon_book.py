#!/usr/bin/env python3
"""
make_mon_book.py - the MON book: a PDF made from metadata/mon_catalogue.json (written by
tools/generate_mon_catalogue.py). A cover, an introduction with the statistics and charts
(plain SVG drawn here), the contents with page numbers, and one page per monitor call: its
description, parameters, limits, the variant table with its marks and evidence, the open
defects and the change log.

The PDF is built in CI as an artifact and attached to releases; it is not kept in git.

Usage:
  python3 tools/make_mon_book.py [-o mon-book.pdf]      (needs weasyprint, tools/requirements-docs.txt)
  python3 tools/make_mon_book.py --html book.html       (the HTML only, for a look in a browser)
"""

import argparse
import html
import json
import os
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CATALOGUE = os.path.join(REPO, "metadata", "mon_catalogue.json")

# Colours: one blue for "done", one grey for "not done", amber for "stops by name".
BLUE = "#2b5d9b"
AMBER = "#c98a1b"
GREEN = "#3c8c4a"
GREY = "#c9ccd1"
INK = "#1d2430"

CSS = """
@page { size: A4; margin: 18mm 16mm 20mm 16mm;
        @bottom-center { content: counter(page); font: 9pt 'DejaVu Sans', sans-serif; color: #666; } }
@page cover { margin: 0; @bottom-center { content: none; } }
body { font: 9.5pt/1.4 'DejaVu Sans', sans-serif; color: %(ink)s; }
h1 { font-size: 20pt; margin: 0 0 4mm 0; color: %(blue)s; }
h2 { font-size: 13pt; margin: 5mm 0 2mm 0; color: %(blue)s; }
h3 { font-size: 10.5pt; margin: 4mm 0 1.5mm 0; }
.cover { page: cover; height: 297mm; background: %(blue)s; color: white; padding: 70mm 22mm 0 22mm; box-sizing: border-box; }
.cover h1 { color: white; font-size: 34pt; margin-bottom: 6mm; }
.cover p { font-size: 13pt; margin: 2mm 0; }
.cover .small { font-size: 10pt; margin-top: 30mm; opacity: .85; }
.section { page-break-before: always; }
.call { page-break-before: always; }
.call h1 { font-size: 16pt; }
.short { color: #555; font-weight: normal; font-size: 11pt; }
table { border-collapse: collapse; width: 100%%; margin: 1mm 0 2mm 0; }
th, td { border-bottom: .3pt solid #bbb; padding: 1mm 1.5mm; text-align: left; vertical-align: top; }
th { background: #eef1f5; font-weight: bold; }
td.n { text-align: right; white-space: nowrap; }
.marks td { font-size: 8pt; overflow-wrap: break-word; }
.ev { font-size: 7.5pt; color: #444; }
.badge { display: inline-block; padding: .4mm 2mm; border-radius: 1.5mm; color: white; font-size: 8.5pt; }
.b-validated { background: %(green)s; } .b-progress { background: %(blue)s; }
.b-stub { background: #8a8f98; } .b-none { background: #b04a3c; }
.toc a { color: %(ink)s; text-decoration: none; }
.toc a::after { content: leader('.') target-counter(attr(href), page); }
.toc li { list-style: none; margin: 0; font-size: 8.5pt; }
.toc ul { padding: 0; columns: 2; column-gap: 8mm; }
.note { color: #555; font-style: italic; }
.y { color: %(green)s; font-weight: bold; } .s { color: %(amber)s; font-weight: bold; } .q { color: #888; }
""" % {"ink": INK, "blue": BLUE, "green": GREEN, "amber": AMBER}


def e(text):
    return html.escape("" if text is None else str(text))


def svg_bars(rows, width=520, label_w=150):
    """Horizontal stacked bars. rows: [(label, [(value, colour, name), ...], total)]."""
    bar_h = 16
    gap = 8
    height = len(rows) * (bar_h + gap) + 4
    parts = ['<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" '
             'font-family="DejaVu Sans" font-size="9">' % (width, height)]
    y = 2
    span = width - label_w - 60
    for label, pieces, total in rows:
        parts.append('<text x="0" y="%d" fill="%s">%s</text>' % (y + 12, INK, e(label)))
        x = label_w
        parts.append('<rect x="%d" y="%d" width="%d" height="%d" fill="%s"/>' % (x, y, span, bar_h, GREY))
        for value, colour, _name in pieces:
            w = 0 if total == 0 else span * value / total
            if w > 0:
                parts.append('<rect x="%.1f" y="%d" width="%.1f" height="%d" fill="%s"/>'
                             % (x, y, w, bar_h, colour))
            x += w
        done = 0
        for value, _c, _n in pieces:
            done += value
        parts.append('<text x="%d" y="%d" fill="%s">%d / %d</text>'
                     % (label_w + span + 6, y + 12, INK, done, total))
        y += bar_h + gap
    parts.append("</svg>")
    return "".join(parts)


def legend(items):
    out = []
    for colour, name in items:
        out.append('<span style="display:inline-block;width:3mm;height:3mm;background:%s;'
                   'margin:0 1mm 0 3mm"></span>%s' % (colour, e(name)))
    return '<p style="font-size:8.5pt">' + "".join(out) + "</p>"


def badge(state):
    cls = {"validated": "b-validated", "in progress": "b-progress", "stub": "b-stub"}.get(state, "b-none")
    return '<span class="badge %s">%s</span>' % (cls, e(state))


def intro(cat):
    st = cat["statistics"]
    cpu = st["cpu"]
    out = ['<div class="section"><h1>About this book</h1>']
    out.append("<p>This book lists every monitor call (MON call) of SINTRAN III, as in the manual "
               "<i>%s</i>, and what ndmonlib - the C library that carries out MON calls for "
               "nd100x, nd500x and sintranx - has of each. Every page is made by a script from "
               "<code>metadata/mon_catalogue.json</code>, which is made from the call files, the "
               "library's code, its tests and its defect list. Nothing in it is typed by hand.</p>"
               % e(cat["manual"]))
    out.append("<h2>The calls</h2>")
    s = st["state"]
    out.append(svg_bars([
        ("All %d calls" % st["calls"],
         [(s.get("validated", 0), GREEN, "validated"), (s.get("in progress", 0), BLUE, "in progress"),
          (s.get("stub", 0), "#8a8f98", "stub")], st["calls"]),
    ]))
    out.append(legend([(GREEN, "validated"), (BLUE, "in progress"), ("#8a8f98", "stub (registered, not run)"),
                       (GREY, "not started (no registry entry)")]))
    out.append("<table><tr><th>State</th><th>Calls</th><th>What it means</th></tr>")
    rows = [("validated", "Registered as validated: it has a test, no open defect, and every variant is built or stops by name (checked by the script)."),
            ("in progress", "The handler runs; something is open or untested."),
            ("stub", "Registered, but the dispatcher does not run the handler."),
            ("not started", "In the manual, not in ndmonlib's registry.")]
    for name, what in rows:
        out.append('<tr><td>%s</td><td class="n">%d</td><td>%s</td></tr>' % (badge(name), s.get(name, 0), e(what)))
    out.append("</table>")

    out.append("<h2>By CPU</h2>")
    out.append("<p>An ND-500 program reaches every registered call; an ND-100 program only a call "
               "with an ND-100 calling form (the others stop by name). A .snx program (sintranx) "
               "follows ND-500: its door sends a registered call through the ND-500 path and refuses "
               "a number with no registry entry.</p>")
    bars = []
    for key, label in (("nd100", "ND-100"), ("nd500", "ND-500"), ("snx", ".snx")):
        c = cpu[key]
        bars.append(("%s: calls running" % label, [(c["calls_running"], BLUE, "running")], st["calls"]))
    out.append(svg_bars(bars))
    out.append("<table><tr><th>CPU</th><th>Calls with a form</th><th>Calls that run</th>"
               "<th>Variant rows</th><th>Built</th><th>Stops by name</th><th>Measured</th><th>Tested</th></tr>")
    for key, label in (("nd100", "ND-100"), ("nd500", "ND-500"), ("snx", ".snx (follows ND-500)")):
        c = cpu[key]
        out.append('<tr><td>%s</td><td class="n">%d</td><td class="n">%d</td><td class="n">%d</td>'
                   '<td class="n">%d</td><td class="n">%d</td><td class="n">%s</td><td class="n">%s</td></tr>'
                   % (label, c["calls_with_form"], c["calls_running"], c["variant_rows"], c["built"],
                      c["stops"], c["measured"] if key != "snx" else "-", c["tested"] if key != "snx" else "-"))
    out.append("</table>")
    out.append("<p>Variants: %d of %d calls have a variant list (one row per function code, device "
               "kind or named error case, per CPU form). A call without one shows \"variants not "
               "listed\" and is never counted as complete.</p>" % (st["with_variants"], st["calls"]))
    vb = []
    for key, label in (("nd100", "ND-100"), ("nd500", "ND-500")):
        c = cpu[key]
        vb.append(("%s variants" % label, [(c["built"], BLUE, "built"), (c["stops"], AMBER, "stops")],
                   c["variant_rows"]))
        vb.append(("%s measured" % label, [(c["measured"], GREEN, "measured")], c["variant_rows"]))
        vb.append(("%s tested" % label, [(c["tested"], GREEN, "tested")], c["variant_rows"]))
    out.append(svg_bars(vb))
    out.append(legend([(BLUE, "built"), (AMBER, "stops by name"), (GREEN, "measured / tested")]))

    out.append("<h2>The most complex calls</h2>")
    out.append("<p>Size = parameters + measured calling entries + variant rows + places that stop by "
               "name + defect headings.</p><table><tr><th>Call</th><th>Name</th><th>Size</th></tr>")
    for m in st["most_complex"]:
        out.append('<tr><td><a href="#c%s">%s</a></td><td>%s</td><td class="n">%d</td></tr>'
                   % (e(m["octal"]), e(m["octal"]), e(m["name"]), m["score"]))
    out.append("</table>")
    out.append("<h2>How to read a call page</h2><ul>"
               "<li><b>Built</b>: the code that does the case (tagged <code>V:&lt;call&gt;.&lt;variant&gt;</code> in the source).</li>"
               "<li><b>Stops</b>: the case stops the program by name, because what SINTRAN III does there is not measured.</li>"
               "<li><b>Measured</b>: measured on lane 2 (real SINTRAN III VSX/500 L on the nd100x emulator), the probe named.</li>"
               "<li><b>Tested</b>: a unit test of ndmonlib named <code>test_&lt;call&gt;_&lt;variant&gt;</code>.</li>"
               "<li><span class=\"q\">not checked</span>: nobody has the evidence yet. It is never filled in by a guess.</li></ul>")
    out.append("</div>")
    return "".join(out)


def toc(cat):
    out = ['<div class="section toc"><h1>Contents</h1><ul>']
    for c in cat["calls"]:
        out.append('<li><a href="#c%s">%s %s</a></li>' % (e(c["octal"]), e(c["octal"]), e(c["name"])))
    out.append("</ul></div>")
    return "".join(out)


def yes_no(v):
    if v is True:
        return "yes"
    if v is False:
        return "no"
    return "not stated"


def mark(value, kind):
    if not value:
        if kind == "measured":
            return '<span class="q">not checked</span>'
        return '<span class="q">no</span>' if kind == "tested" else '<span class="q">-</span>'
    cls = "s" if kind == "stops" else "y"
    return '<span class="%s">yes</span><div class="ev">%s</div>' % (cls, e(value))


def call_page(c):
    out = ['<div class="call" id="c%s">' % e(c["octal"])]
    shorts = ", ".join(c["short_names"])
    out.append('<h1>%s %s <span class="short">%s</span></h1>' % (e(c["octal"]), e(c["name"]), e(shorts)))
    reg = c["registry"]
    out.append("<p>%s &nbsp; handler: <code>%s</code></p>" % (badge(c["state"]), e(c["handler_file"] or "none")))
    if c["description"]:
        paras = str(c["description"]).split("\n\n")
        for p in paras[:6]:
            out.append("<p>%s</p>" % e(p.strip()))
    if c["parameters"]:
        out.append("<h3>Parameters</h3><table><tr><th>Name</th><th>Type</th><th>In/out</th><th>Meaning</th></tr>")
        for p in c["parameters"]:
            out.append("<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td></tr>"
                       % (e(p["name"]), e(p["type"]), e(p["io"]), e(p["description"])))
        out.append("</table>")

    lim = c["limits"]
    man = lim["manual"]
    f = c["forms"]
    out.append("<h3>Limits</h3><table><tr><th></th><th>The manual says</th><th>ndmonlib</th></tr>")
    nd100 = "no ND-100 form (stops by name)" if c["no_nd100_form"] else (
        "form %s" % ("available" if f["nd100"]["available"] else "not available"))
    nd500 = "runs (registered)" if reg["registered"] else "not started"
    out.append("<tr><td>ND-100</td><td>%s</td><td>%s</td></tr>" % (yes_no(man["nd100"]), e(nd100)))
    out.append("<tr><td>ND-500</td><td>%s</td><td>%s</td></tr>" % (yes_no(man["nd500"]), e(nd500)))
    out.append("<tr><td>.snx</td><td>-</td><td>%s</td></tr>" % e(f["snx"].split(":")[0]))
    out.append("<tr><td>User / RT / system programs</td><td>%s / %s / %s</td><td>%s</td></tr>"
               % (yes_no(man["user_programs"]), yes_no(man["rt_programs"]), yes_no(man["system_programs"]),
                  "shell mode only" if lim["shell_mode_only"] else '<span class="q">not checked</span>'))
    for item in lim["ndmonlib"]:
        out.append('<tr><td>ndmonlib limit</td><td>-</td><td>%s<div class="ev">%s</div></td></tr>'
                   % (e(item.get("what")), e(item.get("source"))))
    out.append("</table>")

    out.append("<h3>Variants</h3>")
    if c["variants"] is None:
        out.append('<p class="note">Variants not listed.</p>')
    else:
        vs = c["variant_summary"]
        out.append("<p>%d rows: %d built, %d stop by name, %d measured, %d tested.</p>"
                   % (vs["rows"], vs["built"], vs["stops"], vs["measured"], vs["tested"]))
        out.append('<table class="marks" style="table-layout:fixed"><colgroup><col style="width:19%"><col style="width:8%">'
                   '<col style="width:27%"><col style="width:16%"><col style="width:10%"><col style="width:15%"><col style="width:6%"></colgroup>')
        out.append('<table class="marks"><tr><th>Variant</th><th>CPU</th><th>Case</th><th>Built</th>'
                   '<th>Stops</th><th>Measured</th><th>Tested</th></tr>')
        for v in c["variants"]:
            what = e(v["what"])
            if v["note"]:
                what += '<div class="ev">%s</div>' % e(v["note"])
            out.append("<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td></tr>"
                       % (e(v["id"]), e(v["cpu"]), what, mark(v["built"], "built"), mark(v["stops"], "stops"),
                          mark(v["measured"], "measured"), mark(v["tested"], "tested")))
        out.append("</table>")
    out.append("<p>Places in the handler that stop by name: %d. Tests that name the call: %s.</p>"
               % (c["stop_sites"], e(", ".join(c["tests"]) or "none")))
    measured = f["nd100"]["measured"] + f["nd500"]["measured"]
    if measured:
        out.append("<h3>Measured calling forms</h3><ul>")
        for m in measured:
            out.append('<li>%s<div class="ev">%s</div></li>' % (e(m["what"]), e(m["evidence"])))
        out.append("</ul>")
    bugs = c["bugs"]
    if bugs:
        out.append("<h3>Defects (docs/BUGS.md)</h3><ul>")
        for b in bugs:
            out.append("<li><b>%s</b> (%s) %s</li>" % (e(b["id"]), e(b["state"]), e(b["title"])))
        out.append("</ul>")
    if c["changes"]:
        out.append("<h3>Change log</h3><table><tr><th>Date</th><th>Change</th></tr>")
        for ch in c["changes"][-8:]:
            out.append("<tr><td>%s</td><td>%s</td></tr>" % (e(ch["date"]), e(ch["what"])))
        out.append("</table>")
    out.append("</div>")
    return "".join(out)


def book_html(cat):
    try:
        rev = subprocess.run(["git", "-C", REPO, "rev-parse", "--short", "HEAD"], capture_output=True,
                             text=True, check=False).stdout.strip()
    except OSError:
        rev = ""
    st = cat["statistics"]
    parts = ["<!DOCTYPE html><html><head><meta charset='utf-8'><title>SINTRAN III MON calls in ndmonlib</title>",
             "<style>%s</style></head><body>" % CSS]
    parts.append('<div class="cover"><h1>SINTRAN III<br>Monitor Calls</h1>'
                 "<p>in ndmonlib - all %d calls, what is built, measured and tested</p>"
                 "<p>ND-100, ND-500 and .snx</p>"
                 '<p class="small">RetroCore Labs - github.com/RetroCoreLabs/ndmonlib%s</p></div>'
                 % (st["calls"], (" - commit " + e(rev)) if rev else ""))
    parts.append(intro(cat))
    parts.append(toc(cat))
    for c in cat["calls"]:
        parts.append(call_page(c))
    parts.append("</body></html>")
    return "".join(parts)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-o", "--output", default="mon-book.pdf")
    ap.add_argument("--html", help="write the HTML here and stop")
    args = ap.parse_args()
    with open(CATALOGUE, encoding="utf-8") as f:
        cat = json.load(f)
    text = book_html(cat)
    if args.html:
        with open(args.html, "w", encoding="utf-8") as f:
            f.write(text)
        print("Wrote " + args.html)
        return 0
    import weasyprint
    weasyprint.HTML(string=text, base_url=REPO).write_pdf(args.output)
    print("Wrote " + args.output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
