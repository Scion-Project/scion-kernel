#!/bin/bash
# var-temp-step-test.sh : steps.d/99-var-temp.sh on a synthetic root (no phone, no Apple files): /private/var/dirs_cleaner,
# /private/var/folders/*/*/T and /private/var/tmp emptied with each directory kept (mode and owner as before), the caches
# (folders/*/*/C) and everything else of /private/var kept, a symbolic link never followed, the count and size logged,
# idempotent, CLEAN_VAR_TEMP=0 and undo change nothing, a missing dirs_cleaner left missing. Linux or macOS.
# Exit 0 when all checks pass.
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); S=$H/steps.d/99-var-temp.sh
T=$(mktemp -d); trap 'chmod -R u+rwx "$T" 2>/dev/null; rm -rf "$T"' EXIT
R=$T/root; V=$R/private/var; OUTSIDE=$T/outside
fail=0; chk() { if [[ $2 == "$3" ]]; then echo "ok    $1"; else echo "FAIL  $1: got [$2], want [$3]"; fail=1; fi; }
mkdir -p "$OUTSIDE"; echo keep > "$OUTSIDE/precious"
mkroot() {
	rm -rf "$R"; mkdir -p "$V/db" "$V/local/m2v-cache" "$V/mobile/Library"
	echo db > "$V/db/keep.db"; echo m2v > "$V/local/m2v-cache/keep.bin"; echo pref > "$V/mobile/Library/keep.plist"
	mkdir -m 0700 "$V/dirs_cleaner"
	for x in 03 0D vI; do
		mkdir -p "$V/dirs_cleaner/$x/abc_${x}/T/sub" "$V/dirs_cleaner/$x/abc_${x}/C"
		head -c 200000 /dev/zero > "$V/dirs_cleaner/$x/abc_${x}/T/sub/big"; echo c > "$V/dirs_cleaner/$x/abc_${x}/C/c"
	done
	chmod 1777 "$V/dirs_cleaner/03"; chmod 0755 "$V/dirs_cleaner/0D"
	ln -s "$OUTSIDE" "$V/dirs_cleaner/vI/out"          # a link inside: removed as a link, its target untouched
	mkdir -p "$V/folders/zz/hash1/T/x" "$V/folders/zz/hash1/C/com.apple.metal" "$V/folders/zz/hash1/0"
	chmod 0755 "$V/folders"; chmod 0700 "$V/folders/zz/hash1/T"
	echo t > "$V/folders/zz/hash1/T/x/t"; echo c > "$V/folders/zz/hash1/C/com.apple.metal/shader"; echo u > "$V/folders/zz/hash1/0/u"
	mkdir -p "$V/folders/yy/hash2"; ln -s "$OUTSIDE" "$V/folders/yy/hash2/T"   # a T that is a link: not followed
	mkdir -m 1777 "$V/tmp"; echo log > "$V/tmp/devsh-bg.log"; mkdir "$V/tmp/gnss"; echo esw > "$V/tmp/gnss/esw.bin"; touch "$V/tmp/.hidden"
}
md() { stat -c '%a %u' "$1" 2>/dev/null || stat -f '%Mp%Lp %u' "$1" | sed 's/^0//'; }   # GNU, else BSD (macOS: %Lp alone drops the sticky bit)
modes() { for d in "$V/dirs_cleaner" "$V/folders/zz/hash1/T" "$V/tmp"; do md "$d"; done | tr '\n' ' '; }
kept() { cat "$V/db/keep.db" "$V/local/m2v-cache/keep.bin" "$V/mobile/Library/keep.plist" "$V/folders/zz/hash1/C/com.apple.metal/shader" "$V/folders/zz/hash1/0/u" "$OUTSIDE/precious" | tr '\n' ' '; }
me=$(id -u); MODES="700 $me 700 $me 1777 $me "; KEPT="db m2v pref c u keep "

mkroot
CLEAN_VAR_TEMP=0 bash "$S" "$R" > "$T/o"; chk "CLEAN_VAR_TEMP=0: says so" "$(tail -1 "$T/o")" "99-var-temp: off (CLEAN_VAR_TEMP=0)"
chk "CLEAN_VAR_TEMP=0: changes nothing" "$(find "$V" | wc -l)" "$(mkroot; find "$V" | wc -l)"
bash "$S" "$R" undo > "$T/o"; chk "undo: changes nothing" "$(ls "$V/dirs_cleaner" | tr '\n' ' ')" "03 0D vI "

dc_n=$(find "$V/dirs_cleaner" -mindepth 1 | wc -l | tr -d ' '); dc_k=$(du -sk "$V/dirs_cleaner" | awk '{print $1}')
t_n=$(find "$V/folders/zz/hash1/T" -mindepth 1 | wc -l | tr -d ' '); tmp_n=$(find "$V/tmp" -mindepth 1 | wc -l | tr -d ' ')   # macOS's wc pads
env -u CLEAN_VAR_TEMP bash "$S" "$R" | tee "$T/o"
chk "dirs_cleaner logged (count, KiB)" "$(grep -c "^99-var-temp: /private/var/dirs_cleaner: removed $dc_n entries, $dc_k KiB$" "$T/o")" 1
chk "folders T logged" "$(grep -c "^99-var-temp: /private/var/folders/zz/hash1/T: removed $t_n entries, " "$T/o")" 1
chk "tmp logged" "$(grep -c "^99-var-temp: /private/var/tmp: removed $tmp_n entries, " "$T/o")" 1
chk "a T that is a link is not followed" "$(grep -c "^99-var-temp: /private/var/folders/yy/hash2/T" "$T/o")" 0
chk "total line" "$(tail -1 "$T/o" | sed 's/, [0-9]* KiB.*//')" "99-var-temp: removed $((dc_n + t_n + tmp_n)) entries"
chk "dirs_cleaner, T, tmp empty" "$(find "$V/dirs_cleaner" "$V/folders/zz/hash1/T" "$V/tmp" -mindepth 1 | wc -l | tr -d ' ')" 0
chk "the directories kept, mode and owner as before" "$(modes)" "$MODES"
chk "the rest of /private/var, the caches and the links' targets kept" "$(kept)" "$KEPT"
bash "$S" "$R" > "$T/o"; chk "idempotent: a second run removes nothing" "$(cat "$T/o")" "99-var-temp: removed 0 entries, 0 KiB (0.00 GiB)"

mkroot; rm -rf "$V/dirs_cleaner"; bash "$S" "$R" > /dev/null
chk "no dirs_cleaner (a root built from the IPSW): none made" "$([[ -e $V/dirs_cleaner ]] && echo made || echo absent)" absent
mkroot; mv "$V/tmp" "$T/realtmp"; ln -s "$OUTSIDE" "$V/tmp"; bash "$S" "$R" > "$T/o"
chk "a /private/var/tmp that is a link: left alone, said" "$(grep -c '/private/var/tmp is a symbolic link: left alone' "$T/o") $(cat "$OUTSIDE/precious")" "1 keep"
chk "no /private/var: refused" "$(bash "$S" "$T/nothing" 2>&1 >/dev/null; echo "rc=$?")" "99-var-temp: $T/nothing has no /private/var directory
rc=1"
[[ $fail == 0 ]] && echo "VAR-TEMP-STEP-TEST: PASS" || echo "VAR-TEMP-STEP-TEST: FAIL"; exit $fail
