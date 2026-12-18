#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""tools/camera-seq/split-check.py OLD.c NEW.c|NEW.h...: a driver split into several files moved its code and changed none of it.

OLD is the file as it was (one translation unit); the NEWs are the files it became (and their headers). Checked:
  - every function of OLD is defined in exactly one NEW file, its text (with the comment above it) byte for byte the same,
    except that "static " may be gone from the definition (a function one file now gives another);
  - no NEW file defines a function OLD did not have, and each NEW file keeps OLD's order of its functions;
  - every #define of OLD is in exactly one NEW file, unchanged, and no NEW file has another;
  - the string literals (the log lines, the boot-args' and sysctls' names) are the same multiset.
Exit 1 and the first differences on a failure. Used for the S9's and the S9+'s camera drivers (drivers/camera/exynos/); the
S9's are also run by tools/camera-seq/compare.sh, the S9+'s cannot be (its setfiles are made at build time only).
"""
import re
import sys


def items(src):
    """Top-level items of a C file: (text, kind, name). Comments and blank lines before an item belong to it."""
    out, i, n, depth, start, line_start = [], 0, len(src), 0, 0, True
    code = False
    while i < n:
        c = src[i]
        if c == '\n':
            line_start = True
            i += 1
            continue
        if line_start and c in ' \t':
            i += 1
            continue
        if line_start and c == '#':
            k = src.find('\n', i)
            while k > 0 and src[k - 1] == '\\':
                k = src.find('\n', k + 1)
            k = n if k < 0 else k
            if depth == 0 and not code:
                out.append(src[start:k + 1])
                start = k + 1
            i = k
            continue
        line_start = False
        if src.startswith('/*', i):
            i = src.find('*/', i + 2) + 2
            continue
        if src.startswith('//', i):
            i = src.find('\n', i)
            continue
        if c in '"\'':
            i += 1
            while src[i] != c:
                i += 2 if src[i] == '\\' else 1
            i += 1
            code = True
            continue
        code = True
        end = None
        if c == '{':
            depth += 1
        elif c == '}':
            depth -= 1
            if depth == 0:
                eol = src.find('\n', i + 1)
                eol = n if eol < 0 else eol
                rest = src[i + 1:eol]
                if not ('{' in rest.split(';')[0] and ';' not in rest.split('{')[0]):
                    end = eol
        elif c == ';' and depth == 0:
            end = src.find('\n', i)
            end = n if end < 0 else end
        if end is not None:
            out.append(src[start:end + 1])
            start, i, line_start, code = end + 1, end + 1, True, False
            continue
        i += 1
    if start < n:
        out.append(src[start:])
    assert ''.join(out) == src
    return out


def bare(t):
    t = re.sub(r'/\*.*?\*/', ' ', t, flags=re.S)
    t = re.sub(r'//[^\n]*', ' ', t)
    return t.strip()


def function_name(t):
    b = bare(t)
    if '{' not in b or b.startswith('#'):
        return None
    head = re.sub(r'"(\\.|[^"\\])*"', '""', b.split('{', 1)[0]).strip()
    if '=' in head or re.match(r'(typedef\s+)?(static\s+)?(const\s+)?(struct|union|enum)\b[^()]*$', head):
        return None
    m = re.search(r'(\w+)\s*\((?:[^()]|\([^()]*\))*\)\s*(?:__\w+\s*(?:\([^()]*\))?\s*)*$', head) or \
        re.search(r'(\w+)\s+SYSCTL_HANDLER_ARGS$', head)
    return m.group(1) if m else None


def unstatic(t):
    """the definition with "static " (and "inline ") taken off its first line of code"""
    return re.sub(r'^((?:\s*(?:/\*.*?\*/|//[^\n]*))*\s*)static\s+(inline\s+)?', r'\1', t, count=1, flags=re.S)


def strings(src):
    s = re.sub(r'/\*.*?\*/|//[^\n]*', ' ', src, flags=re.S)
    s = re.sub(r'^\s*#\s*(include|if)\b[^\n]*', ' ', s, flags=re.M)
    return sorted(m.group(0) for m in re.finditer(r'"(\\.|[^"\\\n])*"', s))


def defines(src):
    out = []
    for t in items(src):
        b = bare(t)
        if b.startswith('#define') or re.match(r'#\s*define', b):
            out.append(re.sub(r'^((?:\s*(?:/\*.*?\*/|//[^\n]*))*\s*)', '', t, flags=re.S).rstrip())
    return out


def main(argv):
    old_src = open(argv[0]).read()
    news = {p: open(p).read() for p in argv[1:]}
    errors = []
    old_funcs = [(function_name(t), t) for t in items(old_src) if function_name(t)]
    old_order = [f for f, _ in old_funcs]
    old = dict(old_funcs)
    seen = {}
    for p, src in news.items():
        order = []
        for t in items(src):
            f = function_name(t)
            if not f:
                continue
            order.append(f)
            if f not in old:
                errors.append(f'{p}: {f}() is new')
                continue
            if f in seen:
                errors.append(f'{p}: {f}() is also in {seen[f]}')
            seen[f] = p
            if t != old[f] and t != unstatic(old[f]) and unstatic(t) != unstatic(old[f]):
                errors.append(f'{p}: {f}() differs from the old file\'s')
        if order != [f for f in old_order if f in order]:
            errors.append(f'{p}: its functions are not in the old file\'s order')
    for f in old_order:
        if f not in seen:
            errors.append(f'{f}() is in no new file')
    od = sorted(defines(old_src))
    nd = sorted(d for src in news.values() for d in defines(src) if not re.match(r'#define\s+\w+_SYM(_STR2?)?\(|#define\s+HAKIOS_\w+_INTERNAL_H\b|#define\s+HAKIOS_SOC_FIXED\b', d))
    if 'HAKIOS_SOC_FIXED' in old_src:
        od = [d for d in od if not d.startswith('#define HAKIOS_SOC_FIXED')]
    if od != nd:
        a, b = set(od), set(nd)
        errors.append(f'the #defines differ: only in the old file {sorted(a - b)[:5]}, only in the new ones {sorted(b - a)[:5]}'
                      if a != b else 'a #define is in more than one new file')
    os_, ns = strings(old_src), sorted(s for src in news.values() for s in strings(src) if not re.match(r'"hakios_\w+_"$', s))
    if os_ != ns:
        from collections import Counter
        d1, d2 = Counter(os_) - Counter(ns), Counter(ns) - Counter(os_)
        errors.append(f'the string literals differ: lost {list(d1)[:5]}, new {list(d2)[:5]}')
    for e in errors:
        print('split-check:', e)
    print(f'split-check: {argv[0]}: {len(old_order)} functions in {len(news)} files, '
          f'{len(od)} #defines, {len(os_)} strings: ' + ('FAILED' if errors else 'moved unchanged'))
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
