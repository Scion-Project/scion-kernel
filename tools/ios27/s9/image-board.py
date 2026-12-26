#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""image-board.py [--want starlte|star2lte] FILE : the phone a BOOT image or payload of make-boot-image.sh was made for.

The Galaxy S9 and S9+ differ in their panel, cameras and sensor board, and one's image must not land on the other. The device
tree in an image names its board (/chosen firmware-version, mkadt_starlte.py --board), and the payload is stored as it is, so
the name is read by looking for it. Prints starlte, star2lte or none (an Android boot image, or any file that names no board).
With --want: exit 1 when the file names the other board, or both. `none` passes: flash.sh also writes Android's BOOT back.
"""
import argparse
import mmap
import os
import sys

BOARDS = ('starlte', 'star2lte')


def boards_in(path):
    """the boards the file names, in BOARDS' order"""
    if os.path.getsize(path) == 0:
        return []
    with open(path, 'rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
        return [b for b in BOARDS if m.find(b'%s-entry\0' % b.encode()) >= 0]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--want', choices=BOARDS)
    ap.add_argument('file')
    a = ap.parse_args()
    found = boards_in(a.file)
    if a.want and found not in ([], [a.want]):
        sys.exit('image-board: %s was made for %s, and this is for a %s' % (a.file, ' and '.join(found), a.want))
    print(' '.join(found) or 'none')


if __name__ == '__main__':
    main()
