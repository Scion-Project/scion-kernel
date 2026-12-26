/* SPDX-License-Identifier: MIT-0 */
/*
 * files_volume.m : fileproviderd accepts our HFS Plus volume.
 *
 * fileproviderd serves Files and every document picker. It takes a volume only
 * when statfs() names it "apfs". Our root is HFS Plus, so it had no volume at
 * all, and the first domain it started ended it with the assertion in
 * -[FPDDomain volume], once in every start of iOS.
 *
 * Its volume manager gets the statfs answer as an argument, and there "hfs"
 * becomes "apfs". (Interposing statfs_ext() does nothing: inside the shared
 * cache that call goes straight to the function.) Other file systems, other
 * programs and the encryption questions keep their answers.
 */
#include <objc/runtime.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/param.h>

typedef id (*create_volume_t)(id self, SEL sel, const struct statfs *fs, unsigned int role);
static create_volume_t create_volume;

static id
files_create_volume(id self, SEL sel, const struct statfs *fs, unsigned int role)
{
	struct statfs named;

	if (fs != NULL && strcmp(fs->f_fstypename, "hfs") == 0) {
		named = *fs;
		strlcpy(named.f_fstypename, "apfs", sizeof(named.f_fstypename));
		fs = &named;
	}
	return create_volume(self, sel, fs, role);
}

__attribute__((constructor)) static void
files_volume_init(void)
{
	const char *name = getprogname();
	Method m;

	if (name == NULL || strcmp(name, "fileproviderd") != 0) {
		return;
	}
	m = class_getInstanceMethod(objc_getClass("FPDVolumeManager"),
	    sel_registerName("createVolumeWithStatFS:role:"));
	if (m == NULL || method_getNumberOfArguments(m) != 4) {
		return;
	}
	create_volume = (create_volume_t)method_getImplementation(m);
	method_setImplementation(m, (IMP)files_create_volume);
}
