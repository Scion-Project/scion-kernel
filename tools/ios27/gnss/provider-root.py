#!/usr/bin/env python3
"""provider-root.py ROOT [--undo] : launchd's com.apple.gpsd job on an iOS 27 root for the Galaxy S9 (Scion) made to
start our provider, /private/var/hakios/gnss/scion-gnssd, in place of Apple's gpsd (which stays off: it is not started,
and its ForceDisableGpsd preference stays). The job keeps its Label and its MachServices (com.apple.gpsd, the name
locationd looks up); its program becomes ours, run as root (it opens /dev/hakios-gnss), with its output in
/private/var/hakios/gnss/scion-gnssd.log (counts only). The override that keeps com.apple.gpsd off
(/private/var/db/com.apple.xpc.launchd/disabled.plist, 20-launchd.sh's SCION_GPSD_JOBOFF) is taken out, so launchd
publishes the service again and starts the provider when locationd first asks for it.
locationd talks to com.apple.gpsd only with UseLegacyLibXpc = YES in its domain (com.apple.locationd; without it it uses
the CoreGPS framework, which reaches no service of ours): the key is set for every user (/private/var/preferences) and for
mobile, beside whatever those files hold.
The job as it was, the override's value and the key's previous values are kept in /usr/local/share/scion/gnss-job.plist; --undo puts both back and
deletes that file. Idempotent."""
import os, plistlib, sys

args = [a for a in sys.argv[1:] if not a.startswith('--')]
UNDO = '--undo' in sys.argv
root = args[0]
LABEL = 'com.apple.gpsd'
PROG = '/private/var/hakios/gnss/scion-gnssd'
LOG = '/private/var/hakios/gnss/scion-gnssd.log'
PREF_KEY = 'UseLegacyLibXpc'
PREFS = ((root + '/private/var/preferences', 0, 0, 0o644), (root + '/private/var/mobile/Library/Preferences', 501, 501, 0o600))
STATE = root + '/usr/local/share/scion/gnss-job.plist'
lp = root + '/System/Library/xpc/launchd.plist'
ov = root + '/private/var/db/com.apple.xpc.launchd/disabled.plist'
if UNDO and not os.path.exists(STATE):
    print('provider-root: no record of the job as it was (the step never changed it): unchanged')
    sys.exit(0)
d = plistlib.load(open(lp, 'rb'))
jobs = d['LaunchDaemons']
try:
    o = plistlib.load(open(ov, 'rb'))
except FileNotFoundError:
    o = None


def save():
    with open(lp, 'r+b') as f:
        f.truncate(0); plistlib.dump(d, f, fmt=plistlib.FMT_BINARY)
    if o is not None:
        with open(ov, 'wb') as f:
            plistlib.dump(o, f, fmt=plistlib.FMT_BINARY)
        os.chmod(ov, 0o644)


def pref_file(d):
    return d + '/com.apple.locationd.plist'


def load(p):
    try: return plistlib.load(open(p, 'rb'))
    except FileNotFoundError: return None


def write_pref(d, uid, gid, mode, kv):
    p = pref_file(d)
    if kv is None:
        if os.path.exists(p): os.remove(p)
        return
    os.makedirs(d, exist_ok=True)
    with open(p, 'wb') as f:
        plistlib.dump(kv, f, fmt=plistlib.FMT_BINARY)
    os.chmod(p, mode)
    if os.geteuid() == 0: os.chown(p, uid, gid)


if UNDO:
    st = plistlib.load(open(STATE, 'rb'))
    jobs[st['key']] = st['job']
    if o is not None:
        if 'override' in st: o[LABEL] = st['override']
        else: o.pop(LABEL, None)
    for (dname, uid, gid, mode), was in zip(PREFS, st['prefs']):
        kv = load(pref_file(dname))
        if was.get('file') is False and (kv is None or set(kv) <= {PREF_KEY}): kv = None
        elif kv is not None:
            kv.pop(PREF_KEY, None)
            if 'value' in was: kv[PREF_KEY] = was['value']
        write_pref(dname, uid, gid, mode, kv)
    save()
    os.remove(STATE)
    for dname in (os.path.dirname(STATE), os.path.dirname(os.path.dirname(STATE))):
        try: os.rmdir(dname)
        except OSError: pass
    print(f'{LABEL}: back as it was')
    sys.exit(0)

keys = [k for k, j in jobs.items() if isinstance(j, dict) and j.get('Label') == LABEL]
if len(keys) != 1:
    sys.exit(f'provider-root: {len(keys)} jobs labelled {LABEL} in launchd.plist: expected one')
key = keys[0]
job = jobs[key]
if not os.path.exists(STATE):
    st = {'key': key, 'job': dict(job)}
    if o is not None and LABEL in o: st['override'] = o[LABEL]
    st['prefs'] = []
    for dname, _, _, _ in PREFS:
        kv = load(pref_file(dname))
        st['prefs'].append({'file': kv is not None, **({'value': kv[PREF_KEY]} if kv and PREF_KEY in kv else {})})
    os.makedirs(os.path.dirname(STATE), exist_ok=True)
    with open(STATE, 'wb') as f:
        plistlib.dump(st, f, fmt=plistlib.FMT_BINARY)
if LABEL not in (job.get('MachServices') or {}):
    sys.exit(f'provider-root: the {LABEL} job does not vend {LABEL}')
job.pop('Program', None)
job.pop('Disabled', None)
job['ProgramArguments'] = [PROG]
job['UserName'] = 'root'
job.pop('GroupName', None)
job['StandardOutPath'] = job['StandardErrorPath'] = LOG
job['ExitTimeOut'] = 90   # a stop during the receiver's bring-up (~40 s) waits for its end: a hub left half-way stops answering
if o is not None:
    o.pop(LABEL, None)
for dname, uid, gid, mode in PREFS:
    kv = load(pref_file(dname)) or {}
    kv[PREF_KEY] = True
    write_pref(dname, uid, gid, mode, kv)
save()
print(f'{LABEL}: starts {PROG} (launchd.plist key {key}); the disabled override taken out; locationd: {PREF_KEY} = YES')
