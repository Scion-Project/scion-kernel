#!/usr/bin/env python3
# gate lib/phonehashes.py IMG [--verify]: the named phone's USERDATA chunk hashes (TWRP, read only; ADB and ANDROID_SERIAL
# from the environment, the phone's pinned adb wrapper), written as IMG.hashes in root-sync format so that
# root-sync-resume.py push IMG writes every chunk that differs; --verify compares the phone with IMG and writes nothing.
# (scion-phoneB/b-phonehashes.py with the serial a parameter.)
import hashlib, importlib.util, json, os, sys
RS = os.path.expanduser('~/s9/agents/ios27-phone-gpu/root-sync-resume.py')
sys.path.insert(0, os.path.dirname(RS))
spec = importlib.util.spec_from_file_location('rs', RS); rs = importlib.util.module_from_spec(spec); spec.loader.exec_module(rs)
img = sys.argv[1]; n = os.path.getsize(img) // rs.CHUNK
assert rs.adb(['get-serialno']).strip() == os.environ['ANDROID_SERIAL'], 'wrong phone'
rs.preflight(); ph = rs.phone_hashes(n)
if '--verify' in sys.argv:
    loc = rs.local_hashes(img); bad = [i for i in range(n) if ph[i] != loc[i]]
    h = hashlib.sha256(json.dumps([ph[i] for i in range(n)]).encode()).hexdigest()
    print('VERIFY %d chunks, %d differ %s; hash-of-chunk-hashes %s' % (n, len(bad), bad[:20], h)); sys.exit(1 if bad else 0)
json.dump({'chunks': n, 'phone': ph}, open(img + '.hashes', 'w')); print('HASHES-WRITTEN', n)
