#!/usr/bin/env python3
"""sbca-build-of.py DYLIB [QC_DIR] : which iOS builds' QuartzCore table a built libsbca (/usr/lib/s.dylib) carries.

sbca.c is compiled for one build (-DSBCA_QC_TABLE="sbca-qc/<BUILD>.h", tools/ios27/ca-gpu/build-sbca*.sh); on another build
every patch finds other instructions and is left alone, with nothing on the console. ch-27_3-b (19 Dec 2026) had the 24B156
library on a 24C69 root: no 'BGRA' framebuffer patch, so backboardd presented extended-range frames the panel's DPP does not
take (black for 15 minutes), no EDR patch, no shader warm-up skip (chronod aborted). A build is named when both halves of its
QC_FRAMEBUFFER_PIXEL_FORMAT appear as the immediates of a MOVZ (bits 0-15) and a MOVK (bits 16-31) instruction.
QC_DIR: the sbca-qc headers (default userland/src/sbca-qc of this checkout). Prints the builds, one a line; exit 0 if any.
"""
import os, re, struct, sys

def table(qc_dir):
    out = {}
    for f in sorted(os.listdir(qc_dir)):
        m = re.match(r'(\w+)\.h$', f)
        if not m:
            continue
        t = open(os.path.join(qc_dir, f)).read()
        a = re.search(r'#define\s+QC_FRAMEBUFFER_PIXEL_FORMAT\s+(0x[0-9a-fA-F]+)', t)
        if a:
            out[m.group(1)] = int(a.group(1), 16)
    return out

def moves(data):
    seen = set()
    for i in range(0, len(data) - 3, 4):
        w = struct.unpack_from('<I', data, i)[0]
        op = w & 0x7f800000
        if op == 0x52800000:            # MOVZ (32 or 64 bit)
            seen.add(('z', (w >> 21) & 3, (w >> 5) & 0xffff))
        elif op == 0x72800000:          # MOVK
            seen.add(('k', (w >> 21) & 3, (w >> 5) & 0xffff))
    return seen

def builds_of(path, qc_dir):
    seen = moves(open(path, 'rb').read())
    return [b for b, a in table(qc_dir).items()
            if ('z', 0, a & 0xffff) in seen and ('k', 1, (a >> 16) & 0xffff) in seen]

if __name__ == '__main__':
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    here = os.path.dirname(os.path.abspath(__file__))
    qc = sys.argv[2] if len(sys.argv) == 3 else os.path.join(here, '..', '..', '..', 'userland', 'src', 'sbca-qc')
    found = builds_of(sys.argv[1], qc)
    for b in found:
        print(b)
    sys.exit(0 if found else 1)
