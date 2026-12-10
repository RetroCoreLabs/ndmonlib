#!/usr/bin/env python3
"""check_user_texts.py - no internal words in the texts users see.

Every C string literal under src/ that can reach a user's screen (a stop text given to
mon_request_halt, a command refusal, a "why" text a front end prints) must be plain words in the
call's and the case's own terms. This script reads every string literal in src/*.c and src/*.h,
outside comments, and fails when one holds a word that only this library's developers know:

  - a defect number (BUGS, BUGS.md, M95, S44), a probe name (G104, "probe ..."), the
    measurement lane ("lane 2"), "carve", the name of a document repository ("nd-lang");
  - the library's own names: "ndmonlib", "sintranx", "YAML", "calling.nd100", a C function
    or file name of the library (mon_..., anything.c).

Bug numbers and sources belong in a comment at the line (mon_request_halt logs that line).

Not checked, because they never reach a screen: the format of a log line (mon_log, fprintf,
printf, perror), the descriptions in the call registry (mon_register, mon_register_ex; they go
to the status pages), JSON keys of the dump format, file names given to #include, and names
compared against (strcmp and friends).

    check_user_texts.py [SRC_DIR]     exit 0: none found; 1: each one printed as FILE:LINE: TEXT

Run by ctest as user_texts.
"""
import os
import re
import sys

BS = chr(92)

BANNED = re.compile('|'.join([
    r'\bBUGS\b', r'\bYAML\b', r'calling\.nd100', r'\bmon_[a-z0-9_]+', r'\bnd-lang\b', r'\bprobe\b',
    r'\bG\d{2,4}[A-Z]?\b', r'\bM\d{1,3}\b', r'\bS\d{2}\b', r'\blane ?2\b', r'\bcarve\b',
    r'\bndmonlib\b', r'\bsintranx\b', r'\w\.[ch]\b',
]))

# Calls whose string arguments never reach a user's screen.
NOT_SHOWN = re.compile(r'^(mon_log\w*|MON_LOG\w*|fprintf|printf|perror|puts|mon_register|mon_register_ex|'
                       r'cJSON_\w+|json_text|strcmp|strcasecmp|strncmp|strncasecmp|strstr|getenv)$')


def blank_comments(s):
    """The text with comments and character literals blanked; string literals kept."""
    out = []
    i = 0
    n = len(s)
    while i < n:
        if s.startswith('/*', i):
            j = s.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r'[^\n]', ' ', s[i:j]))
            i = j
        elif s.startswith('//', i):
            j = s.find('\n', i)
            j = n if j < 0 else j
            out.append(' ' * (j - i))
            i = j
        elif s[i] in '"\'':
            q = s[i]
            j = i + 1
            while j < n and s[j] != q:
                j += 2 if s[j] == BS else 1
            lit = s[i:j + 1]
            out.append(lit if q == '"' else "'" + ' ' * (len(lit) - 2) + "'")
            i = j + 1
        else:
            out.append(s[i])
            i += 1
    return ''.join(out)


def enclosing_call(s, pos):
    """The name of the call whose argument list holds pos, or '' when there is none."""
    depth = 0
    k = pos
    while k > 0:
        k -= 1
        c = s[k]
        if c == ')':
            depth += 1
        elif c == '(':
            if depth == 0:
                m = re.search(r'([A-Za-z_]\w*)\s*$', s[:k])
                return m.group(1) if m else ''
            depth -= 1
        elif c in ';{}' and depth == 0:
            return ''
    return ''


def check(src_dir):
    found = 0
    for root, _, files in sorted(os.walk(src_dir)):
        for name in sorted(files):
            if not name.endswith(('.c', '.h')):
                continue
            path = os.path.join(root, name)
            with open(path, encoding='utf-8', errors='replace') as f:
                s = blank_comments(f.read())
            for m in re.finditer(r'"(?:[^"\\]|\\.)*"', s):
                line_start = s.rfind('\n', 0, m.start()) + 1
                if s[line_start:m.start()].lstrip().startswith('#'):
                    continue
                if not BANNED.search(m.group(0)):
                    continue
                if NOT_SHOWN.match(enclosing_call(s, m.start())):
                    continue
                line = s.count('\n', 0, m.start()) + 1
                print('%s:%d: %s' % (os.path.relpath(path, src_dir), line, m.group(0)))
                found += 1
    return found


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    src_dir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, '..', 'src')
    found = check(src_dir)
    if found:
        print('%d text(s) users can see hold internal words (see the header of this script)' % found)
        return 1
    print('user_texts: no internal words in the texts users can see')
    return 0


if __name__ == '__main__':
    sys.exit(main())
