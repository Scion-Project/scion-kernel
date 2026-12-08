#!/bin/bash
# SPDX-License-Identifier: MIT-0
# tools/fetch-archive-test.sh: fetch_archive (tools/fetch-archive.sh) with a pretend curl, in a scratch directory.
# A download cut short is fetched again (it used to stop every later build at the check); a wrong download is removed and
# said; a good file or a good copy in the other build directory is used without the network; curl failing leaves nothing.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d "${TMPDIR:-/tmp}/fetch-archive-test.XXXXXX"); trap 'rm -rf "$T"' EXIT
fails=0
ok() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fails=$((fails + 1)); fi; }
mkdir -p "$T/bin" "$T/w" "$T/alt"
# the pretend curl: "-o FILE URL"; writes $T/served (what the server gives), counts its calls, fails when $T/down exists
cat > "$T/bin/curl" <<CURL
#!/bin/sh
echo call >> "$T/calls"
[ ! -e "$T/down" ] || exit 22
while [ \$# -gt 0 ]; do case "\$1" in -o) out=\$2; shift 2 ;; *) shift ;; esac; done
cat "$T/served" > "\$out"
CURL
chmod +x "$T/bin/curl"
export PATH="$T/bin:$PATH"
. "$ROOT/tools/fetch-archive.sh"
head -c 300000 /dev/urandom > "$T/good"
GOOD=$(archive_sha256 "$T/good")
reset() { rm -f "$T/w/"* "$T/alt/"* "$T/calls" "$T/down"; cp "$T/good" "$T/served"; }
calls() { [ -f "$T/calls" ] && wc -l < "$T/calls" | tr -d ' ' || echo 0; }
cd "$T/w"

reset; fetch_archive a.txz http://x/a.txz "$GOOD" 2> err; r=$?
ok "fresh: fetched, right, no .part left" '[ $r = 0 ] && cmp -s a.txz "$T/good" && [ ! -e a.txz.part ] && [ "$(calls)" = 1 ]'

reset; head -c 1000 "$T/good" > a.txz; fetch_archive a.txz http://x/a.txz "$GOOD" 2> err; r=$?
ok "a download cut short: said, fetched again, right" '[ $r = 0 ] && cmp -s a.txz "$T/good" && grep -q "fetched again" err && [ "$(calls)" = 1 ]'

reset; cp "$T/good" a.txz; fetch_archive a.txz http://x/a.txz "$GOOD" 2> err; r=$?
ok "a good file: kept, no network" '[ $r = 0 ] && cmp -s a.txz "$T/good" && [ "$(calls)" = 0 ] && [ ! -s err ]'

reset; echo "<html>mirror error</html>" > "$T/served"; fetch_archive a.txz http://x/a.txz "$GOOD" 2> err; r=$?
ok "a wrong download: refused, said, nothing left" '[ $r = 1 ] && [ ! -e a.txz ] && [ ! -e a.txz.part ] && grep -q "not $GOOD" err'

reset; touch "$T/down"; fetch_archive a.txz http://x/a.txz "$GOOD" 2> err; r=$?
ok "curl fails: refused, said, nothing left" '[ $r = 1 ] && [ ! -e a.txz ] && [ ! -e a.txz.part ] && grep -q "could not download" err'

reset; cp "$T/good" "$T/alt/a.txz"; fetch_archive a.txz http://x/a.txz "$GOOD" "$T/alt" 2> err; r=$?
ok "a good copy in the other build directory: used, no network" '[ $r = 0 ] && cmp -s a.txz "$T/good" && [ "$(calls)" = 0 ]'

reset; head -c 5000 "$T/good" > "$T/alt/a.txz"; fetch_archive a.txz http://x/a.txz "$GOOD" "$T/alt" 2> err; r=$?
ok "a cut-short copy in the other build directory: not used, fetched" '[ $r = 0 ] && cmp -s a.txz "$T/good" && [ "$(calls)" = 1 ]'

reset; head -c 1000 "$T/good" > a.txz; touch "$T/down"; fetch_archive a.txz http://x/a.txz "$GOOD" 2> err; r=$?
ok "cut short and offline: refused, the bad file not kept" '[ $r = 1 ] && [ ! -e a.txz ]'

# the scripts use it, and no longer the old check
for s in mk-brcmfmac.sh mk-ath11k.sh; do
	ok "$s fetches through fetch_archive" 'grep -q "fetch-archive.sh" "$ROOT/tools/$s" && ! grep -q "sha256sum -c --quiet" "$ROOT/tools/$s"'
done
[ $fails = 0 ] && echo "fetch-archive-test: all passed" || echo "fetch-archive-test: $fails FAILED"
exit $((fails > 0))
