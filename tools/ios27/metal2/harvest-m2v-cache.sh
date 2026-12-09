#!/bin/bash
# harvest-m2v-cache.sh PULLED [OUT [BUNDLE]] : a warm cache for steps.d/81-m2v-cache.sh from a phone's /private/var/local/m2v-cache.
#   PULLED = that directory, copied off the phone after a warm-up with the bundle that will ship (open Settings, Display & Brightness
#   / Appearance, the app switcher, Control Center, a few apps; wait until `PANVK: ... compiled` lines stop). Keeps, per user
#   directory (u<uid>/), the BUILD directories under v1/ written in the warm-up (the running bundle's: its translated shaders, and
#   with SWEET_M2V_CACHE_SPLIT=1 the translator's own directory beside it) and the content directory (PanVK's pipeline data, valid for
#   as long as PanVK is the same); drops older builds' directories. A build directory counts as written in the warm-up when its newest
#   file is at most HARVEST_WINDOW seconds (default 21600, 6 h) older than the newest build directory's.
#   OUT (default tools/ios27/fullroot/warm-m2v) is what the step installs; it is not in git (cache entries are build artefacts).
#   BUNDLE (default build/metal27/stage/StarbiteMetal.bundle when it exists) is the StarbiteMetal.bundle the phone ran during the
#   warm-up: OUT/MANIFEST records its StarbiteMetal and libvulkan_panfrost.dylib (sha256), the build directories and their entry
#   counts and sizes, so steps.d/81-m2v-cache.sh can say loudly when the root it builds ships another bundle (whose cache would
#   find none of these entries).
set -euo pipefail
SRC=${1:?pulled m2v-cache directory}
H=$(cd "$(dirname "$0")" && pwd)
OUT=${2:-$H/../fullroot/warm-m2v}
BUNDLE=${3:-$H/../../../build/metal27/stage/StarbiteMetal.bundle}
WINDOW=${HARVEST_WINDOW:-21600}
sha() { if command -v shasum >/dev/null; then shasum -a 256 "$@"; else sha256sum "$@"; fi; }
mtime() { stat -c %Y "$1" 2>/dev/null || stat -f %m "$1"; }  # GNU first: GNU stat -f is another thing
newest_in() { local t best=0 f; while IFS= read -r -d '' f; do t=$(mtime "$f"); (( t > best )) && best=$t; done < <(find "$1" -type f -print0); echo $best; }
# the content directory's name is fixed: sha256 of the tag the runtime names it by
CONTENT=$(printf 'metal2vulkan shader cache content\0' | sha | cut -d' ' -f1)
rm -rf "$OUT"; mkdir -p "$OUT"
M=$OUT/MANIFEST
{
    echo "format 1"
    echo "harvested $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    if [[ -f $BUNDLE/StarbiteMetal && -f $BUNDLE/libvulkan_panfrost.dylib ]]; then
        echo "starbitemetal $(sha "$BUNDLE/StarbiteMetal" | cut -d' ' -f1)"
        echo "panvk $(sha "$BUNDLE/libvulkan_panfrost.dylib" | cut -d' ' -f1)"
    else
        echo "starbitemetal unknown"
        echo "panvk unknown"
    fi
} > "$M"
[[ -f $BUNDLE/StarbiteMetal ]] || echo "harvest: WARNING: no bundle at $BUNDLE: the manifest cannot name the bundle this cache belongs to (give it as the third argument)" >&2
n=0
for u in "$SRC"/u[0-9]*/; do
    [[ -d $u/v1 ]] || continue
    name=$(basename "$u")
    mkdir -p "$OUT/$name/v1"
    ids=(); times=(); best=0
    for b in "$u"v1/*/; do
        [[ -d $b ]] || continue
        id=$(basename "$b"); [[ $id == "$CONTENT" ]] && continue
        t=$(newest_in "$b")
        ids+=("$id"); times+=("$t"); (( t > best )) && best=$t
    done
    kept=""
    for i in "${!ids[@]}"; do
        id=${ids[$i]}
        if (( best - ${times[$i]} <= WINDOW && ${times[$i]} > 0 )); then
            cp -R "$u/v1/$id" "$OUT/$name/v1/$id"
            echo "build $name $id $(find "$OUT/$name/v1/$id" -type f | wc -l | tr -d ' ') $(du -sk "$OUT/$name/v1/$id" | cut -f1)" >> "$M"
            kept="$kept ${id:0:12}"
        else
            echo "harvest: $name: dropped build ${id:0:12} (last written $(( (best - ${times[$i]}) / 3600 )) h before the newest)"
        fi
    done
    if [[ -d $u/v1/$CONTENT ]]; then
        cp -R "$u/v1/$CONTENT" "$OUT/$name/v1/$CONTENT"
        echo "content $name $(find "$OUT/$name/v1/$CONTENT" -type f | wc -l | tr -d ' ') $(du -sk "$OUT/$name/v1/$CONTENT" | cut -f1)" >> "$M"
    fi
    n=$((n + 1))
    echo "harvest: $name: build${kept:- none}, content $([[ -d $u/v1/$CONTENT ]] && echo yes || echo NO), $(find "$OUT/$name" -type f | wc -l | tr -d ' ') files"
done
(( n )) || { rm -rf "$OUT"; echo "harvest: no u<uid>/ directory with v1/ in $SRC (a phone that ran the older per-program plug-in has backboardd/ instead: boot the new bundle first)"; exit 1; }
du -sk "$OUT" | awk '{print "harvest: " $1 " KiB in '"$OUT"'"}'
echo "harvest: manifest $M ($(grep -c '^build ' "$M") build, $(grep -c '^content ' "$M") content directories)"
