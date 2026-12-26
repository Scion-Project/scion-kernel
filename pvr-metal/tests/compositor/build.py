#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""pvr-compositor, on a Mac: CoreAnimation over this Mac's GPU, or over the phone's front end and the Pixel 10's driver.
usage: pvr-metal/tests/compositor/build.py MESA_OUT TO        (whole paths; the program is TO/pvr-compositor)
MESA_OUT is what mali-metal/tools/mesa-host.sh makes. The front end has a few shaders of its own that Xcode's Metal compiler makes; without
that compiler they are not in it, and it refuses a turned texture."""
import glob
import importlib.util
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OPTIONS = ["-O2", "-g"]
SOURCES = ("pvr-metal/tests/compositor/driver.c", "pvr-metal/tests/core/*.c", "pvr-metal/tests/pvr_fake_memory.c", "pvr-metal/tests/pvr_stream_walk.c")
SHADERS = {"TurnShaders": "sweet_turn_metallib", "YCbCrProbe": "sweet_ycc_probe_metallib", "FetchProbe": "sweet_fetch_probe_metallib"}
FRAMEWORKS = ("Foundation", "Metal", "IOSurface", "QuartzCore", "CoreGraphics", "CoreText")


def front_end(to):
    """a copy of the front end's folder with the files that the bundle's script makes for it"""
    copy = to + "/metal2"
    shutil.rmtree(copy, ignore_errors=True)
    shutil.copytree("tools/ios27/metal2", copy)
    subprocess.run([sys.executable, "tools/ios27/metal/gen-native-dispatch.py", copy + "/bridge/NativeMetalObjects.h", copy], check=True)
    calls = re.findall(r"#define nmb_(\w+) \(nmd", open(copy + "/NativeMetalDispatch.h").read())
    with open(to + "/nmd_fill.inc", "w") as f:
        f.writelines("\t.%s = mmd_%s,\n" % (c, c) for c in calls)
    for name, array in SHADERS.items():
        library = b"\0"
        if subprocess.run(["xcrun", "metal", copy + "/%s.metal" % name, "-o", to + "/own.metallib"], capture_output=True).returncode == 0:
            library = open(to + "/own.metallib", "rb").read()
        else:
            print("no Metal compiler: without %s.metal" % name)
        with open(copy + "/%s.inc" % name, "w") as f:
            f.write("static const unsigned char %s[] = {%s};\n" % (array, ",".join(map(str, library))))
    return copy


def main(mesa, to):
    os.chdir(HERE + "/../../..")
    spec = importlib.util.spec_from_file_location("build_tool", "pvr-metal/tests/build-tool.py")
    tool = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(tool)
    os.makedirs(to, exist_ok=True)
    copy = front_end(to)
    objects = tool.objects_of(SOURCES, mesa, to, OPTIONS, [copy])
    for source in [copy + "/NativeBridgeMetalFrontend.mm", *sorted(glob.glob(HERE + "/*.mm"))]:
        objects.append(to + "/" + os.path.basename(source) + ".o")
        careful = ["-Wall", "-Wextra", "-Wno-missing-field-initializers", "-Werror"] if source.startswith(HERE) else ["-w"]
        if subprocess.run(["clang++", "-std=c++17", "-fobjc-arc", *OPTIONS, *careful, "-I" + copy, "-c", source, "-o", objects[-1]]).returncode != 0:
            sys.exit("not built")
    tool.link("clang++", to + "/pvr-compositor", objects, mesa, OPTIONS, FRAMEWORKS)


if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.platform != "darwin":
        sys.exit(__doc__)
    main(*sys.argv[1:])
