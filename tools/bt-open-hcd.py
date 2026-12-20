#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Open .hcd files for the Bluetooth half of the Galaxy S9's BCM4361 B2, and a check of any .hcd against the loader's rules.

A .hcd is what the kernel's Bluetooth driver sends to the chip before it is used (drivers/bluetooth/bcm4361/hakios.bcm_hci.h,
"the .hcd file"; hakios.bcm4361_bt.c, patch()). Broadcom's own carries about 91 KB of code for the chip, which this
project can host but not publish under a licence of its own. This tool writes files that hold NO Broadcom code and no
Broadcom bytes: it was written in a clean room, from a written description of the format only (docs/ios27/BLUETOOTH-OPEN-HCD.md),
by someone who has never opened Broadcom's files. What it writes is EXPERIMENTAL: neither file has been sent to a chip.

  tools/bt-open-hcd.py --launch-only OUT
        One record, Launch_RAM at ffffffff: "no patch, the ROM as it is". The smallest file the loader accepts.

  tools/bt-open-hcd.py --config-only OUT [--module murata|semco] [--name TEXT] [--address XX:XX:XX:XX:XX:XX] [--build N|none]
        A configuration stream with no code: the crystal's frequency, a default device address, a local name of our own
        and a build number of our own, then Launch_RAM. EXPERIMENTAL twice over: it is not known whether the chip's ROM
        reads a configuration stream at all without Broadcom's code, and it carries no radio calibration.

  tools/bt-open-hcd.py --check FILE [--machine]
        The loader's own rules on FILE (any .hcd), and its structure: records, the address ranges written, the launch
        address, the description the loader would log. Structure only: no contents are printed.
        --machine: one line, "RESULT records writes write_bytes others launch_address name", for the test.

exit: 0 written, or FILE is a patch the loader would send; 1 FILE is not; 2 usage.
"""
import argparse
import struct
import sys

# ---- the container, as the loader reads it (hakios.bcm_hci.h: bcm_hcd_next, bcm_hcd_check) ----------------------------
WRITE_RAM = 0xFC4C              # a le32 address, then the bytes
LAUNCH_RAM = 0xFC4E             # a le32 address
LAUNCH_NO_ENTRY = 0xFFFFFFFF    # "no entry point of its own": the chip restarts and reads what was downloaded
WRITE_MAX = 251                 # data bytes in one Write_RAM: 255 parameter bytes less the address
ROOT_MAX = 1 << 20              # hakios.bcm4361_bt.c, HCD_MAX: the iOS 27 driver reads a file of at most 1 MiB

# bcm_hcd_check()'s answers, by the names of its enum
OK, EMPTY, TRUNCATED, NOT_VENDOR, SHORT_WRITE, NO_LAUNCH, LAUNCH_EARLY, BAD_LAUNCH = (
    "OK", "EMPTY", "TRUNCATED", "NOT_VENDOR", "SHORT_WRITE", "NO_LAUNCH", "LAUNCH_EARLY", "BAD_LAUNCH")
WHY = {
    OK: "good",
    EMPTY: "no records",
    TRUNCATED: "the file ends inside a record",
    NOT_VENDOR: "a record that is not a vendor command",
    SHORT_WRITE: "a Write_RAM without its address",
    NO_LAUNCH: "the last record is not Launch_RAM",
    LAUNCH_EARLY: "a Launch_RAM before the end",
    BAD_LAUNCH: "a Launch_RAM without its address",
}

# ---- the configuration stream (the description's section 1.4 and 5.4) ---------------------------------------------------
STREAM_AT = 0x00215854          # where the chip's ROM looks for the static section
MAGIC_STATIC = b"BRCMcfgS"
MAGIC_DYNAMIC = b"BRCMcfgD"
TERMINATOR = (0xFE, 0x00)
ITEM_CRYSTAL_KHZ = (0x01, 0x01)     # static: le32, the reference crystal in kHz
ITEM_ADDRESS = (0x00, 0x03)         # static: six bytes, least significant first
ITEM_SECTIONS = (0x00, 0x01)        # static: 28 bytes, the dynamic section's address then six zero words
ITEM_NAME = (0x03, 0x03)            # dynamic: the local name and one zero byte
ITEM_BUILD = (0x16, 0x03)           # dynamic: le16, shows as the low bits of the HCI revision

CRYSTAL_KHZ = 37400                 # the S9's module: 37.4 MHz (its Wi-Fi NVRAM says xtalfreq=37400)
# The chip family's default address, the one an S9 reports before the driver writes the phone's own (Write_BD_ADDR, bt=7).
DEFAULT_ADDRESS = "43:61:B2:00:1F:AC"
DEFAULT_BUILD = 1                   # ours: Broadcom's are in the hundreds, so a log line tells them apart
NAMES = {
    # Begin with "BCM" (the loader logs the first printable run of 12 or more that does), and look nothing like
    # Broadcom's "... [Version: ...]" strings, so a log says at once which file went to the chip.
    "murata": "BCM4361B2 Scion open config (no vendor code) murata",
    "semco": "BCM4361B2 Scion open config (no vendor code) semco",
}


def record(opcode, params):
    if not 0 <= len(params) <= 255:
        raise ValueError("a record carries 0 to 255 parameter bytes")
    return struct.pack("<HB", opcode, len(params)) + bytes(params)


def launch():
    return record(LAUNCH_RAM, struct.pack("<I", LAUNCH_NO_ENTRY))


def writes(address, data):
    """Write_RAM records for data at address: contiguous, ascending, at most WRITE_MAX bytes each."""
    out = b""
    for at in range(0, len(data), WRITE_MAX):
        out += record(WRITE_RAM, struct.pack("<I", address + at) + data[at:at + WRITE_MAX])
    return out


def varint(n):
    """A length in base 128, least significant group first, the high bit on every byte but the last."""
    if n < 0:
        raise ValueError("a length is not negative")
    out = bytearray()
    while True:
        low, n = n & 0x7F, n >> 7
        out.append(low | (0x80 if n else 0))
        if not n:
            return bytes(out)


def item(key, payload=b""):
    return bytes(key) + varint(len(payload)) + bytes(payload)


def section(magic, items):
    body = b"".join(items) + item(TERMINATOR)
    return magic + struct.pack("<II", 0, len(body)) + body


def parse_address(text):
    parts = text.split(":")
    if len(parts) != 6 or any(len(p) != 2 for p in parts):
        raise ValueError("an address is XX:XX:XX:XX:XX:XX")
    return bytes(int(p, 16) for p in reversed(parts))       # stored least significant byte first


def check_name(name):
    raw = name.encode("ascii")
    if not raw.startswith(b"BCM"):
        raise ValueError("the name must begin with BCM (the loader logs the first such run)")
    if len(raw) < 12 or len(raw) > 63:
        raise ValueError("the name is 12 to 63 characters (what the loader's log line holds)")
    if any(c < 0x20 or c > 0x7E for c in raw):
        raise ValueError("the name is printable ASCII")
    if "[Version" in name or "Crown" in name:
        raise ValueError("the name must not look like Broadcom's own version string")
    return raw


def config_stream(name, address, build):
    """The static section at STREAM_AT and the dynamic section straight after it."""
    def static(dynamic_at):
        return section(MAGIC_STATIC, [
            item(ITEM_CRYSTAL_KHZ, struct.pack("<I", CRYSTAL_KHZ)),
            item(ITEM_ADDRESS, address),
            item(ITEM_SECTIONS, struct.pack("<7I", dynamic_at, 0, 0, 0, 0, 0, 0)),
        ])
    dynamic_at = STREAM_AT + len(static(0))                 # the static section's size does not depend on the address
    items = [item(ITEM_NAME, name + b"\0")]
    if build is not None:
        items.append(item(ITEM_BUILD, struct.pack("<H", build)))
    return static(dynamic_at) + section(MAGIC_DYNAMIC, items)


def make_launch_only():
    return launch()


def make_config_only(module, name, address, build):
    raw = check_name(name if name is not None else NAMES[module])
    if build is not None and not 0 <= build <= 0xFFFF:
        raise ValueError("the build number is 0 to 65535")
    return writes(STREAM_AT, config_stream(raw, parse_address(address), build)) + launch()


# ---- the check: bcm_hcd_check(), line for line -------------------------------------------------------------------------
def records(data):
    """(opcode, params) of each record; raises EOFError where the file ends inside one (bcm_hcd_next's -1)."""
    at = 0
    while at < len(data):
        if len(data) - at < 3:
            raise EOFError
        opcode, plen = struct.unpack_from("<HB", data, at)
        if len(data) - at - 3 < plen:
            raise EOFError
        yield opcode, data[at + 3:at + 3 + plen]
        at += 3 + plen


def find_name(data):
    """bcm_hcd_find_name(): the first run of 12 or more printable bytes that begins "BCM", in one Write_RAM's data."""
    for i in range(0, len(data) - 2):
        if data[i:i + 3] != b"BCM":
            continue
        n = 0
        while i + n < len(data) and 0x20 <= data[i + n] < 0x7F:
            n += 1
        if n >= 12:
            return data[i:i + n][:63].decode("ascii")
    return ""


def check(data):
    """What bcm_hcd_check() answers, and what it has counted when it answers."""
    info = {"records": 0, "writes": 0, "write_bytes": 0, "others": 0, "launch_address": 0, "name": "", "ranges": []}
    launched = False
    try:
        for opcode, params in records(data):
            if launched:
                return LAUNCH_EARLY, info
            info["records"] += 1
            if opcode >> 10 != 0x3F:
                return NOT_VENDOR, info
            if opcode == WRITE_RAM:
                if len(params) < 4:
                    return SHORT_WRITE, info
                info["writes"] += 1
                info["write_bytes"] += len(params) - 4
                if not info["name"]:
                    info["name"] = find_name(params[4:])
                address = struct.unpack_from("<I", params)[0]
                ranges = info["ranges"]
                if ranges and ranges[-1][1] == address:
                    ranges[-1][1] = address + len(params) - 4
                    ranges[-1][2] += 1
                else:
                    ranges.append([address, address + len(params) - 4, 1])
            elif opcode == LAUNCH_RAM:
                if len(params) < 4:
                    return BAD_LAUNCH, info
                info["launch_address"] = struct.unpack_from("<I", params)[0]
                launched = True
            else:
                info["others"] += 1
    except EOFError:
        return TRUNCATED, info
    if info["records"] == 0:
        return EMPTY, info
    return (OK if launched else NO_LAUNCH), info


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    what = ap.add_mutually_exclusive_group(required=True)
    what.add_argument("--launch-only", metavar="OUT")
    what.add_argument("--config-only", metavar="OUT")
    what.add_argument("--check", metavar="FILE")
    ap.add_argument("--module", choices=sorted(NAMES), default="semco")
    ap.add_argument("--name")
    ap.add_argument("--address", default=DEFAULT_ADDRESS)
    ap.add_argument("--build", default=str(DEFAULT_BUILD))
    ap.add_argument("--machine", action="store_true")
    args = ap.parse_args()

    if args.check:
        data = open(args.check, "rb").read()
        result, info = check(data)
        if args.machine:
            print(result, info["records"], info["writes"], info["write_bytes"], info["others"],
                  "%08x" % info["launch_address"], info["name"])
            return 0 if result == OK else 1
        if result != OK:
            print("%s (%d bytes) is not a patch to send: %s (after %d records)"
                  % (args.check, len(data), WHY[result], info["records"]))
            return 1
        print("%s: %d bytes, %d records: %d Write_RAM (%d bytes), %d other, Launch_RAM at %08x; \"%s\""
              % (args.check, len(data), info["records"], info["writes"], info["write_bytes"], info["others"],
                 info["launch_address"], info["name"] or "(no description)"))
        for first, end, count in info["ranges"]:
            print("  %08x-%08x  %6d bytes in %d Write_RAM" % (first, end, end - first, count))
        if len(data) > ROOT_MAX:
            print("  NOTE: over %d bytes: the iOS 27 driver reads no file that large from the root" % ROOT_MAX)
            return 1
        return 0

    try:
        if args.launch_only:
            out, data = args.launch_only, make_launch_only()
        else:
            build = None if args.build == "none" else int(args.build, 0)
            out, data = args.config_only, make_config_only(args.module, args.name, args.address, build)
    except ValueError as e:
        print("bt-open-hcd: %s" % e, file=sys.stderr)
        return 2
    result, info = check(data)
    if result != OK:        # never write a file the loader would refuse
        print("bt-open-hcd: internal error: the file made is not a patch to send: %s" % WHY[result], file=sys.stderr)
        return 1
    with open(out, "wb") as f:
        f.write(data)
    print("bt-open-hcd: %s: %d bytes, %d records, EXPERIMENTAL, no vendor code, not run on a phone; \"%s\""
          % (out, len(data), info["records"], info["name"] or "(no description)"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
