#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Every hakios.* header a driver includes reaches the kernel tree the driver is copied into.

A kernel tree is the fork of XNU plus the files of this repository the OS profile puts into it (xnu/fork.sh): the lines of the
profile's fork_copy list (profiles/ios-27.copy), or drivers/map and the SoC and device repositories' files. A header that is in
drivers/ but in no such list is found by every host test and by no kernel build, and the kernel is built on a Mac only: this is
the same question, asked without a compiler.

usage: tools/copy-check.py [--map FILE] [--copy FILE] [PROFILE...]        exit 1 and the list if a header is missing

  PROFILE       default: every profile that takes files of this repository into its tree
  --map FILE    read this list in place of drivers/map
  --copy FILE   read this list in place of the profile's fork_copy list

Read are the files of a fork_copy list, and with drivers/map the sources the profile's XNU base builds (drivers/*/conf, `bases`);
then every hakios.* header found from one of them. Each `#include` and `#import` of a hakios.* header is looked up where the
compiler would: a quoted one next to the includer first, then both kinds from the tree's include directories (INCLUDE_DIRS). An
include behind `#if __has_include(X)` counts only if X is in that tree; behind any other condition it always counts, on both
sides of it. What a build makes itself (GENERATED) is not asked for.

What it does not see: an include whose name is a macro, and a header that is in the tree but not exported to the component
(bsd, osfmk, iokit) that includes it.
"""
import argparse
import collections
import importlib.util
import os
import posixpath
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
INCLUDE_DIRS = ("", "bsd", "osfmk", "iokit", "libkern", "pexpert")
SOURCE = (".c", ".cc", ".cpp", ".m", ".mm", ".h", ".s", ".S", ".inc")
SETFILES = "tools/mk-star2-setfiles.sh"
# header name: what makes it at build time
GENERATED = {
    "hakios.s5k2l3_setfiles.h": SETFILES,
    "hakios.s5k3m3_setfiles.h": SETFILES,
}
# the same, in a tree that takes drivers/map (tools/hakios-config.py kernel)
GENERATED_WITH_MAP = {"bsd/dev/hakios.drivers.h"}

COMMENT = re.compile(r'"(?:\\.|[^"\\\n])*"|/\*.*?\*/|//[^\n]*', re.S)
DIRECTIVE = re.compile(r"^[ \t]*#[ \t]*(\w+)[ \t]*(.*?)[ \t]*$")
INCLUDE = re.compile(r'(?:"([^"]+)"|<([^>]+)>)')
HAS_INCLUDE = re.compile(r"^(!?)\s*__has_include\s*\(\s*(\"[^\"]+\"|<[^>]+>)\s*\)$")

Missing = collections.namedtuple("Missing", "includer line name")


def module(name):
    """A tool of this directory with a '-' in its name, as a module."""
    spec = importlib.util.spec_from_file_location(name.replace("-", "_"), os.path.join(ROOT, "tools", name + ".py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def without_comments(text):
    """`text` with its comments blanked, strings kept and every line where it was."""
    def blank(m):
        s = m.group(0)
        return s if s[0] == '"' else " " + "\n" * s.count("\n")
    return COMMENT.sub(blank, text).replace("\\\n", " \n")


def read_list(path, columns):
    """The fields of each line of drivers/map (columns 2) or a fork_copy list (columns 2, or 3 with an attribute)."""
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            fields = line.split(None, columns)
            if fields and not fields[0].startswith("#"):
                yield fields


class Tree:
    """A kernel tree before it is made: {path in the tree: file here} over the fork's checkout."""

    def __init__(self, copied, fork, generated=()):
        self.copied, self.fork, self.generated = copied, fork, set(generated)

    def file(self, path):
        """The file that is at `path` of the tree, or None."""
        if path in self.copied:
            return self.copied[path]
        here = os.path.join(self.fork, path)
        return here if os.path.isfile(here) else None

    def find(self, includer, quoted, name):
        """The path in the tree that `#include name` in `includer` names, or None."""
        dirs = ([posixpath.dirname(includer)] if quoted else []) + list(INCLUDE_DIRS)
        for d in dirs:
            path = posixpath.normpath(posixpath.join(d, name))
            if path in self.generated or self.file(path):
                return path
        return None


def condition(tree, includer, kind, rest):
    """True or False for a condition that can be answered here, None for any other."""
    if kind in ("if", "elif"):
        if rest in ("0", "1"):
            return rest == "1"
        m = HAS_INCLUDE.match(rest)
        if m:
            found = tree.find(includer, m.group(2)[0] == '"', m.group(2)[1:-1]) is not None
            return found != (m.group(1) == "!")
    return None


def includes(tree, includer, text):
    """[(line, quoted, name)] of the includes of `text` that this tree's compiler may reach."""
    out, stack = [], []                      # stack: [this branch may be read, an earlier branch was surely taken]
    for n, line in enumerate(without_comments(text).split("\n"), 1):
        m = DIRECTIVE.match(line)
        if not m:
            continue
        kind, rest = m.groups()
        if kind in ("if", "ifdef", "ifndef"):
            value = condition(tree, includer, kind, rest)
            stack.append([value is not False, value is True])
        elif kind in ("elif", "else") and stack:
            value = True if kind == "else" else condition(tree, includer, kind, rest)
            stack[-1] = [value is not False and not stack[-1][1], stack[-1][1] or value is True]
        elif kind == "endif" and stack:
            stack.pop()
        elif kind in ("include", "import") and all(read for read, _taken in stack):
            m = INCLUDE.match(rest)
            if m:
                out.append((n, m.group(1) is not None, m.group(1) or m.group(2)))
    return out


def check(tree, roots):
    """[Missing] of the hakios.* headers that the files at `roots`, paths in the tree, include, directly or through another,
    and that are not in it."""
    missing, seen, todo = [], set(roots), sorted(roots)
    while todo:
        path = todo.pop()
        if path in tree.generated or not path.endswith(SOURCE):
            continue
        with open(tree.file(path), encoding="utf-8", errors="replace") as fh:
            text = fh.read()
        for line, quoted, name in includes(tree, path, text):
            base = posixpath.basename(name)
            if not base.startswith("hakios.") or base in GENERATED:
                continue
            found = tree.find(path, quoted, name)
            if found is None:
                missing.append(Missing(path, line, name))
            elif found not in seen:
                seen.add(found)
                todo.append(found)
    return sorted(missing)


def from_map(path):
    """{path in the tree: file} of drivers/map."""
    out = {}
    for sub, target in (f[:2] for f in read_list(path, 2)):
        out[target] = os.path.join(ROOT, "drivers", sub, posixpath.basename(target))
    return out


def from_copy(path):
    """{path in the tree: file} of a fork_copy list."""
    return {f[1]: os.path.join(ROOT, f[0]) for f in read_list(path, 2)}


def external():
    """{path in the tree: file} of the SoC and device repositories checked out here (hakios-config.py external-files)."""
    out = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "hakios-config.py"), "external-files"],
                         stdout=subprocess.PIPE, check=True, encoding="utf-8").stdout
    return {target: source for source, target in (line.split("\t") for line in out.splitlines())}


def built(config, base):
    """The paths in the tree of the driver sources an XNU base builds; config is tools/hakios-config.py."""
    lines = config.files_block("bsd", base) + config.files_block("iokit", base)
    return {line.split()[0] for line in lines if not line.startswith("#")}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--map", default="drivers/map")
    ap.add_argument("--copy")
    ap.add_argument("profiles", nargs="*")
    a = ap.parse_args()
    profiles = a.profiles or sorted(f[:-5] for f in os.listdir(os.path.join(ROOT, "profiles")) if f.endswith(".conf"))
    failed = False
    for name in profiles:
        profile = module("os-profile").read(name)
        # as xnu/fork.sh and its callers do it: the fork_copy list if there is one, the drivers unless the profile says none
        copied, roots, generated, lists = {}, set(), (), []
        if profile.get("fork_copy"):
            lists.append(a.copy or profile["fork_copy"])
            copied.update(from_copy(os.path.join(ROOT, lists[-1])))
            roots.update(copied)
        if profile.get("drivers") != "none":
            lists.append(a.map)
            copied.update(from_map(os.path.join(ROOT, a.map)))
            copied.update(external())
            roots.update(built(module("hakios-config"), profile["base"]) & set(copied))
            generated = GENERATED_WITH_MAP
        missing = check(Tree(copied, module("xnu-tree").tree(name), generated), roots)
        for m in missing:
            source = os.path.relpath(copied.get(m.includer, m.includer), ROOT)
            print("copy-check: %s: %s:%d includes %s, which is not in the %s kernel's tree: add it to %s" %
                  (name, source, m.line, m.name, name, " or ".join(lists)))
        print("copy-check: %s: %d files copied, headers missing: %d" % (name, len(copied), len({m.name for m in missing})))
        failed = failed or bool(missing)
    return failed


if __name__ == "__main__":
    sys.exit(main())
