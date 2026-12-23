#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# mesa-cflags.py BUILD OUT: Mesa's include paths and definitions, for C files outside it (mk-mmtest.sh, mk-pvr-metal.sh)
import json, os, shlex, sys
build, out = sys.argv[1], sys.argv[2]
for e in json.load(open(os.path.join(build, "compile_commands.json"))):
    if e["file"].endswith("src/panfrost/lib/pan_desc.c") and "libpan-arch-v6" in e.get("command", e.get("output", "")):
        args = shlex.split(e["command"])
        break
else:
    sys.exit("mesa-cflags: no compile command for the v6 descriptor library in " + build)
keep = []
for a in args:
    if a.startswith("-I"):
        keep.append("-I" + os.path.normpath(os.path.join(e["directory"], a[2:])))
    elif a.startswith("-D") and not a.startswith("-DPAN_ARCH") and shlex.quote(a) == a:
        # (the string-valued definitions, PACKAGE_VERSION and the like, are only for Mesa's own .c files; they would
        # need a second round of shell quoting through $(cat ...), so they are left out)
        keep.append(a)
keep.append("-I" + os.path.join(build, "src/panfrost/lib"))
open(out, "w").write(" ".join(keep) + "\n")
