#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""The shaders of pvr-ask as one .metallib, written as an array of C.
usage: pvr-metal/ask/library.py ASK.ll TO_FOLDER        (TO_FOLDER/ask_air.h; LLVM_AS: which llvm-as)
A library of Metal's has a module for each function: each is ask.ll without the others."""
import os
import re
import subprocess
import sys

STAGES = ("vertex", "fragment", "kernel")


def functions(text):
    """(name, stage, node) of each entry point, by the module's own lists: !air.vertex = !{!102, ...}, !102 = !{ptr @ask_corners, ..."""
    for stage in STAGES:
        for node in re.search(r"^!air\.%s = !{(.*)}$" % stage, text, re.M).group(1).split(", "):
            yield re.search(r"^%s = !{ptr @(\w+)," % node, text, re.M).group(1), stage, node


def alone(text, name, stage, node):
    text = re.sub(r"^define [^\n]* @(\w+)\(.*?^}\n", lambda f: f.group(0) if f.group(1) == name else "", text, flags=re.M | re.S)
    text = re.sub(r"^!\d+ = !{ptr @(\w+),.*\n", lambda f: f.group(0) if f.group(1) == name else "", text, flags=re.M)
    text = re.sub(r"^!air\.(?:%s) = .*\n" % "|".join(STAGES), "", text, flags=re.M)
    return text + "!air.%s = !{%s}\n" % (stage, node)


def main(source, to):
    text, specs = open(source).read(), []
    for name, stage, node in functions(text):
        module = "%s/%s.bc" % (to, name)
        subprocess.run([os.environ.get("LLVM_AS", "llvm-as"), "-o", module], input=alone(text, name, stage, node).encode(), check=True)
        specs.append("%s:%s:%s" % (name, stage, module))
    subprocess.run([sys.executable, "tools/metal/mkmetallib.py", to + "/ask.metallib", *specs], check=True, stdout=subprocess.DEVNULL)
    subprocess.run([sys.executable, "mali-metal/shaders/embed.py", to + "/ask_air.h", "ask_air=" + to + "/ask.metallib"], check=True)


if __name__ == "__main__":
    main(*sys.argv[1:])
