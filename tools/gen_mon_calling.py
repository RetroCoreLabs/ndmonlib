#!/usr/bin/env python3
"""
gen_mon_calling.py - write the fetch and return code of each CPU from the `calling:` block of
the call YAML files (metadata/calls/*.yaml), as plain C.

Writes:
  include/ndmon/mon_calling_gen.h  per call: the argument struct MonArgs_<n>B, the prototype of
                                   the hand-written work function, and static inline fetch,
                                   return and entry functions for the ND-100 and the ND-500
  src/core/mon_calling_gen.c       mon_nd100_calls[] and mon_nd500_calls[], indexed by the call
                                   number (no lookup by name at run time)

Only the forms below are known to the generator; anything else in a calling block stops it
with the file and the field named, so a form is never guessed:
  nd100 params: loc reg (kind int16), loc reg_bytes (kind bytes, regs in byte order),
                loc list (kind int16, or kind text with bytes: and count:, or with bytes: alone:
                the text then ends at its apostrophe or at bytes:)
  nd100 params: loc reg_addr, kind buffer, io O, when success (an output buffer at the word
                address in one register, written as words, left byte first, on success)
  nd100 params: loc reg_addr, kind buffer, io I (an input buffer of bytes: bytes, read as words
                from the word address in one register, left byte first)
  nd100 params: loc reg_addr, kind buffer, io IO, when success (read as io I does, and written
                back as io O does on success: the five-word block of 20B and 25B)
  nd100 params: loc reg, kind int16, signed: true (widened with its sign to 32 bits)
  nd100 params: loc reg_field, kind int16, byte: left or right (one byte of one register: 214B X)
  nd100 return: form skip_on_ok (error_reg A; result: registers written on success only;
                error_also: [D] with error_also_source: the code in those registers too, 257B)
                or form skip_on_nonzero (result: names one result, put in its register whatever
                the answer; the call skips when it is not 0)
                or form skip_kept (success: P+2, error: P+1, the registers as they were either
                way; no results: 205B, measured)
                or form no_return (the call does not come back; no results; parameters are
                fetched as for any other form: 0B has none, 65B the error number in A)
                or form no_skip (back at P+1, the registers as they were except result:
                registers and output words, both written on success: 11B, 113B)
  nd100 result: reg A (16 bits), or regs: [A, D] (32 bits, high half first: 11B)
  nd100 params: loc list, kind int_array, count:, io O, when success (count 16-bit words at
                the address in a list entry: 113B); with io I the words are read in (56B)
  nd100 params: loc list, kind area (the area at the word address held in a list entry: 117B);
                loc list, kind int16 also takes signed: true and unit: words, as loc reg does
  nd100 return: form skip_by_work (skip: names a result with no register that the work part sets:
                not 0 gives P+2; the other results written to their registers on success: 60B)
  nd100 return: form code_or_zero (back at P+1 always; error_reg 0 on success, the error code
                on an error: 117B)
  A wait (wait_requested) is not committed on either CPU: the entry returns before the return
  part, nothing is written, and the front end makes the call again
  nd100 params: loc reg_addr, kind int32 (a double word at the word address in one register, high
                word first: 221B NoOfPages)
  nd100 params: loc reg_addr, kind text, io O, when success, bytes: (an output text at the word
                address in one register: the work part's _len bytes written one at a time, left
                byte first, the other byte of the last word kept: 256B A)
  nd100 params: loc reg_addr, kind text, bytes: (a text at the word address in one register,
                left byte first, ending after an apostrophe or at bytes:); with
                register_after: past_text the register holds, on success, the word after the
                one with the last byte read (32B: X; return form no_skip only)
                or form none (status_reg A, from result:;
                error_status: the octal value status_reg gets when the call fails, measured;
                with no result in status_reg it is 0 on success and error_status on an error)
  nd500 params: pass address with kind int32, descriptor (bytes:), text_descriptor_or_raw
                (count:, bytes:); optional: true and io: O for a written parameter
                (when: success - written only when the call succeeds)
  nd500 params: kind int_array with io O and count: (32-bit words from the argument's address)
  nd500 params: kind buffer with io O (bytes:, written byte by byte from the argument's address)
  nd500 params: kind text with io O and out: descriptor_or_raw (bytes:, written byte by byte where
                mon_text_out_address points: a descriptor's address or the argument's: 214B)
                or with no io (an input buffer: bytes: bytes read from the argument's address)
  nd500 return: form k_flag; result reg W1 when: success; error_map (a code of the work part that
                this CPU gets as another code, both octal)
A calling block is generated only when src/handlers defines the call's work function
mon_work_<n>B_<Name>; the others are listed and skipped (their handlers have not moved yet).
The rules for the block: NDInsight Developer/MON/calls/SCHEMA-EMULATION-BLOCK.md.

Usage:  python3 tools/gen_mon_calling.py          (from anywhere; paths are from this file)
        python3 tools/gen_mon_calling.py --check  (exit 1 when the checked-in files differ)
"""

import glob
import os
import re
import sys

import yaml

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CALLS = os.path.join(REPO, "metadata", "calls")
OUT_H = os.path.join(REPO, "include", "ndmon", "mon_calling_gen.h")
OUT_C = os.path.join(REPO, "src", "core", "mon_calling_gen.c")

REGS = {"A": "a", "D": "d", "T": "t", "X": "x", "L": "l", "B": "b"}


class GenError(Exception):
    pass


def need(cond, where, what):
    if not cond:
        raise GenError(f"{where}: {what}")


def c_comment(text):
    return text.replace("*/", "* /")


def field_decls(call):
    """The argument struct: every parameter either CPU names, once."""
    fields = {}
    order = []

    def add(name, decl):
        if name in fields:
            need(fields[name] == decl, call["where"], f"parameter {name} has two C types: {fields[name]} / {decl}")
            return
        fields[name] = decl
        order.append(name)

    for cpu in ("nd100", "nd500"):
        part = call["calling"].get(cpu)
        if not part or not part.get("available"):
            continue   # available: false - no form for that CPU (7B on the ND-500: not measured)
        for p in part["params"]:
            kind = p["kind"]
            if kind in ("int16", "int32"):
                add(p["name"], f"uint32_t {p['name']};")
            elif kind == "int_array":
                # count: integers, one machine word each (16 bits on the ND-100, 32 on the ND-500)
                need("count" in p, call["where"], f"{cpu} {p['name']}: kind int_array needs count:")
                add(p["name"], f"uint32_t {p['name']}[{int(p['count'])}];")
            elif kind == "area":
                # an area whose length the work part decides (MonArea, mon_calling.h)
                add(p["name"], f"MonArea  {p['name']};")
            elif kind in ("bytes", "descriptor", "text", "text_descriptor_or_raw", "buffer"):
                need("bytes" in p, call["where"], f"{cpu} {p['name']}: kind {kind} needs bytes:")
                add(p["name"], f"uint8_t  {p['name']}[{int(p['bytes'])}];\n    uint32_t {p['name']}_len;")
                if p.get("zero") == "terminal":
                    # zero: terminal - address 0 means "read the text from the terminal" (50B
                    # X = 0); the fetch reads nothing and sets <name>_from_terminal for the work part
                    add(p["name"] + "_from_terminal", f"uint32_t {p['name']}_from_terminal;")
            else:
                raise GenError(f"{call['where']}: {cpu} {p['name']}: kind {kind} is not known to the generator")
        for r in part.get("result", []) or []:
            if r["name"] not in fields:
                add(r["name"], f"uint32_t {r['name']};")
    if not order:
        # a call with no parameters and no results on either CPU (0B): C has no empty struct
        return ["uint32_t no_parameters;  /* the call has none; C has no empty struct */"]
    return [fields[n] for n in order]


def gen_fetch_nd100(call, S):
    part = call["calling"]["nd100"]
    w = call["where"]
    lines = [] if part["params"] else ["    (void)c; (void)a;"]
    list_reg = part.get("list_reg")
    if list_reg:
        need(list_reg in REGS, w, f"nd100 list_reg {list_reg}")
        lines.append(f"    const uint16_t list = c->{REGS[list_reg]};   /* address of the parameter list */")
        lines.append("    (void)list;                            /* a list of outputs only is read by the return */")
    for p in part["params"]:
        loc, kind, n = p["loc"], p["kind"], p["name"]
        if loc == "reg" and kind == "int16":
            need(len(p["regs"]) == 1, w, f"nd100 {n}: reg takes one register")
            if p.get("signed"):
                # signed: true - the value is a two's complement 16-bit number (3B: strategy -1);
                # widened with its sign, as the ND-500 passes the same parameter as a 32-bit integer
                lines.append(f"    a->{n} = (uint32_t)(int32_t)(int16_t)c->{REGS[p['regs'][0]]};   /* signed */")
            elif p.get("unit") == "words":
                # unit: words - the ND-100 gives a count of 16-bit words where the work part
                # takes bytes (76B: the ND-100 block size is in words, the ND-500 one in bytes)
                lines.append(f"    a->{n} = 2u * (uint32_t)c->{REGS[p['regs'][0]]};   /* words to bytes */")
            else:
                lines.append(f"    a->{n} = c->{REGS[p['regs'][0]]};")
            if "range" in p:
                # range: [lo, hi] and range_error: the code this CPU gives for a value outside,
                # before anything else is looked at (measured; the YAML cites it in range_source)
                lo, hi = (int(v) for v in p["range"])
                err = str(p.get("range_error", ""))
                need(re.fullmatch(r"[0-7]+", err) is not None and "range_source" in p, w,
                     f"nd100 {n}: range needs an octal range_error and a range_source")
                lines.append(f"    if ((int32_t)a->{n} < {lo} || (int32_t)a->{n} > {hi}) return 0{err};   /* {n} outside {lo}..{hi}: {err}B */")
        elif loc == "reg" and kind == "int32":
            # a double word in two registers, high half in the first (73B: A and D, as STD stores them)
            rr = p["regs"]
            need(len(rr) == 2 and all(r in REGS for r in rr), w, f"nd100 {n}: reg int32 takes two registers")
            lines.append(f"    a->{n} = ((uint32_t)c->{REGS[rr[0]]} << 16) | c->{REGS[rr[1]]};   /* {rr[0]} high, {rr[1]} low */")
        elif loc == "reg_field" and kind == "int16":
            # one byte of a register (214B: X holds the directory index in its left byte, the
            # user index in its right byte; MAC example LDX INDEX in the manual)
            need(len(p["regs"]) == 1 and p.get("byte") in ("left", "right"), w,
                 f"nd100 {n}: reg_field takes one register and byte: left or right")
            r = REGS[p["regs"][0]]
            if p["byte"] == "left":
                lines.append(f"    a->{n} = (uint32_t)(c->{r} >> 8);   /* {n}: left byte of {p['regs'][0]} */")
            else:
                lines.append(f"    a->{n} = (uint32_t)(c->{r} & 0377u);   /* {n}: right byte of {p['regs'][0]} */")
        elif loc == "reg_bytes" and kind == "bytes":
            regs = p["regs"]
            need(len(regs) * 2 == int(p["bytes"]), w, f"nd100 {n}: {len(regs)} registers for {p['bytes']} bytes")
            for i, r in enumerate(regs):
                lines.append(f"    a->{n}[{2 * i}] = (uint8_t)(c->{REGS[r]} >> 8);  a->{n}[{2 * i + 1}] = (uint8_t)c->{REGS[r]};")
            lines.append(f"    a->{n}_len = {int(p['bytes'])}u;")
        elif loc == "list" and kind == "int16":
            need(list_reg, w, f"nd100 {n}: loc list with no list_reg")
            # through the list hook: SINTRAN III's GETn reads the list with PTM 1, so through the
            # alternative page table (mon_calling.h, read_list_word)
            v = f"mon_nd100_list_word(c, mon_nd100_list_word(c, (uint16_t)(list + {int(p['index'])}u)))"
            if p.get("signed"):
                # signed: true - as for loc reg (117B: block -1 is "the next")
                lines.append(f"    a->{n} = (uint32_t)(int32_t)(int16_t){v};   /* signed */")
            elif p.get("unit") == "words":
                # unit: words - as for loc reg (117B: the ND-100 count is in words)
                lines.append(f"    a->{n} = 2u * (uint32_t){v};   /* words to bytes */")
            else:
                lines.append(f"    a->{n} = {v};")
        elif loc == "list" and kind == "area":
            # an area at the word address held in a list entry (117B: the buffer)
            need(list_reg, w, f"nd100 {n}: loc list with no list_reg")
            lines.append(f"    a->{n}.ctx = NULL; a->{n}.c = c; a->{n}.addr = mon_nd100_list_word(c, (uint16_t)(list + {int(p['index'])}u));   /* {n}: the area at the address in list entry {int(p['index'])}, the entry read as any list word (behind page table 2 after 33B: BUGS M183) */")
        elif loc == "list" and kind == "text":
            pass  # after the count, below
        elif loc == "list" and kind == "int_array" and p.get("io") == "O":
            need(list_reg, w, f"nd100 {n}: loc list with no list_reg")
            # an output: written by the return (nd100_out_buffers)
        elif loc == "list" and kind == "int_array" and p.get("io") == "I":
            # an input: count 16-bit words at the address in list entry index (56B: the five
            # user parameters)
            # Both through the list hook: after MON 33B SINTRAN reads them through the alternative page
            # table (nd-lang probe M2SGU case 1 on lane 2)
            need(list_reg, w, f"nd100 {n}: loc list with no list_reg")
            cnt = int(p["count"])
            lines += [
                f"    {{   /* {n}: {cnt} words at the address in list entry {int(p['index'])} */",
                f"        const uint16_t at = mon_nd100_list_word(c, (uint16_t)(list + {int(p['index'])}u));",
                # two lines: one would pass the 100 columns of .clang-format, which splits it like this
                f"        for (uint32_t k = 0; k < {cnt}u; k++)",
                f"            a->{n}[k] = mon_nd100_list_word(c, (uint16_t)(at + k));",
                f"    }}",
            ]
        elif loc == "reg_addr" and kind == "text" and p.get("io") == "O":
            need(len(p["regs"]) == 1 and "bytes" in p, w, f"nd100 {n}: reg_addr output text takes one register and bytes:")
            # an output text: written by the return, byte by byte (nd100_out_buffers)
        elif loc == "reg_addr" and kind == "text":
            # the text bytes through the list hook: after MON 33B SINTRAN reads a parameter text through
            # the alternative page table (nd-lang probe M2SGR case 2, 50B; mon_calling.h, read_list_word)
            need(len(p["regs"]) == 1 and "bytes" in p, w, f"nd100 {n}: reg_addr text takes one register and bytes:")
            r, mx = REGS[p["regs"][0]], int(p["bytes"])
            if p.get("zero") == "terminal":
                lines += [f"    a->{n}_len = 0;",
                          f"    a->{n}_from_terminal = (c->{r} == 0u);   /* {p['regs'][0]} = 0: the text is read from the terminal */",
                          f"    if (!a->{n}_from_terminal)"]
            lines += [
                f"    {{   /* {n}: bytes from the word address in {p['regs'][0]}, left byte first; at most {mx};",
                f"         * the copy ends after an apostrophe (047B), which the work part reads as the end */",
                f"        const uint16_t at = c->{r};",
                f"        uint32_t i = 0;",
                f"        while (i < {mx}u) {{",
                f"            const uint16_t word = mon_nd100_list_word(c, (uint16_t)(at + (i >> 1)));",
                f"            const uint8_t ch = (uint8_t)((i & 1u) ? word : (word >> 8));",
                f"            a->{n}[i++] = ch;",
                f"            if (ch == 047u) break;",
                f"        }}",
                f"        a->{n}_len = i;",
                f"    }}",
            ]
        elif loc == "reg_addr" and kind == "int32":
            # a double word at the word address in one register, high word first (221B: T the
            # address of the page count, LDT (SIZE in the manual example)
            need(len(p["regs"]) == 1, w, f"nd100 {n}: reg_addr int32 takes one register")
            r = REGS[p["regs"][0]]
            # through the list hook, as the list entries: after MON 33B SINTRAN reads it through page table 2
            # (nd-lang probe M2SGX case 1, 221B's page count)
            lines.append(f"    a->{n} = ((uint32_t)mon_nd100_list_word(c, c->{r}) << 16) |")
            lines.append(f"            mon_nd100_list_word(c, (uint16_t)(c->{r} + 1u));   /* {n}: the double word at the address in {p['regs'][0]} */")
        elif loc == "reg_addr" and kind == "area":
            need(len(p["regs"]) == 1, w, f"nd100 {n}: reg_addr area takes one register")
            lines.append(f"    a->{n}.ctx = NULL; a->{n}.c = c; a->{n}.addr = c->{REGS[p['regs'][0]]};   /* {n}: the area at the word address in {p['regs'][0]} */")
        elif loc == "reg_addr" and kind == "buffer" and p.get("io") == "O":
            need(len(p["regs"]) == 1, w, f"nd100 {n}: reg_addr takes one register")
            # an output buffer: written by the return
        elif loc == "reg_addr" and kind == "buffer" and p.get("io") in ("I", "IO"):
            need(len(p["regs"]) == 1 and int(p["bytes"]) % 2 == 0, w,
                 f"nd100 {n}: reg_addr input buffer takes one register and an even bytes:")
            r, nb = REGS[p["regs"][0]], int(p["bytes"])
            # read through mon_nd100_list_word: after MON 33B SINTRAN reads such a buffer behind page table 2
            # (nd-lang probes M2IB, M2IC on lane 2: the tables of 3B and 4B, the block of 25B; ndmonlib BUGS M183)
            lines += [
                f"    for (uint32_t k = 0; k < {nb // 2}u; k++) {{   /* {n}: {nb // 2} words from the address in {p['regs'][0]}, left byte first */",
                f"        const uint16_t word = mon_nd100_list_word(c, (uint16_t)(c->{r} + k));",
                f"        a->{n}[2u * k] = (uint8_t)(word >> 8);  a->{n}[2u * k + 1u] = (uint8_t)word;",
                f"    }}",
                f"    a->{n}_len = {nb}u;",
            ]
        else:
            raise GenError(f"{w}: nd100 {n}: loc {loc} with kind {kind} is not known to the generator")
    for p in part["params"]:
        if p["loc"] == "list" and p["kind"] == "text":
            # the list entry and the text bytes through the list hook, as the int16 list entries (nd-lang
            # probe M2SGR case 1, 322B: the name is taken from page table 2 after MON 33B)
            # count: names the parameter that bounds the text; with no count: the text ends at its
            # apostrophe or at bytes: (322B: the segment name, 'EXSEG' in the manual's MAC example)
            n, cnt, mx = p["name"], p.get("count"), int(p["bytes"])
            if cnt is not None:
                need(any(q["name"] == cnt for q in part["params"]), w, f"nd100 {n}: count {cnt} is not a parameter")
            lim = f"a->{cnt} < {mx}u ? a->{cnt} : {mx}u" if cnt is not None else f"{mx}u"
            lines += [
                f"    {{   /* {n}: bytes from a word address, left byte first; at most {cnt or 'bytes:'} and {mx};",
                f"         * the copy ends after an apostrophe (047B), which the work part reads as the end */",
                f"        const uint16_t at = mon_nd100_list_word(c, (uint16_t)(list + {int(p['index'])}u));",
                f"        const uint32_t lim = {lim};",
                f"        uint32_t i = 0;",
                f"        while (i < lim) {{",
                f"            const uint16_t word = mon_nd100_list_word(c, (uint16_t)(at + (i >> 1)));",
                f"            const uint8_t ch = (uint8_t)((i & 1u) ? word : (word >> 8));",
                f"            a->{n}[i++] = ch;",
                f"            if (ch == 047u) break;",
                f"        }}",
                f"        a->{n}_len = i;",
                f"    }}",
            ]
    return lines


def nd100_out_buffers(part, w):
    """Output buffers at a word address in a register (loc reg_addr, kind buffer, io O, when
    success): the bytes of the struct go out as words, left byte first."""
    out = []
    # every output goes through mon_nd100_put_word (write_list_word): after MON 33B SINTRAN writes them behind page
    # table 2 (nd-lang probes M2SGU, M2IC, M2WB on lane 2; ndmonlib BUGS M183)
    for p in part["params"]:
        if p["loc"] == "list" and p["kind"] == "int_array" and p.get("io") == "O":
            # integers, one 16-bit word each, at the address in list entry index (113B: the seven
            # clock words); read before any result register is written, as the list register
            # may also carry a result
            need(p.get("when") == "success", w, f"nd100 {p['name']}: an output array needs when: success")
            n, cnt, lr = p["name"], int(p["count"]), REGS[part["list_reg"]]
            out += [
                f"        {{   /* {n}: {cnt} words at the address in list entry {int(p['index'])} */",
                f"            const uint16_t at = mon_nd100_list_word(c, (uint16_t)(c->{lr} + {int(p['index'])}u));",
                f"            for (uint32_t k = 0; k < {cnt}u; k++) mon_nd100_put_word(c, (uint16_t)(at + k), (uint16_t)a->{n}[k]);",
                f"        }}",
            ]
            continue
        if p["loc"] == "reg_addr" and p.get("kind") == "text" and p.get("io") == "O":
            # an output text (256B: the full file name at A): the work part's bytes, its _len of
            # them, written one at a time, left byte first; the other byte of the last word keeps
            # what it held (nd-lang probe MONFF: the byte after the apostrophe kept 377B)
            need(p.get("when") == "success", w, f"nd100 {p['name']}: an output text needs when: success")
            n, r = p["name"], REGS[p["regs"][0]]
            out += [
                f"        for (uint32_t k = 0; k < a->{n}_len && k < sizeof a->{n}; k++) {{   /* {n}: bytes at {p['regs'][0]}, left byte first */",
                f"            const uint16_t at = (uint16_t)(c->{r} + (k >> 1));",
                f"            const uint16_t old = mon_nd100_list_word(c, at);",
                f"            mon_nd100_put_word(c, at, (k & 1u) ? (uint16_t)((old & 0177400u) | a->{n}[k])",
                f"                                               : (uint16_t)((old & 0377u) | ((uint16_t)a->{n}[k] << 8)));",
                f"        }}",
            ]
            continue
        if p["loc"] != "reg_addr" or p.get("kind") != "buffer" or p.get("io") not in ("O", "IO"):
            continue   # an input (3B's table, a text) is read by the fetch, not written back
        need(p.get("when") == "success", w, f"nd100 {p['name']}: an output buffer needs when: success")
        n, r = p["name"], REGS[p["regs"][0]]
        out += [
            f"        for (uint32_t k = 0; k + 1u < a->{n}_len; k += 2u)   /* {n}: words at {p['regs'][0]}, left byte first */",
            f"            mon_nd100_put_word(c, (uint16_t)(c->{r} + (k >> 1)), (uint16_t)((a->{n}[k] << 8) | a->{n}[k + 1u]));",
        ]
    return out


def nd100_result_sets(part, w):
    """Results into registers: `reg: A` takes the low 16 bits; `regs: [A, D]` a 32-bit value as
    a double word, high half in the first register (MAC STD stores A, then D: 11B)."""
    sets = []
    for res in part.get("result") or []:
        n = res["name"]
        if "regs" in res:
            rr = res["regs"]
            need(len(rr) == 2 and all(r in REGS for r in rr), w, f"nd100 result {res}: regs takes two registers")
            sets.append(f"        c->{REGS[rr[0]]} = (uint16_t)(a->{n} >> 16);  /* {n}, high half */")
            sets.append(f"        c->{REGS[rr[1]]} = (uint16_t)a->{n};          /* {n}, low half */")
        else:
            need(res.get("reg") in REGS, w, f"nd100 result {res}: reg must be one of {list(REGS)}")
            sets.append(f"        c->{REGS[res['reg']]} = (uint16_t)a->{n};  /* {n} */")
    return sets


def nd100_text_after(part, w, form):
    """register_after: past_text on a loc reg_addr kind text parameter: on success the register
    holds the word after the one that holds the text's last byte read (the ending apostrophe),
    as SINTRAN III leaves X after 32B OutMessage (nd-lang tests/moncall M32 and probe MONQM:
    X + (bytes read + 1) / 2; the carved MSG worker adds the bytes it scanned, halved to words,
    to the saved X)."""
    out = []
    for p in part["params"]:
        if "register_after" not in p:
            continue
        where = f"{w} {p['name']}"
        need(p["register_after"] == "past_text", where, f"register_after {p['register_after']} is not known")
        need(p.get("loc") == "reg_addr" and p.get("kind") == "text", where,
             "register_after needs loc reg_addr kind text")
        need(form == "no_skip", where, "register_after is known only with return form no_skip")
        r = REGS[p["regs"][0]]
        out.append(f"        c->{r} = (uint16_t)(c->{r} + (a->{p['name']}_len + 1u) / 2u);"
                   f"   /* {p['regs'][0]}: the word after the one with the last byte read */")
    return out


def gen_return_nd100(call):
    part = call["calling"]["nd100"]
    ret = part["return"]
    w = call["where"]
    nd100_text_after(part, w, ret["form"])   # register_after with another form stops the generator
    if ret["form"] == "no_return":
        # the call does not come back (0B, 65B): the work part asks the front end to stop the
        # program. Parameters are fetched as usual (65B: the error number in A); a result would
        # have nowhere to go.
        need(not part.get("result"), w, "nd100 no_return with results")
        return ["    (void)ctx; (void)a; (void)r;",
                "    c->skip = 0;                           /* does not return: the work part stops the program */"]
    if ret["form"] == "no_skip":
        # back at P+1, measured (12B: probe MONP8); the registers as they were, except the ones
        # result: names (11B: the time in A and D, probe MONPA), and output words (113B), both
        # written on success. The call has no error return on the ND-100: an error code has
        # nowhere to go, and on an error nothing is written.
        sets = nd100_out_buffers(part, w) + nd100_result_sets(part, w) + nd100_text_after(part, w, "no_skip")
        if not sets:
            return ["    (void)ctx; (void)a; (void)r;",
                    "    c->skip = 0;                           /* P+1, the registers as they were */"]
        return ["    (void)ctx;",
                "    c->skip = 0;                           /* P+1 */",
                "    if (r == MON_SUCCESS) {",
                *sets,
                "    }"]
    if ret["form"] == "skip_kept":
        # success P+2, error P+1, no register written either way (205B: function 0 came back at
        # P+2 with no saved register changed, a function above 17B at P+1 with A D T X as loaded;
        # nd-lang round28-lane2-2026-12-13.md section 1, probe MONHC)
        need(not part.get("result"), w, "nd100 skip_kept with results")
        return ["    (void)ctx; (void)a;",
                "    c->skip = (r == MON_SUCCESS) ? 1 : 0;  /* success: P+2; error: P+1; registers kept */"]
    if ret["form"] == "skip_on_nonzero":
        # one result in its register, success or not; the skip says whether it is not 0 (312B)
        res = [x for x in (part.get("result") or []) if x["name"] == ret.get("result")]
        need(len(res) == 1 and res[0].get("reg") in REGS, w,
             "nd100 skip_on_nonzero: result: must name one result with a register")
        n, rr = res[0]["name"], REGS[res[0]["reg"]]
        return ["    (void)ctx; (void)r;",
                f"    c->{rr} = (uint16_t)a->{n};  /* {n}, whatever the answer */",
                f"    c->skip = (c->{rr} != 0u);     /* the skip return only when it is not 0 */"]
    if ret["form"] == "skip_on_ok":
        need(ret.get("error_reg") in REGS, w, "nd100 return skip_on_ok needs error_reg")
        r = REGS[ret["error_reg"]]
        # results: written to their registers on success only (the skip return); on an error the
        # code goes to error_reg and no result is written
        sets = nd100_out_buffers(part, w) + nd100_result_sets(part, w)
        # error_also: more registers that get the same code on an error, measured (257B: D)
        also = []
        for extra in ret.get("error_also") or []:
            need(extra in REGS and extra != ret["error_reg"], w,
                 "nd100 return error_also names a register other than error_reg")
            need(bool(ret.get("error_also_source")), w,
                 "nd100 return error_also needs error_also_source")
            also.append(f"        c->{REGS[extra]} = (uint16_t)ctx->error_code;  /* the code in {extra} too, measured */")
        # error_zero: {reg: D, codes: [255B]} - that register set to 0 on those error codes only, measured (257B)
        ez = ret.get("error_zero")
        if ez:
            need(ez.get("reg") in REGS and ez.get("reg") != ret["error_reg"] and ez.get("codes") and
                 bool(ret.get("error_zero_source")), w,
                 "nd100 return error_zero needs reg (not error_reg), codes and error_zero_source")
            conds = " || ".join(f"ctx->error_code == 0{int(str(k).rstrip('B'), 8):o}" for k in ez["codes"])
            also.append(f"        if ({conds}) c->{REGS[ez['reg']]} = 0u;  /* {ez['reg']} 0 on these codes, measured */")
        return ([] if sets else ["    (void)a;"]) + [
            "    if (r == MON_SUCCESS) {",
            "        c->skip = 1;                       /* success: P+2 */",
            *sets,
            "    } else {",
            f"        c->skip = 0;                       /* error: P+1, the code in {ret['error_reg']} */",
            f"        c->{r} = (uint16_t)ctx->error_code;",
            *also,
            "    }",
        ]
    if ret["form"] == "skip_by_work":
        # the work part says which return (60B N500M: functions 15B and 16B came back at P+2, 0B at
        # P+1, both with A and D written; nd-lang moncall-60b-104b-users-monb2-2026-12-14.md section 3).
        # skip: names a result with no register; the other results go to their registers on success.
        sk = ret.get("skip")
        res = [x for x in (part.get("result") or []) if x["name"] == sk]
        need(len(res) == 1 and "reg" not in res[0] and "regs" not in res[0], w,
             "nd100 skip_by_work: skip: must name one result with no register")
        others = dict(part)
        others["result"] = [x for x in part["result"] if x["name"] != sk]
        sets = nd100_result_sets(others, w)
        return ["    (void)ctx;",
                "    if (r == MON_SUCCESS) {",
                f"        c->skip = a->{sk} != 0u ? 1 : 0;   /* the work part says which return */",
                *sets,
                "    } else {",
                "        c->skip = 0;                       /* error: P+1, the registers as they were */",
                "    }"]
    if ret["form"] == "code_or_zero":
        # back at P+1 always; error_reg gets 0 on success and the error code on an error (117B:
        # probe MONPK, A 0 after a read, 132B for a file not open; the other registers as loaded)
        need(ret.get("error_reg") in REGS, w, "nd100 return code_or_zero needs error_reg")
        # the output words before error_reg is set: their list address may be in it (57B: A)
        outs, res = nd100_out_buffers(part, w), nd100_result_sets(part, w)
        return ([] if outs or res else ["    (void)a;"]) + [
            "    c->skip = 0;                           /* P+1, success or not */",
            "    if (r == MON_SUCCESS) {",
            *outs,
            f"        c->{REGS[ret['error_reg']]} = 0u;                  /* success: 0 in {ret['error_reg']} */",
            *res,
            "    } else {",
            f"        c->{REGS[ret['error_reg']]} = (uint16_t)ctx->error_code;   /* the code in {ret['error_reg']} */",
            "    }",
        ]
    if ret["form"] == "none":
        st = ret.get("status_reg")
        need(st in REGS, w, "nd100 return none needs status_reg")
        res = [x for x in (part.get("result") or []) if x["reg"] == st]
        es = ret.get("error_status")
        if not res and es is not None:
            # no result: status_reg is only the call's status, 0 on success and error_status on
            # an error, both measured (36B, 307B: nd-lang tests/moncall M36 and M307 give A 0
            # for device 1 and 177777B for the devices refused)
            need(re.fullmatch(r"[0-7]+", str(es)) is not None, w, f"nd100 error_status {es} is not octal")
            return [
                "    (void)ctx; (void)a;",
                "    c->skip = 0;                           /* no skip return for this call */",
                f"    c->{REGS[st]} = (r == MON_SUCCESS) ? 0u : (uint16_t)0{es}u;"
                "  /* 0 on success, error_status on an error: both measured */",
            ]
        need(len(res) == 1, w, f"nd100 return none: one result in {st} needed")
        if es is not None:
            # error_status: the value SINTRAN III gives in status_reg when the call fails
            # (measured; the YAML cites the evidence), an octal string such as '140002'
            need(re.fullmatch(r"[0-7]+", str(es)) is not None, w, f"nd100 error_status {es} is not octal")
            return [
                "    (void)ctx;",
                "    c->skip = 0;                           /* no skip return for this call */",
                f"    c->{REGS[st]} = (r == MON_SUCCESS) ? (uint16_t)a->{res[0]['name']}"
                f" : (uint16_t)0{es}u;  /* on an error: error_status, measured */",
            ]
        return [
            "    (void)ctx; (void)r;",
            "    c->skip = 0;                           /* no skip return for this call */",
            f"    c->{REGS[st]} = (uint16_t)a->{res[0]['name']};",
        ]
    raise GenError(f"{w}: nd100 return form {ret['form']} is not known to the generator")


def gen_fetch_nd500(call):
    part = call["calling"]["nd500"]
    w = call["where"]
    # (void): a call whose parameters are all outputs (11B, 113B) reads nothing here
    lines = ["    (void)ctx; (void)a;"] if int(part["min_args"]) == 0 else ["    (void)a;",
        f"    if (ctx->arg_count < {int(part['min_args'])}u) {{",
        f"        mon_log(MON_LOG_WARN, \"MON {call['octal']}: missing parameters (need {int(part['min_args'])}, got %u)\", ctx->arg_count);",
        "        return MON_ERR_MISSING_PARAMETER;  /* 157B, as the hand-written handlers give it */",
        "    }",
    ]
    for p in part["params"]:
        n, kind, i = p["name"], p["kind"], int(p["index"])
        need(p["pass"] == "address", w, f"nd500 {n}: pass {p['pass']} is not known to the generator")
        if p.get("io") == "O":
            continue
        guard = f"if (ctx->arg_count > {i}u) " if p.get("optional") else ""
        if kind == "int32":
            lines.append(f"    {guard}a->{n} = mon_call_ring_value({i}u, ctx->read_word(ctx->cpu, ctx->arg_addresses[{i}]));")
        elif kind == "descriptor":
            mx = int(p["bytes"])
            lines += [
                f"    {{   /* {n}: [count:4][address:4]; min(count, {mx}) bytes; the copy ends after a 0 byte */",
                f"        const uint32_t desc = ctx->arg_addresses[{i}];",
                f"        const uint32_t count = ctx->read_word(ctx->cpu, desc);",
                f"        const uint32_t at = ctx->read_word(ctx->cpu, desc + 4u);",
                f"        const uint32_t lim = count < {mx}u ? count : {mx}u;",
                f"        uint32_t k = 0;",
                f"        while (k < lim) {{",
                f"            const uint8_t ch = ctx->read_byte(ctx->cpu, at + k);",
                f"            a->{n}[k++] = ch;",
                f"            if (ch == 0u) break;",
                f"        }}",
                f"        a->{n}_len = k;",
                f"    }}",
            ]
        elif kind == "text_descriptor_or_raw":
            pass  # after the count, below
        elif kind == "buffer":
            # an input buffer (no io: O): bytes: bytes from the argument's address, byte by byte
            mx = int(p["bytes"])
            lines += [
                f"    {guard}{{   /* {n}: {mx} bytes from the address of the argument */",
                f"        for (uint32_t k = 0; k < {mx}u; k++) a->{n}[k] = ctx->read_byte(ctx->cpu, ctx->arg_addresses[{i}] + k);",
                f"        a->{n}_len = {mx}u;",
                f"    }}",
            ]
        else:
            raise GenError(f"{w}: nd500 {n}: kind {kind} is not known to the generator")
    for p in part["params"]:
        if p["kind"] != "text_descriptor_or_raw":
            continue
        n, i, mx, cnt = p["name"], int(p["index"]), int(p["bytes"]), p["count"]
        cp = [q for q in part["params"] if q["name"] == cnt]
        need(len(cp) == 1, w, f"nd500 {n}: count {cnt} is not a parameter")
        ci = int(cp[0]["index"])
        lines += [
            f"    {{   /* {n}: {i + 1} CALLG arguments = a [count:4][address:4] descriptor; more = the text",
            f"         * itself, bounded by {cnt}; at most {mx} bytes; the copy ends after an apostrophe */",
            f"        uint32_t lim = {mx}u;",
            f"        uint32_t at = ctx->arg_addresses[{i}];",
            f"        if (ctx->arg_count > {ci}u && a->{cnt} < lim) lim = a->{cnt};",
            f"        if (ctx->arg_count == {i + 1}u) {{",
            f"            uint32_t count = 0, base = 0;",
            f"            for (int k = 0; k < 4; k++) count = (count << 8) | ctx->read_byte(ctx->cpu, at + (uint32_t)k);",
            f"            for (int k = 0; k < 4; k++) base = (base << 8) | ctx->read_byte(ctx->cpu, at + 4u + (uint32_t)k);",
            f"            at = base;",
            f"            if (count < lim) lim = count;",
            f"        }}",
            f"        uint32_t k = 0;",
            f"        while (k < lim) {{",
            f"            const uint8_t ch = ctx->read_byte(ctx->cpu, at + k);",
            f"            a->{n}[k++] = ch;",
            f"            if (ch == 047u) break;",
            f"        }}",
            f"        a->{n}_len = k;",
            f"    }}",
        ]
    lines.append("    return 0;")
    return lines


def gen_return_nd500(call):
    part = call["calling"]["nd500"]
    w = call["where"]
    need(part["return"]["form"] == "k_flag", w, "nd500 return form other than k_flag")
    lines = ["    (void)ctx; (void)a; (void)r;",
             "    /* K and the error code are set by mon_set_error / mon_set_success in the work part */"]
    for p in part["params"]:
        if p.get("io") in ("O", "IO"):   # IO: read by the fetch, written back here
            i = int(p["index"])
            need(p.get("when") in (None, "success"), w, f"nd500 {p['name']}: when {p.get('when')}")
            ok = "r == MON_SUCCESS && " if p.get("when") == "success" else ""
            if p["kind"] == "int32":
                lines.append(f"    if ({ok}ctx->arg_count > {i}u) ctx->write_word(ctx->cpu, ctx->arg_addresses[{i}], a->{p['name']});")
            elif p["kind"] == "int_array":
                lines += [f"    if ({ok}ctx->arg_count > {i}u)   /* {p['name']}: {int(p['count'])} 32-bit words from the address of the argument */",
                          f"        for (uint32_t k = 0; k < {int(p['count'])}u; k++) ctx->write_word(ctx->cpu, ctx->arg_addresses[{i}] + 4u * k, a->{p['name']}[k]);"]
            elif p["kind"] == "text" and p.get("out") == "descriptor_or_raw":
                # out: descriptor_or_raw - the text goes where mon_text_out_address points: the
                # address in a [count:4][address:4] descriptor, or the argument itself (214B:
                # ADA-COMPILER-A00 passes a descriptor, MON-CALL-LIB the buffer)
                lines += [f"    if ({ok}ctx->arg_count > {i}u) {{   /* {p['name']}: a descriptor's address or the argument's */",
                          f"        const uint32_t at = mon_text_out_address(ctx, {i});",
                          f"        for (uint32_t k = 0; k < a->{p['name']}_len; k++) ctx->write_byte(ctx->cpu, at + k, a->{p['name']}[k]);",
                          f"    }}"]
            elif p["kind"] == "buffer":
                lines += [f"    if ({ok}ctx->arg_count > {i}u)   /* {p['name']}: bytes from the address of the argument */",
                          f"        for (uint32_t k = 0; k < a->{p['name']}_len; k++) ctx->write_byte(ctx->cpu, ctx->arg_addresses[{i}] + k, a->{p['name']}[k]);"]
            else:
                raise GenError(f"{w}: nd500 {p['name']}: io O with kind {p['kind']} is not known to the generator")
    for res in part.get("result") or []:
        need(res["reg"] == "W1" and res.get("when") == "success", w, f"nd500 result {res}")
        lines.append(f"    if (r == MON_SUCCESS && ctx->set_i1) ctx->set_i1(ctx->cpu, a->{res['name']});")
    emap = part["return"].get("error_map") or []
    if emap:
        # error_map: a code of the work part that this CPU gets as another code (measured, cited
        # in the YAML). A switch on constants; nothing is searched at run time.
        lines += ["    if (r != MON_SUCCESS) {", "        switch (ctx->error_code) {"]
        for e in emap:
            need(re.fullmatch(r"[0-7]+", str(e["work"])) and re.fullmatch(r"[0-7]+", str(e["code"])), w,
                 f"nd500 error_map {e}")
            lines.append(f"        case 0{e['work']}: mon_set_error(ctx, 0{e['code']}); break;   /* {e['work']}B -> {e['code']}B */")
        lines += ["        default: break;", "        }", "    }"]
    return lines


HANDLERS = os.path.join(REPO, "src", "handlers")


def has_work_part(tag, name):
    """True when src/handlers defines mon_work_<tag>_<name>: the handler has been moved to the
    fetch / work / return split. A calling block for a call whose handler has not moved yet is
    data only; generating its entries would name a work function that does not exist."""
    pat = re.compile(rf"^MonResult\s+mon_work_{re.escape(tag)}_{re.escape(name)}\s*\(", re.M)
    for path in glob.glob(os.path.join(HANDLERS, f"mon_{tag}_*.c")):
        if pat.search(open(path, encoding="utf-8").read()):
            return True
    return False


ND100_WAITING = []   # call numbers with a calling.nd100 block whose handler has no work part


def load_calls():
    calls = []
    waiting = []
    for path in sorted(glob.glob(os.path.join(CALLS, "*.yaml"))):
        data = yaml.safe_load(open(path, encoding="utf-8"))
        if not isinstance(data, dict) or "calling" not in data:
            continue
        octal = str(data["octal"])
        m = re.fullmatch(r"([0-7]+)B", octal)
        need(m, path, f"octal {octal}")
        if not has_work_part(m.group(1) + "B", data["name"]):
            waiting.append(octal)
            nd100_part = data["calling"].get("nd100") or {}
            if nd100_part.get("available"):
                # an ND-100 form in the YAML and no work part: the stop says so (mon_nd100_no_form)
                ND100_WAITING.append(int(m.group(1), 8))
            continue
        calls.append({"where": os.path.relpath(path, REPO), "octal": octal, "num": int(m.group(1), 8),
                      "tag": m.group(1) + "B", "name": data["name"], "calling": data["calling"]})
    calls.sort(key=lambda c: c["num"])
    if waiting:
        print("calling blocks not generated (handler not moved to a work part yet): " + " ".join(waiting))
    return calls


def scalar_inits(call):
    """Every field set before the fetch, so a field one CPU does not pass is 0, never stale."""
    out = []
    for d in field_decls(call):
        for m in re.finditer(r"uint32_t (\w+);", d):
            out.append(f"    a.{m.group(1)} = 0;")
    return out


# The fields that name a file or device by number. An ND-500 program's number is turned into the slot once, at the
# ND-500 entry (mon_file_number_nd500, docs/FILE-NUMBER-SPACES.md). Not for the opens: their FileNo is the number the
# program asks for (50B OpenFile, 220B DirectOpen, 235B OpenScratchFile).
FILE_NUMBER_FIELDS = ("FileNumber", "FileNo", "DeviceNumber")
OPENS = (0o50, 0o220, 0o235)


def nd500_file_number_converts(call):
    if int(call["num"]) in OPENS:
        return []
    out = []
    for d in field_decls(call):
        for m in re.finditer(r"uint32_t (\w+);", d):
            if m.group(1) in FILE_NUMBER_FIELDS:
                out.append(f"    a.{m.group(1)} = (uint32_t)mon_file_number_nd500((int)a.{m.group(1)});"
                           "   /* once, to the slot (docs/FILE-NUMBER-SPACES.md) */")
    return out


def generate(calls):
    h = [
        "/* GENERATED by tools/gen_mon_calling.py from the calling: blocks of the YAML files in metadata/calls.",
        " * Do not edit; change the YAML (in NDInsight, then tools/import_mon_calls.py) and run the",
        " * generator again. See mon_calling.h for the three parts of a call. */",
        "#ifndef MON_CALLING_GEN_H",
        "#define MON_CALLING_GEN_H",
        "",
        "#include \"mon.h\"",
        "#include \"mon_dump.h\"",
        "#include \"mon_errors.h\"",
        "#include \"mon_calling.h\"",
        "#include \"mon_file_table.h\"   /* mon_file_number_nd500 */",
        "",
    ]
    c = [
        "/* GENERATED by tools/gen_mon_calling.py - the entries by call number. Do not edit. */",
        "#include \"mon_calling_gen.h\"",
        "",
    ]
    nd100, nd500, nd100_names = {}, {}, {}
    for call in calls:
        t, nm = call["tag"], call["name"]
        S = f"MonArgs_{t}"
        h.append(f"/* ---- MON {t} {nm} ({call['where']}) " + "-" * max(4, 60 - len(t) - len(nm)) + " */")
        h.append(f"typedef struct {S} {{")
        for d in field_decls(call):
            h.append(f"    {d}")
        h.append(f"}} {S};")
        h.append(f"MonResult mon_work_{t}_{nm}(MonContext *ctx, {S} *a);")
        h.append("")
        if call["calling"].get("nd100", {}).get("available"):
            h.append(f"static inline int mon_fetch_nd100_{t}(MonNd100 *c, {S} *a)")
            h.append("{")
            h += gen_fetch_nd100(call, S)
            h.append("    return 0;")
            h.append("}")
            h.append(f"static inline void mon_return_nd100_{t}(MonContext *ctx, MonNd100 *c, const {S} *a, MonResult r)")
            h.append("{")
            h += gen_return_nd100(call)
            h.append("}")
            h.append(f"static inline MonResult mon_nd100_{t}(MonContext *ctx, MonNd100 *c)")
            h.append("{")
            h.append(f"    {S} a;")
            h += scalar_inits(call)
            # a fetch that returns a code (range: on a parameter) ends the call there, with that code
            h.append(f"    const int e = mon_fetch_nd100_{t}(c, &a);")
            h.append("    if (e != 0) {")
            h.append("        mon_set_error(ctx, e);")
            h.append(f"        mon_return_nd100_{t}(ctx, c, &a, MON_ERROR);")
            h.append("        return MON_ERROR;")
            h.append("    }")
            h.append(f"    const MonResult r = mon_work_{t}_{nm}(ctx, &a);")
            # a wait (1B with nothing typed) is not committed: nothing is written back, and the
            # front end makes the call again when input has come (mon_types.h wait_requested)
            h.append("    if (ctx->wait_requested) return r;   /* not committed: made again after the wait */")
            h.append(f"    mon_return_nd100_{t}(ctx, c, &a, r);")
            h.append("    return r;")
            h.append("}")
            nd100[call["num"]] = f"mon_nd100_{t}"
            nd100_names[call["num"]] = nm
        if call["calling"].get("nd500", {}).get("available"):
            h.append(f"static inline int mon_fetch_nd500_{t}(MonContext *ctx, {S} *a)")
            h.append("{")
            h += gen_fetch_nd500(call)
            h.append("}")
            h.append(f"static inline void mon_return_nd500_{t}(MonContext *ctx, const {S} *a, MonResult r)")
            h.append("{")
            h += gen_return_nd500(call)
            h.append("}")
            h.append(f"static inline MonResult mon_nd500_{t}(MonContext *ctx)")
            h.append("{")
            h.append(f"    {S} a;")
            h += scalar_inits(call)
            h.append(f"    const int e = mon_fetch_nd500_{t}(ctx, &a);")
            h.append("    if (e != 0) {")
            h.append("        mon_set_error(ctx, e);")
            h.append("        return MON_ERROR;")
            h.append("    }")
            h += nd500_file_number_converts(call)
            h.append(f"    const MonResult r = mon_work_{t}_{nm}(ctx, &a);")
            h.append("    if (ctx->wait_requested) return r;   /* not committed: made again after the wait */")
            h.append(f"    mon_return_nd500_{t}(ctx, &a, r);")
            h.append("    return r;")
            h.append("}")
            nd500[call["num"]] = f"mon_nd500_{t}"
        h.append("")
    h.append("#endif /* MON_CALLING_GEN_H */")

    need(all(n < 256 for n in nd100), "nd100", "a call above 377B has an ND-100 form")
    for arr, name, size, typ, entries in (("nd100", "mon_nd100_calls", "MON_ND100_CALLS", "MonNd100Entry", nd100),
                                          ("nd500", "mon_nd500_calls", "MON_ND500_CALLS", "MonNd500Entry", nd500)):
        c.append(f"{typ} const {name}[{size}] = {{")
        for n in sorted(entries):
            c.append(f"    [0{n:o}] = {entries[n]},")
        c.append("};")
        c.append("")
    # the YAML name of each ND-100 entry: the call log names a call the registry does not hold
    # (205B Debug, kept out of the registry on purpose, has no ND-500 form)
    c.append("const char *const mon_nd100_call_names[MON_ND100_CALLS] = {")
    for n in sorted(nd100_names):
        c.append(f'    [0{n:o}] = "{nd100_names[n]}",')
    c.append("};")
    c.append("")
    # calls whose YAML has an ND-100 form but whose handler has no work part yet: the stop text
    # names that reason instead of a missing block (mon_nd100_no_form; sintranx BUGS S44)
    need(all(n < 256 for n in ND100_WAITING), "nd100", "a call above 377B has an ND-100 form")
    c.append("const unsigned char mon_nd100_form_waiting[MON_ND100_CALLS] = {")
    for n in sorted(ND100_WAITING):
        c.append(f"    [0{n:o}] = 1,")
    c.append("};")
    c.append("")
    return "\n".join(h) + "\n", "\n".join(c)


def main():
    check = "--check" in sys.argv[1:]
    try:
        hdr, src = generate(load_calls())
    except GenError as e:
        print(f"gen_mon_calling: {e}", file=sys.stderr)
        return 2
    if check:
        same = all(os.path.exists(p) and open(p).read() == t for p, t in ((OUT_H, hdr), (OUT_C, src)))
        print("generated files are up to date" if same else "generated files DIFFER - run tools/gen_mon_calling.py")
        return 0 if same else 1
    open(OUT_H, "w").write(hdr)
    open(OUT_C, "w").write(src)
    print(f"wrote {os.path.relpath(OUT_H, REPO)} and {os.path.relpath(OUT_C, REPO)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
