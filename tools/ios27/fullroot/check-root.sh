#!/bin/bash
# check-root.sh MOUNTED_ROOT : offline sanity of a built (or owner) root. Exit 0 only if every hard check passes.
# DEVICE=frankel: the Pixel 10's root (stock cache, software rendering); its own checks are in check-root-frankel.sh.
set -uo pipefail
DEVICE=${DEVICE:-starlte}; S9=1; [[ $DEVICE != frankel ]] || S9=; export DEVICE   # S9: what only the Galaxy S9's root has
R=$1; H=$(cd "$(dirname "$0")" && pwd); PY=${PY:-python3}
fail=0; ok() { echo "ok    $*"; }; bad() { echo "FAIL  $*"; fail=1; }; info() { echo "info  $*"; }
for f in sbin/launchd System/Library/CoreServices/SpringBoard.app/SpringBoard usr/libexec/backboardd Applications/Preferences.app/Preferences \
         ${S9:+usr/lib/s.dylib usr/local/starbite/lib/libOSMesa.8.dylib usr/local/starbite/lib/libsbgl.dylib} \
         System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e.01 \
         private/var/keybags/systembag.kb System/Library/xpc/launchd.plist System/Library/xpc/launchd-disabled.plist; do
    if [[ -e $R/$f ]]; then ok "present $f"
    # a directory of root's that an ordinary user may not enter (pixel/build-root.sh, which looks before the owners are written)
    elif [[ -d $R/${f%/*} && ! -x $R/${f%/*} ]]; then info "not looked at: $f (${f%/*} is closed to this user)"
    else bad "missing $f"; fi; done
# the media library's directory (steps.d/45-media-library.sh): without it MusicLibrary raises and Settings and atc abort (docs/ios27/SETTINGS.md)
M=$R/private/var/mobile/Media/iTunes_Control
# (a hard check since 9 Dec 2026: a root built before 18 Nov lacked it and Settings > General > About aborted on phone 1 again)
if [[ -d $M && $(stat -f %u "$M") == 501 ]]; then ok "iTunes_Control owned by mobile"; else bad "no iTunes_Control owned by mobile (Settings > About and atc abort in MusicLibrary; steps.d/45-media-library.sh)"; fi
# a root that has run holds files of its daemons' users. Given to root, logd ends at once and SpringBoard waits for ever
while read -r u f; do
    [[ -e $R/private/var/$f ]] || continue
    [[ $(stat -f %u "$R/private/var/$f") == "$u" ]] && ok "/private/var/$f belongs to user $u" || bad "/private/var/$f does not belong to user $u"
done <<< "64 Keychains/keychain-2.db
272 db/diagnostics/logd.0.log
501 mobile/Containers/Data/Application"
# the wallpaper stand-in and the brightness library: the phone starts without them (docs/ios27/INSTALL-S9.md, section 4)
[[ -z $S9 ]] || for f in usr/lib/m.dylib usr/lib/b.dylib; do [[ -e $R/$f ]] && ok "present $f" || info "absent $f (optional: wallpaper stand-in / brightness slider)"; done
# full-ness: nothing trimmed, symbols out
nl=$(find "$R/System/Library" -name '*.lproj' -type d ! -name 'en.lproj' ! -name Base.lproj ! -name English.lproj ! -name 'en_*.lproj' 2>/dev/null | wc -l | tr -d ' ')
ne=$(find "$R/System" -name '*.espresso.*' 2>/dev/null | wc -l | tr -d ' '); nm=$(find "$R/System" -name '*.mlmodelc' -type d 2>/dev/null | wc -l | tr -d ' ')
info "non-English .lproj dirs under /System/Library: $nl ; espresso files: $ne ; mlmodelc dirs: $nm"
for d in LinguisticData PreinstalledAssetsV2 Health NanoTimeKit Assistant OnBoardingBundles Audio; do [[ -d $R/System/Library/$d ]] && ok "kept /System/Library/$d" || info "absent /System/Library/$d (trimmed build or not in this IPSW)"; done
ns=$(find "$R/private/preboot" "$R/System" -name '*.symbols' 2>/dev/null | wc -l | tr -d ' '); [[ $ns == 0 ]] && ok "no .symbols files" || info ".symbols files present: $ns"
info "apps in /Applications: $(ls "$R/Applications" | grep -c '\.app$') ; staged_system_apps left: $(ls "$R/private/var/staged_system_apps" 2>/dev/null | grep -c '\.app$')"
# cache: root copy hard-linked to the cryptex copy, mapping/grow state, patched words
C=$R/System/Library/Caches/com.apple.dyld; K=$R/private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld
nf=$(ls "$C" | wc -l | tr -d ' '); nk=$(ls "$K" | wc -l | tr -d ' '); [[ $nf == "$nk" ]] && ok "cache files: $nf (root) = $nk (cryptex)" || bad "cache file count $nf vs $nk"
nolink=0; for f in "$K"/*; do [[ $(stat -f %i "$f") == $(stat -f %i "$C/${f##*/}" 2>/dev/null) ]] || nolink=$((nolink+1)); done
[[ $nolink == 0 ]] && ok "root cache = hard links of the cryptex cache" || bad "$nolink cache files not hard-linked"
if [[ -n $S9 ]]; then   # the S9's cache pipeline
if [[ -f ${IOS27_PRIVATE:-$H/private}/patches.txt ]]; then
    while read -r va exp new rest; do [[ $va == \#* || -z $va ]] && continue
        "$PY" -I "${IOS27_TOOLS:-$H/..}/speed/cachepatch.py" "$C" $va $new $new --dry-run 2>&1 | grep -q "already patched" && ok "cache word $va = $new" || bad "cache word $va != $new"
    done < "${IOS27_PRIVATE:-$H/private}/patches.txt"
fi
"$PY" -I "${IOS27_TOOLS:-$H/..}/speed/swift-timebase.py" "$C" --dry-run 2>&1 | grep -q "already patched" && ok "Swift concurrency deadlines use the 26 MHz timebase" || bad "Swift concurrency deadlines still assume 24 MHz (speed/swift-timebase.py; Task.sleep returns at once)"
"$PY" -I "${IOS27_TOOLS:-$H/..}/speed/audio-timebase.py" "$C" --dry-run 2>&1 | grep -q "already patched" && ok "the audio host clock uses the 26 MHz timebase" || bad "the audio stack still assumes a 24 MHz host clock (speed/audio-timebase.py; AVAudioTime and host-time conversions 8.3 % off)"
# 5e cntfrq-fix is on by default (CNTFRQ_FIX=0 turns it off): a root built with it off legitimately lacks it
if [[ ${CNTFRQ_FIX:-1} == 1 ]]; then
    "$PY" -I "${IOS27_TOOLS:-$H/..}/speed/cntfrq-fix.py" "$C" --dry-run 2>&1 | grep -q "already patched" && ok "CNTFRQ_EL0 readers scaled for 26 MHz (WebKit, VisualLocalization)" || bad "CNTFRQ_EL0 still reads zero on this root (speed/cntfrq-fix.py; Safari relaunch loop)"
else
    "$PY" -I "${IOS27_TOOLS:-$H/..}/speed/cntfrq-fix.py" "$C" --dry-run 2>&1 | grep -q "already patched" && ok "CNTFRQ_EL0 readers scaled for 26 MHz (WebKit, VisualLocalization)" || info "CNTFRQ_EL0 readers left at the stock +inf scale (CNTFRQ_FIX=0; speed/cntfrq-fix.py)"
fi
fi
# launchd sanity
/usr/bin/python3 - "$R" <<'PY' || fail=1
import os, plistlib, sys
r = sys.argv[1]; bad = 0
d = plistlib.load(open(r + '/System/Library/xpc/launchd.plist', 'rb')); dis = plistlib.load(open(r + '/System/Library/xpc/launchd-disabled.plist', 'rb'))
jobs = d['LaunchDaemons']; labels = [j.get('Label') for j in jobs.values()]
print(f'info  launchd.plist: {len(jobs)} jobs, {len(dis)} moved to launchd-disabled.plist')
dup = {l for l in labels if labels.count(l) > 1}
print('ok    no duplicate labels' if not dup else 'info  duplicate labels (stock iOS 27 launchd.plist has them): %s' % sorted(dup))
pc = [k for k, j in jobs.items() if '_PanicOnCrash' in j]
print('ok    no _PanicOnCrash' if not pc else 'FAIL  _PanicOnCrash on %d jobs' % len(pc)); bad |= bool(pc)
miss = []
for k, j in jobs.items():
    p = j.get('Program') or (j.get('ProgramArguments') or [None])[0]
    if p and not (os.path.lexists(r + p)): miss.append((j.get('Label'), p))
print('info  jobs whose executable is not on the root: %d %s' % (len(miss), [m[0] for m in miss][:12]))
both = [dis[k].get('Label') for k in dis if k in jobs]; print('ok    disabled jobs not in launchd.plist' if not both else 'FAIL  in both: %s' % both); bad |= bool(both)
# com.apple.medialibraryd: Settings > General > About and atc abort in MusicLibrary without it (docs/ios27/SETTINGS.md)
for need in ('com.apple.backboardd', 'com.apple.SpringBoard', 'com.apple.configd', 'com.apple.lsd', 'com.apple.runningboardd', 'com.herolte.autorun',
             'com.apple.medialibraryd'):
    has = any(j.get('Label') == need for j in jobs.values()); print(('ok    ' if has else 'FAIL  ') + 'job ' + need); bad |= (not has)
# Settings > General > iPhone Storage: storagedatad, storagekitd, spaceattributiond and CacheDelete's deleted (com.apple.cache_delete);
# spaceattributiond's job is limited to an APFS device tree (filesystems:e-apfs), which the S9's ADT is not, so launchd
# refuses it ("error = 138") unless steps.d/47-storage.sh took the key out (docs/ios27/SETTINGS.md, "iPhone Storage")
for need in ('com.apple.storagedatad', 'com.apple.storagekitd', 'com.apple.spaceattributiond', 'com.apple.cache_delete'):
    has = any(j.get('Label') == need for j in jobs.values()); print(('ok    ' if has else 'FAIL  ') + 'job ' + need + ' (iPhone Storage)'); bad |= (not has)
# Only with ENABLE_STORAGE_JOBS=1: on HFS+ the loaded job finds no clone mapping, exits and is restarted every 10 s (47-storage.sh)
lim = [j['_LimitLoadToDeviceTree'] for j in jobs.values() if j.get('Label') == 'com.apple.spaceattributiond' and '_LimitLoadToDeviceTree' in j]
if os.environ.get('ENABLE_STORAGE_JOBS', '0') == '1':
    print('ok    com.apple.spaceattributiond loadable on the S9 (no APFS device-tree limit)' if not lim else
          'FAIL  com.apple.spaceattributiond limited to %s: launchd will not load it on the S9 (steps.d/47-storage.sh)' % lim[0]); bad |= bool(lim)
else:
    print('info  com.apple.spaceattributiond limited to %s as shipped (ENABLE_STORAGE_JOBS=1 lifts it)' % (lim[0] if lim else 'nothing'))
ov = plistlib.load(open(r + '/private/var/db/com.apple.xpc.launchd/disabled.plist', 'rb'))
# jobs a feature step turns on again on purpose, recognised by how the step starts them (steps.d/92-audio-bt.sh runs
# bluetoothd through hakios-inject with the S9's Bluetooth library)
on_by_step = {'com.apple.bluetoothd': ('92-audio-bt or 92-bt', '/usr/libexec/hakios-inject')}
for gone in ('com.apple.CommCenter', 'com.apple.bluetoothd'):
    on = [j for j in jobs.values() if j.get('Label') == gone]
    has = bool(on) and ov.get(gone) is not True
    step = on_by_step.get(gone)
    if has and step and all((j.get('ProgramArguments') or [None])[0] == step[1] for j in on):
        print('ok    on by %s (through %s): %s' % (step[0], step[1], gone)); continue
    print(('FAIL  still enabled: ' if has else 'ok    off: ') + gone); bad |= has
# audiomxd's Bluetooth plug-in asks for bluetoothd's service without a pause when there is none (steps.d/93-bt-hal-plugin.sh)
bt = any(j.get('Label') == 'com.apple.bluetoothd' and not j.get('Disabled') for j in jobs.values()) and ov.get('com.apple.bluetoothd') is not True
hal = os.path.isdir(r + '/System/Library/Audio/Plug-Ins/HAL/BTAudioHALPlugin.driver')
if hal and not bt: print('FAIL  BTAudioHALPlugin.driver without bluetoothd: audiomxd asks for it in a loop (93-bt-hal-plugin.sh)'); bad = 1
else: print('ok    BTAudioHALPlugin.driver %s, bluetoothd %s' % ('in place' if hal else 'not loaded', 'on' if bt else 'off'))
# imagent is on (lists/daemons-stopgap.list): what crash-looped was MessagesBlastDoorService, which imagent spawns; it must stay renamed
# by steps.d/50-xpc-disable.sh until its own QuartzCore SIGTRAP is fixed
bd = r + '/System/Library/PrivateFrameworks/MessagesBlastDoorSupport.framework/XPCServices/MessagesBlastDoorService.xpc'
bd_on = os.path.isdir(bd)
print(('FAIL  not renamed (50-xpc-disable.sh): ' if bd_on else 'ok    renamed: ') + 'MessagesBlastDoorService.xpc'); bad |= bd_on
# rapportd serves com.apple.CompanionLink: with it off, homed's RPClient activation fails, each failure schedules two retries
# (2^n every ~2 min) and homed grows to its 320 MB limit in ~38 min (FULLROOT.md, "Stop-gaps (tracked)", homed)
rp = [j for j in jobs.values() if j.get('Label') == 'com.apple.rapportd']
rp_ok = bool(rp) and ov.get('com.apple.rapportd') is not True
print(('ok    on: ' if rp_ok else 'FAIL  off (homed needs its CompanionLink): ') + 'com.apple.rapportd'); bad |= (not rp_ok)
print('info  launchctl overrides:', len(ov))
sys.exit(1 if bad else 0)
PY
/usr/bin/python3 -I "$H/job-needs.py" "$R" || fail=1   # a job that is on has the services it needs (lists/job-needs.list)
# the build: the root's own SystemVersion.plist and the build its first-boot record names (com.apple.migration.plist's
# LastSystemVersion, written by the herolte tune from BUILD_VERSION): when they differ backboardd migrates data at first boot
/usr/bin/python3 - "$R" <<'PY' || fail=1
import plistlib, sys
r = sys.argv[1]
def get(path, key):
    try:
        with open(r + path, 'rb') as f:
            return plistlib.load(f).get(key)
    except Exception:
        return None
sv = get('/System/Library/CoreServices/SystemVersion.plist', 'ProductBuildVersion')
mg = get('/private/var/mobile/Library/Preferences/com.apple.migration.plist', 'LastSystemVersion')
if sv and mg and sv != mg:
    print('FAIL  build: the root is %s, its LastSystemVersion says %s (BUILD_VERSION of the build)' % (sv, mg)); sys.exit(1)
print(('ok    build %s (SystemVersion = LastSystemVersion)' % sv) if sv and mg else 'info  build: SystemVersion %s, LastSystemVersion %s' % (sv, mg))
PY
# prefs
/usr/bin/python3 - "$R" <<'PY' || fail=1
import plistlib, sys
P = sys.argv[1] + '/private/var/mobile/Library/Preferences/'
a = plistlib.load(open(P + 'com.apple.Accessibility.plist', 'rb'))
g = plistlib.load(open(P + '.GlobalPreferences.plist', 'rb'))
bad = a.get('ReduceMotionEnabled') is not False or a.get('ReduceTransparencyEnabled') is not False or g.get('CAEnableIOSurfaceCompression') is not False
print('FAIL  prefs' if bad else 'ok    prefs: ReduceMotion/Transparency OFF, CA compression off'); sys.exit(1 if bad else 0)
PY
# overlay + Mach-O pass idempotent
if [[ -n $S9 ]]; then   # the overlay and the two rewrites are the S9's
O=${OVERLAY:-${IOS27_PRIVATE:-$H/private}/overlay}
# files of the overlay that steps.d/80-metal-ca.sh owns after it: the two test jobs' plists it deletes, the two lists it
# writes (mtl2-env keeps the overlay's other lines, in its own order); they are not compared
OWNED80=" System/Library/LaunchDaemons/com.starbite.m2vtest.plist System/Library/LaunchDaemons/com.starbite.mtl27test.plist private/var/local/mtl2-env private/var/local/mtl2-clients "
n=0; while IFS= read -r l; do h=${l%% *}; f=${l#*  }; f=${f#./}
    case $OWNED80 in *" $f "*) info "overlay file left to 80-metal-ca: $f"; continue;; esac
    [[ $(shasum -a 256 "$R/$f" 2>/dev/null | cut -c1-64) == "$h" ]] || { n=$((n+1)); echo "      overlay differs: $f"; }; done < "$O/MANIFEST.sha256"
[[ $n == 0 ]] && ok "overlay files all present with matching sha256" || bad "$n overlay files differ"
# the same rewriter steps.d/10-macho-a64e.sh runs (tools/ios27/a64e/a64e-rewrite.py; there is none under pipeline/cache)
r=$("$PY" -I "${IOS27_PIPELINE:-$H/pipeline}/root/macho-rewrite.py" "${A64E:-$H/../a64e/a64e-rewrite.py}" "$R" --dry-run 2>&1 | tail -1); echo "info  Mach-O a64e dry run: $r"
case $r in *"'ret': 0, 'br': 0, 'blr': 0, 'pac': 0,"*"errors 0") ok "Mach-O a64e rewrite is complete (0 sites left, 0 errors)";; *) bad "Mach-O a64e rewrite incomplete";; esac
# the LSE rewrite of the files outside the caches (steps.d/96-macho-lse.sh): every logged site still holds its thunk
if [[ -f $R/private/var/local/macho-lse.log ]]; then
    r=$("$PY" -I "$H/../lse/macho-lse.py" verify "$R" --log "$R/private/var/local/macho-lse.log" 2>&1 | tail -1)
    case $r in "verify: "*" ok, 0 bad") ok "Mach-O LSE rewrite: $r";; *) bad "Mach-O LSE rewrite: $r";; esac
else info "no Mach-O LSE rewrite on this root (steps.d/96-macho-lse.sh not run, or run with ENABLE_MACHO_LSE=0)"; fi
else . "$H/check-root-frankel.sh"; fi
# the switches every root with Metal carries (mtl2-env.required, written by steps.d/83-metal-everywhere.sh): the 24C69 root of 19 Dec 2026
# was built from steps.d without them and ran without HOT_MTL2_CONSOLE, STARBITE_DRM_FENCES and MM_AFBC=0
[[ -z $S9 ]] || if r=$(bash "$H/mtl2-env-check.sh" "$R/private/var/local/mtl2-env" 2>&1); then ok "${r#mtl2-env-check: }"; else bad "mtl2-env: $(echo "$r" | sed 's/^mtl2-env-check: //' | tr '\n' ';')"; fi
# the time zone (steps.d/41-timezone.sh): the owner's, not iOS's US/Pacific
tz=$(readlink "$R/private/var/db/timezone/localtime" 2>/dev/null || true)
[[ $tz == "/var/db/timezone/zoneinfo/${SCION_TZ:-Europe/Dublin}" ]] && ok "time zone ${tz#/var/db/timezone/zoneinfo/}" || bad "time zone: localtime -> ${tz:-nothing}, not ${SCION_TZ:-Europe/Dublin} (steps.d/41-timezone.sh)"
if [[ -n $S9 ]]; then
# /usr/lib/s.dylib (libsbca) carries this root's QuartzCore table (ca-gpu/sbca-build-of.py): another build's patches all miss
# silently (ch-27_3-b, 19 Dec 2026: the 24B156 library on 24C69, the screen black for 15 minutes after a fresh install)
rb=$(/usr/bin/python3 -c 'import plistlib,sys; print(plistlib.load(open(sys.argv[1],"rb"))["ProductBuildVersion"])' "$R/System/Library/CoreServices/SystemVersion.plist" 2>/dev/null || true)
sb=$(python3 -I "$H/../ca-gpu/sbca-build-of.py" "$R/usr/lib/s.dylib" 2>/dev/null | paste -sd' ' - || true)
[[ -n $rb && " $sb " == *" $rb "* ]] && ok "s.dylib carries $rb's QuartzCore table" || bad "s.dylib's QuartzCore table is for '${sb:-no known build}', the root is ${rb:-unknown} (tools/ios27/ca-gpu/build-sbca.sh with IOS27_BUILD=$rb)"
fi
lo=$(stat -f %u:%g "$R/private/var/db/timezone/localtime" 2>/dev/null || true)
[[ $lo == 0:0 ]] && ok "localtime is root's" || bad "localtime owned ${lo:-by nobody}, not 0:0 (mkroot.sh sets it with hfs-own.py; check owners-on)"
# the native Metal driver (steps.d/82-mtl2-native.sh): a process named in mtl2-native needs the dylib beside the plug-in and a
# marker directory it can write (the launch guard), else it never gets the native back end
if [[ -s $R/private/var/local/mtl2-native ]]; then
    N=$R/private/var/local/mtl2-native-refused
    d=$(cd "$R/System/Library/Extensions/StarbiteMetal.bundle" 2>/dev/null && ls libmali_metal.dylib libpvr_metal.dylib 2>/dev/null | head -1 || true)
    [[ -n $d ]] && ok "native Metal for: $(tr '\n' ' ' < "$R/private/var/local/mtl2-native")($d in the bundle)" || bad "mtl2-native names processes but StarbiteMetal.bundle has neither libmali_metal.dylib nor libpvr_metal.dylib (steps.d/82-mtl2-native.sh)"
    [[ -d $N && $(stat -f %Lp "$N" 2>/dev/null || stat -c %a "$N") == 777 ]] && ok "mtl2-native-refused/ is 0777 (the launch guard can write its markers)" || bad "mtl2-native-refused/ missing or not 0777: the native processes cannot arm their launch guard"
    n=$(find "$N" -mindepth 1 -maxdepth 1 2>/dev/null | wc -l | tr -d ' '); [[ $n == 0 ]] && ok "no launch-guard markers on the root" || info "$n launch-guard marker(s) on the root: those processes start on metal2vulkan"
    c=$(find "$R/private/var/local/m2v-cache/u501/mali-metal" -name '*.bin' 2>/dev/null | wc -l | tr -d ' '); info "native shader cache for uid 501: $c entries"
else info "no native Metal on this root (no /private/var/local/mtl2-native: MTL2_NATIVE=0, or steps.d/82-mtl2-native.sh found no libmali_metal.dylib)"; fi
# the package manager (steps.d/60-sileo.sh): all of it or none of it, and nothing it must not bring
if [[ -d $R/jb ]]; then
    for f in jb/usr/bin/dpkg jb/usr/bin/apt-get jb/prep.sh jb/.scion-stamp usr/local/bin/jb_seed usr/local/bin/var_sync; do
        [[ -e $R/$f ]] && ok "present $f" || bad "missing $f"; done
    # Sileo, Zebra or both (PACKAGE_MANAGER of tools/ios27/sileo/prepare.sh), each with its copy in /Applications (60-sileo.sh, 61-zebra.sh)
    pms=0
    for a in Sileo Zebra; do
        [[ -d $R/jb/Applications/$a.app ]] || continue
        pms=$((pms+1))
        [[ -x $R/jb/Applications/$a.app/$a && -e $R/Applications/$a.app/.scion-prefix-app ]] && ok "package manager $a, with its /Applications copy" || bad "$a is in the prefix without its /Applications copy"
    done
    [[ $pms -ge 1 ]] && ok "$pms package manager(s) in the prefix" || bad "no package manager (Sileo or Zebra) in the prefix"
    for c in chmod cp mkdir mv rm; do [[ $(readlink "$R/bin/$c" 2>/dev/null) == /var/jb/usr/bin/$c ]] && ok "/bin/$c -> the prefix" || bad "/bin/$c is not the prefix's link"; done
    [[ $(/usr/bin/python3 "$H/../sileo/jobs.py" "$R" list | grep -c ' present$') -ge 2 ]] && ok "launchd jobs com.scion.jbseed, com.scion.varsync" || bad "the prefix's launchd jobs are not in launchd.plist"
    /usr/bin/python3 "$H/../sileo/jobs.py" "$R" list | grep -q 'sileotest.plist present' && info "com.scion.sileotest is on this root: a TEST root (SILEO_SELFTEST=1), not a release"
    [[ ! -e $R/jb/usr/sbin/sshd && ! -e $R/jb/usr/lib/TweakLoader.dylib ]] && ok "no OpenSSH, no tweak injection in the prefix" || bad "OpenSSH or tweak injection is in the prefix"
    [[ -z $(awk -F: '!/^#/ && NF >= 10 && $2 != "*" && $2 != "!"' "$R/jb/etc/master.passwd") ]] && ok "no account with a password in the prefix" || bad "an account with a password is in the prefix"
    [[ -z $(find "$R/jb" ! -type l -perm -0002 | head -1) ]] && ok "nothing writable by everybody in the prefix" || bad "files writable by everybody in the prefix"
    [[ $(stat -f %u "$R/jb/usr/bin/dpkg") == 0 ]] && ok "the prefix is root's" || info "the prefix is not root's on this mount (no owners, or made without root): jb_seed makes it so on the phone"
else
    info "no package manager on this root (ENABLE_SILEO=0)"
fi
# Apple ID, App Store, AppSync & CoreFP services (steps.d/75,76,87,88,89; on by default)
if [[ -f $R/usr/lib/libunixnu_ios_auth_compat.dylib ]]; then
    for p in usr/libexec/unixnu-anisetted System/Library/LaunchDaemons/org.unixnu.anisetted.plist usr/local/bin/scion-apple-check; do
        [[ -f $R/$p ]] && ok "apple-auth: $p" || info "apple-auth: $p absent (offline or partial build)"
    done
else info "apple-auth absent (ENABLE_APPLE_AUTH=0)"; fi
if [[ -f $R/usr/lib/libscion_mescal.dylib ]]; then
    for p in usr/lib/libscion_store.dylib usr/lib/libscion_fairplay.dylib usr/lib/libscion_mad.dylib usr/libexec/scion-fairplayd System/Library/LaunchDaemons/org.scion.fairplayd.plist; do
        [[ -f $R/$p ]] && ok "appstore: $p" || bad "appstore: missing $p"
    done
    [[ -x $R/private/var/db/scion-sapd/sapd-ios && -f $R/System/Library/LaunchDaemons/org.scion.sapd.plist ]] \
        && ok "appstore: on-device sapd installed" || info "appstore: sapd absent (APPSTORE_SKIP_SAPD=1 or missing go/cmake/ninja)"
else info "appstore absent (ENABLE_APPSTORE=0)"; fi
if [[ -f $R/usr/lib/UniXNUAppSync.dylib ]]; then
    [[ -x $R/usr/libexec/unixnu-appinst ]] && ok "appsync: UniXNUAppSync.dylib + unixnu-appinst" || bad "appsync: missing unixnu-appinst"
    [[ -f $R/usr/lib/libunixnu-ldid.dylib ]] && ok "appsync: libunixnu-ldid.dylib" || info "appsync: libunixnu-ldid.dylib absent (APPSYNC_SKIP_LDID=1)"
else info "appsync absent (ENABLE_APPSYNC=0)"; fi
[[ -x $R/usr/libexec/unixnu-corefp-helper ]] && ok "corefp-helper: unixnu-corefp-helper" || info "corefp-helper absent (ENABLE_COREFP_HELPER=0)"
# the libraries the feature steps installed for sweetinject= (inject-record.sh): each one on the root
for e in "$R"/usr/local/share/scion/sweetinject.d/*; do
    [[ -f $e ]] || continue; read -r lib progs < "$e" || true
    [[ -f $R$lib ]] && ok "for sweetinject: $lib ($progs)" || bad "recorded for sweetinject but not on the root: $lib"
done
df -h "$R" | tail -1 | sed 's/^/info  /'; echo "info  inodes/files: $(find "$R" -xdev 2>/dev/null | wc -l | tr -d ' ') entries"
[[ $fail == 0 ]] && echo "CHECK-ROOT: ALL HARD CHECKS PASSED" || echo "CHECK-ROOT: FAILURES"; exit $fail
