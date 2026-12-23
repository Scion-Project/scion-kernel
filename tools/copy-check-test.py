#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""tools/copy-check.py: a made-up tree for each rule, and the real lists without hakios.pvr_scratch.h, the header that was in
neither when the Pixel 10's kernel could not be built, which must fail in both kernels. The real lists read the forks of XNU
(tools/xnu-tree.py), so with the network the first time."""
import importlib.util
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TOOL = os.path.join(HERE, "copy-check.py")
spec = importlib.util.spec_from_file_location("copy_check", TOOL)
cc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cc)

failed = []


def expect(what, got, want):
    if got != want:
        failed.append(f"{what}: got {got!r}, expected {want!r}")


def missing(copied, fork=(), generated=(), roots=None):
    """[(includer, line, name)] of a made-up tree: {path in the tree: text} copied, and the same in the fork."""
    with tempfile.TemporaryDirectory() as top:
        def put(kind, files):
            for path, text in dict(files).items():
                os.makedirs(os.path.dirname(os.path.join(top, kind, path)), exist_ok=True)
                with open(os.path.join(top, kind, path), "w", encoding="utf-8") as fh:
                    fh.write(text)
            return {path: os.path.join(top, kind, path) for path in dict(files)}
        here = put("copied", copied)
        put("fork", fork)
        tree = cc.Tree(here, os.path.join(top, "fork"), generated)
        return [tuple(m) for m in cc.check(tree, set(here) if roots is None else roots)]


A = "bsd/dev/hakios.a.c"
B = "bsd/dev/hakios.b.h"
MISSING_B = [(A, 1, "hakios.b.h")]
QUOTED = '#include "hakios.b.h"\n'

# where a header may be
expect("copied too", missing({A: QUOTED, B: ""}), [])
expect("not copied", missing({A: QUOTED}), MISSING_B)
expect("in the fork", missing({A: QUOTED}, {B: ""}), [])
expect("in another directory", missing({A: QUOTED, "bsd/net/hakios.b.h": ""}), MISSING_B)
expect("<sys/>", missing({A: "#include <sys/hakios.b.h>\n", "bsd/sys/hakios.b.h": ""}), [])
expect("<sys/> only next to the includer", missing({A: "#include <sys/hakios.b.h>\n", B: ""}), [(A, 1, "sys/hakios.b.h")])
expect("<> is not looked for next to the includer", missing({A: "#include <hakios.b.h>\n", B: ""}), [(A, 1, "hakios.b.h")])
expect("up and down", missing({A: '#include "../sys/hakios.b.h"\n', "bsd/sys/hakios.b.h": ""}), [])
expect("IOKit's C++ and bsd/", missing({"iokit/Kernel/hakios.a.cpp": "#include <dev/hakios.b.h>\n", B: ""}), [])
expect("made by the build", missing({A: QUOTED}, generated={B}), [])
expect("a table made by the build", missing({A: '#include "hakios.s5k2l3_setfiles.h"\n'}), [])
expect("not a hakios header", missing({A: '#include <sys/param.h>\n#include "other.h"\n'}), [])

# includes are followed, through the fork's headers too, and round in circles
expect("a header's header", missing({A: QUOTED, B: "\n#include <sys/hakios.c.h>\n"}), [(B, 2, "sys/hakios.c.h")])
expect("a fork header's header", missing({A: QUOTED}, {B: '#include "hakios.c.h"\n'}), [(B, 1, "hakios.c.h")])
expect("a circle", missing({A: QUOTED, B: QUOTED}), [])
expect("a file not built", missing({A: "", "bsd/dev/hakios.off.c": QUOTED}, roots={A}), [])

# how an include is written
expect("spaces, #import, a comment after", missing({A: '  #  import   "hakios.b.h"  /* why */\n'}), MISSING_B)
expect("in comments", missing({A: '/* \n#include "hakios.b.h"\n*/\n// #include "hakios.b.h"\n'}), [])
expect("a comment sign in a string", missing({A: 'char *s = "/*";\n' + QUOTED}), [(A, 2, "hakios.b.h")])

# conditions
HAS = "#if __has_include(<vm/vm_kern_xnu.h>) /* xnu-12377 */\n"
NEW = {"osfmk/vm/vm_kern_xnu.h": ""}
expect("asked for, and not there", missing({A: '#if __has_include("hakios.b.h")\n' + QUOTED + "#endif\n"}), [])
expect("another header's branch, off", missing({A: HAS + QUOTED + "#endif\n"}), [])
expect("another header's branch, on", missing({A: HAS + QUOTED + "#endif\n"}, NEW), [(A, 2, "hakios.b.h")])
expect("its #else, on", missing({A: HAS + "#else\n" + QUOTED + "#endif\n"}), [(A, 3, "hakios.b.h")])
expect("its #else, off", missing({A: HAS + "#else\n" + QUOTED + "#endif\n"}, NEW), [])
expect("not there", missing({A: HAS.replace("__has", "!__has") + QUOTED + "#endif\n"}), [(A, 2, "hakios.b.h")])
expect("a branch in one that is off", missing({A: HAS + "#ifdef X\n" + QUOTED + "#endif\n#endif\n"}), [])
expect("after the #endif", missing({A: HAS + "#endif\n" + QUOTED}), [(A, 3, "hakios.b.h")])
expect("an option: both sides", missing({A: "#if OPTION\n" + QUOTED + '#else\n#include "hakios.c.h"\n#endif\n'}),
       [(A, 2, "hakios.b.h"), (A, 4, "hakios.c.h")])
expect("#if 0, #elif", missing({A: "#if 0\n" + QUOTED + "#elif OPTION\n" + QUOTED + "#endif\n"}), [(A, 4, "hakios.b.h")])
expect("after a branch surely taken", missing({A: "#if 1\n#elif OPTION\n" + QUOTED + "#else\n" + QUOTED + "#endif\n"}), [])

# the real lists: whole, and without the header that was forgotten
LOST = "hakios.pvr_scratch.h"


def without(path, top):
    """A copy of a list without LOST's line."""
    with open(os.path.join(ROOT, path), encoding="utf-8") as fh:
        lines = fh.readlines()
    kept = [line for line in lines if LOST not in line]
    expect(f"{path} names {LOST}", len(lines) - len(kept), 1)
    out = os.path.join(top, os.path.basename(path))
    with open(out, "w", encoding="utf-8") as fh:
        fh.writelines(kept)
    return out


def run(*args):
    r = subprocess.run([sys.executable, TOOL, *args], stdout=subprocess.PIPE, encoding="utf-8", check=False)
    return r.returncode, r.stdout


with tempfile.TemporaryDirectory() as scratch:
    for profile, option, path in (("ios-16.5", "--map", "drivers/map"), ("ios-27", "--copy", "profiles/ios-27.copy")):
        code, said = run(profile)
        expect(f"{profile}, whole", (code, LOST in said), (0, False))
        code, said = run(option, without(path, scratch), profile)
        expect(f"{profile} without {LOST}", (code, f"includes {LOST}" in said, "headers missing: 1" in said), (1, True, True))

for f in failed:
    print("FAIL", f)
print("copy-check-test: %s" % ("FAILED" if failed else "ok"))
sys.exit(1 if failed else 0)
