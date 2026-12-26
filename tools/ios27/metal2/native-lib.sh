# shellcheck shell=sh
# SPDX-License-Identifier: MIT
# Sourced by mk-mmtest.sh (the Galaxy S9's driver) and mk-pvr-metal.sh (the Pixel 10's): the part of a native Metal driver's
# build for the phone that is the same for any GPU. It expects CC, W, O (the objects' folder), NM (native-metal), AIR
# (tools/mesa/air) and MESA_CFLAGS, adds every object it makes to $objs, and with SYNTAX_ONLY=1 only checks.

# compile SRC OBJ FLAGS...: to OBJ, or with SYNTAX_ONLY=1 a syntax check only
compile() {
	src=$1; obj=$2; shift 2
	# shellcheck disable=SC2086
	if [ -n "${SYNTAX_ONLY:-}" ]; then $CC "$@" -fsyntax-only "$src"; else $CC "$@" -c "$src" -o "$obj"; fi
	objs="$objs $obj"
}

# native_front_end GEN FLAGS...: the AIR front end (tools/mesa/air: its meson.build's libair list; the bundle's Mesa build does
# not have it), with Mesa's own warning set rather than -Werror, and the refusing stubs gen-stubs.py wrote to GEN
native_front_end() {
	gen=$1; shift
	# one list of them for every build: meson.build's
	front=$(grep -o "'air_[a-z_]*\.c'" "$AIR/meson.build" | tr -d "'" | sed 's/\.c$//')
	[ -n "$front" ] || { echo "native-lib.sh: no files of the AIR front end in $AIR/meson.build" >&2; return 1; }
	for f in $front; do
		# shellcheck disable=SC2086
		compile "$AIR/$f.c" "$O/$f.o" -std=c11 -O2 -g -Wall -Wno-override-init -Wno-unused-function -Wno-unknown-warning-option "-I$AIR" $MESA_CFLAGS
	done
	compile "$gen/stubs.c" "$O/stubs.o" -std=c11 -O2 -g -Wall -Werror "$@" "-I$NM/include" -Itools/ios27/metal2/bridge "-I$gen"
}

# sign FILE...: ad hoc, for pages of SCION_PAGE_SIZE bytes where that is said (a kernel with 16 KiB pages looks at each whole one)
sign() {
	codesign -f -s - ${SCION_PAGE_SIZE:+--pagesize "$SCION_PAGE_SIZE"} "$@"
}

# native_program NAME OBJECTS LIBRARIES...: $W/stage/NAME, a program with the driver in it, signed likewise
native_program() {
	name=$1; shift
	$CC -o "$W/sym/$name" "$@" -framework IOKit -framework CoreFoundation -lc++ -lz -Wl,-dead_strip
	cp "$W/sym/$name" "$W/stage/$name"
	xcrun strip -x "$W/stage/$name" && sign "$W/stage/$name"
	ls -la "$W/stage/$name"
}

# native_dylib NAME OBJECTS LIBRARIES...: $W/stage/NAME.dylib, ad hoc signed (unstripped in $W/sym)
native_dylib() {
	name=$1; shift
	# Every symbol the frontend dlsyms (gen-native-dispatch.py); native-dispatch-test.sh checks this line against it.
	printf '_mmd_abi\n_mmd_abi_count\n_mm_set_refusal_hook\n_mm_set_log_hook\n_mm_texture_swizzle\n_mm_argument_buffers\n_mm_texture_resource_id\n_mm_sampler_resource_id\n' > "$O/exports"
	# shellcheck disable=SC2086
	$CC -dynamiclib -install_name "@loader_path/$name.dylib" -o "$W/sym/$name.dylib" "$@" \
		-exported_symbols_list "$O/exports" -framework IOKit -framework CoreFoundation -lc++ -lz -Wl,-dead_strip
	cp "$W/sym/$name.dylib" "$W/stage/$name.dylib"
	xcrun strip -x "$W/stage/$name.dylib" && sign "$W/stage/$name.dylib"
	ls -la "$W/stage/$name.dylib"
}
