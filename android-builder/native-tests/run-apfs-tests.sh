# Run with: bash run-apfs-tests.sh
# Host validation of the Android APFS task core (census + extract) against the
# tools/apfs standard: the image is built by tools/apfs/mkapfs.py, the census
# and the extracted tree are compared with what went into it, and the census's
# owners, modes and link targets are checked against the manifest mkapfs used.
#
# usage: android-builder/native-tests/run-apfs-tests.sh
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
CPP="$ROOT/android-builder/app/src/main/cpp"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

# ---------------------------------------------------------------- the volume
SRC="$TMP/vol0"
mkdir -p "$SRC/bin" "$SRC/System/Library/Frameworks/Foo.framework/en.lproj" \
         "$SRC/private/var/db" "$SRC/private/var/empty"
printf '#!/bin/sh\nexit 0\n' > "$SRC/bin/true.sh"
python3 -c 'open("'"$SRC"'/System/Library/big","w").write(("The quick brown fox. " * 4097))'
ln -s ../big "$SRC/System/Library/link-to-big"
ln -s ../Foo.framework "$SRC/System/Library/Frameworks/link-framework"

# the manifest mkapfs is given: overrides of owner, mode, one manifest-only dir
cat > "$TMP/manifest.txt" <<'EOF'
100755	33	33	bin/true.sh
40700	0	0	private/var/db
40755	0	0	private/var/empty
120777	0	80	System/Library/link-to-big	../big
EOF

python3 "$ROOT/tools/apfs/mkapfs.py" -o "$TMP/test.apfs" -z "vol0=$SRC,manifest=$TMP/manifest.txt"

# ------------------------------------------------------------------ the test
cc -std=c11 -D_DEFAULT_SOURCE -O2 -Wall -Wextra -Wno-sign-compare -Wno-unused-parameter \
	-I"$CPP/apfs" -I"$CPP/apfs/shim" -I"$CPP/apfs/libdeflate" -I"$CPP" \
	-o "$TMP/apfs-tasks-test" \
	"$HERE/apfs_tasks_test.c" "$CPP/apfs_tasks.c" \
	"$CPP/apfs/apfs_lib.c" "$CPP/apfs/apfs_write.c" "$CPP/apfs/apfs_store.c" \
	"$CPP/apfs/apfs_zbitmap.c" "$CPP/apfs/apfs_deflate.c" \
	"$CPP/apfs/libdeflate/lib/adler32.c" \
	"$CPP/apfs/libdeflate/lib/deflate_decompress.c" \
	"$CPP/apfs/libdeflate/lib/zlib_decompress.c" \
	-lz -pthread

mkdir -p "$TMP/out"
"$TMP/apfs-tasks-test" "$TMP/test.apfs" "$TMP/census.txt" "$TMP/out"

# --------------------------------------------------------------- the checks
# 1. every file comes out byte for byte (the compressed one decompressed)
diff -r "$SRC" "$TMP/out"

# 2. owners, modes and link targets agree with the manifest mkapfs was given
python3 "$HERE/compare-census.py" "$TMP/manifest.txt" "$TMP/census.txt" "$SRC"

echo "run-apfs-tests: census and extraction agree with mkapfs.py"
