# The MON catalogue and the MON book

`metadata/mon_catalogue.json` lists all 268 monitor calls of *SINTRAN III Monitor Calls*
(ND-860228.2 EN) with what ndmonlib has of each. The MON book is a PDF made from it. Both
are made by scripts; nothing in them is typed by hand.

## Make them

```bash
python3 tools/generate_mon_catalogue.py           # write metadata/mon_catalogue.json (commit it)
python3 tools/generate_mon_catalogue.py --check   # what CI runs: fails on any problem below
pip install -r tools/requirements-docs.txt        # pinned: pyyaml, mkdocs-material, weasyprint
python3 tools/make_mon_book.py -o mon-book.pdf    # the book (not kept in git)
```

The book is built by the **MON book** workflow on every push to `main` (download it from the
run's artifacts) and attached to each published release.

## Where each fact comes from

| Fact | Source |
|---|---|
| Description, parameters, the manual's limits (ND-100, ND-500, user, RT, system programs) | `metadata/calls/<oct>B_<Name>.yaml`: manual text and `compatibility:` |
| No ND-100 form | `calling.nd100` missing or `available: false` |
| Measured calling forms | `calling.nd100.measured`, `calling.nd500.measured` |
| ndmonlib's own limits, shell mode only | `limits:` in the YAML |
| State (validated, in progress, stub, not started) | `src/core/mon_registry.c`; a call not registered is "not started" |
| .snx | follows ND-500: the .snx door (sintranx `src/subsys/snx/snx.c`, `step_call`) sends a registered call through the ND-500 path and refuses a number with no registry entry |
| Defects | the `## M<n>` headings of `docs/BUGS.md` that name the call; open when the last bracket says open |
| Stop-by-name sites | calls of `mon_request_halt` / `mon_nd100_no_form` in the handler file |
| Tests of a call | test functions whose name holds the call number (`test_1B`, `test_m18_1B_62B_...`) |

## Variants

A variant is one row per function code, device kind or named error case, **per CPU form**, in
the YAML's `variants:` block (schema: NDInsight `Developer/MON/calls/SCHEMA-EMULATION-BLOCK.md`).
Its marks:

- **built** - the row names the code, and the code carries `/* V:<oct>B.<id> */` at that case;
- **stops** - the case stops the program by name, with the same tag;
- **measured** - measured on lane 2 (SINTRAN III VSX/500 L on nd100x), probe named;
- **tested** - a test function `test_<oct>B_<id>` exists in `test/` and is called.

A mark nobody has evidence for is left out and shows as "not checked". A call without a
`variants:` block shows "variants not listed" and never counts as complete.

To add variants to a call: write the rows in **both** YAML copies (NDInsight first), put the
tags in the code, name the tests `test_<oct>B_<id>`, then run the catalogue script and
commit its JSON. `--check` fails when a built or stops row has no tag, a tag has no row, or the
JSON is stale.

## The validated rule

A call registered `MON_STATUS_VALIDATED` must have a test that names it, no open M heading in
`docs/BUGS.md`, and (with a variant list) every row built or stops. `--check` fails otherwise.
On 2026-12-05 27 calls did not meet it and were set to `MON_STATUS_IN_PROGRESS`, which runs the
handler the same way (`src/core/mon_dispatch.c`: the in-progress behaviour defaults to
continue). A call goes back to validated when its tests exist and its M headings are closed.
