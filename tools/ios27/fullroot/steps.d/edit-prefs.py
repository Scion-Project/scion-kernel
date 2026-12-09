#!/usr/bin/env python3
"""edit-prefs.py ROOT : mobile preferences of the full root (idempotent; mobile:mobile 501:501, 0600).
  Accessibility: Reduce Motion / Reduce Transparency / increased contrast / slide-transition reduction all OFF (real iOS 27 look)
  .GlobalPreferences + PosterBoard: CAEnableIOSurfaceCompression / CAEnableFramebufferCompression = NO (the S9 GPU path has no AFBC)
  springboard + BacklightServices: watchdogs off (a missed check-in must not kill SpringBoard / panic)
Frame-rate switches, each OFF unless its variable is set in the build's environment (docs/ios27/SMOOTH.md; each is also a
toggle the user has in Settings, so a phone can try one without a new root):
  SCION_REDUCE_TRANSPARENCY=1  Accessibility > Display & Text Size > Reduce Transparency ON (iOS draws its materials opaque:
                               fewer blur passes and no glass refraction draws on the Home Screen)
  SCION_REDUCE_MOTION=1        Accessibility > Motion > Reduce Motion ON (cross-fades for zooms, no parallax)
  SCION_CA_DEEP=0              CAEnableDeepFramebuffer = NO for every process (global domain and backboardd): CoreAnimation's
                               own targets 8 bits a channel instead of extended range (held as RGBA16Float on the S9); the
                               panel is driven at 8 bits either way
  SCION_STATUSBAR_PROVIDER=C   UIStatusBarVisualProviderClassName = C in the global domain (for a canvas no iPhone has, e.g.
                               make-boot-image.sh --canvas 375pt: _UIStatusBarVisualProvider_Split1125, the 375-point layout)
"""
import os, plistlib, sys
P = sys.argv[1] + '/private/var/mobile/Library/Preferences'
os.makedirs(P, exist_ok=True); os.chown(sys.argv[1] + '/private/var/mobile', 501, 501)
def setkeys(name, kv, mode=0o600, drop=()):
    p = P + '/' + name
    try: d = plistlib.load(open(p, 'rb'))
    except (FileNotFoundError, plistlib.InvalidFileException): d = {}
    d.update(kv)
    for k in drop: d.pop(k, None)   # a switch off again: its key gone, iOS's own default back
    open(p, 'wb').write(plistlib.dumps(d, fmt=plistlib.FMT_BINARY)); os.chmod(p, mode); os.chown(p, 501, 501)
    print(f'{name}: {sorted(kv)}')
def env_on(name, on='1'):
    v = os.environ.get(name, '')
    if v not in ('', '0', '1'):
        sys.exit(f'edit-prefs: {name}={v!r}: 0 or 1')
    return v == on
rt, rm = env_on('SCION_REDUCE_TRANSPARENCY'), env_on('SCION_REDUCE_MOTION')
setkeys('com.apple.Accessibility.plist', {'ReduceMotionEnabled': rm, 'ReduceTransparencyEnabled': rt,
        'EnhancedBackgroundContrastEnabled': rt, 'ReduceMotionReduceSlideTransitionsPreference': False,
        'ReduceMotionAutoplayAnimatedImagesEnabled': False}, 0o644)
if rt or rm:
    print(f'edit-prefs: frame-rate switches: Reduce Transparency {"ON" if rt else "off"}, Reduce Motion {"ON" if rm else "off"}')
glob, gdrop = {'CAEnableFramebufferCompression': False, 'CAEnableIOSurfaceCompression': False}, []
if env_on('SCION_CA_DEEP', '0'):
    glob['CAEnableDeepFramebuffer'] = False
    setkeys('com.apple.backboardd.plist', {'CAEnableDeepFramebuffer': False})
    print('edit-prefs: frame-rate switch: CAEnableDeepFramebuffer NO (SCION_CA_DEEP=0)')
else:
    gdrop.append('CAEnableDeepFramebuffer')
    if os.path.exists(P + '/com.apple.backboardd.plist'):
        setkeys('com.apple.backboardd.plist', {}, drop=('CAEnableDeepFramebuffer',))
sbp = os.environ.get('SCION_STATUSBAR_PROVIDER', '')
if sbp:
    if not sbp.startswith('_UIStatusBarVisualProvider_') or not sbp.replace('_', '').isalnum():
        sys.exit(f'edit-prefs: SCION_STATUSBAR_PROVIDER={sbp!r}: a _UIStatusBarVisualProvider_ class name')
    glob['UIStatusBarVisualProviderClassName'] = sbp
else:
    gdrop.append('UIStatusBarVisualProviderClassName')
setkeys('.GlobalPreferences.plist', glob, drop=gdrop)
setkeys('com.apple.PosterBoard.plist', {'CAEnableDeepFramebuffer': False, 'CAEnableFramebufferCompression': False,
        'CAEnableIOSurfaceCompression': False})
setkeys('com.apple.springboard.plist', {'BKNoWatchdogs': True, 'disableWatchdog': True, 'FBDisableWatchdog': True, 'SBDisableWatchdog': True})
setkeys('com.apple.frontboard.plist', {'FBDisableWatchdog': True})
setkeys('com.apple.BacklightServices.plist', {'backlightWatchdogsDisabled': True, 'BacklightWatchdogsDisabled': True,
        'ignoreWatchdogPanicRequests': True})
