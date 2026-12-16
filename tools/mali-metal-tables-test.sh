#!/bin/sh
# tools/mali-metal-tables-test.sh: host tests for mali-metal/tables (Metal -> Mali-G72 tables).
# Reuses mali-metal/out/mesa if already built by mali-metal-test.sh (or builds via mali-metal/tools/mesa-host.sh),
# and skips cleanly with exit 0 when the Mesa 26.2.6 pin is unavailable (unless MMT_REQUIRE_MESA=1).
set -e
R=$(cd "$(dirname "$0")/.." && pwd)
M=$R/mali-metal
T=$M/tables
OUT=${MESA_OUT:-$M/out/mesa}

skip() {
	echo "mali-metal/tables: SKIPPED: $1"
	[ -z "$MMT_REQUIRE_MESA" ] || exit 1
	exit 0
}

mkdir -p "$OUT"
if [ -n "$MESA_OUT" ] && [ -f "$OUT/mali-metal.cflags" ] && [ -f "$OUT/mali-metal.libs" ]; then
	echo "-- mali-metal/tables: using prebuilt Mesa at $OUT"
else
	if ! { command -v meson >/dev/null && python3 -c 'import mako, yaml, packaging' 2>/dev/null; }; then
		if [ ! -x "$OUT/venv/bin/meson" ]; then
			python3 -m venv "$OUT/venv" >/dev/null 2>&1 || skip "no python3 venv for meson"
			"$OUT/venv/bin/pip" install -q 'meson>=1.4' mako pyyaml packaging >/dev/null 2>&1 ||
				skip "meson/mako could not be installed (offline?)"
		fi
		PATH=$OUT/venv/bin:$PATH
		export PATH
	fi
	command -v ninja >/dev/null || skip "no ninja"

	rc=0
	"$M/tools/mesa-host.sh" "$OUT" || rc=$?
	[ "$rc" -ne 2 ] || skip "Mesa 26.2.6 pin tarball is not available"
	[ "$rc" -eq 0 ] || exit "$rc"
fi

echo "-- mali-metal/tables: building and running host tests (ASan + UBSan)"
make -s -C "$T" MESA_OUT="$OUT" out/host/mmt_test
if ! "$T/out/host/mmt_test" > "$T/out/host/test.log" 2>&1; then
	if grep -q 'unexpected memory mapping\|DEADLYSIGNAL' "$T/out/host/test.log" && command -v setarch >/dev/null 2>&1; then
		setarch "$(uname -m)" -R "$T/out/host/mmt_test" > "$T/out/host/test.log" 2>&1 || { cat "$T/out/host/test.log"; exit 1; }
	else
		cat "$T/out/host/test.log"
		exit 1
	fi
fi
cat "$T/out/host/test.log"
