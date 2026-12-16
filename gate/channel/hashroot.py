#!/usr/bin/env python3
# gate channel/hashroot.py IMG: the root image's identity as the phone side reports it: sha256 of the JSON list of its
# chunk hashes (root-sync's CHUNK size) = the "hash-of-chunk-hashes" lib/phonehashes.py --verify prints after a push.
import hashlib, importlib.util, json, os, sys
RS = os.path.expanduser('~/s9/agents/ios27-phone-gpu/root-sync-resume.py'); sys.path.insert(0, os.path.dirname(RS))
spec = importlib.util.spec_from_file_location('rs', RS); rs = importlib.util.module_from_spec(spec); spec.loader.exec_module(rs)
img = sys.argv[1]; n = os.path.getsize(img) // rs.CHUNK; loc = rs.local_hashes(img)
print(hashlib.sha256(json.dumps([loc[i] for i in range(n)]).encode()).hexdigest())
