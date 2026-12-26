#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""A program around the whole Metal driver, out of these sources, on the host build of Mesa that mali-metal/tools/mesa-host.sh makes.
usage: pvr-metal/tests/build-tool.py TOOL MESA_OUT TO [the compiler's options]       (TO: a folder, made; the program is TO/TOOL)
pvr-sweep: how many functions of a Metal library become programs. pvr-compare: what they draw against what Apple's GPU drew."""
import concurrent.futures
import glob
import os
import shlex
import subprocess
import sys

SOURCES = ("pvr-metal/driver/*/*.c", "pvr-metal/stream/*.c", "pvr-metal/state/*.c", "pvr-metal/compiler/*/*.c", "native-metal/src/*/*.c")
TOOLS = {
    "pvr-sweep": ("pvr-metal/tests/sweep/sweep_[!t]*.c",),
    "pvr-compare": ("pvr-metal/tests/compare/compare_[!t]*.c", "pvr-metal/tests/core/*.c", "pvr-metal/tests/sweep/sweep_alone.c", "pvr-metal/tests/sweep/sweep_reasons.c",
                    "pvr-metal/tests/pvr_fake_memory.c", "pvr-metal/tests/pvr_stream_walk.c"),
}
FOLDERS = ("pvr-metal/driver/*", "pvr-metal/stream", "pvr-metal/state", "pvr-metal/compiler", "pvr-metal/compiler/*", "pvr-metal/tests",
           "pvr-metal/tests/sweep", "pvr-metal/tests/core", "drivers/gpu/pvr/program", "drivers/gpu/pvr/mmu", "drivers/gpu/pvr/user", "native-metal/include",
           "native-metal/src", "tools/ios27/metal2/bridge")


def named(patterns):
    return sorted(f for p in patterns for f in glob.glob(p))


def objects_of(sources, mesa, to, options, folders=()):
    """the driver and what else is asked for, compiled"""
    os.makedirs(to, exist_ok=True)
    # each call of Metal's that native-metal does not have refuses
    subprocess.run([sys.executable, "native-metal/tools/gen-stubs.py", "tools/ios27/metal2/bridge/NativeMetalObjects.h", to,
                    *glob.glob("native-metal/src/*/*.c")], check=True, stderr=subprocess.DEVNULL)
    flags = ["-I" + d for d in [*folders, *named(FOLDERS)] if os.path.isdir(d)] + ["-I" + to]
    flags += shlex.split(open(mesa + "/mali-metal.cflags").read()) + ["-I" + mesa + "/build/src/compiler/nir"]

    def compiled(source):
        o = os.path.join(to, source.replace("/", "_") + ".o")
        careful = ["-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-sign-compare", "-Wno-missing-field-initializers", "-Wno-type-limits", "-Werror"]
        done = subprocess.run(["cc", "-std=gnu11", *options, *flags, *(careful if "pvr-metal/tests/" in source else ["-w"]), "-c", source, "-o", o])
        return o if done.returncode == 0 else None
    with concurrent.futures.ThreadPoolExecutor(int(os.environ.get("JOBS", os.cpu_count()))) as pool:
        objects = list(pool.map(compiled, [*named(SOURCES + sources), to + "/stubs.c"]))
    if None in objects:
        sys.exit("not built")
    return objects


def link(compiler, program, objects, mesa, options, frameworks=()):
    apple = [x for f in ("CoreFoundation", "IOKit", *frameworks) for x in ("-framework", f)] if sys.platform == "darwin" else []
    done = subprocess.run([compiler, *options, *objects, *shlex.split(open(mesa + "/mali-metal.libs").read()), *apple, "-lm", "-lpthread", "-o", program])
    if done.returncode != 0:
        sys.exit(program + ": not linked")


def main(tool, mesa, to, *options):
    os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../.."))
    options = list(options) or ["-O1", "-g"]
    link("cc", to + "/" + tool, objects_of(TOOLS[tool], mesa, to, options), mesa, options)


if __name__ == "__main__":
    if len(sys.argv) < 4 or sys.argv[1] not in TOOLS:
        sys.exit(__doc__)
    main(*sys.argv[1:])
