#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""edit-prefs-test.py : steps.d/edit-prefs.py on a scratch root (host test; chown is a no-op here).
Without any switch the preferences are what they were before the frame-rate switches (Reduce Transparency / Reduce Motion
off, no CAEnableDeepFramebuffer, no status bar class); each switch sets exactly its keys; set back to off, its keys go;
a bad value is refused. SCION_GPSD_OFF (on by default): with SCION_GPSD_OFF=0 no com.apple.coregps file is made anywhere;
unset or 1, ForceDisableGpsd is true in the any-user file (0644) and in gpsd's own (0600), other keys of an existing file are
kept; set to 0 again, the key is gone and a file that held nothing else is removed."""
import os, plistlib, runpy, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.environ.get('EDIT_PREFS_UNDER_TEST') or os.path.join(HERE, 'steps.d', 'edit-prefs.py')   # the variable: a copy with a fault put in
SWITCHES = ('SCION_REDUCE_TRANSPARENCY', 'SCION_REDUCE_MOTION', 'SCION_CA_DEEP', 'SCION_STATUSBAR_PROVIDER', 'SCION_GPSD_OFF')

def run(root, **env):
    code = ('import os, runpy, sys; os.chown = lambda *a, **k: None; sys.argv = [sys.argv[1], sys.argv[2]]; '
            'runpy.run_path(sys.argv[0], run_name="__main__")')
    e = {k: v for k, v in os.environ.items() if k not in SWITCHES}
    e.update(env)
    return subprocess.run([sys.executable, '-c', code, SCRIPT, root], env=e, capture_output=True, text=True)

def load(root, name):
    p = os.path.join(root, 'private/var/mobile/Library/Preferences', name)
    return plistlib.load(open(p, 'rb')) if os.path.exists(p) else None

fails = 0
def check(what, ok):
    global fails
    print(('ok   ' if ok else 'FAIL ') + what)
    fails += not ok

with tempfile.TemporaryDirectory() as root:
    r = run(root)
    check('default run succeeds', r.returncode == 0)
    ax, g = load(root, 'com.apple.Accessibility.plist'), load(root, '.GlobalPreferences.plist')
    check('default: Reduce Transparency and Reduce Motion off', ax['ReduceTransparencyEnabled'] is False and
          ax['EnhancedBackgroundContrastEnabled'] is False and ax['ReduceMotionEnabled'] is False)
    check('default: the global domain as before (two compression keys only)',
          g == {'CAEnableFramebufferCompression': False, 'CAEnableIOSurfaceCompression': False})
    check('default: no backboardd preferences written', load(root, 'com.apple.backboardd.plist') is None)
    check('default: Setup is done, by the Setup of 27.3', load(root, 'com.apple.purplebuddy.plist') ==
          {'SetupDone': True, 'SetupFinishedAllSteps': True, 'SetupVersion': 15})
    r = run(root, SCION_REDUCE_TRANSPARENCY='1', SCION_REDUCE_MOTION='1', SCION_CA_DEEP='0',
            SCION_STATUSBAR_PROVIDER='_UIStatusBarVisualProvider_Split1125')
    check('switches on: succeeds', r.returncode == 0)
    ax, g, bb = (load(root, n) for n in ('com.apple.Accessibility.plist', '.GlobalPreferences.plist', 'com.apple.backboardd.plist'))
    check('switches on: Reduce Transparency (both keys) and Reduce Motion on', ax['ReduceTransparencyEnabled'] is True and
          ax['EnhancedBackgroundContrastEnabled'] is True and ax['ReduceMotionEnabled'] is True)
    check('switches on: CAEnableDeepFramebuffer NO globally and for backboardd',
          g.get('CAEnableDeepFramebuffer') is False and bb == {'CAEnableDeepFramebuffer': False})
    check('switches on: the status bar class named', g.get('UIStatusBarVisualProviderClassName') == '_UIStatusBarVisualProvider_Split1125')
    check('switches on: the other keys kept', g['CAEnableIOSurfaceCompression'] is False and
          load(root, 'com.apple.springboard.plist')['SBDisableWatchdog'] is True)
    r = run(root)
    ax, g, bb = (load(root, n) for n in ('com.apple.Accessibility.plist', '.GlobalPreferences.plist', 'com.apple.backboardd.plist'))
    check('switches off again: back to the defaults', ax['ReduceTransparencyEnabled'] is False and ax['ReduceMotionEnabled'] is False
          and g == {'CAEnableFramebufferCompression': False, 'CAEnableIOSurfaceCompression': False} and bb == {})
    for env in ({'SCION_REDUCE_MOTION': 'yes'}, {'SCION_CA_DEEP': '2'}, {'SCION_STATUSBAR_PROVIDER': 'NSObject'},
                {'SCION_STATUSBAR_PROVIDER': '_UIStatusBarVisualProvider_X;rm'}):
        r = run(root, **env)
        check(f'refused: {env}', r.returncode != 0)
GPS_ANY, GPS_OWN = 'private/var/preferences/com.apple.coregps.plist', 'private/var/db/gpsd/Library/Preferences/com.apple.coregps.plist'
def gps(root, rel):
    p = os.path.join(root, rel)
    return plistlib.load(open(p, 'rb')) if os.path.exists(p) else None
def tree(root):     # every file of the root that is not one of mobile's preferences
    return sorted(os.path.relpath(os.path.join(d, f), root) for d, _, fs in os.walk(root) for f in fs
                  if 'private/var/mobile/' not in os.path.join(d, f) + '/')
with tempfile.TemporaryDirectory() as root:
    r = run(root, SCION_GPSD_OFF='0')
    check('gpsd: SCION_GPSD_OFF=0 writes nothing outside mobile\'s preferences', r.returncode == 0 and tree(root) == [])
    check('gpsd: SCION_GPSD_OFF=0 says nothing about location', 'location switch' not in r.stdout)
    r = run(root)
    check('gpsd: on by default (no variable): both files, ForceDisableGpsd true', r.returncode == 0 and 'ForceDisableGpsd YES' in r.stdout
          and gps(root, GPS_ANY) == {'ForceDisableGpsd': True} and gps(root, GPS_OWN) == {'ForceDisableGpsd': True})
    r = run(root, SCION_GPSD_OFF='0')
    check('gpsd: SCION_GPSD_OFF=0 after the default removes both files', r.returncode == 0 and tree(root) == [])
    r = run(root, SCION_GPSD_OFF='1')
    check('gpsd: switch on succeeds and says so', r.returncode == 0 and 'ForceDisableGpsd YES' in r.stdout)
    check('gpsd: ForceDisableGpsd true, and nothing else, in the any-user file and in gpsd\'s own',
          gps(root, GPS_ANY) == {'ForceDisableGpsd': True} and gps(root, GPS_OWN) == {'ForceDisableGpsd': True})
    check('gpsd: exactly those two files', tree(root) == sorted((GPS_ANY, GPS_OWN)))
    mode = lambda rel: os.stat(os.path.join(root, rel)).st_mode & 0o777 if os.path.exists(os.path.join(root, rel)) else None
    check('gpsd: modes 0644 (any user) and 0600 (gpsd\'s own)', mode(GPS_ANY) == 0o644 and mode(GPS_OWN) == 0o600)
    r = run(root, SCION_GPSD_OFF='1')
    check('gpsd: a second run changes nothing', gps(root, GPS_ANY) == {'ForceDisableGpsd': True} and tree(root) == sorted((GPS_ANY, GPS_OWN)))
    r = run(root, SCION_GPSD_OFF='0')
    check('gpsd: off again, both files are gone', r.returncode == 0 and tree(root) == [])
    os.makedirs(os.path.dirname(os.path.join(root, GPS_ANY)), exist_ok=True)
    open(os.path.join(root, GPS_ANY), 'wb').write(plistlib.dumps({'EnableGalileo': True, 'ForceDisableGpsd': False}))
    r = run(root, SCION_GPSD_OFF='1')
    check('gpsd: an existing file keeps its other keys', gps(root, GPS_ANY) == {'EnableGalileo': True, 'ForceDisableGpsd': True})
    r = run(root, SCION_GPSD_OFF='0')
    check('gpsd: off again, the key is gone and the other key stays', gps(root, GPS_ANY) == {'EnableGalileo': True} and gps(root, GPS_OWN) is None)
    for v in ('yes', '2', 'true'):
        r = run(root, SCION_GPSD_OFF=v)
        check(f'gpsd: refused: SCION_GPSD_OFF={v}', r.returncode != 0 and gps(root, GPS_ANY) == {'EnableGalileo': True})
print('edit-prefs-test:', 'FAILED' if fails else 'all passed')
sys.exit(1 if fails else 0)
