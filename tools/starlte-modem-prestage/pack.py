#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""pack.py PRE.Image INNER.img TEMPLATE.img OUT.img

The pre-stage's Image, then INNER.img's kernel slot (BootShim, UEFI, XNUP payload) at the next 4 KiB, as the kernel of a BOOT
image whose header and device tree are TEMPLATE.img's."""
import hashlib
import importlib.util
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('spb', ROOT / 'tools/ios27/starlte-pack-boot.py')
spb = importlib.util.module_from_spec(spec)
spec.loader.exec_module(spb)
pre, inner, template, out_path = sys.argv[1:]

b = Path(inner).read_bytes()
assert b[:8] == b'ANDROID!'
size, page = struct.unpack_from('<I', b, 8)[0], struct.unpack_from('<I', b, 36)[0]
slot = b[page:page + size]
assert struct.unpack_from('<I', slot, 0x84)[0] != 0xd2be0005, 'the shim still puts the payload in the modem\'s memory'
assert slot[0xb0 + 0x200000:0xb0 + 0x200004] == b'XNUP', 'no payload behind the shim and the UEFI'
assert b'cp_pre=0' in slot, 'no cp_pre=0 for the pre-stage to rewrite'

kernel = bytearray(Path(pre).read_bytes())
kernel += bytes(-len(kernel) % 4096)
kernel += slot
tpl = spb.parse(Path(template).read_bytes())
stock = spb.image_header(tpl['kernel'])
struct.pack_into('<3Q', kernel, 8, *stock)
struct.pack_into('<Q', kernel, 16, max((len(kernel) + 0x10000 + 0xfff) & ~0xfff, stock[1]))
ramdisk, align, dt = bytes(4096), tpl['align'], tpl['dt']
sha = hashlib.sha1()
for blob in (bytes(kernel), ramdisk, b'', dt):
    sha.update(blob)
    sha.update(struct.pack('<I', len(blob)))
hdr = bytearray(tpl['page'])
hdr[:8] = b'ANDROID!'
struct.pack_into('<10I', hdr, 8, len(kernel), tpl['kernel_addr'], len(ramdisk), tpl['ramdisk_addr'], 0, tpl['second_addr'],
                 tpl['tags_addr'], tpl['page'], len(dt), tpl['os_version'])
hdr[48:64] = tpl['name']
hdr[64:576] = tpl['cmdline']
hdr[576:596] = sha.digest()
hdr[608:1632] = tpl['extra_cmdline']
out = bytearray(hdr)
for blob in (bytes(kernel), ramdisk, dt):
    out += blob + bytes(align(len(blob)) - len(blob))
assert len(out) <= spb.BOOT_PARTITION_SIZE, 'larger than BOOT: %d' % len(out)
Path(out_path).write_bytes(out)
print('%s: %d bytes, sha256 %s' % (out_path, len(out), hashlib.sha256(out).hexdigest()))
