#!/bin/sh
# tools/mali-metal-test.sh: mali-metal's host checks (the native Metal driver, M0; off by default, see
# docs/ios27/NATIVE-METAL.md).
#   1. without Mesa: the Metal object layer against the ABI generated from the bridge's header (make abi), and
#      mk-mali-metal-cache.sh's plumbing (tools/ios27/metal2/tests/mali-metal-cache-test.sh)
#   2. with the PanVK pin's Mesa (26.2.6 + its patches, built for the host by mali-metal/tools/mesa-host.sh): a clear
#      and a textured draw encoded as Bifrost job chains on the fake GPU, decoded by Mesa's pandecode, checked,
#      mutated; a frame through the Metal ABI end to end; the phone's backend (starbite-drm's requests) against a
#      stand-in kernel (make test, ASan + UBSan); and the phone's test program on the host (make mmtest)
# Step 2 is skipped, saying so, when the pin cannot be had (no network for the tarball, no meson and no pip to get
# it): exit 0 then, since step 1 still ran. MALI_METAL_REQUIRE_MESA=1 makes that a failure instead.
#   MESA_OUT=<dir>   where the Mesa build goes (default mali-metal/out/mesa; kept for the next run)
set -e
R=$(cd "$(dirname "$0")/.." && pwd)
M=$R/mali-metal
OUT=${MESA_OUT:-$M/out/mesa}

skip() {
	echo "mali-metal: SKIPPED the Mesa half of the checks: $1"
	[ -z "$MALI_METAL_REQUIRE_MESA" ] || exit 1
	exit 0
}

echo "-- mali-metal: the object layer against the generated ABI (no Mesa)"
make -s -C "$M" abi
echo "-- mali-metal: the warm shader cache's making (mk-mali-metal-cache.sh, a stand-in mm-pipelines; no Mesa)"
bash "$R/tools/ios27/metal2/tests/mali-metal-cache-test.sh"

# meson >= 1.4 and Mako, PyYAML, packaging for Mesa's generators: the system's, else a venv beside the build.
mkdir -p "$OUT"
if ! { command -v meson >/dev/null && python3 -c 'import mako, yaml, packaging' 2>/dev/null; }; then
	if [ ! -x "$OUT/venv/bin/meson" ]; then
		python3 -m venv "$OUT/venv" >/dev/null 2>&1 || skip "no python3 venv to install meson into"
		"$OUT/venv/bin/pip" install -q 'meson>=1.4' mako pyyaml packaging >/dev/null 2>&1 ||
			skip "meson/mako could not be installed (offline?)"
	fi
	PATH=$OUT/venv/bin:$PATH
	export PATH
fi
command -v ninja >/dev/null || skip "no ninja"

echo "-- mali-metal: Mesa 26.2.6 (the PanVK pin) for the host"
rc=0
"$M/tools/mesa-host.sh" "$OUT" || rc=$?
[ "$rc" -ne 2 ] || skip "the Mesa 26.2.6 tarball is not available"
[ "$rc" -eq 0 ] || exit "$rc"

echo "-- mali-metal: the encoder and the Metal ABI on the fake GPU (sanitizers)"
make -s -C "$M" MESA_OUT="$OUT" out/host/mali_metal_test
# Kernels with a large mmap randomisation can stop the sanitizers before main: then once more without it.
if ! "$M/out/host/mali_metal_test" > "$M/out/host/test.log" 2>&1; then
	if grep -q 'unexpected memory mapping\|DEADLYSIGNAL' "$M/out/host/test.log" && command -v setarch >/dev/null 2>&1; then
		setarch "$(uname -m)" -R "$M/out/host/mali_metal_test" > "$M/out/host/test.log" 2>&1 || { cat "$M/out/host/test.log"; exit 1; }
	else
		cat "$M/out/host/test.log"
		exit 1
	fi
fi
cat "$M/out/host/test.log"
echo "-- mali-metal: the same under ThreadSanitizer (the queue's threads and their handlers)"
make -s -C "$M" MESA_OUT="$OUT" tsan > "$M/out/host/tsan.log" 2>&1 || { cat "$M/out/host/tsan.log"; exit 1; }
tail -n 1 "$M/out/host/tsan.log"
echo "-- mali-metal: mmtest (the phone's M1 test) on the host"
if ! make -s -C "$M" MESA_OUT="$OUT" mmtest > "$M/out/host/mmtest.log" 2>&1; then
	if grep -q 'unexpected memory mapping\|DEADLYSIGNAL' "$M/out/host/mmtest.log" && command -v setarch >/dev/null 2>&1; then
		setarch "$(uname -m)" -R make -s -C "$M" MESA_OUT="$OUT" mmtest > "$M/out/host/mmtest.log" 2>&1 || { cat "$M/out/host/mmtest.log"; exit 1; }
	else
		cat "$M/out/host/mmtest.log"
		exit 1
	fi
fi
cat "$M/out/host/mmtest.log"
echo "-- mali-metal: mm-pipelines (a pipeline journal made again through the driver) on its sample journal"
if ! make -s -C "$M" MESA_OUT="$OUT" pipelines > "$M/out/host/pipelines.log" 2>&1; then
	if grep -q 'unexpected memory mapping\|DEADLYSIGNAL' "$M/out/host/pipelines.log" && command -v setarch >/dev/null 2>&1; then
		setarch "$(uname -m)" -R make -s -C "$M" MESA_OUT="$OUT" pipelines > "$M/out/host/pipelines.log" 2>&1 || { cat "$M/out/host/pipelines.log"; exit 1; }
	else
		cat "$M/out/host/pipelines.log"
		exit 1
	fi
fi
cat "$M/out/host/pipelines.log" "$M/out/host/pipelines-sample.out" "$M/out/host/pipelines-libs.out" "$M/out/host/pipelines-k.out"
