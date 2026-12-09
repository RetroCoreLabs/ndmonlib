# The per-command test data: commands.json

One entry per SINTRAN III command. Two tests read it:

- ndmonlib `test/unit/test_sintran_commands.c` (ctest `sintran_commands`): ndmonlib's @-prompt command layer
  (`mon_command_line.h`), with no program around it;
- sintranx `src/tests/test_commands_console.py` (ctest `commands_console`): the same cases typed at the console of
  the real program through its MCP server (the `run` tool, or key by key when a question is asked).

Both print `N of 252 enabled` and their passes, failures and skips. A disabled command is listed and skipped.

## The sources, and which one decides

| Field | Source | Written by |
| --- | --- | --- |
| `name`, `help_list` | `metadata/sintran_commands.txt`: `HELP,,,` typed on lane 2 (SINTRAN III VSX/500 L on nd100x), 252 commands, with the mark HELP printed (`-`, `RT`, `SYSTEM`) | `tools/gen_command_tests.py` |
| `help_file`, `group` | nd100x `docs/SINTRAN-Commands.md`, the help file (see below) | `tools/gen_command_tests.py` |
| `manual` | NDInsight `Reference-Manuals/ND-60.128.5 EN SINTRAN III Reference Manual.md` (OCR): page, format, the parameter table with each `default = ...` text, rules (each with its list items, tables and continuation lines), and `text`: the whole page as plain text, line by line in the manual's order (what sintranx shows for EXPLAIN) | `tools/gen_command_tests.py` |
| `enabled` | ndmonlib's @-prompt list (`mon_command_row_at`, rows with the prompt door; `test_sintran_commands --rows`) | `tools/gen_command_tests.py`; the test checks it against the list again |
| `questions`, `refusals`, `cases`, `differences`, `abbreviation`, `notes` | lane-2 measurements (nd-lang `docs/measurements/*`) and the lane-2 cases already in `test/unit/test_command_line.c`; each item names its source in `source` | by hand; the generator keeps them |

Lane 2 decides. The manual comes next. The help file decides nothing: where it disagrees with lane 2, the entry's
`differences` holds both texts. No expected text is made up: a field with no source stays empty, and a case
without `output` checks only its result (`done` or `asked`).

A case: `line`, `answers` (typed to the questions in order), `user` (default LANE2), `result` (`done`: back at
the prompt; `asked`: a question is open), `output` (the questions, the echoed answers and what was printed, CR LF
as `\r\n`, as ndmonlib's test collects them; the console test expects the line and CR LF before it, and CR and
`@` after it when the case is done), `own_terminal` (the case names the own terminal by that number; the console
skips it when its own terminal has another number), `source`.

Regenerate after a change to any source (the hand fields are kept):

    test_sintran_commands --rows > rows.txt
    python3 tools/gen_command_tests.py . <nd100x>/docs/SINTRAN-Commands.md \
        "<NDInsight>/Reference-Manuals/ND-60.128.5 EN SINTRAN III Reference Manual.md" rows.txt

## Where the help file comes from

The nd100x glass terminal (`template-glass/`) has View -> Help. `template-glass/js/help-window.js` fetches
`SINTRAN-Commands.html`; the nd100x `Makefile` copies `docs/SINTRAN-Commands.html` into the WASM glass build.
The HTML came in the same commit as the Markdown's appendix (below); its SET-TERMINAL-TYPE section was read
and is the same text as the Markdown's. The two files were not compared section by section; this data is made
from the Markdown.

- git: `docs/SINTRAN-Commands.md` came in nd100x commit b07f250 (2025-06-03, "Added SINTRAN commands", 10123
  lines). Commit 7be8b1e (2025-08-21, "Updated documentation to include APPENDIX") added 1533 lines (the terminal
  types appendix) and `docs/SINTRAN-Commands.html`. No other commit changed either file.
- Its header: "This document contains a reference of all available SINTRAN III commands." It names no manual,
  no version and no way it was made.
- What it holds: four groups. Commands: 184 sections (plus 15 names SINTRAN III's `HELP,,,` does not list:
  CHANGE-BACKGROUND-SEGMENT-SIZE, INITIALIZE-ERROR-LOG, LIST-DEVICE-FUNCTION, LIST-MASS-STORAGE-UNIT, START, STOP,
  SUSPEND, TERMINATE, TEST-COMMAND, TIME, TYPE, UNLOAD, UNLOCK, UNMOUNT, UNRESERVE); Sintran-Service-Program
  (81 names); ND-500 Monitor commands (120 names); the terminal types appendix.
- Against `HELP,,,` on lane 2: 76 of the 252 commands have no section in the help file.
- Against the manual ND-60.128.5: of the 162 listed commands with a format in both, the formats are the same
  (spaces and backquotes left out) for 60 and different for 102. Examples: SET-TERMINAL-TYPE (help file
  `@SET-TERMINAL-TYPE <terminal type>`, "Permitted only for user SYSTEM", types "VT100, ANSI, TTY"; manual page 273
  `@SET-TERMINAL-TYPE <terminal number>,<terminal type>`, permitted for all users, a decimal number), RTON (help
  file no parameter; manual `<program>`), INTV (help file `vector_number, address`; manual
  `<program name>,<no. of time units>,<time unit>`). 91 help-file sections say "Permitted only for user SYSTEM".
- So the help file is not a copy of the manual, and its formats and rules are not used as expected values unless
  lane 2 or the manual agrees. Who wrote its text, and from what, is not recorded anywhere found.

## The manual text

The manual is an OCR copy. Its headings are written `# @NAME`, `# aNAME` (the @ read as a) or `## NAME`, and its
parts `**Format:**` or `## Format:`; the generator reads all of these. 12 of the 252 commands have no page found
(ABORT, IOSET, LIST-INITIAL-COMMANDS, LIST-SERVERS, START-SERVERS, UNLOCK-DIRECTORY, SET-MASS-STORAGE-SIZE,
SET-DIRECTORY-UNAVAILABLE, SET-DIRECTORY-AVAILABLE, LIST-ALL-OPEN-FILES, FILE-SYSTEM-ERROR-MESSAGES,
AUTOMATIC-ND5000-ERROR-MESSAGES), and 16 pages have no format the generator could read; those fields stay empty.
The OCR text is copied as it is, faults included (HELP's page shows the format of LIST-DEVICE-FUNCTIONS).
