#!/usr/bin/env python3
# gate lib/phonehashes.py IMG [--verify]: the named phone's USERDATA chunk hashes (TWRP, read only; ADB and ANDROID_SERIAL
# from the environment, the phone's pinned adb wrapper), written as IMG.hashes in root-sync format so that
# root-sync-resume.py push IMG writes every chunk that differs; --verify compares the phone with IMG and writes nothing.
# (scion-phoneB/b-phonehashes.py with the serial a parameter.)
# First it reads USERDATA's size (blockdev --getsize64 on the device s9guard resolved) and refuses (TOO-BIG, nothing read
# or written) an image that would reach USERDATA's last 64 MiB, where the kernel keeps its console log: the room is
# hfs-grow.py's fit(), the size channel/fitroot.sh grows a staged root to. It prints the size to record in phones/*.conf.
import hashlib, importlib.util, json, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
RS = os.path.expanduser('~/s9/agents/ios27-phone-gpu/root-sync-resume.py')


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path); m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m); return m


hg = load('hfs_grow', os.path.join(HERE, '..', '..', 'tools', 'ios27', 's9', 'hfs-grow.py'))


def room(userdata_bytes, img_bytes):
    """(ok, line): whether an image of img_bytes may be written to a USERDATA of userdata_bytes, and what to print."""
    fit = hg.fit(userdata_bytes)
    line = 'USERDATA %d bytes (USERDATA_BYTES=%d); root %d bytes, room %d' % (userdata_bytes, userdata_bytes, img_bytes, fit)
    if img_bytes > fit:
        return False, 'TOO-BIG: %s: the root would reach the console log in USERDATA\'s last 64 MiB; nothing read or written' % line
    if img_bytes < fit:
        line += ' (%d MiB of USERDATA unused: staged for a smaller USERDATA, or before USERDATA_BYTES was in phones/*.conf)' % ((fit - img_bytes) >> 20)
    return True, line


def main():
    sys.path.insert(0, os.path.dirname(RS)); rs = load('rs', RS)
    img = sys.argv[1]; n = os.path.getsize(img) // rs.CHUNK
    assert rs.adb(['get-serialno']).strip() == os.environ['ANDROID_SERIAL'], 'wrong phone'
    rs.preflight()
    good, line = room(int(rs.adb(['shell', 'blockdev --getsize64 %s' % rs.DEV]).strip()), os.path.getsize(img))
    print(line, flush=True)
    if not good:
        sys.exit(1)
    ph = rs.phone_hashes(n)
    if '--verify' in sys.argv:
        loc = rs.local_hashes(img); bad = [i for i in range(n) if ph[i] != loc[i]]
        h = hashlib.sha256(json.dumps([ph[i] for i in range(n)]).encode()).hexdigest()
        print('VERIFY %d chunks, %d differ %s; hash-of-chunk-hashes %s' % (n, len(bad), bad[:20], h)); sys.exit(1 if bad else 0)
    json.dump({'chunks': n, 'phone': ph}, open(img + '.hashes', 'w')); print('HASHES-WRITTEN', n)


if __name__ == '__main__':
    main()
