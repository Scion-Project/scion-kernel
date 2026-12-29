#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""patch-uefi-payload.py IN_FD OUT_FD [NEW_BASE]

Moves the HakiOS UEFI's "XNU Payload" landing place from 0xF0000000 (the start of the modem's memory, modem_if) to
NEW_BASE (default 0xD8000000), so that the CP image can be checked by the secure world BEFORE the UEFI runs and stay
untouched. Binary patch of the prebuilt SILICIUM_UEFI.fd, every change asserted against the expected original bytes:
  - PrePi (FFS 1, uncompressed): the memory-map descriptor "XNU Payload" (address 0xF0000000, length 0x04000000)
  - the LZMA-compressed DXE volume (FFS 2): the same descriptor in the four DXE drivers that link MemoryMapLib
    (ChipInfoDxe, PmicDxe, SimpleFbDxe, RamManagerDxe), and BdsDxe's five instructions that name the payload
    (movz/movk of 0xF000 / 0xF3FF in the upper half), then recompressed (LZMA alone header with the real size),
    the GUID section and FFS 2 re-sized, FFS 2's header checksum set, the rest of the FV filled with 0xFF.
Nothing else changes. Prints what it did.
"""
import lzma
import struct
import sys
import uuid

IN, OUT = sys.argv[1], sys.argv[2]
NEW = int(sys.argv[3], 0) if len(sys.argv) > 3 else 0xD8000000
OLD = 0xF0000000
assert NEW & 0xFFFF == 0 and NEW < 1 << 32
fd = bytearray(open(IN, 'rb').read())
assert len(fd) == 0x200000

# ---- the FV and its two files (layout seen in the prebuilt image) ----
assert fd[0x28:0x2c] == b'_FVH'
F1, F2 = 0x48, 0xb000
assert fd[F2 + 18] == 0x0b and fd[F1 + 18] == 0x03
f2_size = int.from_bytes(fd[F2 + 20:F2 + 23], 'little')
assert f2_size == 0x69eab
assert fd[F2 + 17] == 0xAA and fd[F2 + 19] == 0x00      # no file checksum (fixed 0xAA)

# ---- PrePi descriptor ----
DESC = struct.pack('<QQ', OLD, 0x04000000)
NDESC = struct.pack('<QQ', NEW, 0x04000000)
p = 0x91b8
assert fd[p:p + 16] == DESC and fd[p - 32:p - 21] == b'XNU Payload'
assert fd.count(DESC) == 1
fd[p:p + 16] = NDESC
print(f'PrePi: descriptor at {p:#x} -> {NEW:#x}')

# ---- the compressed DXE volume ----
LZMA_GUID = uuid.UUID('EE4E5898-3914-4259-9D6E-DC7BD79403CF').bytes_le
S = F2 + 24                                              # the GUID section
s_size = int.from_bytes(fd[S:S + 3], 'little')
assert fd[S + 3] == 0x02 and fd[S + 4:S + 20] == LZMA_GUID and s_size == f2_size - 24
data_off, attrs = struct.unpack_from('<HH', fd, S + 20)
assert data_off == 24
comp = bytes(fd[S + data_off:S + s_size])
props, dict_size, unpacked = comp[0], struct.unpack_from('<I', comp, 1)[0], struct.unpack_from('<Q', comp, 5)[0]
dec = bytearray(lzma.decompress(comp, format=lzma.FORMAT_ALONE))
assert len(dec) == unpacked == 2379784, (len(dec), unpacked)
print(f'DXE volume: {len(comp)} bytes compressed, {len(dec)} unpacked, props {props:#x} dict {dict_size:#x}')

for off, name in ((0x6f9bc, 'ChipInfoDxe'), (0x78b3c, 'PmicDxe'), (0x8c6a4, 'SimpleFbDxe'), (0xe7a7c, 'RamManagerDxe')):
    assert dec[off:off + 16] == DESC, name
    dec[off:off + 16] = NDESC
    print(f'  {name}: descriptor at {off:#x} -> {NEW:#x}')
assert dec.count(DESC) == 0


def movw(word, imm):
    return (word & ~(0xFFFF << 5)) | (imm << 5)


hi_old, hi_new = OLD >> 16, NEW >> 16
tail_old, tail_new = (OLD + 0x3FFF000) >> 16, (NEW + 0x3FFF000) >> 16          # 0xF3FF -> 0xDBFF
for off, want in ((0x964ec, 0x52be0008), (0x96500, 0x72be0016), (0x9688c, 0x52be0008), (0x968a0, 0x52be0001),
                  (0x96874, 0x72be7ff3)):
    w = struct.unpack_from('<I', dec, off)[0]
    assert w == want, (hex(off), hex(w))
    imm = (w >> 5) & 0xFFFF
    new_imm = hi_new if imm == hi_old else tail_new if imm == tail_old else None
    assert new_imm is not None
    struct.pack_into('<I', dec, off, movw(w, new_imm))
    print(f'  BdsDxe {off:#x}: {w:#010x} -> {movw(w, new_imm):#010x} (imm {imm:#x} -> {new_imm:#x})')

# recompress: raw LZMA1 with the original properties, the 13-byte header written with the real size
lc, rem = props % 9, props // 9
lp, pb = rem % 5, rem // 5
raw = lzma.compress(bytes(dec), format=lzma.FORMAT_RAW,
                    filters=[{'id': lzma.FILTER_LZMA1, 'dict_size': dict_size, 'lc': lc, 'lp': lp, 'pb': pb}])
newcomp = bytes([props]) + struct.pack('<I', dict_size) + struct.pack('<Q', len(dec)) + raw
assert lzma.decompress(newcomp, format=lzma.FORMAT_ALONE) == bytes(dec)
new_s_size = 24 + len(newcomp)
new_f_size = 24 + new_s_size
fv_end = 0x200000
assert F2 + new_f_size + 8 < fv_end
sect = bytearray(fd[S:S + 24])
sect[0:3] = new_s_size.to_bytes(3, 'little')
ffs = bytearray(fd[F2:F2 + 24])
ffs[20:23] = new_f_size.to_bytes(3, 'little')
ffs[16] = 0
hdr = bytearray(ffs)
hdr[17] = 0        # the file checksum byte and the state are not in the header sum
hdr[23] = 0
ffs[16] = (0x100 - (sum(hdr) & 0xFF)) & 0xFF
body = bytes(ffs) + bytes(sect) + newcomp
fd[F2:fv_end] = body + b'\xff' * (fv_end - F2 - len(body))
print(f'DXE volume recompressed: {len(newcomp)} bytes; FFS 2 {f2_size:#x} -> {new_f_size:#x}, header checksum {ffs[16]:#04x}')

# a final look: the new image parses the same way and decompresses to the patched bytes
chk = bytes(fd)
s2 = int.from_bytes(chk[F2 + 20:F2 + 23], 'little')
assert s2 == new_f_size and (sum(chk[F2:F2 + 16]) + chk[F2 + 16] + sum(chk[F2 + 18:F2 + 23])) & 0xFF == 0
assert lzma.decompress(chk[S + 24:S + new_s_size], format=lzma.FORMAT_ALONE) == bytes(dec)
open(OUT, 'wb').write(chk)
print(f'written {OUT}')
