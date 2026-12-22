/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.ufs_guard_frankel.h: what is never written on a Pixel 10 (frankel, Tensor G5), whose flash holds its owner's
 * Android: the write guard's list for the SoC entries lga and lga-qemu (hakios.ufshc.c). No boot argument changes it.
 *
 * Three nets, any of which is enough (hakios.ufs_guard.h):
 *   - every name below, with or without a slot suffix, without case;
 *   - every name with a slot suffix (_a, _b): this port's own partitions have none;
 *   - every name that is NOT one this port gives its own partitions. An Android partition nobody thought of here has
 *     a name of Android's, and is refused for that.
 *
 * The names are the partitions of Google's Tensor phones as their public flashing instructions and device trees name them,
 * and what Android itself calls its partitions; facts, no table of any phone's is in here.
 */
#ifndef _HAKIOS_UFS_GUARD_FRANKEL_H_
#define _HAKIOS_UFS_GUARD_FRANKEL_H_

#include "hakios.ufs_guard.h"

static const char *const ufs_guard_frankel_never[] = {
	/* the owner's data, and what it cannot be read without */
	"userdata*", "metadata*", "persist*", "keystore*", "keydata*", "keyrefuge*", "trusty*", "tee*", "cache",
	/* the system, and Android's own switches (which slot, a wipe asked for, the unlock state) */
	"super*", "system*", "vendor*", "product*", "odm*", "misc*", "frp*", "devinfo*", "oem*", "mfg*", "uda*",
	/* the kernel's side of the boot chain, and its verification */
	"boot*", "init_boot*", "recovery*", "vbmeta*", "dtb*", "pvmfw*", "vendor_boot*", "vendor_kernel_boot*",
	/* the boot loaders and the firmware they start */
	"bl*", "pbl*", "abl*", "xbl*", "tzsw*", "tz*", "ldfw*", "gsa*", "gcf*", "gsc*", "dpm*", "cpm*", "aoc*", "aop*",
	"acpm*", "apc*", "mba*", "sbl*", "fw*", "firmware*", "dram*", "ddr*", "ufs*", "gpt*", "partition*",
	/* the radio, its calibration and its identity: losing these is permanent */
	"*efs*", "modem*", "radio*", "fsg*", "fsc*", "nv*",
	/* what the phone keeps about itself */
	"logbuf*", "logdump*", "klog*", "kpan*", "ramdump*", "steady*", "param*", "reserve*", "rpmb*", "factory*",
};

/* the names a partition of this port's may have at all */
static const char *const ufs_guard_frankel_own[] = {
	"scion*", "ios*", "darwin*",
};

static const struct ufs_guard_device ufs_guard_frankel = {
	.name = "frankel",
	.never = ufs_guard_frankel_never,
	.never_count = sizeof(ufs_guard_frankel_never) / sizeof(ufs_guard_frankel_never[0]),
	.own = ufs_guard_frankel_own,
	.own_count = sizeof(ufs_guard_frankel_own) / sizeof(ufs_guard_frankel_own[0]),
	.slots_are_theirs = true,
};

#endif /* _HAKIOS_UFS_GUARD_FRANKEL_H_ */
