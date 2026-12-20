#!/usr/bin/env python3
# gate channel/hashroot.py IMG: the root image's identity as the phone side reports it: sha256 of the JSON list of its
# chunk hashes (root-sync's CHUNK size) = the "hash-of-chunk-hashes" lib/phonehashes.py --verify prints after a push.
import hashlib, importlib.util, json, os, sys
RS = os.path.expanduser('~/s9/agents/ios27-phone-gpu/root-sync-resume.py'); sys.path.insert(0, os.path.dirname(RS))
spec = importlib.util.spec_from_file_location('rs', RS); rs = importlib.util.module_from_spec(spec); spec.loader.exec_module(rs)
# hashroot.py IMG LIST: the list itself written to LIST too, exactly the text that is hashed (the channel's root.chunks:
# scion-xnu-recovery checks each chunk of root.img against it before writing, and the list against root_chunks_sha256).
img = sys.argv[1]; n = os.path.getsize(img) // rs.CHUNK; loc = rs.local_hashes(img)
text = json.dumps([loc[i] for i in range(n)])
if len(sys.argv) > 2:
    with open(sys.argv[2], 'w') as f:
        f.write(text)
print(hashlib.sha256(text.encode()).hexdigest())
