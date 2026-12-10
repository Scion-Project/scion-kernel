#!/bin/sh
# tools/ios27/metal/bundle-patches-test.sh: the patches mk-bundle27.sh applies to its copy of tools/ios27/metal2 (the frontend and
# HotMetal2) still apply to the tools/ios27/metal2 of this tree, in the script's order, exactly: no rejected hunk and no fuzz.
# mk-bundle27.sh stops at a rejected hunk (patch ... || exit 1), but only on the Mac, at the end of a bridge and PanVK build; and a
# hunk applied with fuzz is applied where it may no longer mean the same thing. A change to NativeBridgeMetalFrontend.mm or
# HotMetal2.mm that moves a patch's context (8 Dec: #434's self.handle broke frontend-dexr.diff and frontend-turned.diff) fails here.
# The list is read from mk-bundle27.sh itself, so a patch added there is checked too. Linux or macOS; needs only patch(1).
#   sh tools/ios27/metal/bundle-patches-test.sh   (exit 1 on any reject, fuzz or missing patch)
set -e
M=$(cd "$(dirname "$0")" && pwd); SB=$(cd "$M/../../.." && pwd)
command -v patch >/dev/null 2>&1 || { echo "bundle-patches-test: no patch(1) on this host: skipped"; exit 0; }
[ -f "$SB/tools/ios27/metal2/NativeBridgeMetalFrontend.mm" ] || { echo "bundle-patches-test: no tools/ios27/metal2 in this tree: skipped"; exit 0; }
# the patch names: the words between "for p in" and "; do patch" on mk-bundle27.sh's patch line
list=$(sed -n 's/.*for p in \(.*\); do patch .*tools\/ios27\/metal\/patches\/\$p\.diff.*/\1/p' "$M/mk-bundle27.sh")
[ -n "$list" ] || { echo "bundle-patches-test: no patch list found in mk-bundle27.sh (has its patch line changed shape?)"; exit 1; }
T=$(mktemp -d "${TMPDIR:-/tmp}/sb-bundle-patches.XXXXXX")
trap 'rm -rf "$T"' EXIT
# the same base mk-bundle27.sh copies: $W/src27/tools/ios27/metal2
mkdir -p "$T/src27/tools/ios27" && cp -R "$SB/tools/ios27/metal2" "$T/src27/tools/ios27/"
n=0; bad=0
for p in $list; do
	f="$M/patches/$p.diff"
	if [ ! -f "$f" ]; then echo "FAIL $p: patches/$p.diff is in mk-bundle27.sh's list but not in the tree"; bad=1; break; fi
	# -F 0: a hunk whose context does not match exactly is rejected, not applied with fuzz (GNU and BSD patch both take it)
	if out=$(patch -p1 -F 0 -d "$T/src27" < "$f" 2>&1); then :; else
		echo "FAIL $p (applied after $n others, in mk-bundle27.sh's order):"; echo "$out" | grep -vE '^(patching|Hmm|\|)' | sed 's/^/  /'
		for r in $(find "$T/src27" -name '*.rej'); do echo "  -- ${r#$T/src27/}:"; sed 's/^/  /' "$r"; done
		bad=1; break
	fi
	if echo "$out" | grep -qi 'fuzz'; then echo "FAIL $p: applied with fuzz:"; echo "$out" | sed 's/^/  /'; bad=1; break; fi
	n=$((n+1))
done
[ -z "$(find "$T/src27" -name '*.rej')" ] || bad=1
# N12 (frontend-native-seed.diff): on the native path a commit still cleans a big IOSurface whose seed moved (another process's
# CPU writes into a surface a long-lived texture reads); only the after-GPU phase is left to mali-metal. The P2 form returned
# at once for every phase under nmd_native(), so a texture over such a surface showed stale pixels until it was re-created.
if [ $bad -eq 0 ]; then
	FE="$T/src27/tools/ios27/metal2/NativeBridgeMetalFrontend.mm"
	fs=$(sed -n '/^static void flushSurfaces(/,/^}/p' "$FE")
	if echo "$fs" | grep -q 'if(nmd_native() || !surfaces.count)return;' || ! echo "$fs" | grep -q '(native && finish))return;' ||
	   ! echo "$fs" | grep -q 'surfaceNeedsFlush(surface,finish,native)'; then
		echo "FAIL: flushSurfaces skips the commit-time seed check on the native path (frontend-native-seed.diff missing or undone)"; bad=1
	fi
fi
[ $bad -eq 0 ] || { echo "bundle-patches-test: the Metal bundle's patches do not apply to tools/ios27/metal2 (refresh the hunk against the file as it is now)"; exit 1; }
echo "bundle-patches-test: $n patches apply to tools/ios27/metal2 in mk-bundle27.sh's order, no reject, no fuzz:"; echo "  $list" | tr -s ' '
