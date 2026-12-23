#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Serve a disk image to a phone on the USB cable, for reading only: the root of a run that writes nothing to the phone's storage.

usage: usb-disk.py IMAGE            the phone started with usb_disk=1 ufs_root=usb rd=ufsroot0 rootrw=1
       usb-disk.py --stdio IMAGE    questions on standard input, answers on standard output (tools/usb-disk-test.sh)

The image is opened for reading and never written; nothing in the protocol asks for more (drivers/usb/function/hakios.usb_disk.h).
Start it before or after the phone, and leave it running for the whole of the run: the phone reads its programs through it. After a
pulled cable it finds the phone again by itself. The image must not change while a phone runs from it: its size and time are looked at
before each answer, and a changed one is refused.

Needs libusb 1.0 (macOS: brew install libusb; Linux: libusb-1.0-0, and the right to open the device).
"""
import ctypes
import ctypes.util
import os
import signal
import struct
import sys
import time
import zlib

VID, PID = 0x1209, 0x0002               # pid.codes' test numbers, for development only
INTERFACE, EP_IN, EP_OUT = 2, 0x83, 0x03
HEAD, MOST = 64, 128 * 1024
ASK, ANSWER = 0x31716453, 0x31616453
HELLO, READ = 1, 2
OK, E_ASK, E_RANGE, E_IMAGE, E_FILE = range(5)


class Image:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDONLY)
        self.size = os.lseek(self.fd, 0, os.SEEK_END)
        self.was = self.now()
        if self.size == 0 or self.size % 4096:
            sys.exit('usb-disk: %s: %d bytes are not a disk of 4 KB blocks' % (path, self.size))
        # the same file served again is the same image; one that was written to in between is not
        seed = struct.pack('<QQ', self.size, self.was[1]) + os.pread(self.fd, 1 << 20, 0)
        self.identity = (zlib.crc32(seed) << 32 | zlib.crc32(seed[::-1])) or 1
        self.reads = self.bytes = 0

    def now(self):
        s = os.fstat(self.fd)
        return s.st_size, s.st_mtime_ns

    def answer(self, ask):
        """the answer's bytes, or None for something that is no question"""
        if len(ask) != HEAD:
            return None
        magic, number, what, count, where, image = struct.unpack_from('<IIIIQQ', ask)
        if magic != ASK or struct.unpack_from('<I', ask, 60)[0] != zlib.crc32(ask[:60]):
            return None
        status, data = OK, b''
        if image not in (0, self.identity):
            status = E_IMAGE
        elif what == READ:
            if count == 0 or count > MOST or where + count > self.size:
                status = E_RANGE
            else:
                try:
                    data = os.pread(self.fd, count, where)
                except OSError:
                    data = b''
                if len(data) != count or self.now() != self.was:
                    status, data = E_FILE, b''
                self.reads += 1
                self.bytes += len(data)
        elif what != HELLO or count != 0:
            status = E_ASK
        head = struct.pack('<IIIIQQI', ANSWER, number, status, len(data), self.size, self.identity, zlib.crc32(data)).ljust(60, b'\0')
        return head + struct.pack('<I', zlib.crc32(head)) + data


def stdio(image):
    while True:
        ask = sys.stdin.buffer.read(HEAD)
        if len(ask) < HEAD:
            return
        out = image.answer(ask)
        if out is not None:
            sys.stdout.buffer.write(out)
            sys.stdout.buffer.flush()


def library():
    for name in (ctypes.util.find_library('usb-1.0'), '/opt/homebrew/lib/libusb-1.0.dylib', '/usr/local/lib/libusb-1.0.dylib', 'libusb-1.0.so.0'):
        try:
            if name:
                return ctypes.CDLL(name)
        except OSError:
            pass
    sys.exit('usb-disk: no libusb 1.0 here (macOS: brew install libusb)')


def usb(image):
    u = library()
    p = ctypes.c_void_p
    u.libusb_open_device_with_vid_pid.restype = p
    u.libusb_open_device_with_vid_pid.argtypes = [p, ctypes.c_uint16, ctypes.c_uint16]
    u.libusb_bulk_transfer.argtypes = [p, ctypes.c_ubyte, p, ctypes.c_int, ctypes.POINTER(ctypes.c_int), ctypes.c_uint]
    for f in (u.libusb_claim_interface, u.libusb_release_interface):
        f.argtypes = [p, ctypes.c_int]
    u.libusb_close.argtypes = [p]
    if u.libusb_init(None) != 0:
        sys.exit('usb-disk: libusb did not start')
    into, got = ctypes.create_string_buffer(512), ctypes.c_int()
    said = 0
    while True:
        dev = u.libusb_open_device_with_vid_pid(None, VID, PID)
        if not dev or u.libusb_claim_interface(dev, INTERFACE) != 0:
            if dev:
                u.libusb_close(dev)
            if time.time() - said > 30:
                print('usb-disk: waiting for the phone (%04x:%04x)' % (VID, PID), flush=True)
                said = time.time()
            time.sleep(0.25)
            continue
        print('usb-disk: the phone is there', flush=True)
        shown = time.time()
        while True:
            # no limit: a phone that has all it needs asks nothing for minutes, and on a Mac each read that is given up resets the
            # endpoint on the cable. A pulled cable ends it
            e = u.libusb_bulk_transfer(dev, EP_IN, into, 512, ctypes.byref(got), 0)
            if e != 0:
                break
            out = image.answer(into.raw[:got.value])
            if out is None:
                continue
            # one transfer, whatever its length: the phone waits for just so many bytes
            if u.libusb_bulk_transfer(dev, EP_OUT, out, len(out), ctypes.byref(got), 5000) not in (0, -7):
                break
            if time.time() - shown > 10:
                print('usb-disk: %d reads, %d MB' % (image.reads, image.bytes >> 20), flush=True)
                shown = time.time()
        print('usb-disk: the phone is gone (libusb %d); %d reads, %d MB so far' % (e, image.reads, image.bytes >> 20), flush=True)
        u.libusb_release_interface(dev, INTERFACE)
        u.libusb_close(dev)


def main(argv):
    args = [a for a in argv[1:] if a != '--stdio']
    if len(args) != 1 or args[0].startswith('-'):
        sys.exit(__doc__)
    image = Image(args[0])
    if '--stdio' in argv:
        return stdio(image)
    print('usb-disk: %s, %d MB, read only' % (args[0], image.size >> 20), flush=True)
    signal.signal(signal.SIGINT, signal.SIG_DFL)        # Ctrl-C while libusb waits; there is nothing to put away
    usb(image)


if __name__ == '__main__':
    main(sys.argv)
