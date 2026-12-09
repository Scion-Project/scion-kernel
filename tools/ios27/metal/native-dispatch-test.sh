#!/bin/sh
# tools/ios27/metal/native-dispatch-test.sh: the frontend's per-process driver switch (gen-native-dispatch.py, NATIVE-METAL.md §7)
# on the host, against a stand-in bridge (every nmb_* fails, but for a device named "bridge") and a stand-in mali-metal (the
# generated mmd_abi[] of mali-metal/tools/gen-stubs.py over a three-call objects file: its device is named "mali-metal"; the
# other 136 calls are the real generated refusals). No Mesa, no Metal: cc, python3 and a POSIX shell.
#   sh tools/ios27/metal/native-dispatch-test.sh   (exit 1 on any failed check)
set -e
M=$(cd "$(dirname "$0")" && pwd); SB=$(cd "$M/../../.." && pwd)
CC=${CC:-cc}
command -v "$CC" >/dev/null 2>&1 && command -v python3 >/dev/null 2>&1 || { echo "native-dispatch-test: no cc or python3: skipped"; exit 0; }
T=$(mktemp -d "${TMPDIR:-/tmp}/sb-native-dispatch.XXXXXX")
trap '[ -n "$KEEP" ] || rm -rf "$T"' EXIT
H=$SB/tools/ios27/metal2/bridge/NativeMetalObjects.h
mkdir -p "$T/gen/bridge" "$T/lib" "$T/var" "$T/native"
cp "$H" "$T/gen/bridge/"
python3 "$M/gen-native-dispatch.py" "$H" "$T/gen" 2>/dev/null

# the stand-in bridge: every nmb_* fails the way the ABI says, but device_open, device_name and last_error
python3 - "$SB" "$H" "$T/bridge.c" <<'EOF'
import importlib.util, os, sys
sb, header, out = sys.argv[1:4]
spec = importlib.util.spec_from_file_location("g", os.path.join(sb, "mali-metal/tools/gen-stubs.py"))
g = importlib.util.module_from_spec(spec); spec.loader.exec_module(g)
special = {
    "nmb_device_open": "static int dev; return (NmbDevice *)&dev;",
    "nmb_device_name": 'return (size_t)snprintf(out, size, "bridge");',
    "nmb_last_error": 'return "bridge: no error";',
}
with open(out, "w") as c:
    c.write('#include <stdio.h>\n#include "bridge/NativeMetalObjects.h"\n#pragma GCC diagnostic ignored "-Wunused-parameter"\n')
    for ret, name, args in g.prototypes(header):
        sep = "" if ret.endswith("*") else " "
        c.write(f"{ret}{sep}{name}({g.named(args)})\n{{\n   {special.get(name, g.failure(ret, name))}\n}}\n")
EOF

# the stand-in mali-metal: three calls of its own, the generated refusals for the rest, and the error/refusal plumbing of
# mali-metal/src/encoder.c (copied in shape: mm_set_error hands "not supported" errors to the hook)
cat > "$T/native/objects.c" <<'EOF'
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mali_metal.h"
#include "mmd_abi.h"
static char err[256];
static const char *call_;
static void (*hook_)(const char *, const char *);
void mm_set_refusal_hook(void (*h)(const char *, const char *)) { hook_ = h; }
void mm_set_call(const char *c) { call_ = c; }
const char *mm_last_error(void) { return err; }
void mm_set_error(const char *fmt, ...)
{
   va_list ap;
   va_start(ap, fmt);
   vsnprintf(err, sizeof(err), fmt, ap);
   va_end(ap);
   if (hook_ && !strncmp(err, "mali-metal: not supported", 25))
      hook_(call_, err);
   call_ = NULL;
}
NmbDevice *
mmd_device_open(const char *loader, const char *cache)
{
   static int dev;
   if (strcmp(loader, "starbite") || getenv("FAKE_NO_GPU")) {
      mm_set_call("device_open");
      mm_set_error("mali-metal: no Panfrost device (starbite-drm): stand-in");
      return NULL;
   }
   return (NmbDevice *)&dev;
}
size_t
mmd_device_name(const NmbDevice *d, char *out, size_t size)
{
   return (size_t)snprintf(out, size, "mali-metal");
}
const char *
mmd_last_error(void)
{
   return err;
}
EOF
python3 "$SB/mali-metal/tools/gen-stubs.py" "$H" "$T/native/objects.c" "$T/native" 2>/dev/null
NF="-std=c11 -Wall -Werror -Wno-unused-parameter -fPIC -I$SB/mali-metal/include -I$T/gen/bridge -I$T/gen -I$T/native"
$CC $NF -shared -o "$T/lib/libmali_metal.so" "$T/native/objects.c" "$T/native/stubs.c"

cat > "$T/main.c" <<'EOF'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "NativeMetalDispatch.h"
void sm2_logs(const char *s) { printf("LOG %s\n", s); }
int main(int argc, char **argv)
{
   NmbDevice *d = nmd_device_open(argv[1], NULL);
   char name[64] = "";
   if (d)
      nmb_device_name(d, name, sizeof(name));
   printf("DEVICE %s native=%d\n", d ? name : "(none)", nmd_native());
   for (int i = 2; i < argc; i++) {
      /* calls mali-metal refuses: nmb_compute_pipeline_new (a generated stub), then nmb_buffer_new */
      if (!strcmp(argv[i], "compute"))
         printf("CALL compute %s\n", nmb_compute_pipeline_new(d, NULL) ? "ok" : "refused");
      if (!strcmp(argv[i], "buffer"))
         printf("CALL buffer %s\n", nmb_buffer_new(d, 64, 0, NULL) ? "ok" : "refused");
   }
   return 0;
}
EOF
$CC -std=c11 -Wall -Werror -I"$T/gen" -DNMD_VAR="\"$T/var\"" -DNMD_LIBRARY_NAME='"libmali_metal.so"' \
	-o "$T/dispatchtest" "$T/main.c" "$T/gen/NativeMetalDispatch.c" "$T/bridge.c" -ldl

n=0; bad=0
# check NAME OUTPUT-FILE: each following argument a line pattern (grep -E) that must be in it; "!PATTERN" must not
check() {
	what=$1; file=$2; shift 2; n=$((n+1)); ok=1
	for p in "$@"; do
		case $p in
		!*) if grep -qE -- "${p#!}" "$file"; then ok=0; echo "FAIL $what: has /${p#!}/"; fi ;;
		*) grep -qE -- "$p" "$file" || { ok=0; echo "FAIL $what: no /$p/"; } ;;
		esac
	done
	[ $ok -eq 1 ] || { bad=1; sed 's/^/    /' "$file"; }
}
run() { out=$T/out.$n; "$T/dispatchtest" "$@" > "$out" 2>&1 || true; }
LOADER=$T/lib/libvulkan_panfrost.so
MARK=$T/var/mtl2-native-refused/dispatchtest

run "$LOADER" compute
check "no mtl2-native: the bridge, silently" "$out" '^DEVICE bridge native=0' '!native-metal'
echo "SpringBoard, -dispatchtest" > "$T/var/mtl2-native"; run "$LOADER"
check "not listed: the bridge, silently" "$out" '^DEVICE bridge native=0' '!native-metal'
echo "* -dispatchtest" > "$T/var/mtl2-native"; run "$LOADER"
check "-name wins over *" "$out" '^DEVICE bridge native=0' '!native-metal'
echo "backboardd dispatchtest" > "$T/var/mtl2-native"; run "$LOADER"
check "listed: mali-metal" "$out" '^DEVICE mali-metal native=1' 'native-metal: mali-metal for this process .* 3 of [0-9]+ calls'
[ ! -e "$MARK" ] || { echo "FAIL: a marker without a refusal"; bad=1; }
run "$LOADER" compute compute buffer
check "a refusal: logged once, the process stays on mali-metal" "$out" '^DEVICE mali-metal native=1' \
	'refused: nmb_compute_pipeline_new: mali-metal: not supported: nmb_compute_pipeline_new' '^CALL buffer refused'
[ "$(grep -c 'refused:' "$out")" = 1 ] || { echo "FAIL: the refusal was logged $(grep -c 'refused:' "$out") times"; bad=1; }
grep -q '^nmb_compute_pipeline_new: mali-metal: not supported' "$MARK" 2>/dev/null || { echo "FAIL: no marker $MARK"; bad=1; }
run "$LOADER" compute
check "the next launch: the bridge, with the marker's reason" "$out" '^DEVICE bridge native=0' \
	'refused on an earlier launch .*nmb_compute_pipeline_new' '!refused: nmb_'
rm -f "$MARK"; FAKE_NO_GPU=1 run "$LOADER"
check "the device refused: the bridge now, marked" "$out" '^DEVICE bridge native=0' 'mali-metal refused the device \(mali-metal: no Panfrost'
grep -q '^nmb_device_open: ' "$MARK" 2>/dev/null || { echo "FAIL: no marker after the device's refusal"; bad=1; }
rm -f "$MARK"; run "$T/elsewhere/libvulkan_panfrost.so"
check "no library beside the loader: the bridge, not marked" "$out" '^DEVICE bridge native=0' 'does not load'
[ ! -e "$MARK" ] || { echo "FAIL: marked for a missing library"; bad=1; }
[ $bad -eq 0 ] || { echo "native-dispatch-test: FAILED"; exit 1; }
echo "native-dispatch-test: $n cases: the switch picks per process at device open, a refusal is logged once and marked, the next launch is metal2vulkan's"
