# SPDX-License-Identifier: MIT-0
# shellcheck shell=bash
# check-root-frankel.sh : sourced by check-root.sh for DEVICE=frankel: what the Pixel 10's root must and must not have
# (docs/ios27/PIXEL10.md). R, H, PY and ok/bad/info are check-root.sh's.
# the counter's frequency in the cache (steps.d/46-timebase.sh)
hz=$(cat "$R/private/var/local/timebase-hz" 2>/dev/null || true); want=${TIMEBASE_HZ:-38400000}
if [[ $hz == "$want" ]]; then
    read -r tn td < <("$PY" -I -c 'import sys,math; h=int(sys.argv[1]); g=math.gcd(10**9, h); print(10**9 // g, h // g)' "$hz")
    for t in swift audio; do
        "$PY" -I "${IOS27_TOOLS:-$H/..}/speed/$t-timebase.py" "$C" --numer "$tn" --denom "$td" --dry-run 2>&1 | grep -q "already patched" \
            && ok "the cache's $t clock uses $hz Hz" || bad "the cache's $t clock is not at $hz Hz (steps.d/46-timebase.sh)"
    done
else bad "timebase: the root is made for '${hz:-24000000}' Hz, not $want: every Swift sleep returns at once (steps.d/46-timebase.sh)"; fi
# the words of the cache this port changes (steps.d/48-cache-words.sh): the wallpaper's store, Core Image without Metal, Settings, kbd
W=${CACHE_WORDS:-$H/../pixel/cache-words-$("$PY" -I -c 'import plistlib,sys; print(plistlib.load(open(sys.argv[1], "rb"))["ProductBuildVersion"])' "$R/System/Library/CoreServices/SystemVersion.plist").txt}
if [[ -f $W ]]; then
    while read -r va was new note; do [[ -n $va && $va != \#* ]] || continue
        "$PY" -I "$H/../speed/cachepatch.py" "$C" "$va" "$was" "$new" --dry-run 2>&1 | grep -q "already patched" && ok "cache word ${note%% (*}" || bad "cache word $va is not $new (steps.d/48-cache-words.sh): $note"
    done < "$W"
else bad "no ${W##*/}: the cache's words are not changed for this iOS build (steps.d/48-cache-words.sh)"; fi
# the wallpaper's layers (steps.d/49-wallpaper-png.sh); a name is no proof, the data is
n=0; while IFS= read -r -d '' f; do [[ $(dd if="$f" bs=1 skip=1 count=3 2>/dev/null) == PNG ]] || n=$((n + 1)); done < <(find "$R/Library/Wallpaper" -type f -iname '*.heic' -print0 2>/dev/null)
[[ $n == 0 ]] && ok "wallpaper layers are PNG data" || bad "$n wallpaper layers are HEIC data: a black wallpaper (steps.d/49-wallpaper-png.sh)"
# software rendering until the GPU is proven (steps.d/84-ca-software.sh), and no half of the S9's Metal
/usr/bin/python3 - "$R" "${CA_SOFTWARE:-$([[ ${ENABLE_PVR_METAL:-0} == 1 ]] && echo 0 || echo 1)}" <<'PY' || fail=1
import os, plistlib, sys
r, soft = sys.argv[1:3]; bad = 0
jobs = list(plistlib.load(open(r + '/System/Library/xpc/launchd.plist', 'rb'))['LaunchDaemons'].values())
def job(l): return next((j for j in jobs if j.get('Label') == l), None)
off = (job('com.apple.backboardd') or {}).get('EnvironmentVariables', {}).get('CA_DISABLE_ASYNCHRONOUS') == '1'
good = off == (soft == '1'); bad |= not good
print(('ok    ' if good else 'FAIL  ') + 'backboardd: CoreAnimation\'s asynchronous drawing %s, CA_SOFTWARE=%s' % ('off' if off else 'on', soft))
flags = r + '/private/var/preferences/FeatureFlags/Domain/SwiftUI.plist'
plain = (plistlib.load(open(flags, 'rb')) if os.path.exists(flags) else {}).get('Solarium', {}).get('Enabled') is False
good = plain == (soft == '1'); bad |= not good
print(('ok    ' if good else 'FAIL  ') + 'Liquid Glass %s, CA_SOFTWARE=%s' % ('off' if plain else 'as Apple has it', soft))
metal = os.path.exists(r + '/private/var/local/mtl2-native')
if metal and soft == '1':
    print('FAIL  software rendering is asked for, yet /private/var/local/mtl2-native names Metal processes'); bad = 1
# the programs our steps put on the root and the job that starts each: both or neither
for path, label in (('/usr/libexec/scion-thermald', 'org.scion.thermald'), ('/usr/libexec/scion-phoned', 'org.scion.phoned')):
    have, j = os.path.exists(r + path), job(label)
    if have != (j is not None):
        print('FAIL  %s is %s, its job %s is %s' % (path, 'there' if have else 'missing', label, 'there' if j else 'missing')); bad = 1
    else:
        print(('ok    installed and started: ' if have else 'info  not on this root: ') + label)
    for k in ('StandardOutPath', 'StandardErrorPath'):
        if j and j.get(k) == '/dev/console':
            print('FAIL  %s writes to /dev/console: backboardd does not start then' % label); bad = 1
sys.exit(bad)
PY
if [[ ${ENABLE_THERMALD:-1} != 0 && ! -e $R/usr/libexec/scion-thermald ]]; then bad "no scion-thermald (steps.d/93-thermald.sh; ENABLE_THERMALD=0 leaves it out)"; fi
# a library that goes into Apple's arm64e programs must be arm64e, and everything of ours signed for 16 KB pages
for f in "$R"/usr/lib/{cam,libscion_*,libunixnu*,UniXNU*,bt*}.dylib "$R"/usr/libexec/{scion-*,unixnu-*,hakios-*}; do
    [[ -f $f ]] || continue
    r=$("$PY" -I "$H/macho-pages.py" "$f" 2>&1) || { bad "${f#"$R"}: $r"; continue; }
    case ${f##*/}:$r in *.dylib:*arm64e*" 16384") ok "${f#"$R"}: $r";; *.dylib:*) bad "${f#"$R"}: $r (a library for Apple's programs: arm64e, 16384)";;
        *" 16384") ok "${f#"$R"}: $r";; *) bad "${f#"$R"}: $r: not signed for 16 KB pages";; esac
done
# nothing of the S9's own
for f in usr/lib/s.dylib usr/lib/b.dylib usr/lib/m.dylib usr/lib/o.dylib usr/local/starbite/lib/libOSMesa.8.dylib; do
    [[ ! -e $R/$f ]] || bad "$f is the S9's"; done
