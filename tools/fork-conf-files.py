#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
# tools/fork-conf-files.py LIST TREE [--again]: the build lines of a fork_copy list (profiles/ios-27.copy) put into the
# kernel tree's conf/files (docs/architecture.md, "A driver of several files").
#
# A LIST line is "SOURCE TARGET [ATTRIBUTE...]". With an attribute (a .c line only: "optional scion_generic_arm64"),
# "TARGET<TAB>ATTRIBUTE" is appended to TREE/<TARGET's first directory>/conf/files (bsd/conf/files, iokit/conf/files),
# so that the kernel compiles a file the fork's own list does not name. A line without one adds nothing: the file is a
# header, or the fork lists it by hand.
#
#   xnu/fork.sh calls it once, on the fork's freshly checked-out tree: a TARGET the fork already lists is refused (the
#   attribute would compile it twice, or under a second condition).
#   --again (tools/ios27/dxb-common.sh, an incremental tree): a line already there as written is left; a missing one is
#   appended (XNU's configuration depends on conf/files, so make sees it); a TARGET listed with another attribute is
#   refused, and a fresh tree (FRESH=1) is the way out.
# Exit status 0, or 1 with what was wrong on stderr; nothing is written when anything is wrong.
import re
import sys
from pathlib import Path

ATTRIBUTE = re.compile(r"^[A-Za-z0-9_]+( [A-Za-z0-9_]+)*$")


def wanted(list_path):
    """(target, attribute, line number) of every LIST line that carries an attribute"""
    out = []
    for n, raw in enumerate(Path(list_path).read_text().splitlines(), 1):
        if raw.startswith("#") or not raw.strip():
            continue
        fields = raw.split()
        if len(fields) < 2:
            raise ValueError(f"{list_path}:{n}: not \"SOURCE TARGET [ATTRIBUTE]\"")
        if len(fields) == 2:
            continue
        target, attribute = fields[1], " ".join(fields[2:])
        if not target.endswith(".c") and not target.endswith(".cpp"):
            raise ValueError(f"{list_path}:{n}: {target}: only a .c or .cpp line takes a build attribute")
        if not ATTRIBUTE.match(attribute):
            raise ValueError(f"{list_path}:{n}: {target}: \"{attribute}\" is no conf/files attribute")
        out.append((target, attribute, n))
    return out


def listed(conf_text):
    """target -> attribute of every line of a conf/files"""
    out = {}
    for raw in conf_text.splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        fields = line.split()
        out[fields[0]] = " ".join(fields[1:])
    return out


def main(argv):
    args = [a for a in argv if a != "--again"]
    again = len(args) != len(argv)
    if len(args) != 2:
        print("usage: tools/fork-conf-files.py LIST TREE [--again]", file=sys.stderr)
        return 1
    list_path, tree = args
    try:
        lines = wanted(list_path)
    except ValueError as e:
        print(f"fork-conf-files: {e}", file=sys.stderr)
        return 1
    appends, errors, seen = {}, [], set()
    for target, attribute, n in lines:
        if target in seen:
            errors.append(f"{list_path}:{n}: {target} has a build attribute twice")
            continue
        seen.add(target)
        conf = Path(tree) / target.split("/", 1)[0] / "conf" / "files"
        if not conf.is_file():
            errors.append(f"{list_path}:{n}: {target}: the tree has no {conf}")
            continue
        have = listed(conf.read_text())
        if target in have:
            if not again:
                errors.append(f"{list_path}:{n}: {target}: the fork's {conf.relative_to(tree)} lists it already "
                              f"(\"{have[target]}\"): drop the attribute here, or the fork's line")
            elif have[target] != attribute:
                errors.append(f"{list_path}:{n}: {target}: {conf.relative_to(tree)} has it as \"{have[target]}\", "
                              f"the list as \"{attribute}\": make the tree again (FRESH=1)")
            continue
        appends.setdefault(conf, []).append(f"{target}\t{attribute}\n")
    if errors:
        for e in errors:
            print(f"fork-conf-files: {e}", file=sys.stderr)
        return 1
    for conf, new in appends.items():
        text = conf.read_text()
        with conf.open("a") as f:
            if text and not text.endswith("\n"):
                f.write("\n")
            f.writelines(new)
        for line in new:
            print(f"fork-conf-files: {conf.relative_to(tree)}: {line.strip()}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
