#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""No driver writes an Exynos GPIO (pin-controller) register itself: every change of a bank's CON, DAT, PUD or DRV goes
through "hakios.exynos_gpio.h" (drivers/soc/exynos/hakios.exynos_gpio.c), which holds the bank's lock around the read and
the write. A private read-modify-write loses another driver's change of the same register (docs/reference/exynos-gpio.md).

usage: tools/gpio-write-check.py [--profile PROFILE] [--no-fork] [--shrink] [--report] [FILE...]

  (none)     exit 1 when a source writes a GPIO register directly more often than tools/gpio-write-check.allow lets it
             (a file not listed: not at all), or the list allows more than a file has (lower it: the list only shrinks)
  --shrink   rewrite the list with what the sources have now where that is less; it never raises or adds an entry
  --report   print every direct write found, with its line
  FILE...    check only these files (nothing allowed, no fork): what the unit test and a quick look use

What is read: this repository's drivers/ and socs/ sources and, unless --no-fork, the files the profile's fork adds
(tools/xnu-tree.py), named "fork:PATH".

What counts as a direct write (per file, comments ignored):
  a GPIO mapping   a variable or field assigned from a mapping call (ml_io_map, map_word, hakios_physmap*, ...) of an
                   address whose name says pin controller (..GPIO.._PA, ..pins_pa), and any other name the file gives that
                   mapping (`gpio = peric0`); a function's parameter is one inside that function when the file calls it
                   with a GPIO mapping as its first argument (`pin_out(peric0 + GPG2, ...)` makes pin_out's `bank` one)
                   (a function named pin, pin_* or gpio_* takes a bank as its first parameter whoever calls it); a
                   `struct ... name = { ..., ..GPIO.._PA` block is one too
  a write          a call of a register-write function (wr, wr32, set_bits, clr_bits, rmw, ...) whose first argument
                   starts with a GPIO mapping, or an assignment through a pointer made from one (`*(volatile uint32_t *)x =`,
                   or `*dat =` after `volatile uint32_t *dat = (volatile uint32_t *)(bank + 4)`)
Reads are not counted. The file that implements the lock (hakios.exynos_gpio.c) is not read.
"""
import argparse
import importlib.util
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
ALLOW = os.path.join(HERE, "gpio-write-check.allow")
SOURCE = (".c", ".cpp", ".h")
TRACKED = ("drivers", "socs")
EXEMPT = ("hakios.exynos_gpio.c", "hakios.exynos_gpio_rmw.h")
ADDRESS = r"\w*(?:GPIO\w*_PA|pins_pa)\b"
MAPPER = r"(?:ml_io_map\w*|map_word|map_page|hakios_physmap\w*|io_map\w*)"
NAME = r"[A-Za-z_]\w*(?:(?:->|\.)\w+)*"
WRITERS = r"(?:wr|wr8|wr16|wr32|wrl|write32|writel|reg_write|mmio_write|set_bits|clr_bits|clear_bits|rmw|modify|update_bits)"
MAPPED = re.compile(r"(%s)\s*=\s*[^;]*?\b%s\s*\([^;]*?%s" % (NAME, MAPPER, ADDRESS))
BLOCK = re.compile(r"\bstruct\s+\w+\s+(\w+)\s*=\s*\{[^;{}]*?%s" % ADDRESS)       # struct block gpio = { "GPIO_AUD", ABOX_GPIO_PA, ...
HELPER = re.compile(r"^(?:pin|pins?_\w+|gpio_\w+)$")           # a pin helper by its name: its first parameter is a bank
ALIAS = re.compile(r"(%s)\s*=\s*[^;=]*?(%s)" % (NAME, NAME))
FUNCTION = re.compile(r"^(\w+)\s*\(([^;{}]*)\)\s*\{", re.M)      # a definition whose name starts its line (the tree's style)
PARAM = re.compile(r"(\w+)\s*(?:\[[^\]]*\])?\s*$")


def strip_comments(text):
    """`text` with comments and string contents blanked, line breaks kept."""
    def blank(m):
        return re.sub(r"[^\n]", " ", m.group(0))
    text = re.sub(r"/\*.*?\*/", blank, text, flags=re.S)
    text = re.sub(r"//[^\n]*", blank, text)
    return re.sub(r'"(?:\\.|[^"\\\n])*"', lambda m: '"' + " " * (len(m.group(0)) - 2) + '"', text)


def last(name):
    return re.split(r"->|\.", name)[-1]


def mappings(text):
    """The names (their last component) this file uses for a mapping of a GPIO block."""
    names = {last(m.group(1)) for m in MAPPED.finditer(text)} | {m.group(1) for m in BLOCK.finditer(text)}
    grew = True
    while grew:                                         # gpio = peric0; peric0 = peric0_va (a mapping handed over)
        grew = False
        for m in ALIAS.finditer(text):
            a, b = last(m.group(1)), last(m.group(2))
            if b in names and a not in names and re.match(r"%s\s*=\s*[^;=]*?\b%s\b\s*[;,?:)]" % (re.escape(m.group(1)), re.escape(m.group(2))), text[m.start():]):
                names.add(a)
                grew = True
    return names


def functions(text):
    """[(name, [parameter names], body start, body end)] of the definitions in `text`."""
    out = []
    for m in FUNCTION.finditer(text):
        depth, i = 1, m.end()
        while i < len(text) and depth:
            depth += {"{": 1, "}": -1}.get(text[i], 0)
            i += 1
        params = [p.group(1) for p in (PARAM.search(a.strip()) for a in m.group(2).split(",")) if p]
        out.append((m.group(1), params, m.end(), i))
    return out


def write_sites(body, names):
    """[offset] in `body` of the writes through one of `names`."""
    if not names:
        return []
    alt = "|".join(sorted(re.escape(n) for n in names))
    first = r"(?:[(&]\s*)*(?:[A-Za-z_]\w*(?:->|\.))*(?:%s)\b" % alt
    call = re.compile(r"\b%s\s*\(\s*%s" % (WRITERS, first))
    deref = re.compile(r"\*\s*\(\s*volatile\s+\w+\s*\*\s*\)\s*\(?\s*%s[^;=]*?(?:[|&^+-]|<<|>>)?=(?!=)" % first)
    sites = {m.start() for m in call.finditer(body)} | {m.start() for m in deref.finditer(body)}
    # volatile uint32_t *dat = (volatile uint32_t *)(bank + 4); ... *dat = want;
    pointer = re.compile(r"\*\s*(\w+)\s*=\s*\(\s*volatile\s+\w+\s*\*\s*\)\s*%s" % first)
    for name in {m.group(1) for m in pointer.finditer(body)}:
        through = re.compile(r"(?<![\w)\]])\*\s*%s\s*(?:[|&^+-]|<<|>>)?=(?!=)(?!\s*\(\s*volatile)" % re.escape(name))
        sites |= {m.start() for m in through.finditer(body)}
    return sorted(sites)


def direct_writes(source):
    """[(line number, line text)] of the direct GPIO register writes in a source file's text."""
    text = strip_comments(source)
    names = mappings(text)
    funcs = functions(text)
    # a helper's parameter is a GPIO mapping when the file calls the helper with one (to a fixed point: helpers call helpers)
    tainted = {name: {params[0]} for name, params, _, _ in funcs if params and HELPER.match(name)}
    grew = True
    while grew:
        grew = False
        for name, params, _, _ in funcs:
            if not params or params[0] in tainted.get(name, ()):
                continue
            for cname, cparams, start, end in [(None, [], 0, len(text))] + funcs:
                scope = names | set(tainted.get(cname, ())) if cname else names
                if not scope:
                    continue
                alt = "|".join(sorted(re.escape(n) for n in scope))
                if re.search(r"\b%s\s*\(\s*&?\s*(?:[A-Za-z_]\w*(?:->|\.))*(?:%s)\b" % (re.escape(name), alt), text[start:end] if cname else text):
                    tainted.setdefault(name, set()).add(params[0])
                    grew = True
                    break
    sites = set()
    covered = [False] * len(text)
    for name, _, start, end in funcs:
        for off in write_sites(text[start:end], names | tainted.get(name, set())):
            sites.add(start + off)
        for i in range(start, end):
            covered[i] = True
    for off in write_sites(text, names):                # (file scope: initialisers, macros)
        if not covered[off]:
            sites.add(off)
    lines = source.split("\n")
    out = []
    for off in sorted(sites):
        n = text.count("\n", 0, off)
        out.append((n + 1, lines[n].strip()))
    return out


def tracked_files(root):
    out = subprocess.run(["git", "-C", root, "ls-files", "--", *TRACKED], capture_output=True, text=True, check=True).stdout
    return [p for p in out.splitlines() if p.endswith(SOURCE) and os.path.basename(p) not in EXEMPT]


def fork_files(profile):
    """{"fork:PATH": text} of the source files the fork adds whole."""
    spec = importlib.util.spec_from_file_location("xnu_tree", os.path.join(HERE, "xnu-tree.py"))
    xt = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(xt)
    files, path, new = {}, None, False
    for line in xt.diff(profile).split("\n"):
        if line.startswith("--- "):
            new = line[4:].strip() == "/dev/null"
        elif line.startswith("+++ "):
            p = line[4:].strip()
            path = p[2:] if p.startswith("b/") and new and p.endswith(SOURCE) else None
            if path:
                files["fork:" + path] = []
        elif path and line.startswith("+"):
            files["fork:" + path].append(line[1:])
    return {p: "\n".join(lines) for p, lines in files.items() if os.path.basename(p) not in EXEMPT}


def read_allow(path):
    """{file: (count, line number)} and the list's lines."""
    allow, lines = {}, open(path).read().split("\n") if os.path.exists(path) else []
    for n, line in enumerate(lines, 1):
        parts = line.split("#", 1)[0].split()
        if len(parts) == 2 and parts[1].isdigit():
            allow[parts[0]] = (int(parts[1]), n)
    return allow, lines


def check(found, allow):
    """The problems: found is {file: [(line, text)]}, allow {file: (count, line)}."""
    errors = []
    for path in sorted(found):
        have, may = len(found[path]), allow.get(path, (0, 0))[0]
        if have > may:
            errors.append(f"{path}: {have} direct write(s) of a GPIO register, {may} allowed: change the pin through "
                          f"\"hakios.exynos_gpio.h\" (hakios_exynos_gpio_out/_set/_function/_pull/_drive/_field)")
            errors.extend(f"  {path}:{n}: {text}" for n, text in found[path])
    for path, (may, n) in sorted(allow.items()):
        have = len(found.get(path, ()))
        if have < may:
            errors.append(f"tools/gpio-write-check.allow:{n}: {path} has {have} direct write(s) now, the list allows {may}: "
                          f"lower it (--shrink); the list only shrinks")
    return errors


def shrink(lines, allow, found):
    out, changed = [], 0
    by_line = {n: path for path, (_, n) in allow.items()}
    for n, line in enumerate(lines, 1):
        path = by_line.get(n)
        if path is not None:
            have, may = len(found.get(path, ())), allow[path][0]
            if have == 0:
                changed += 1
                continue
            if have < may:
                line = re.sub(r"^(\S+\s+)\d+", lambda m: m.group(1) + str(have), line)
                changed += 1
        out.append(line)
    return out, changed


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--profile", default="ios-27")
    ap.add_argument("--no-fork", action="store_true")
    ap.add_argument("--shrink", action="store_true")
    ap.add_argument("--report", action="store_true")
    ap.add_argument("files", nargs="*")
    a = ap.parse_args()
    if a.files:
        sources = {p: open(p, errors="replace").read() for p in a.files}
        allow, lines = {}, []
    else:
        sources = {p: open(os.path.join(ROOT, p), errors="replace").read() for p in tracked_files(ROOT)}
        if not a.no_fork:
            sources.update(fork_files(a.profile))
        allow, lines = read_allow(ALLOW)
        if a.no_fork:
            allow = {p: v for p, v in allow.items() if not p.startswith("fork:")}
    found = {p: w for p, w in ((p, direct_writes(t)) for p, t in sources.items()) if w}
    if a.shrink:
        kept, changed = shrink(lines, allow, found)
        with open(ALLOW, "w") as f:
            f.write("\n".join(kept))
        print(f"gpio-write-check: {changed} entries lowered or deleted")
        return 0
    if a.report:
        for path in sorted(found):
            for n, text in found[path]:
                print(f"{path}:{n}: {text}")
    errors = check(found, allow)
    for e in errors:
        print(e)
    print(f"gpio-write-check: {sum(len(w) for w in found.values())} direct write(s) of a GPIO register in {len(found)} file(s), "
          f"{sum(c for c, _ in allow.values())} allowed, {len(errors)} problem(s)")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
