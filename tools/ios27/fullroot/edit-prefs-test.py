#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""edit-prefs-test.py : steps.d/edit-prefs.py on a scratch root (host test; chown is a no-op here).
Without any switch the preferences are what they were before the frame-rate switches (Reduce Transparency / Reduce Motion
off, no CAEnableDeepFramebuffer, no status bar class); each switch sets exactly its keys; set back to off, its keys go;
a bad value is refused."""
import os, plistlib, runpy, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, 'steps.d', 'edit-prefs.py')
SWITCHES = ('SCION_REDUCE_TRANSPARENCY', 'SCION_REDUCE_MOTION', 'SCION_CA_DEEP', 'SCION_STATUSBAR_PROVIDER')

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
print('edit-prefs-test:', 'FAILED' if fails else 'all passed')
sys.exit(1 if fails else 0)
