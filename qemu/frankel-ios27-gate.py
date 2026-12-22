#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""One run of qemu/frankel-ios27-gate.sh, judged: the serial log, and the console zone out of QEMU's RAM.

usage: frankel-ios27-gate.py panic|timed SERIAL.log RAM.bin [stood]

The zone is read the way Linux reads a ramoops console after a restart (fs/pstore/ram_core.c: "DBGC", start, size, a
ring), at xnuloader's qemu-lga address. "stood": the machine was still there when the time was up.
"""
import struct
import sys

RAM_BASE, ZONE, ZONE_SIZE = 0x40000000, 0xE0000000, 0x10000
BOOT = ["platform qemu-lga", "console zone e0000000..e000ffff given to the kernel", "SWEET CPU: 2/2 CPUs initialized", "GPT right",
        "FRANKEL: root on the UFS partition userdata: found", "BSD root: ufsroot0", "Hello from user space on Darwin!"]
# a panic's restart is not announced (the kernel's print is silent in a panic): that the machine went is the proof,
# without lga_restart it stands waiting for a debugger
END = {"panic": ["panic(", "initproc failed to start"],
       "timed": ["lga_restart: lga_restart_after=60: the run's time is up", "lga_restart: restart (PSCI 84000009)"]}
# the kernel's own lines: the zone must have them too (the loader's lines are before the kernel had the zone)
KEPT = ["SWEET CPU: 2/2 CPUs initialized", "BSD root: ufsroot0", "Hello from user space on Darwin!"]


def in_order(text, wants, what, path):
    at = 0
    for want in wants:
        found = text.find(want, at)
        if found < 0:
            last = [line for line in text[at:].splitlines() if line.strip()][-12:]
            sys.exit("frankel-ios27-gate: FAILED (%s): no '%s' in %s after the lines before it; its last lines:\n  %s\n(%s)"
                     % (name, want, what, "\n  ".join(last), path))
        at = found
    return at


def zone_text(path):
    with open(path, "rb") as f:
        f.seek(ZONE - RAM_BASE)
        zone = f.read(ZONE_SIZE)
    if len(zone) != ZONE_SIZE:
        sys.exit("frankel-ios27-gate: FAILED (%s): %s is too short to hold the console zone" % (name, path))
    sig, start, size = struct.unpack_from("<4sII", zone)
    ring = ZONE_SIZE - 12
    if sig != b"DBGC" or size > ring or start > size:
        sys.exit("frankel-ios27-gate: FAILED (%s): the console zone is not one Linux would take (signature %r, start %d, size %d)"
                 % (name, sig, start, size))
    data = zone[12:]
    return (data[start:size] + data[:start]).decode("latin-1"), size


name, serial_path, ram_path = sys.argv[1:4]
stood = len(sys.argv) > 4 and sys.argv[4] == "stood"
serial = open(serial_path, errors="replace").read()
spoke = in_order(serial, BOOT, "the serial log", serial_path)
panic = serial.find("panic(")
if 0 <= panic < spoke:
    sys.exit("frankel-ios27-gate: FAILED (%s): a panic before process 1 spoke (%s)" % (name, serial_path))
if name == "timed" and panic >= 0:
    sys.exit("frankel-ios27-gate: FAILED (timed): a panic in a run that was to end by its timer (%s)" % serial_path)
in_order(serial[spoke:], END[name], "the serial log", serial_path)
if stood:
    sys.exit("frankel-ios27-gate: FAILED (%s): the machine stood: the kernel did not restart it (%s)" % (name, serial_path))
kept, size = zone_text(ram_path)
in_order(kept, KEPT + END[name], "the console zone", ram_path)
print("frankel-ios27-gate: %s: shim, xnuloader, XNU on 2 cores, the root off the UFS device, process 1, the restart by the kernel; "
      "the console zone holds %d bytes Linux would show, the run's lines among them" % (name, size))
