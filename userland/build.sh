Warning: truncated output (original token count: 24835)
Total output lines: 1384

#!/bin/bash
# Build the user-space side of the bring-up.
#
#   hello            one raw-syscall program; as a RAM disk on its own it boots through mockfs
#   root.apfs        the small image: our init and test programs, etc/rc, and the launchd jobs
#                    (LaunchDaemons/), an APFS container (../tools/apfs/mkapfs.py). It travels in
#                    the payload next to the kernel (the second RAM disk, /dev/md1) and is mounted
#                    on /redwood. Rebuilt every time.
#                      ALONE=1      the small image is the whole root, with no system image beside it (the Galaxy
#                                   S9's BOOT image, which has room for nothing more): init is its /sbin/launchd,
#                                   /redwood points back at the image itself, and etc/rc is rc.alone unless RC= says
#                                   otherwise -- init's checks, then a wait while the kernel's drivers log.
#                                   With RC=rc.launchd and boot-arg system_apfs=ufs_NAME, init makes the system
#                                   image on that partition the root and the boot goes on as a RAM boot's
#                      VK_DIR=DIR   with the Vulkan library of the guest (gfxstream's Vulkan over /dev/vgpu3d,
#                                   tools/gfxstream/VULKAN.md) and its test, built by tools/gfxstream/mk-vk.sh ios
#                                   (which needs Xcode's clang): DIR/libhakios.vk.dylib into lib/, DIR/vk_test
#                                   into bin/ (rc.jobs runs it once; without it that line just says "not found")
#                      PANVK_DIR=DIR with PanVK, Mesa's Vulkan driver for the Mali (the S9's G72), and its test, built by
#                                   tools/mk-panvk.sh (DIR is xnu-deps/build/panvk/out): DIR/libvulkan_panfrost.dylib into
#                                   lib/, DIR/vk_smoke into bin/. Nothing uses the driver but vk_smoke
#                                   (RC_JOBS=rc.jobs.vksmoke) and, with METAL=vk METAL_ICD=/redwood/lib/libvulkan_panfrost.dylib,
#                                   the Metal plug-in behind boot-arg metal=N. PanVK refuses the G72 unless the program sets
#                                   PAN_I_WANT_A_BROKEN_VULKAN_DRIVER=1 (vk_smoke --mali-v6). docs/metal.md.
#                      RC=<file>    etc/rc: rc.launchd (default) hands process 1 to the Darwin launchd
#                                   after init's checks; rc.darwin runs a few Darwin programs and halts
#                      JOBS="..."   labels of the stock Darwin launchd jobs to load (default: DARWIN_JOBS)
#                      REST=1       ... and the rest of them, started only when asked for (see mkjobs.py)
#                      WIFID=0      without wifid, Darwin's Wi-Fi daemon, which is in by default (see below)
#                      OSLOG="..."  labels of the jobs whose os_log output goes to the console ("all": every
#                                   one of JOBS; default: only the window server, which says little)
#                      INJECT="..." the programs started with a library of ours, "LIBRARY NAME..." per line
#                                   (default: src/inject.c in backboardd, src/inject_sb.c in SpringBoard,
#                                   src/inject_media.c in mediaserverd);
#                                   init hands the list to the kernel (etc/inject.conf -> sysctl kern.exec_inject)
#                      BT=0         without Bluetooth, which is in by default (BT=1, the same as leaving it unset):
#                                   Bluetooth on the Galaxy S9 and S9+ (kernel bt=7, drivers/bluetooth/bcm4361/hakios.bcm4361_bt.c):
#                                   the jobs com.apple.bluetoothd (its transport BT_HCI_TRANSPORT=H4:POSIX:
#                                   com.apple.uart.bluetooth,4000000 -- the kernel's control at the chip's rate; give
#                                   BT_HCI_TRANSPORT= for another) and com.apple.BlueTool; BlueTool started with
#                                   lib/libhakios.bluetool.dylib (src/inject_bluetool.c), which has it run this
#                                   phone's own scripts, etc/bluetool/ (bluetool/ here), instead of Apple's firmware
#                                   loading; bluetoothd started with lib/libhakios.bluetoothd.dylib
#                                   (src/inject_bluetoothd.c: its iAP PTY non-blocking, so that an accessory offering
#                                   iAP does not stop its stack). Headphones (A2DP, HFP): the audio server's own Bluetooth
#                                   plug-in, BTAudioHALPlugin.driver, from your IPSW (sysimage/unpack.sh, sysimage/bt-hal/),
#                                   in lib/ and hal/, bound by init over the system image's plug-in directory.
#                                   devices/starlte/BLUETOOTH.md, "iOS"
#                      JB_KEPT_ONLY=1 a prefix in the system image (tools/mk-jb.sh) only for a kept /private/var: copied
#                                   there once (src/jb_seed.c), with no icon and nothing in memory before that or
#                                   without one. The installer's.
#                      EXTRA="..."  more programs for /redwood/bin (files on this machine): one-off
#                                   diagnostics, which a file given as RC_JOBS can then run
#                      EXTRA_SHARE="..." directories on this machine to copy whole into /redwood/share,
#                                   each under its own name: the data a one-off diagnostic reads, when it
#                                   needs more than a program (tools/air/intrincheck.py --emit writes such
#                                   a directory). This goes into the boot volume, which every recipe
#                                   carries and which the flash recipe puts in RAM, so its size is paid
#                                   for at every boot -- a few megabytes, not more
#                      FILEVOL_EXTENTS=FILE
#                                   a generated tools/filevol-extents.py manifest to include verbatim as
#                                   /redwood/share/system-extents.json in the RAM APFS image (the kernel
#                                   reads this from md1 before root mount; userdata stays unmounted)
#                      WEBCLIPS=1   web apps on the home screen from the first boot (off by default): the clips of
#                                   webclips/manifest.json -- Wikipedia, Mastodon, Element, OpenStreetMap ... -- as the
#                                   directories Safari's "Add to Home Screen" makes, in mobile/Library/WebClips of
#                                   the data volume (tools/mk-webclips.py draws their icons: ours, not the sites' logos).
#                                   WEBCLIPS_FULLSCREEN=1: open them as stand-alone web apps, not in Safari (untried)
#                      SEED=<file>  a seed of the data volume, as share/var.seed: /private/var as an earlier
#                                   boot left it (tools/var-seed.py takes it out of a store's disk image), which
#                                   init unpacks over the template with boot-arg var_seed=1 (src/var_store.c).
#                                   It travels in this image, so its size is paid in RAM at every boot
#                      RC_JOBS=<file> what the job com.hakios.demo runs: rc.jobs (default), or
#                                   rc.jobs.unlock, which also swipes the lock screen away (for the phone,
#                                   where nothing else can touch the screen yet).
#                                   A job list cannot assume a shell. Darwin 16.5's own root has none at all
#                                   -- /bin is df and ps, and nothing else -- so a line beginning /bin/sh
#                                   fails with "No such file or directory" and status 127 on a flash-root
#                                   boot. The /var/jb/bin/sh that rc.jobs.jb and rc.jobs.sileo run is the
#                                   package manager's prefix, which only a JB=1 image carries. And init
#                                   runs these lines itself (src/init.c, run_command): words split on
#                                   blanks, no quoting, no variable assignment, no redirection beyond a
#                                   trailing ">> FILE" and "&". So a program that needs a value passed to
#                                   it needs an option for it, not an environment variable -- which is why
#                                   air_run grew --buffer.
#                      GL=1         with an OpenGL ES implementation for the window server: Mesa
#                                   (tools/mk-mesa.sh fetches and builds it) behind src/eagl.c, as
#                                   lib/libOSMesa.8.dylib (16 MB, freedreno and panfrost) and
#                                   lib/libhakios.gl.dylib. Where the kernel has started the phone's GPU,
#                                   CoreAnimation then draws with its OpenGL ES renderer, by that GPU
#                                   (boot-arg gpu=1); anywhere else -- QEMU, no boot-arg, no firmware in
#                                   ../fw-gpu -- the library is not even loaded and nothing changes
#                                   (src/inject.c, opengl_es()). The Galaxy S9's Mali counts as well: its
#                                   service, HakiosMali, is there once the kernel's mali=9 has brought it up.
#                                   NO_AIR=1 beside it: without the AIR compiler library (Metal shaders on
#                                   the Adreno, docs/air.md), which the S9 does not use.
#                                   GL=gfx: the library draws with the HOST's GPU instead: gfxstream over
#                                   virtio-gpu (src/gfx, /dev/vgpu3d; AVF on the Pixel: the PowerVR), as
#                                   lib/libhakios.gl.dylib (no Mesa), plus bin/gfx_test. Boot-arg gl=1 loads
#                                   it into the window server.
#                                   GL=test: only the library and bin/gl_test (a triangle, src/gl_test.c;
#                                   RC_JOBS=rc.jobs.gltest runs it); the window server stays as it is.
#                      METAL=vk     the Metal plug-in (lib/HakiosMetal.bundle) is Metal on Vulkan instead of src/HakiosMetal.m:
#                                   AdrenoMetal's frontend (src/metalvk/) over lib/libmetal2vulkan.dylib, metal2vulkan's runtime
#                                   (tools/metal/mk-metal2vulkan.sh ios builds it; 18 MB), on the Vulkan driver at
#                                   /redwood/lib/libhakios.vk.dylib (gfxstream's, on the Pixel) or the one METAL_ICD=PATH names
#                                   (lib/HakiosMetal.icd). Plus bin/m2v_test and share/m2v_test.metallib: the same checks as on a
#                                   Mac, on the guest's driver (RC_JOBS=rc.jobs.metalvk). Still behind boot-arg metal=N like the
#                                   other plug-in; with no driver at that path there is simply no device. docs/metal-plan.md.
#                                   The bundle's executable links none of it: HakiosMetal.bundle/HakiosMetalVK.dylib (the
#                                   frontend) and through it the runtime and the driver are loaded at the device's first use.
#                                   Also bin/metal_tri, share/metal_tri.metallib and MetalTri.app (a triangle through the Metal
#                                   API, src/metalvk/metal_tri.m) and bin/metal_libcheck (a library's functions through
#                                   pipelines), which open the plug-in themselves, shown the device by
#                                   lib/HakiosMetal.clients: no boot-arg needed. M2V_DIR=DIR takes a libmetal2vulkan.dylib
#                                   already built (mk-metal2vulkan.sh ios, which also runs on Linux). On the S9:
#                                   PANVK_DIR=... METAL=vk METAL_ICD=/redwood/lib/libvulkan_panfrost.dylib (docs/metal.md).
#                      TURNIP=1     with Turnip, Mesa's Vulkan driver for the Adreno (tools/mk-turnip.sh), as
#                                   lib/libvulkan_freedreno.dylib (11 MB), and bin/vk_turnip_test, which runs it once round
#                                   (src/vk_turnip_test.c; RC_JOBS=rc.jobs.vkturnip): the first piece of a Metal on Vulkan
#                      M2V=1        (with TURNIP=1) and UniXNU's Metal on Vulkan (tools/mk-m2v.sh: AdrenoMetal's
#                                   frontend over metal2vulkan), in bin/m2v_test, which opens it as a Metal device
#                                   and draws (src/m2v_test.m; RC_JOBS=rc.jobs.m2vtest)
#                      ADSP=1       with the audio DSP's firmware from ../fw-audio in fw/ (20 MB; for the
#                                   kernel's adsp_step=N, drivers/audio/hakios.adsp.c, which runs before the root is
#                                   mounted). Not beside GL=1: the two do not fit the 64 MB the loader takes with
#                                   the kernel. adsp=1 needs none of it: the system image has the firmware in /fw.
#                      MODEM=1      stage checked local MPSS firmware from ../fw-modem in system.apfs /fw.
#                      DEVICE=NAME  with the firmware of a device's own repository, devices/NAME/firmware/
#                                   (every file but its READMEs and SHA256SUMS), in fw/: DEVICE=starlte for the Galaxy S9's
#                                   audio, Wi-Fi, Bluetooth and sensor hub (ABOX's calliope images, DSM ...), DEVICE=star2lte
#                                   for the S9+'s (the same files but its own speaker tuning and ABOX ext images). The vendor's
#                                   files are not in the repository, only their sums: devices/NAME/tools/fetch-firmware.sh
#                                   makes them complete first (FIRMWARE_FROM=DIR: from a directory of your own, else the
#                                   public sources it pins; devices/starlte/firmware/audio/README.md).
#                                   Default: the device the kernel is configured for, CONFIG_DEVICE of ../.config, when
#                                   its repository has firmware sums: so an S9 image always carries its firmware and its
#                                   drivers never need the phone's VENDOR partition; DEVICE=none: without.
#                                   This does not start the modem; the XNU MPSS driver is still required.
#   system.apfs      the system image, the root filesystem (the resident RAM disk, /dev/md0), an
#                    APFS container: the part of Darwin userland 16.5 chosen by ../sysimage/select-system.py at
#                    its real paths, the dyld shared cache, and src/stage0.c as /sbin/launchd (the
#                    real one is /sbin/launchd.darwin). 2.5 GB; upload once per loader session with
#                    `xl ramdisk userland/system.apfs`. Rebuilt when missing, when its inputs
#                    (stage0, the manifest, the cryptex files) are newer, or with SYSTEM=1 (after
#                    changing the recipe below).
#   flashboot.apfs   FLASHBOOT=1: the RAM part of a boot whose root is the Darwin volume on the phone's
#                    flash (see below); with CRYPTEXES=flash the boot volume alone, the cryptexes being
#                    on the flash. FLASHBOOT=1 also decides what goes into root.apfs: the job list is
#                    then made for the whole Darwin volume (mkjobs.py --root-volume), so it holds daemons
#                    -- fairplayd, identityservicesd, passd ... -- that the system image has not got.
#                    That root.apfs is for a flash boot; a RAM boot wants one built without FLASHBOOT=1,
#                    or launchd will fail to start those few when something asks for them.
#
#   PREBUILT=1       do not compile anything: take our programs from ../prebuilt/userland (this is also
#                    what happens when the cross toolchain is not set up, see ../xnu-deps/setup.sh);
#                    the images are then made of them and of the Darwin files alone (python3)
#   CHECK=1          check every image (every container) as it is made: apfsck has to find it clean and
#                    the kernel's apfs_lib has to read every volume back as the directory it was made of
#                    (../tools/apfs/check-image.sh; the system image takes a few minutes more)
set -e
# a copy of a tree that shares its files' data: hard links (Linux), clones of the files (macOS's APFS, whose cp has no -l)
linkcopy() { if [ "$(uname)" = Darwin ]; then cp -cRp "$1" "$2"; else cp -al "$1" "$2"; fi; }
cd "$(dirname "$(readlink -f "$0")")"
source ../xnu-env.sh

CC="xnu-clang -arch arm64 -Os -static -nostdlib -ffreestanding -fno-stack-protector -fno-builtin -Wall -Wextra"
LD="-Wl,-e,_start -Wl,-pagezero_size,0x100000000"
DYN="xnu-clang -arch arm64 -isysroot ${THEOS:-$HOME/theos}/sdks/iPhoneOS16.5.sdk -O1"
DARWIN=../sysimage
CACHE=$DARWIN/20F66__iPhone10,3_6
# sysimage/rootfs and sysimage/cryptex must be this copy's own directories of hard links, the way
# tools/new-workspace.sh makes them. A symlink to another copy's tree makes sysroot a symlink too, because
# cp -a does not follow one, and then every rm -rf and mv below edits the shared extraction in place. That
# happened on 19 October 2026: 491 LaunchDaemons, NanoLaunchDaemons, LaunchAngels, xpc/launchd.plist and
# private/var went out of the main copy's tree, and only the hard links in the other copies still held them.
for d in rootfs cryptex cryptex-app; do
	[ -L $DARWIN/$d ] || continue
	echo "build.sh: sysimage/$d is a symlink to $(readlink $DARWIN/$d)" >&2
	echo "build.sh: it has to be a directory of this copy's own: rm it and cp -al the original over," >&2
	echo "build.sh: as tools/new-workspace.sh does. Building against a link damages the shared tree." >&2
	exit 1
done
# The stock Darwin jobs given to launchd, roughly in the order they were brought up.
DARWIN_JOBS=${JOBS-"
	com.apple.notifyd com.apple.cfprefsd.xpc.daemon com.apple.cfprefsd.xpc.daemon.system com.apple.logd
	com.apple.syslogd com.apple.distnoted.xpc.daemon com.apple.diagnosticd com.apple.fseventsd
	com.apple.containermanagerd com.apple.containermanagerd.system com.apple.runningboardd
	com.apple.backboardd com.apple.mobile.usermanagerd com.apple.mobilegestalt.xpc com.apple.lsd
	com.apple.powerd com.apple.analyticsd com.apple.logd_helper
	com.apple.iconservices.iconservicesagent com.apple.pluginkit.pkd
	com.apple.SpringBoard com.apple.chronod
"}
# com.apple.chronod is WidgetKit's host: it asks every widget extension for its timeline and hands
# SpringBoard the rendered views. Without the job SpringBoard asked launchd for it every second
# ("Could not find job with label com.apple.chronod", failed lookups of com.apple.chronoservices) and
# the home screen's Weather and Calendar widgets stayed blank white boxes. It used to abort in
# RenderBox for want of that framework's default.metallib; the system image carries the small
# shader libraries now (sysimage/select-system.py), and on QEMU's AVF layout (23 October 2026) it ran
# without a crash, started the extensions on demand and both widgets showed their content
# (Calendar the day, Weather "No weather data", there being no network and no location).
# Darwin's own Wi-Fi daemon, for Settings to have a Wi-Fi to show: the kernel answers it in
# drivers/wifi/hakios.apple80211.c. With the radio (wifi=1) Settings then shows Wi-Fi on, the network joined and the
# networks the radio hears. NOT FINISHED: a network cannot be joined from Settings yet.
# It is in by default now, because it costs nothing where the…14835 tokens truncated… is for is above.
fwhave= fwnone=
for d in gpu wifi haptic camera audio; do
	if [ -d ../fw-$d ]; then fwhave="$fwhave $d"; else fwnone="$fwnone $d"; fi
done
echo "build.sh: fw/: $(ls -1 root/fw 2>/dev/null | wc -l) files from ../fw-*:${fwhave:- none present}${fwnone:+, absent:$fwnone}"
# The images are what somebody would be handed to run this on a second phone, and two of the things
# build.sh puts in them are secrets: the Wi-Fi network's name and passphrase, and the host's own
# private key for ssh. Both are one small file inside 2.5 GB, and nobody would notice either leave.
secrets=
[ -f root/fw/network ] && secrets="$secrets fw/network (the name and passphrase of your Wi-Fi)"
[ -f root/var/root/.ssh/ssh_host_ed25519_key ] &&
	secrets="$secrets /var/root/.ssh/ssh_host_ed25519_key (a private key)"
if [ -n "$secrets" ]; then
	echo "build.sh: this image carries:$secrets"
	echo "build.sh: do not pass it on as it is; SHARE=1 builds the same image without them."
fi
# When the Darwin volume on the phone's flash is to become the root (boot-arg root_apfs=ufs_darwin,
# with flashboot.apfs resident; src/init.c, flash_root): an empty directory to hide Darwin's
# NanoLaunchDaemons and LaunchAngels with,
# xpc without launchd.plist (launchd would read that list of all of Darwin's jobs instead of
# LaunchDaemons) and the audio server's plug-in directory with only our device in it.
mkdir -p root/empty root/xpc root/hal
for f in extensions.plist extensions.plist.sig; do
	[ -f $DARWIN/rootfs/System/Library/xpc/$f ] && cp $DARWIN/rootfs/System/Library/xpc/$f root/xpc/
done
[ -d root/lib/HakiosAudio.driver ] && ln -s /redwood/lib/HakiosAudio.driver root/hal/HakiosAudio.driver
# BT=1: the audio server's Bluetooth plug-in, from the user's own IPSW (sysimage/unpack.sh). Without it bluetoothd's A2DP and
# HFP devices have no client ("[Server.Audio] Error, unable to sendMsg due to no available xpc client connections"), Control
# Center lists no headphones and nothing is played. init (audio_plugins) binds root/hal over the system image's directory
# when that has our device only.
if [ -n "$BT" ]; then
	BTHAL=$DARWIN/bt-hal/System/Library/Audio/Plug-Ins/HAL/BTAudioHALPlugin.driver
	if [ -f $BTHAL/BTAudioHALPlugin ]; then
		cp -R $BTHAL root/lib/BTAudioHALPlugin.driver
		ln -s /redwood/lib/BTAudioHALPlugin.driver root/hal/BTAudioHALPlugin.driver
		echo "build.sh: BT=1: BTAudioHALPlugin.driver in the small image (A2DP and HFP audio)"
	else
		echo "build.sh: BT=1: $BTHAL is missing (sysimage/unpack.sh): no Bluetooth audio"
	fi
fi
# Programs and libraries of more than 4 MB (Turnip, UniXNU's Metal on Vulkan: TURNIP=1, M2V=1) live in the system
# image, in /usr/local/redwood, with a link in their place here: the small image is loaded with the kernel, in the
# 64 MB the loader takes for both (with them it grew from 6.6 to 26 MB).
rm -rf big
for f in $(cd root && find lib bin -type f -size +4M 2>/dev/null); do
	mkdir -p big/$(dirname $f)
	mv root/$f big/$f
	ln -s /usr/local/redwood/$f root/$f
	echo "build.sh: $f ($(stat -c %s big/$f) bytes) in the system image, /usr/local/redwood/$f"
done
[ -d big ] && SYSTEM=1          # (the links point into it: it is made again with them)
# the image: zlib where it saves room (a small file whole in its attribute, as Apple keeps them); fw/
# as it is, which the kernel's drivers use where it lies in memory (drivers/storage/hakios.image.c)
if [ -n "$FILEVOL_EXTENTS" ]; then
	[ -f "$FILEVOL_EXTENTS" ] || { echo "build.sh: FILEVOL_EXTENTS: $FILEVOL_EXTENTS is not a file" >&2; exit 1; }
	mkdir -p root/share
	cp "$FILEVOL_EXTENTS" root/share/system-extents.json
	echo "build.sh: file-volume extent manifest embedded in root.apfs (md1:/redwood/share/system-extents.json)"
fi
python3 ../tools/apfs/mkapfs.py -z --plain fw -o root.apfs redwood=root | tail -1
[ -z "$CHECK" ] || ../tools/apfs/check-image.sh root.apfs redwood=root

# --- the RAM part of a boot off the flash: FLASHBOOT=1 -> flashboot.apfs --------------------------------
# With the Darwin volume on the phone's flash as the root, all that has to come from RAM is what is not
# on it -- the two cryptexes, OS with the dyld shared cache and App -- and what starts the boot: three
# APFS containers back to back in the one resident image. The first, the boot volume, is the root the
# kernel starts from (rd=md0): stage0 as /sbin/launchd mounts the small image on /redwood and runs its
# init, which with boot-arg root_apfs=DEV mounts the volume on /flash, makes it the root and moves the
# boot volume to the volume's /private/preboot, then mounts the second container -- the OS cryptex -- on
# the boot volume's empty Cryptexes/OS and the third -- Apple's App cryptex as it is -- on Cryptexes/App:
# /private/preboot/Cryptexes/OS and App, where the volume's own /System/Cryptexes/OS and App point and
# where Darwin grafts the cryptexes (src/init.c, flash_root; the kernel's apfs takes "/dev/md0,c=1" and
# "c=2", and bsd/vm/vm_unix.c takes a shared cache from Cryptexes/OS). CRYPTEX_IMAGE=FILE:
# Apple's own image of the cryptex as it is instead of this one remade (2.6 GB against 1 GB: too much
# for the phone's memory beside Darwin, not for QEMU's). Upload it with `xl ramdisk userland/flashboot.apfs`.
# CRYPTEXES=flash: the boot volume alone (20 MB) -- the cryptexes are Apple's images as they are on the
# flash, in darwin right after the Darwin volume (../tools/darwin-write.py put them there), and init mounts
# them from there, the same containers 1 and 2 of the root's own device.
if [ -n "$FLASHBOOT" ] && [ -f $CACHE/dyld_shared_cache_arm64 ]; then
	rm -rf flashboot flashboot.os
	mkdir -p flashboot/sbin flashboot/redwood flashboot/dev flashboot/flash flashboot/Cryptexes/OS flashboot/Cryptexes/App
	cp obj/stage0 flashboot/sbin/launchd
	# the OS cryptex, and the shared cache in it, only where this image will carry it:
	# with CRYPTEXES=flash the cryptexes are read from the phone's flash and this tree is
	# built and thrown away unused. The guard ends with the cache: everything after it goes
	# into the boot volume, which every recipe carries, flash cryptexes included
	if [ "$CRYPTEXES" != flash ]; then
		if [ -d $DARWIN/cryptex ]; then linkcopy $DARWIN/cryptex flashboot.os; else mkdir -p flashboot.os; fi
		D=flashboot.os/System/Library/Caches/com.apple.dyld
		mkdir -p $D
		for f in $CACHE/dyld_shared_cache_arm64*; do
			case "$f" in *.symbols) continue ;; esac
			# -f: a cryptex fetched with the cache already in it would otherwise stop the build
			ln -f "$f" $D/
		done
	fi
	# the audio DSP's firmware and the speaker amplifiers' configuration, as in the system image's /fw: the kernel
	# reads the firmware as soon as there is a root (this image, adsp=1), the configuration maybe later -- by then
	# from the Darwin volume's /fw, which src/init.c (flash_root) binds to this
	if [ -f ../fw-audio/adsp.mdt ]; then
		mkdir -p flashboot/fw
		cp ../fw-audio/adsp.mdt ../fw-audio/adsp.b0[2-9] ../fw-audio/adsp.b[1-9][0-9] flashboot/fw/
	fi
	if [ -f ../fw-audio/aw882xx_acf.bin ]; then
		mkdir -p flashboot/fw
		cp ../fw-audio/aw882xx_acf.bin flashboot/fw/
	fi
	# the package manager's prefix, when tools/mk-jb.sh has fetched one: /jb of the boot volume, which is
	# /private/preboot/jb once the Darwin volume is the root -- the volume where a rootless jailbreak keeps its
	# Procursus on an iPhone as well; init grafts it onto /var/jb (src/init.c, mount_writable)
	if [ -d ../jb/root/var/jb ]; then
		cp -a ../jb/root/var/jb flashboot/jb
		mkdir -p flashboot/jb-rw        # where init mounts the prefix's writable copy (src/init.c)
		# and what Sileo runs from /bin, for init to put over the Darwin volume's /bin (see the system image below)
		mkdir -p flashboot/jb-bin
		for c in $SILEO_BIN; do
			ln -s /var/jb/usr/bin/$c flashboot/jb-bin/$c
		done
		echo "  the package manager's prefix: $(du -sh flashboot/jb | cut -f1) as /jb of the boot volume"
	fi
	python3 ../tools/apfs/mkapfs.py -z --plain fw -o flashboot.boot.apfs Boot=flashboot | tail -1
	[ -z "$CHECK" ] || ../tools/apfs/check-image.sh flashboot.boot.apfs Boot=flashboot
	# the third container: Apple's App cryptex as it is (10 MB; unpack.sh), for the boot volume's Cryptexes/App
	APP=""
	[ -f $DARWIN/cryptex-app.dmg ] && APP=$DARWIN/cryptex-app.dmg
	if [ "$CRYPTEXES" = flash ]; then
		mv flashboot.boot.apfs flashboot.apfs
	elif [ -n "$CRYPTEX_IMAGE" ]; then
		cat flashboot.boot.apfs "$CRYPTEX_IMAGE" $APP > flashboot.apfs
	else
		python3 ../tools/apfs/mkapfs.py -z -o flashboot.os.apfs OS=flashboot.os | tail -1
		[ -z "$CHECK" ] || ../tools/apfs/check-image.sh flashboot.os.apfs OS=flashboot.os
		cat flashboot.boot.apfs flashboot.os.apfs $APP > flashboot.apfs
		rm -f flashboot.os.apfs
	fi
	rm -rf flashboot flashboot.os flashboot.boot.apfs
	echo "flashboot.apfs: $(( $(wc -c < flashboot.apfs) / 1048576 )) MB"
fi

# --- the system image -----------------------------------------------------------------------------
if [ -f $DARWIN/system.manifest ] && [ -f $CACHE/dyld_shared_cache_arm64 ] &&
	{ [ ! -f system.apfs ] || [ obj/stage0 -nt system.apfs ] || [ $DARWIN/system.manifest -nt system.apfs ] ||
	  [ $DARWIN/cryptex -nt system.apfs ] || [ $DARWIN/cryptex-app -nt system.apfs ] || [ ../jb/.stamp -nt system.apfs ] || [ -n "$SYSTEM" ]; }; then
	# what sysimage/select-system.py has chosen since sysimage/rootfs was extracted is not in it, and would not be
	# in the image either (so it was once with the audio plug-ins and the system's sounds: Darwin found no
	# speaker and played nothing, though our device was there and the kernel's side worked)
	if [ -f $DARWIN/.done-rootfs ] && [ $DARWIN/select-system.py -nt $DARWIN/.done-rootfs ]; then
		echo "build.sh: sysimage/select-system.py has changed since sysimage/rootfs was extracted: run KEEP=1 sysimage/unpack.sh" >&2
		exit 1
	fi
	rm -rf sysroot
	linkcopy $DARWIN/rootfs sysroot                   # hard links or clones: no copies of the 0.5 GB
	# launchd must load our choice of jobs, not all 500 that Darwin has
	rm -rf sysroot/System/Library/LaunchDaemons sysroot/System/Library/NanoLaunchDaemons \
		sysroot/System/Library/LaunchAngels sysroot/System/Library/xpc/launchd.plist
	ln -s /redwood/LaunchDaemons sysroot/System/Library/LaunchDaemons
	mkdir -p sysroot/redwood sysroot/sbin
	# where the kernel mounts the Darwin root container off the phone's flash (boot-arg apfs_volume=):
	# Darwin has no /System/Volumes, and nothing can make a directory in this image once it is built
	mkdir -p sysroot/System/Volumes/Darwin
	# which system image this is: on a kept /private/var, init has lsd build its database again when it changes
	# (src/init.c, forget_launchservices_on_new_image: every image is 20F66, so LaunchServices never sees one change)
	cat /proc/sys/kernel/random/uuid > sysroot/.scion-system-stamp
	# the applications Darwin installs on its first boot are system applications here (see select-system.py)
	if [ -d sysroot/private/var/staged_system_apps ]; then
		mv sysroot/private/var/staged_system_apps/* sysroot/Applications/
		rm -rf sysroot/private/var
	fi
	mv sysroot/sbin/launchd sysroot/sbin/launchd.darwin
	cp obj/stage0 sysroot/sbin/launchd
	# the applications' frame rate: on a phone CoreAnimation holds every process to 60 frames a second unless its
	# bundle says CADisableMinimumFrameDurationOnPhone, which no application of an iPhone X's system does; the panel
	# here runs at 120 (IOMFBDisplayRefresh, MiniIOMobileFramebuffer.cpp). New files, not edits: sysroot's are links
	python3 mkhighrate.py sysroot
	# the audio DSP's firmware, the phone's own from ../fw-audio (never in the repository), where the kernel reads
	# it once the root is mounted (drivers/audio/hakios.adsp.c, adsp=1): 20 MB that do not fit beside GL=1 in the small image
	if [ -f ../fw-audio/adsp.mdt ]; then
		mkdir -p sysroot/fw
		cp ../fw-audio/adsp.mdt ../fw-audio/adsp.b0[2-9] ../fw-audio/adsp.b[1-9][0-9] sysroot/fw/
	fi
	# MPSS firmware is much too large for the small boot image. Keep it in the system APFS,
	# only when explicitly requested, after checking every loadable segment against this DTB.
	# This stages the files; a separate XNU MPSS driver is still required to start the modem.
	if [ -n "$MODEM" ]; then
		[ -f ../fw-modem/modem.mdt ] || { echo "build.sh: MODEM=1 needs ../fw-modem/modem.mdt" >&2; exit 1; }
		../devices/redwood/tools/modem_firmware.py --dtb ../devices/redwood/prebuilt/device-tree.dtb --firmware-dir ../fw-modem \
			--node /soc/qcom,mss@4080000 >/dev/null
		mkdir -p sysroot/fw
		cp ../fw-modem/modem.mdt ../fw-modem/modem.b[0-9][0-9] sysroot/fw/
		# ... and the firmware partition's image/ (its mcfg configurations and the registry's *.jsn, pulled from
		# the phone's /vendor/firmware_mnt/image into ../fw-modem/image), which the modem reads over TFTP (hakios.mpss.c)
		if [ -d ../fw-modem/image ]; then
			rm -rf sysroot/fw/image && cp -R ../fw-modem/image sysroot/fw/image
		fi
	fi
	# ... and the speaker amplifiers' configuration, the phone's /vendor/etc/aw882xx_acf.bin (drivers/audio/hakios.speaker.c,
	# for sound=3): Android's own register values, which are not in the repository either
	if [ -f ../fw-audio/aw882xx_acf.bin ]; then
		mkdir -p sysroot/fw
		cp ../fw-audio/aw882xx_acf.bin sysroot/fw/
	fi
	# the package manager's prefix, when tools/mk-jb.sh has fetched one: the Procursus bootstrap with
	# Sileo in it, as /jb. It cannot live at /var/jb in the image, whose /private/var is another
	# filesystem: on a kept volume a job copies it there once (src/jb_seed.c), on a memory filesystem
	# init grafts it there at every boot (src/init.c, graft_tree).
	if [ -d ../jb/root/var/jb ]; then
		rm -rf sysroot/jb
		cp -a ../jb/root/var/jb sysroot/jb
		# which bootstrap this is: jb_seed seeds a kept /private/var again when the copy's stamp differs
		[ -f ../jb/.stamp ] && cp ../jb/.stamp sysroot/jb/.scion-stamp
		# the applications of the prefix are system applications here: LaunchServices builds its
		# database afresh at every boot by walking /Applications, which is how their icons appear
		# (JB_KEPT_ONLY=1, the installer's: not those. The image is shared by phones that may have no kept
		# /private/var, where a system application of the prefix would be an icon that opens nothing: the prefix
		# is there only once src/jb_seed.c has copied it, and registers its applications itself, from there.)
		if [ -z "$JB_KEPT_ONLY" ]; then
			for app in sysroot/jb/Applications/*.app; do
				[ -d "$app" ] && cp -a "$app" sysroot/Applications/
			done
		fi
		# Sileo moves, copies and removes files as root with /bin/mv, /bin/cp, /bin/rm, /bin/mkdir and
		# /bin/chmod -- where a jailbreak with a writable root keeps them -- and Darwin's /bin has df and ps
		# alone: every one of those spawns failed with nothing said, and the package it had downloaded never
		# reached apt's archives ("Unable to fetch some archives"). The prefix's own programs, by those names.
		for c in $SILEO_BIN; do
			ln -sf /var/jb/usr/bin/$c sysroot/bin/$c
		done
		echo "  the package manager's prefix: $(du -sh sysroot/jb | cut -f1) as /jb (init puts it at /var/jb)"
	fi
	# An application of this port's own, registered the same free way the prefix's are: a plain
	# directory in /Applications, which the LaunchServices database is rebuilt from at every boot
	# by walking that directory -- no installd, no container, no uicache. cp -a and not a link,
	# because a bundle of symbolic links is refused ("Unable to register") and the boot-time
	# registrar passes over mount points.
	#
	# This is in the SYSTEM image and not the small one, so a change to it costs a 2.5 GB rebuild
	# and a re-upload: SYSTEM=1 is what makes this line run again.
	if [ -d obj/HakiosTriangle.app ]; then
		cp -a obj/HakiosTriangle.app sysroot/Applications/
		echo "  HakiosTriangle.app in /Applications (com.hakios.triangle, scheme hakiostriangle:)"
	fi
	if [ -d obj/HakiosGPS.app ]; then
		cp -a obj/HakiosGPS.app sysroot/Applications/
		echo "  HakiosGPS.app in /Applications (com.hakios.gps, scheme hakiosgps:)"
	fi
	# METAL=vk: a triangle drawn by Metal on the Mali (src/metalvk/metal_tri.m), only in an image built with it
	if [ "$METAL" = vk ] && [ -d obj/MetalTri.app ]; then
		cp -a obj/MetalTri.app sysroot/Applications/
		echo "  MetalTri.app in /Applications (com.hakios.metaltri)"
	fi
	# Applications from outside this tree: every .app in ../apps, which is kept out of the
	# repository the way ../fw-* and ../jb are, so that nothing of somebody else's package can
	# reach it. They go into /Applications beside the port's own on exactly the same terms --
	# a plain directory, which LaunchServices finds by walking that folder at every boot.
	#
	# cp -aL and not cp -a: a bundle made of symbolic links is refused ("Unable to register"),
	# so whatever a link points at is copied as the file itself.
	# Their names go to /Applications/.extra-apps: jb_seed registers each with uicache once the prefix is there.
	rm -f sysroot/Applications/.extra-apps
	for app in ../apps/*.app; do
		[ -d "$app" ] || continue
		cp -aL "$app" sysroot/Applications/
		echo "${app##*/}" >> sysroot/Applications/.extra-apps
		echo "  ${app##*/} in /Applications ($(du -sm "$app" | cut -f1) MB from ../apps)"
	done
	# ... and the port's own applications put there above: LaunchServices does not walk /Applications again on a kept
	# /private/var, so a new one (or a new build of one) is registered by jb_seed the same way
	for app in HakiosTriangle.app HakiosGPS.app MetalTri.app; do
		[ -d "sysroot/Applications/$app" ] && echo "$app" >> sysroot/Applications/.extra-apps
	done
	# our audio device, where the audio server looks for such plug-ins (and for no others: Apple's are left out)
	mkdir -p sysroot/System/Library/Audio/Plug-Ins/HAL
	ln -s /redwood/lib/HakiosAudio.driver sysroot/System/Library/Audio/Plug-Ins/HAL/HakiosAudio.driver
	# the plug-in Metal opens when the accelerator names it (boot-arg metal=1; without it nothing names this bundle)
	rm -rf sysroot/usr/local/redwood
	[ -d big ] && mkdir -p sysroot/usr/local && cp -a big sysroot/usr/local/redwood
	mkdir -p sysroot/System/Library/Extensions
	[ -d root/lib/HakiosMetal.bundle ] && ln -sfn /redwood/lib/HakiosMetal.bundle sysroot/System/Library/Extensions/HakiosMetal.bundle
	# METAL_ICD's file is read "beside the bundle", which is either directory depending on the path the bundle was loaded by
	if [ -f root/lib/HakiosMetal.icd ]; then ln -sfn /redwood/lib/HakiosMetal.icd sysroot/System/Library/Extensions/HakiosMetal.icd; fi
	if [ -f root/lib/HakiosMetal.clients ]; then
		ln -sfn /redwood/lib/HakiosMetal.clients sysroot/System/Library/Extensions/HakiosMetal.clients
	fi
	# the OS cryptex: on a device a separate volume grafted at /System/Cryptexes/OS. It holds the dyld
	# shared cache (dyld looks there first) and a few libraries and resources outside the cache.
	mkdir -p sysroot/System/Cryptexes
	if [ -d $DARWIN/cryptex ]; then linkcopy $DARWIN/cryptex sysroot/System/Cryptexes/OS; fi
	# the App cryptex, the same way: Safari's daemons (eight launchd jobs run them from there), its settings and
	# the bundles around it, which the root's links reach (System/Library/PreferenceBundles/MobileSafariSettings.bundle...)
	if [ -d $DARWIN/cryptex-app ]; then linkcopy $DARWIN/cryptex-app sysroot/System/Cryptexes/App; fi
	D=sysroot/System/Cryptexes/OS/System/Library/Caches/com.apple.dyld
	mkdir -p $D
	for f in $CACHE/dyld_shared_cache_arm64*; do
		case "$f" in *.symbols) continue ;; esac     # symbolication data, never mapped
		# -f: a cryptex fetched with the cache already in it would otherwise stop the build
		ln -f "$f" $D/
	done
	# zlib where it saves room, as Apple keeps the root (a small file whole in its attribute): 5.4 GB of
	# files in 2.5 GB, what fits into the phone's RAM beside Darwin
	python3 ../tools/apfs/mkapfs.py -z -o system.apfs System=sysroot,manifest=$DARWIN/system.manifest | tail -1
	[ -z "$CHECK" ] || ../tools/apfs/check-image.sh system.apfs System=sysroot,manifest=$DARWIN/system.manifest
	rm -rf sysroot
fi
