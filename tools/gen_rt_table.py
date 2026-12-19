#!/usr/bin/env python3
"""
gen_rt_table.py - write SINTRAN III's RT description table, as the L07 carve has it, as C.

Owner decision 2026-12-19 (nd-lang docs/sintran-guide-vs-sintranx-2026-12-19.md section 2a): one RT
description table laid out as SINTRAN's, every system RT program at its real address with the words of
the carved image.

Reads, in $NDINSIGHT_DIR/tools/sintran-segment-carver/versions/L-VSX-500/segments/:
  044-S3IDPIT.bin  (load 004000B) the RT descriptions. The cell RTSTA 004020B holds 012071B (DUMMY),
                   RTEND 004323B holds 031041B; a description is 26B words, so 348 places. A program's
                   number is its place: (address - RTSTA) / 26B.
  010-S3RTFIL.bin  the RT file: 16-byte records, words 0-2 the name (48 bits of SIXBIT, as ndfs-c
                   ndfs_sintran_decode_packed_name), low byte of word 5 = 27B for an RT program, word 6 its
                   RT description, word 7 its start address. The records the system was generated with come
                   first; after a gap (the first step between two records of more than 16 bytes) come the
                   programs the RT LOADER added on that pack. Measured: the carved pack and the lane-2 pack
                   name the same 106 programs before the gap and differ only after it (XFTRAD, FSART on the
                   one; DMASRV, DMAFR, DMATO on the other), and their 044-S3IDPIT records differ only in
                   those places and in COSPO's word 11B.

A place with words that the RT file does not name (the background programs past BAK34, which the RT
file of neither pack lists) takes its name from the L07 symbol list of the RT descriptions
($NDINSIGHT_DIR/SINTRAN/NPL-SOURCE/SYMBOLS/L07/SYMBOL-2-LIST.SYMB.TXT; names
there are cut to 5 characters, and not always as a prefix: RWRT10 is RWR10). Where the RT file names a
place, its name is used.

Writes src/support/mon_rt_table_gen.c: mon_rt_table[] - each place's 26B words as carved and the name of
a generated program, NULL for a place with none. The RT LOADER's places of the carved pack are written
as zero words: they are free in our table (the RT LOADER of ndmonlib puts its own programs there).

Checks, else exit 1: each named record's word 10B equals the RT file's start address; every place with a
nonzero word is named or is an RT LOADER place.

  --check   write nothing; exit 1 when the checked-in file differs from what would be written.
Without NDINSIGHT_DIR (or with a segment missing) the tool exits 2: not run.
"""
import hashlib
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_C = os.path.join(ROOT, 'src', 'support', 'mon_rt_table_gen.c')
SEGS = 'tools/sintran-segment-carver/versions/L-VSX-500/segments/'
DPIT, RTFIL = '044-S3IDPIT.bin', '010-S3RTFIL.bin'
DPIT_BASE = 0o4000
RTSTA_CELL, RTEND_CELL = 0o4020, 0o4323
WORDS = 0o26


def load(name):
    nd = os.environ.get('NDINSIGHT_DIR')
    if not nd:
        print('NOT RUN: NDINSIGHT_DIR is not set', file=sys.stderr)
        sys.exit(2)
    path = os.path.join(nd, SEGS, name)
    if not os.path.isfile(path):
        print('NOT RUN: %s not found' % path, file=sys.stderr)
        sys.exit(2)
    return open(path, 'rb').read()


# SYMBOL-2-LIST holds the RT descriptions (BAK01=023337 at line 175); SYMBOL-1-LIST is the code and the
# resident data, whose values collide with RT addresses (GETOL=026677 is BAK81's place), so it is not used.
SYMS = ['SINTRAN/NPL-SOURCE/SYMBOLS/L07/SYMBOL-2-LIST.SYMB.TXT']


def load_symbols():
    nd = os.environ.get('NDINSIGHT_DIR')
    by_value, texts = {}, []
    for rel in SYMS:
        path = os.path.join(nd, rel)
        if not os.path.isfile(path):
            print('NOT RUN: %s not found' % path, file=sys.stderr)
            sys.exit(2)
        data = open(path, 'rb').read()
        texts.append(data)
        for line in data.decode('ascii', 'replace').splitlines():
            if '=' not in line:
                continue
            name, value = line.strip().split('=', 1)
            try:
                v = int(value.strip(), 8)
            except ValueError:
                continue
            by_value.setdefault(v, []).append(name.strip())
    return by_value, texts


def sixbit(w0, w1, w2):
    n = (w0 << 32) | (w1 << 16) | w2
    s = ''
    while n:
        c = n & 0o77
        n >>= 6
        if 1 <= c <= 26:
            s = chr(ord('A') + c - 1) + s
        elif 0x30 <= c <= 0x39:
            s = chr(c) + s
        else:
            return None
    return s or None


def fail(text):
    print('gen_rt_table: ' + text, file=sys.stderr)
    sys.exit(1)


def main():
    dpit, rtfil = load(DPIT), load(RTFIL)
    symbols, symbol_texts = load_symbols()

    def dw(a):
        return struct.unpack('>H', dpit[(a - DPIT_BASE) * 2:(a - DPIT_BASE) * 2 + 2])[0]

    def rw(o):
        return struct.unpack('>H', rtfil[o:o + 2])[0]

    rtsta, rtend = dw(RTSTA_CELL), dw(RTEND_CELL)
    if rtsta != 0o12071 or rtend != 0o31041 or (rtend - rtsta) % WORDS:
        fail('RTSTA/RTEND are %06o/%06o, not 012071/031041' % (rtsta, rtend))
    places = (rtend - rtsta) // WORDS

    # The RT file's RT program records, in file order
    recs = []
    for o in range(0, len(rtfil) - 15, 2):
        a = rw(o + 12)
        if (rw(o + 10) & 0o377) != 0o27 or not (rtsta <= a < rtend) or (a - rtsta) % WORDS:
            continue
        name = sixbit(rw(o), rw(o + 2), rw(o + 4))
        if name:
            recs.append((o, a, name, rw(o + 14)))
    gap = len(recs)
    for i in range(1, len(recs)):
        if recs[i][0] - recs[i - 1][0] > 16:
            gap = i
            break
    generated, loader = recs[:gap], recs[gap:]
    names = {}
    for o, a, name, start in generated:
        if a in names:
            fail('two names for %06o: %s and %s' % (a, names[a], name))
        names[a] = (name, start)
    loader_places = {a for o, a, name, start in loader}

    rows, from_symbols = [], []
    for n in range(places):
        a = rtsta + n * WORDS
        w = [dw(a + i) for i in range(WORDS)]
        name = None
        if a in loader_places:
            w = [0] * WORDS
        elif a in names:
            name, start = names[a]
            if w[0o10] != start:
                fail('%s %06o: word 10B %06o, the RT file says start %06o' % (name, a, w[0o10], start))
        elif any(w):
            sym = symbols.get(a, [])
            if len(sym) > 1 and rows and rows[-1][2]:
                # values of other kinds collide (TO12Q=026725 is BAK82's place): keep the one of the
                # previous place's family (BAK81, BAK82)
                sym = [x for x in sym if x[:3] == rows[-1][2][:3]]
            if len(sym) != 1:
                fail('place %06o has words, no name in the RT file and symbols %s' % (a, symbols.get(a, [])))
            name = sym[0]
            from_symbols.append((name, a))
        rows.append((n, a, name, w))

    h_dpit = hashlib.sha256(dpit).hexdigest()
    h_rtfil = hashlib.sha256(rtfil).hexdigest()
    h_syms = [hashlib.sha256(t).hexdigest() for t in symbol_texts]
    out = []
    out.append('/* Generated by tools/gen_rt_table.py from the L07 carve (NDInsight')
    out.append(' * tools/sintran-segment-carver/versions/L-VSX-500/segments/): %s sha256 %s,' % (DPIT, h_dpit))
    out.append(' * %s sha256 %s. Do not edit: run the tool again.' % (RTFIL, h_rtfil))
    out.append(' * Names past the RT file from the L07 SYMBOL-2-LIST (sha256 %s):' % h_syms[0])
    out.append(' * %d places, %s to %s.' % (len(from_symbols),
               from_symbols[0][0] if from_symbols else '-', from_symbols[-1][0] if from_symbols else '-'))
    out.append(' * %d places, %d named; the RT LOADER places of the carved pack left free:' % (places, len(names) + len(from_symbols)))
    out.append(' * %s. */' % ', '.join('%s %06oB' % (nm, a) for o, a, nm, s in loader))
    out.append('')
    out.append('#include "mon_rt_table.h"')
    out.append('')
    out.append('const MonRtTablePlace mon_rt_table[MON_RT_TABLE_PLACES] = {')
    for n, a, name, w in rows:
        nm = '"%s"' % name if name else 'NULL'
        words = ', '.join('0%o' % x if x else '0' for x in w)
        out.append('    {%s, {%s}},  /* %d: %06oB */' % (nm, words, n, a))
    out.append('};')
    text = '\n'.join(out) + '\n'

    if '--check' in sys.argv[1:]:
        old = open(OUT_C).read() if os.path.isfile(OUT_C) else ''
        if old != text:
            print('gen_rt_table: %s differs from the carve; run tools/gen_rt_table.py' % OUT_C, file=sys.stderr)
            sys.exit(1)
        sys.exit(0)
    with open(OUT_C, 'w') as f:
        f.write(text)
    print('wrote %s: %d places, %d named in the RT file, %d from the symbol lists, %d RT LOADER places left free'
          % (OUT_C, places, len(names), len(from_symbols), len(loader)))


if __name__ == '__main__':
    main()
