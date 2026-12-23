# SPDX-License-Identifier: MIT-0
"""The files of the made-up Pixel 10 for tools/modem/s5400-test.sh, into the directory it is started in: a modem.bin with the
phone's table and nothing of its content, its folder, the list of radio configurations, the GPS chip's file, the two NV files
as they are in tools/modem/f2fsro.xz.b64. usage: phone.py F2FSRO.XZ.B64"""
import base64, gzip, json, lzma, os, struct, sys, zlib


def noise(seed, n):
    x, out = seed, bytearray()
    while len(out) < n:
        x = (x * 1103515245 + 12345) & 0xffffffff
        out += struct.pack('<I', x ^ x >> 13)
    return bytes(out[:n])


NV = 0x80000
parts = [('BOOT', noise(1, 0x15000), None), ('MAIN', noise(2, 0x23450), None), ('PSP', noise(3, 0x1000), None),
         ('NV_NORM', None, NV), ('NV_PROT', None, NV), ('RF_CFG', None, 0x3000), ('REPLAY', None, 0x800), ('BUILD', b'made up\n' * 12, None)]
table, body, at = [struct.pack('<12sIIIII', b'TOC', 0, 0, 0x200, 0x11, 7)], b'', 0x200
for i, (name, data, size) in enumerate(parts):
    if data is None:
        table.append(struct.pack('<12sIIIII', name.encode(), 0, 0, size, 0, i + 1))
    else:
        table.append(struct.pack('<12sIIIII', name.encode(), at, 0x40000000 + at, len(data), zlib.crc32(data), i + 1))
        body += data
        at += len(data)
folder = 'tree/images/laguna-made-up'
os.makedirs(folder)
os.symlink('laguna-made-up', 'tree/images/default')
open(folder + '/modem.bin', 'wb').write(b''.join(table).ljust(0x200, b'\0') + body)
row = dict(stage=6, major=1, minor=0, rf_sku=1, rf_sub=7, modem_hw=10, rfid=615, hwinfo=1041, config_file='rf/right.bin')
json.dump({'configurations': [{'platform': 5, 'product': 3, 'config_table': [row]}]}, open(folder + '/hardware_config.json', 'w'))
rf = noise(9, 0x3000)
open('right.bin', 'wb').write(rf)
open(folder + '/right.bin.gz', 'wb').write(gzip.compress(rf, mtime=0))
open('kepler.bin', 'wb').write(noise(10, 0x23456))
efs = lzma.decompress(base64.b64decode(open(sys.argv[1]).read()))
with open('efs.img', 'wb') as f:
    for i in range(0, len(efs), 65536):
        if any(efs[i:i + 65536]):
            f.seek(i)
            f.write(efs[i:i + 65536])
    f.truncate(len(efs))
for f in (1, 2):
    open('nv%d.bin' % (f - 1), 'wb').write(b''.join(struct.pack('<I', (f + b * 0x9e3779b1) & 0xffffffff) * 1024 for b in range(NV // 4096)))
