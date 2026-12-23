#!/bin/bash
# SPDX-License-Identifier: MIT-0
# The disk on the USB cable without a cable: the protocol (drivers/usb/function/hakios.usb_disk.h) with its answers lost, cut, late and
# broken, then the same questions to tools/usb-disk.py, then copies of the header with one mistake each, every one of which must fail.
set -e
cd "$(dirname "$0")/.."
# without it every mistake would seem to be caught
command -v timeout >/dev/null || { echo "usb-disk-test: needs timeout (macOS: brew install coreutils)" >&2; exit 2; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
build() { cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/usb_disk_test.c -o "$2" -lz; }
build drivers/usb/function "$tmp/t"; "$tmp/t"
"$tmp/t" "$tmp/image"
before=$(cksum <"$tmp/image")
python3 - "$tmp/t" "$tmp/image" <<'PY'
import os, subprocess, sys
s = subprocess.Popen([sys.executable, 'tools/usb-disk.py', '--stdio', sys.argv[2]], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
fds = (s.stdout.fileno(), s.stdin.fileno())
sys.exit(subprocess.call([sys.argv[1], *map(str, fds)], pass_fds=fds, timeout=60))
PY
# the server's own loop, with a stand-in for libusb that is the cable and the phone
cc -O1 -g -Wall -Wextra -Werror -shared -fPIC -I drivers/usb/function tools/usb_disk_cable.c -o "$tmp/cable.so" -lz -lpthread
cable() { # cable <server>
	IMAGE="$tmp/image" timeout 60 python3 - "$1" "$tmp" <<'PY'
import ctypes, importlib.util, sys
spec = importlib.util.spec_from_file_location('usb_disk', sys.argv[1])
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
m.library = lambda: ctypes.CDLL(sys.argv[2] + '/cable.so')
m.main(['usb-disk.py', sys.argv[2] + '/image'])
PY
}
cable tools/usb-disk.py >"$tmp/said" || { tail -1 "$tmp/said"; exit 1; }
tail -1 "$tmp/said"
served() { # served <text as it is> <text with the mistake> <what it is>
	python3 - tools/usb-disk.py "$tmp/bad.py" "$1" "$2" <<'PY'
import sys
src, dst, was, bad = sys.argv[1:]
t = open(src).read()
if t.count(was) != 1: sys.exit("usb-disk-test: the line of a mistake is not there exactly once: " + was)
open(dst, "w").write(t.replace(was, bad))
PY
	if cable "$tmp/bad.py" >/dev/null 2>&1; then echo "usb-disk-test: NOT CAUGHT: $3" >&2; exit 1; fi
	echo "usb-disk-test: caught: $3"
}
served 'ctypes.byref(got), 0)' 'ctypes.byref(got), 1000)' "the server gives up a read of a phone that asks nothing"
served 'INTERFACE, EP_IN, EP_OUT = 2,' 'INTERFACE, EP_IN, EP_OUT = 1,' "the serial port's interface claimed"
served 'u.libusb_release_interface(dev, INTERFACE)' 'sys.exit(1)' "the end at the first pulled cable"
[ "$before" = "$(cksum <"$tmp/image")" ] || { echo "usb-disk-test: the image was changed" >&2; exit 1; }
n=0
mistake() { # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1)); mkdir "$tmp/m$n"
	python3 - drivers/usb/function/hakios.usb_disk.h "$tmp/m$n/hakios.usb_disk.h" "$1" "$2" <<'PY'
import sys
src, dst, was, bad = sys.argv[1:]
t = open(src).read()
if t.count(was) != 1: sys.exit("usb-disk-test: the line of a mistake is not there exactly once: " + was)
open(dst, "w").write(t.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/t"
	if timeout 20 "$tmp/m$n/t" >/dev/null 2>&1; then echo "usb-disk-test: NOT CAUGHT: $3" >&2; exit 1; fi
	echo "usb-disk-test: caught: $3"
}
mistake 'a->number != q.number ||' '' "an answer to another question taken"
mistake 'crc32(0, to, bytes) != a->data_crc' 'false' "broken data taken"
mistake '(uint32_t)usbd_get(b + 60, 4) == crc32(0, b, 60)' 'true' "a broken header taken"
mistake 'q.image != 0 && q.image != image' 'false' "another image not seen"
mistake 'q.where > size || q.bytes > size - q.where' 'q.where + q.bytes > size' "a sum that wraps"
mistake 'where > c->size || len > c->size - where' 'false' "a read past the end asked for"
mistake 'to += n;' '' "the second part of a long read over the first"
echo "usb-disk-test: $n mistakes in the protocol and 3 in the server caught"
