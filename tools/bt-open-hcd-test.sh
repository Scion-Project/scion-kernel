#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/bt-open-hcd.py (the open .hcd files for the Galaxy S9's Bluetooth, docs/ios27/BLUETOOTH-OPEN-HCD.md) on this machine:
#   1. what it writes is what the description of the format says (read back here by a parser of this test's own), and
#      holds nothing that is the vendor code's: no write into the code or patch-data regions, no patch entry, no code
#      call, no poke;
#   2. its --check answers exactly as the kernel's loader does: drivers/bluetooth/bcm4361/hakios.bcm_hci.h's
#      bcm_hcd_check() (lines 313-355), built here as tools/bt_open_hcd_test.c under the address and undefined-behaviour
#      sanitizers, on the files made, on one made-up file for each of its seven refusals, and on 600 files of noise
#      and of damaged good files;
#   3. each of six faults put into a copy of the tool on purpose is caught.
# No vendor file is read: every .hcd here is made by the tool or made up by the test.
# usage: tools/bt-open-hcd-test.sh          needs cc and python3 (3.9 or later)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
PY=${PY:-python3}

cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all tools/bt_open_hcd_test.c -o "$tmp/loader"

# checks TOOL DIR: every check, against the tool TOOL; prints what fails; exit status 1 if anything does.
checks() {
	"$PY" -I - "$1" "$2" "$tmp/loader" <<'PY'
import importlib.util, os, random, struct, subprocess, sys
tool, work, loader = sys.argv[1], sys.argv[2], sys.argv[3]
os.makedirs(work, exist_ok=True)
failed = []


def want(ok, what):
    if not ok:
        failed.append(what)


def run(*args):
    p = subprocess.run([sys.executable, tool] + list(args), stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    return p.returncode, p.stdout.decode(), p.stderr.decode()


def theirs(path):          # the kernel's loader
    p = subprocess.run([loader, path], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    return p.returncode, p.stdout.decode().rstrip("\n")


def ours(path):            # the tool's --check
    rc, out, _ = run("--check", path, "--machine")
    return rc, out.rstrip("\n")


def put(name, data):
    path = os.path.join(work, name)
    with open(path, "wb") as f:
        f.write(data)
    return path


def rec(opcode, params=b""):
    return struct.pack("<HB", opcode, len(params)) + params


# ---- a parser of the test's own: the container (description, 1.1) and the stream (1.4) ----
def read_records(data):
    out, at = [], 0
    while at < len(data):
        opcode, n = struct.unpack_from("<HB", data, at)
        assert at + 3 + n <= len(data)
        out.append((opcode, data[at + 3:at + 3 + n]))
        at += 3 + n
    return out


def read_section(mem, at, magic):
    assert mem[at:at + 8] == magic, "magic"
    word, body = struct.unpack_from("<II", mem, at + 8)
    assert word == 0, "the header's word is zero"
    items, p, end = [], at + 16, at + 16 + body
    while p < end:
        key = (mem[p], mem[p + 1])
        p += 2
        n = shift = 0
        while True:
            b = mem[p]
            p += 1
            n |= (b & 0x7F) << shift
            shift += 7
            if not b & 0x80:
                break
        items.append((key, bytes(mem[p:p + n])))
        p += n
    assert p == end, "the body length is exact"
    assert items[-1] == ((0xFE, 0x00), b""), "ends with the terminator"
    return items, end


LAUNCH = rec(0xFC4E, b"\xff\xff\xff\xff")

# ---- 1a. the launch-only file ----
launch_only = os.path.join(work, "launch.hcd")
rc, out, _ = run("--launch-only", launch_only)
want(rc == 0 and "EXPERIMENTAL" in out, "launch-only: written, and said to be experimental")
want(open(launch_only, "rb").read() == LAUNCH, "launch-only: exactly one Launch_RAM at ffffffff, 7 bytes")
want(theirs(launch_only) == (0, "OK 1 0 0 0 ffffffff "), "launch-only: the loader takes it")

# ---- 1b. the configuration-only file, both modules ----
for module in ("murata", "semco"):
    path = os.path.join(work, module + ".hcd")
    rc, out, _ = run("--config-only", path, "--module", module)
    want(rc == 0 and "EXPERIMENTAL" in out, module + ": written, and said to be experimental")
    try:
        records = read_records(open(path, "rb").read())
        want(records[-1] == (0xFC4E, b"\xff\xff\xff\xff"), module + ": Launch_RAM at ffffffff last")
        want(all(op == 0xFC4C for op, _ in records[:-1]), module + ": Write_RAM and nothing else before it")
        mem, at = bytearray(), 0x00215854
        for _, params in records[:-1]:
            address = struct.unpack_from("<I", params)[0]
            want(address == at, module + ": one contiguous ascending range from 00215854")
            want(1 <= len(params) - 4 <= 251, module + ": at most 251 bytes a Write_RAM")
            want(not 0x00130000 <= address < 0x00150000, module + ": nothing written where the vendor's code and its data live")
            mem += params[4:]
            at += len(params) - 4
        static, end = read_section(mem, 0, b"BRCMcfgS")
        want([k for k, _ in static] == [(0x01, 0x01), (0x00, 0x03), (0x00, 0x01), (0xFE, 0x00)], module + ": the static items, in order")
        want(static[0][1] == struct.pack("<I", 37400), module + ": the crystal is 37.4 MHz")
        want(static[1][1] == bytes.fromhex("AC1F00B26143"), module + ": the default address, least significant byte first")
        pointer = struct.unpack("<7I", static[2][1])
        want(pointer[0] == 0x00215854 + end and pointer[1:] == (0,) * 6, module + ": the pointer names where the dynamic section is")
        dynamic, end2 = read_section(mem, pointer[0] - 0x00215854, b"BRCMcfgD")
        want(end2 == len(mem), module + ": the stream ends at the last byte written")
        keys = [k for k, _ in dynamic]
        want(keys == [(0x03, 0x03), (0x16, 0x03), (0xFE, 0x00)], module + ": the name, the build number, the terminator; nothing else")
        for bad in ((0x10, 0x01), (0x06, 0x01), (0x03, 0x01)):
            want(bad not in keys, module + ": no patch entry, code call or poke")
        name = dynamic[0][1]
        want(name.endswith(b"\0") and name[:3] == b"BCM" and module.encode() in name, module + ": a name of our own, zero-ended")
        want(b"[Version" not in name and b"Crown" not in name, module + ": the name is not the vendor's")
        want(dynamic[1][1] == struct.pack("<H", 1), module + ": build number 1")
        rc, line = theirs(path)
        want(rc == 0 and line.startswith("OK %d %d %d 0 ffffffff BCM" % (len(records), len(records) - 1, len(mem))),
             module + ": the loader takes it and logs our name")
    except Exception as e:      # a file that cannot be read back at all
        want(False, module + ": read back (" + repr(e) + ")")

# ---- 1c. the options ----
path = os.path.join(work, "opt.hcd")
rc, _, _ = run("--config-only", path, "--build", "none", "--address", "02:11:22:33:44:55", "--name", "BCM open test name")
try:
    records = read_records(open(path, "rb").read())
    mem = b"".join(p[4:] for _, p in records[:-1])
    static, end = read_section(mem, 0, b"BRCMcfgS")
    dynamic, _ = read_section(mem, end, b"BRCMcfgD")
    want(rc == 0 and static[1][1] == bytes.fromhex("554433221102"), "--address: stored least significant byte first")
    want([k for k, _ in dynamic] == [(0x03, 0x03), (0xFE, 0x00)], "--build none: no build item")
    want(dynamic[0][1] == b"BCM open test name\0", "--name: taken")
except Exception as e:
    want(False, "the options: read back (" + repr(e) + ")")
for bad in (["--name", "Open name without the prefix"], ["--name", "BCM short"], ["--name", "BCM4361B2 Crown [Version: 1]"],
            ["--address", "43:61:B2"], ["--build", "70000"]):
    refused = os.path.join(work, "refused.hcd")
    rc, _, _ = run("--config-only", refused, *bad)
    want(rc == 2 and not os.path.exists(refused), "refused, and nothing written: " + " ".join(bad))

# ---- 2. --check against the loader: one made-up file for each answer ----
W = rec(0xFC4C, struct.pack("<I", 0x00215854) + b"x" * 20)
cases = {
    "OK": W + LAUNCH,
    "EMPTY": b"",
    "TRUNCATED": W + LAUNCH[:5],
    "NOT_VENDOR": rec(0x0C03) + LAUNCH,                             # HCI_Reset is not a vendor command
    "SHORT_WRITE": rec(0xFC4C, b"\x54\x58\x21") + LAUNCH,
    "NO_LAUNCH": W,
    "LAUNCH_EARLY": LAUNCH + W,
    "BAD_LAUNCH": W + rec(0xFC4E, b"\xff\xff\xff"),
}
for expect, data in cases.items():
    path = put("case-" + expect, data)
    a, b = theirs(path), ours(path)
    want(a[1].split(" ")[0] == expect, "the loader answers %s for the made-up file (it says %s)" % (expect, a[1]))
    want(a == b, "--check and the loader agree on %s (%r, %r)" % (expect, b, a))
# what the loader also takes: another vendor command; two Launch_RAMs are not taken; a name needs 12 printable bytes
extra = {
    "other-vendor": (rec(0xFC27, b"\0" * 12) + W + LAUNCH, "OK 3 1 20 1 ffffffff "),
    "two-launches": (LAUNCH + LAUNCH, "LAUNCH_EARLY 1 0 0 0 ffffffff "),
    "name-short": (rec(0xFC4C, b"\0\0\0\0BCM short\0") + LAUNCH, "OK 2 1 10 0 ffffffff "),
    "name-long": (rec(0xFC4C, b"\0\0\0\0..BCM twelve ok\0") + LAUNCH, "OK 2 1 16 0 ffffffff BCM twelve ok"),
    "name-first": (rec(0xFC4C, b"\0\0\0\0BCM the first one\0") + rec(0xFC4C, b"\0\0\0\0BCM the second one\0") + LAUNCH,
                   "OK 3 2 37 0 ffffffff BCM the first one"),
}
for name, (data, line) in extra.items():
    path = put("extra-" + name, data)
    a, b = theirs(path), ours(path)
    want(a[1] == line, "the loader on %s: %r" % (name, a[1]))
    want(a == b, "--check and the loader agree on %s (%r, %r)" % (name, b, a))

# ---- 2b. noise, and good files damaged: the two must say the same, whatever it is ----
rng = random.Random(4361)
good = open(os.path.join(work, "semco.hcd"), "rb").read()
noise = []
for n in range(600):
    if n % 3 == 0:
        data = bytes(rng.getrandbits(8) for _ in range(rng.randrange(0, 400)))
    elif n % 3 == 1:        # vendor-looking records, so the walk goes deep
        data = b"".join(rec(rng.choice((0xFC4C, 0xFC4C, 0xFC4E, 0xFC27, 0x0C03)), bytes(rng.getrandbits(8) for _ in range(rng.randrange(0, 40))))
                        for _ in range(rng.randrange(0, 12)))
    else:
        data = bytearray(good)
        for _ in range(rng.randrange(1, 4)):
            data[rng.randrange(len(data))] = rng.getrandbits(8)
        data = bytes(data[:rng.randrange(1, len(data) + 1)])
    noise.append((put("noise-%03d" % n, data), data))
# the loader once over all of them; the tool's check() called in this process (the same function --check prints from)
p = subprocess.run([loader] + [path for path, _ in noise], stdout=subprocess.PIPE)
lines = p.stdout.decode("latin-1").split("\n")[:-1]
spec = importlib.util.spec_from_file_location("bt_open_hcd", tool)
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)
want(len(lines) == len(noise), "the loader answered for every file of noise")
kinds = set()
for (path, data), line in zip(noise, lines):
    result, info = mod.check(data)
    mine = "%s %d %d %d %d %08x %s" % (result, info["records"], info["writes"], info["write_bytes"], info["others"],
                                      info["launch_address"], info["name"])
    kinds.add(result)
    if mine != line:
        want(False, "--check and the loader disagree on %s: %r, %r" % (data.hex(), mine, line))
        break
want(len(kinds) >= 6, "the noise reached at least six of the loader's eight answers (%s)" % " ".join(sorted(kinds)))

# ---- 2c. --check's own output: the ranges, and the exit status ----
rc, out, _ = run("--check", os.path.join(work, "semco.hcd"))
want(rc == 0 and "00215854-" in out and "Launch_RAM at ffffffff" in out, "--check prints the range written and the launch address")
rc, out, _ = run("--check", os.path.join(work, "case-NO_LAUNCH"))
want(rc == 1 and "the last record is not Launch_RAM" in out, "--check says why a file is not a patch, in the loader's words")

for what in failed:
    print("  FAILED: " + what)
print("%d check(s) failed" % len(failed) if failed else "all checks passed")
sys.exit(1 if failed else 0)
PY
}

echo "tools/bt-open-hcd.py:"
checks tools/bt-open-hcd.py "$tmp/good"

# 3. faults put in on purpose: each must be caught by the checks above
n=0
fault() { # WHAT SED-EXPRESSION
	n=$((n + 1))
	sed "$2" tools/bt-open-hcd.py > "$tmp/fault$n.py"
	if cmp -s tools/bt-open-hcd.py "$tmp/fault$n.py"; then echo "fault $n ($1) changed nothing: the test is out of date"; exit 1; fi
	if checks "$tmp/fault$n.py" "$tmp/fault$n" > "$tmp/fault$n.out" 2>&1; then
		echo "fault $n NOT caught: $1"; exit 1
	fi
	echo "ok   fault $n caught ($(grep -c FAILED "$tmp/fault$n.out") check(s) failed): $1"
}
fault "the stream put somewhere else" 's/^STREAM_AT = 0x00215854/STREAM_AT = 0x00215858/'
fault "the section pointer one byte off" 's/dynamic_at = STREAM_AT + len(static(0))/dynamic_at = STREAM_AT + len(static(0)) + 1/'
fault "the terminator not counted in the body length" 's/struct.pack("<II", 0, len(body)) + body/struct.pack("<II", 0, len(body) - 3) + body/'
fault "the address stored most significant byte first" 's/for p in reversed(parts))/for p in parts)/'
fault "--check takes a file with no Launch_RAM" 's/return (OK if launched else NO_LAUNCH), info/return OK, info/'
fault "--check takes a record that is not a vendor command" 's/if opcode >> 10 != 0x3F:/if False:/'
echo "bt-open-hcd-test: all passed"
