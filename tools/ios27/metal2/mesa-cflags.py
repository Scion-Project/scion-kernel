#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# mesa-cflags.py BUILD OUT [nir]: Mesa's include paths and definitions, for C files outside it: those of the v6 descriptor
# library (mk-mmtest.sh), or with `nir` NIR's own, from a build that has nothing else (mk-pvr-metal.sh)
import json, os, shlex, sys
build, out = sys.argv[1], sys.argv[2]
nir = sys.argv[3:] == ["nir"]
file, library = ("src/compiler/nir/nir.c", "libnir") if nir else ("src/panfrost/lib/pan_desc.c", "libpan-arch-v6")
for e in json.load(open(os.path.join(build, "compile_commands.json"))):
    if e["file"].endswith(file) and library in e.get("command", e.get("output", "")):
        args = shlex.split(e["command"])
        break
else:
    sys.exit("mesa-cflags: no compile command for " + file + " in " + build)
keep = []
for a in args:
    if a.startswith("-I"):
        keep.append("-I" + os.path.normpath(os.path.join(e["directory"], a[2:])))
    elif a.startswith("-D") and not a.startswith("-DPAN_ARCH") and shlex.quote(a) == a:
        # (the string-valued definitions, PACKAGE_VERSION and the like, are only for Mesa's own .c files; they would
        # need a second round of shell quoting through $(cat ...), so they are left out)
        keep.append(a)
keep.append("-I" + os.path.join(build, "src/compiler/nir" if nir else "src/panfrost/lib"))
open(out, "w").write(" ".join(keep) + "\n")
