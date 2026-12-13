#!/bin/bash
# tools/make-kernel.sh [make args]: build the kernel, and judge the result by what failed, not by the exit status.
#
#   tools/make-kernel.sh -j8         what `make kernel` runs
#   tools/make-kernel.sh --judge LOG   judge a log of an earlier build (no build; this is how it is tested)
#
# xnu-build.sh has to be run with -k ("keep going"), and with it the build exits 2 on this configuration
# even though the kernel is linked: the last steps of XNU's own build make the kernel extensions' symbol
# sets (config/*.symbolset) and run check_all_exports, and they fail with "exported name not in import
# list" for names this kernel does not have (DriverKit's IOService methods, Apple silicon's _t8110dart_*):
# the machine configuration for an Android phone leaves those parts out. Nothing here loads a kext. But
# an exit status that is always 2 says nothing, and ignoring it would let a real compile or link error
# pass. So this accepts exactly the failures that belong to those symbol-set steps, and any other make
# target that fails (a compile, a link) fails the build. Then the kernel file must exist.
cd "$(dirname "$0")/.." || exit 1
# the kernel tree and machine configuration are the OS profile's (profiles/*.conf, docs/two-bases.md)
SRC=$(OS_PROFILE_QUIET=1 python3 tools/os-profile.py get src 2>/dev/null || echo xnu-src/xnu-8796.121.2)
# A profile with `builder dxb-ios` (ios-27: the Galaxy S9 on xnu-12377, an iOS-target XNU) is not built by xnu-build.sh but by
# darwin-xnu-build, in build/dxb-12377, with the Kernel Debug Kit and Xcode you bring: tools/ios27/build-xnu-ios.sh. Everything below
# that is the same for it: the log is judged the same way and the kernel ends up as ./hakios-kernel.
BUILDER=$(OS_PROFILE_QUIET=1 python3 tools/os-profile.py get builder 2>/dev/null || true)
if [ "$BUILDER" = dxb-ios ]; then
	SRC=build/dxb-12377/xnu
	KERNEL=${KERNEL:-$(tools/ios27/build-xnu-ios.sh --kernel-path)}
fi
MACHINE=${MACHINE:-$(OS_PROFILE_QUIET=1 python3 tools/os-profile.py get machine 2>/dev/null || echo BCM2837)}
export MACHINE
KERNEL=${KERNEL:-$SRC/BUILD/obj/DEVELOPMENT_ARM64_$MACHINE/mach.development.$(echo "$MACHINE" | tr '[:upper:]' '[:lower:]')}

# the make targets that failed, less the ones that are the symbol-set steps and the targets that only
# stand above them (config_all and the recursion into config/, and the top-level `all`). GNU make 4 names the makefile's line
# in a failed target ([Makefile:12: all]); macOS's make 3.81 does not ([all]).
unexpected_failures() {
	grep -E '^make(\[[0-9]+\])?: \*\*\* ' "$1" |
		grep -vE '\.symbolset\]|check_all_exports|config_all|_recurse_into_config|\[(Makefile:[0-9]+: )?all\] Error'
}

judge() { # judge LOG: 0 if the kernel is built and only the symbol-set steps failed
	local bad
	bad=$(unexpected_failures "$1")
	if [ -n "$bad" ]; then
		echo "make-kernel: a build step failed that is not one of the kext symbol-set checks:"
		echo "$bad" | cut -c1-200
		return 1
	fi
	[ -f "$KERNEL" ] || { echo "make-kernel: no kernel was produced: $KERNEL"; return 1; }
	return 0
}

if [ "$1" = --judge ]; then
	judge "$2" && echo "make-kernel: the log shows a built kernel; only the kext symbol-set checks failed"
	exit
fi

# what was edited in drivers/ goes into the kernel tree first (only what is newer than the tree's copy), and then the
# drivers the .config builds (CONFIG_HAKIOS_*; every driver when there is no .config): docs/drivers-config.md
python3 tools/os-profile.py require || exit 1
# (on a base whose series has the place for them: xnu/apply-series.sh; not in darwin-xnu-build's tree, which the fork and its
# fork_copy lines make whole)
if [ "$BUILDER" != dxb-ios ] && [ -d "$SRC" ] && grep -qF "# HakiOS drivers: made by tools/hakios-config.py kernel" "$SRC/bsd/conf/files"; then
	xnu/sync-drivers.sh "$SRC" || exit 1
	python3 tools/hakios-config.py kernel --tree "$SRC" || exit 1
	python3 xnu/patches/display-handoff/apply.py "$SRC" || exit 1
fi
if [ "$BUILDER" != dxb-ios ] && [ -f "$SRC/bsd/vfs/vfs_subr.c" ]; then
	python3 tools/trace-vfs-switch-root.py "$SRC" || exit 1
	python3 tools/trace-vfs-cache.py "$SRC" || exit 1
fi
export XNU_SRC=${XNU_SRC:-$PWD/$SRC}
log=${KERNEL_LOG:-xnu-build.log}
if [ "$BUILDER" = dxb-ios ]; then
	# darwin-xnu-build's make is verbose (some 40,000 lines): all of it is in the log, and the terminal gets its steps, its
	# errors and a sign of life
	# (no kernel of an earlier run stands in for this one if the builder fails before it gets to link: a missing Xcode, say)
	rm -f "$KERNEL"
	tools/ios27/build-xnu-ios.sh "$@" 2>&1 | tee "$log" | awk -v logfile="$log" '
		/⇒|\[info\]|\[error\]| error:|\*\*\* |^build-xnu-ios|^firehose-ios|^fork:|^apply-series|Build Done/ { print; fflush() }
		NR % 4000 == 0 { printf "make-kernel: %d lines of %s\n", NR, logfile; fflush() }'
	status=${PIPESTATUS[0]}
else
	./xnu-build.sh -k "$@" 2>&1 | tee "$log"
	status=${PIPESTATUS[0]}
fi
# The kernel's name is HakiOS's: XNU's build calls its output mach.<config>.<machine>, and the copy every tool takes
# (xl, make phone, make qemu-open, tools/update-prebuilt.sh) is ./hakios-kernel
named() { cp -p "$KERNEL" hakios-kernel && echo "make-kernel: built: hakios-kernel ($KERNEL)"; }
if [ "$status" -eq 0 ]; then
	named
	exit 0
fi
if judge "$log"; then
	named
	echo "make-kernel: (exit status $status is the kext symbol-set checks failing, as they do on this configuration; see $0)"
	exit 0
fi
exit 1
