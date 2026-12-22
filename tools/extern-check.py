#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""No new `extern` declarations in Scion's .c files: a function or variable another file defines is declared by that file's
header, which the user includes (docs/architecture.md, "Headers"). The ones there are now are listed in
tools/extern-check.allow, and the list only shrinks.

usage: tools/extern-check.py [--profile PROFILE] [--shrink] [--report]

  (none)     exit 1 when a source declares an `extern` the list does not have, or the list has one no source declares
  --shrink   rewrite tools/extern-check.allow without the entries no source declares any more (it never adds one)
  --report   also print the count of listed declarations per file, largest first

What is read:
  fork     the lines the profile's fork (tools/xnu-tree.py, default ios-27) adds to Apple's XNU, in .c, .cpp, .m and .mm files:
           Scion's kernel files whole and Scion's lines in Apple's files; Apple's own declarations are not counted. Apple's
           sources the fork carries as they are (HFS Plus, libpthread: APPLE_PORTS) are not read, nor is UniXNU's key store,
           kept close to its origin so that a later version can be taken (UPSTREAM; docs/ios27/KEYSTORE.md).
  tracked  this repository's drivers/ and socs/ sources.

A declaration is `extern` (or `extern "C"`) at file or block scope, named by the symbol it declares; one inside an
`extern "C" {` block is not seen. An entry is "fork:PATH SYMBOL" or "PATH SYMBOL", with a note after '#'. To take one off
the list, declare the symbol in its owner's header, include that header, delete the `extern`, and run --shrink.
"""
import argparse
import collections
import importlib.util
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
ALLOW = os.path.join(HERE, "extern-check.allow")
SOURCE = (".c", ".cpp", ".m", ".mm")
TRACKED = ("drivers", "socs")
UPSTREAM = ("iokit/Kernel/arm/NativeKeyStore",)
APPLE_PORTS = ("bsd/sweet_hfs/core/", "bsd/sweet_hfs/hfs_encodings/", "bsd/pthread/sweet_libpthread/")
EXTERN = re.compile(r'^\s*extern\s+(?:"C"\s*)?(?=[A-Za-z_])')      # not an extern "C" { block
NOISE = re.compile(r"\b(?:__attribute__|__asm__|__asm|asm|__printflike|__scanflike|__XNU_INTERNAL|__abortlike)\s*\(")
POINTER = re.compile(r"\(\s*\*+\s*(\w+)\s*\)")
OBJECT = re.compile(r"(\w+)\s*(?:\[[^\]]*\]\s*)*(?:=|;|,|$)")


def strip_balanced(text, m):
    """`text` without the call that `m` (a match ending at its '(') starts, parentheses balanced."""
    depth, i = 1, m.end()
    while i < len(text) and depth:
        depth += {"(": 1, ")": -1}.get(text[i], 0)
        i += 1
    return text[:m.start()] + " " + text[i:]


def symbol(decl):
    """The name an extern declaration declares, or None."""
    text = re.sub(r"/\*.*?\*/|//[^\n]*", " ", decl)
    text = EXTERN.sub("", text, count=1)
    text = re.sub(r"\{[^{}]*\}", " ", text)               # extern struct tag { ... } name;
    m = NOISE.search(text)
    while m:
        text = strip_balanced(text, m)
        m = NOISE.search(text)
    text = text.split(";")[0] + ";"
    paren = text.find("(")
    if paren >= 0:
        m = POINTER.match(text, paren)
        if m:
            return m.group(1)                       # a pointer to a function: int (*name)(...)
        m = re.search(r"(\w+)\s*$", text[:paren])
        return m.group(1) if m else None            # a function: int name(...)
    m = OBJECT.search(text)
    return m.group(1) if m else None


def declarations(lines):
    """[(line index, symbol)] of the extern declarations in `lines` (a declaration may run over a few lines)."""
    out, comment = [], False
    for i, line in enumerate(lines):
        s = line.strip()
        if comment:
            comment = "*/" not in s
            continue
        if s.startswith("/*") and "*/" not in s:
            comment = True
            continue
        if not EXTERN.match(line) or s.endswith("{"):
            continue
        decl = line
        j = i
        while ";" not in re.sub(r"/\*.*?\*/|//[^\n]*", "", decl) and j + 1 < len(lines) and j - i < 8:
            j += 1
            decl += "\n" + lines[j]
        name = symbol(decl)
        if name:
            out.append((i, name))
    return out


def added_runs(diff_text):
    """{path: [[line, ...], ...]}: the runs of consecutive lines a `git diff -U0` adds, per file."""
    runs, path, run = collections.defaultdict(list), None, None
    for line in diff_text.split("\n"):
        if line.startswith("+++ "):
            p = line[4:].strip()
            path = p[2:] if p.startswith("b/") else None
            run = None
        elif line.startswith("@@"):
            run = None
        elif path and line.startswith("+"):
            if run is None:
                run = []
                runs[path].append(run)
            run.append(line[1:])
        else:
            run = None
    return runs


def fork_found(diff_text):
    """{("fork:" + path, symbol)} declared in the lines the fork adds."""
    found = set()
    for path, runs in added_runs(diff_text).items():
        if not path.endswith(SOURCE) or path.startswith(APPLE_PORTS + UPSTREAM):
            continue
        for run in runs:
            found.update(("fork:" + path, name) for _, name in declarations(run))
    return found


def tracked_found(root):
    out = subprocess.run(["git", "-C", root, "ls-files", "--", *TRACKED], capture_output=True, text=True, check=True).stdout
    found = set()
    for p in out.splitlines():
        if p.endswith(SOURCE):
            with open(os.path.join(root, p), errors="replace") as f:
                found.update((p, name) for _, name in declarations(f.read().split("\n")))
    return found


def read_allow(path):
    """{(path, symbol): line number} and the file's lines."""
    allow, lines = {}, open(path).read().split("\n") if os.path.exists(path) else []
    for n, line in enumerate(lines, 1):
        words = line.split("#", 1)[0].split()
        if not words:
            continue
        if len(words) != 2:
            raise SystemExit(f"{path}:{n}: expected 'PATH SYMBOL [# note]'")
        allow[tuple(words)] = n
    return allow, lines


def check(found, allow, allow_name="tools/extern-check.allow"):
    errors = []
    for path, name in sorted(found - set(allow)):
        where = path[5:] + " (in the fork)" if path.startswith("fork:") else path
        errors.append(f"{where}: `extern` {name}: declare it in the header of the file that defines it and include that "
                      f"header (docs/architecture.md, \"Headers\")")
    for key in sorted(set(allow) - found, key=lambda k: allow[k]):
        errors.append(f"{allow_name}:{allow[key]}: {key[0]} no longer declares {key[1]}: delete the entry "
                      f"(tools/extern-check.py --shrink)")
    return errors


def shrink(lines, allow, found):
    """The allow file's lines without the entries `found` no longer has."""
    gone = {n for key, n in allow.items() if key not in found}
    return [l for n, l in enumerate(lines, 1) if n not in gone], len(gone)


def fork_diff(profile):
    spec = importlib.util.spec_from_file_location("xnu_tree", os.path.join(HERE, "xnu-tree.py"))
    xt = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(xt)
    return xt.diff(profile)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--profile", default="ios-27")
    ap.add_argument("--shrink", action="store_true")
    ap.add_argument("--report", action="store_true")
    a = ap.parse_args()
    found = fork_found(fork_diff(a.profile)) | tracked_found(ROOT)
    allow, lines = read_allow(ALLOW)
    if a.shrink:
        kept, gone = shrink(lines, allow, found)
        with open(ALLOW, "w") as f:
            f.write("\n".join(kept))
        print(f"extern-check: {gone} entries deleted, {len(allow) - gone} left")
        return 0
    if a.report:
        for path, n in collections.Counter(p for p, _ in allow).most_common():
            print(f"{n:4d} {path}")
    errors = check(found, allow)
    for e in errors:
        print(e)
    fork = sum(1 for p, _ in allow if p.startswith("fork:"))
    print(f"extern-check: {len(allow)} listed ({fork} in the fork's kernel files, {len(allow) - fork} in drivers/ and socs/), "
          f"{len(errors)} problem(s)")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
