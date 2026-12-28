/* SPDX-License-Identifier: MIT-0 */
/*
 * usbdrop_install.h: an .ipa into /var/jb/Applications, for usbdropd.c, whose say() and T() it uses.
 *
 * Installing: the bundle into /var/jb/Applications, owned by mobile (SpringBoard
 * deletes it as mobile), registered with uicache. An application still under Apple's DRM or made for a later iOS is refused.
 */
#ifndef _USBDROP_INSTALL_H_
#define _USBDROP_INSTALL_H_

#include <CoreFoundation/CoreFoundation.h>
#include <dirent.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <spawn.h>
#include <sys/mount.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include "ipazip.h"
#include "usbdrop_share.h"

#define APPS            "/private/var/jb/Applications"
#define UICACHE         "/private/var/jb/usr/bin/uicache"
#define MOBILE          501

/* ---- property lists ---- */

static CFDictionaryRef
plist_read(const char *path)
{
	struct stat st;
	CFPropertyListRef p = NULL;
	uint8_t *raw;
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0) {
		return NULL;
	}
	if (fstat(fd, &st) == 0 && st.st_size > 0 && st.st_size < 4 << 20 && (raw = malloc((size_t)st.st_size)) != NULL) {
		if (read(fd, raw, (size_t)st.st_size) == st.st_size) {
			CFDataRef d = CFDataCreate(NULL, raw, st.st_size);

			p = CFPropertyListCreateWithData(NULL, d, kCFPropertyListImmutable, NULL, NULL);
			CFRelease(d);
		}
		free(raw);
	}
	close(fd);
	if (p != NULL && CFGetTypeID(p) != CFDictionaryGetTypeID()) {
		CFRelease(p);
		p = NULL;
	}
	return p;
}

static bool
plist_string(CFDictionaryRef d, CFStringRef key, char *out, size_t cap)
{
	CFTypeRef v = d != NULL ? CFDictionaryGetValue(d, key) : NULL;

	out[0] = 0;
	return v != NULL && CFGetTypeID(v) == CFStringGetTypeID() && CFStringGetCString(v, out, (CFIndex)cap, kCFStringEncodingUTF8) &&
	    out[0] != 0;
}

/* ---- installing ---- */

/* rm -rf, and never through a link */
static int
remove_tree(const char *path)
{
	struct stat st;
	struct dirent *de;
	DIR *dir;

	if (lstat(path, &st) != 0) {
		return errno == ENOENT ? 0 : -1;
	}
	if (!S_ISDIR(st.st_mode)) {
		return unlink(path);
	}
	if ((dir = opendir(path)) == NULL) {
		return -1;
	}
	while ((de = readdir(dir)) != NULL) {
		char sub[PATH_MAX];

		if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0 && share_join(sub, sizeof(sub), path, de->d_name)) {
			(void)remove_tree(sub);
		}
	}
	closedir(dir);
	return rmdir(path);
}

static int
own_tree(const char *path)
{
	struct stat st;
	struct dirent *de;
	DIR *dir;
	int r = 0;

	if (lstat(path, &st) != 0 || lchown(path, MOBILE, MOBILE) != 0) {
		return -1;
	}
	if (!S_ISDIR(st.st_mode)) {
		return S_ISREG(st.st_mode) ? chmod(path, st.st_mode & 0777) : 0;      /* chown took nothing off, but be sure */
	}
	if ((dir = opendir(path)) == NULL) {
		return -1;
	}
	while (r == 0 && (de = readdir(dir)) != NULL) {
		char sub[PATH_MAX];

		if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0) {
			r = share_join(sub, sizeof(sub), path, de->d_name) ? own_tree(sub) : -1;
		}
	}
	closedir(dir);
	return r;
}

static int
uicache(const char *verb, const char *path)
{
	char *const argv[] = { (char *)"uicache", (char *)verb, (char *)path, NULL };
	char *const envp[] = { (char *)"PATH=/var/jb/usr/bin:/var/jb/bin:/usr/bin:/bin:/usr/sbin:/sbin", (char *)"HOME=/var/root", NULL };
	pid_t pid;
	int status = -1, r = posix_spawn(&pid, UICACHE, NULL, NULL, argv, envp);

	if (r != 0) {
		say("uicache: %s", strerror(r));
		return -1;
	}
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	say("uicache %s %s: status %d", verb, path, status);
	return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

/* 1: the program's code is encrypted (from the App Store, as Apple gives it out): it cannot run here. 0: not; -1: no arm64 program */
static int
encrypted(const char *path)
{
	uint8_t head[4096];
	struct mach_header_64 *mh = (struct mach_header_64 *)(void *)head;
	int fd = open(path, O_RDONLY | O_CLOEXEC), result = -1;
	off_t at = 0;

	if (fd < 0) {
		return -1;
	}
	if (pread(fd, head, sizeof(head), 0) >= (ssize_t)sizeof(struct fat_header) && OSSwapBigToHostInt32(*(uint32_t *)(void *)head) == FAT_MAGIC) {
		uint32_t n = OSSwapBigToHostInt32(((struct fat_header *)(void *)head)->nfat_arch);
		struct fat_arch *fa = (struct fat_arch *)(void *)(head + sizeof(struct fat_header));

		at = -1;
		for (uint32_t i = 0; i < n && i < 32; i++) {
			if ((cpu_type_t)OSSwapBigToHostInt32((uint32_t)fa[i].cputype) == CPU_TYPE_ARM64) {
				at = OSSwapBigToHostInt32(fa[i].offset);
				break;
			}
		}
	}
	if (at >= 0 && pread(fd, head, sizeof(*mh), at) == (ssize_t)sizeof(*mh) && mh->magic == MH_MAGIC_64 && mh->cputype == CPU_TYPE_ARM64 &&
	    mh->sizeofcmds < 1 << 20) {
		uint32_t len = mh->sizeofcmds, n = mh->ncmds;
		uint8_t *cmds = malloc(len + 1u);

		if (cmds != NULL && pread(fd, cmds, len, at + (off_t)sizeof(*mh)) == (ssize_t)len) {
			result = 0;
			for (uint32_t off = 0; n > 0 && off + 8 <= len; n--) {
				struct load_command *lc = (struct load_command *)(void *)(cmds + off);

				if (lc->cmdsize < 8 || lc->cmdsize > len - off) {
					break;
				}
				if (lc->cmd == LC_ENCRYPTION_INFO_64 && lc->cmdsize >= sizeof(struct encryption_info_command_64) &&
				    ((struct encryption_info_command_64 *)(void *)lc)->cryptid != 0) {
					result = 1;
				}
				off += lc->cmdsize;
			}
		}
		free(cmds);
	}
	close(fd);
	return result;
}

static int
version_compare(const char *a, const char *b)
{
	for (int i = 0; i < 3; i++) {
		long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);

		if (x != y) {
			return x < y ? -1 : 1;
		}
		a += *a == '.';
		b += *b == '.';
	}
	return 0;
}

/* the bundle in APPS whose identifier is id: its path, false when there is none */
static bool
installed(const char *id, char *path, size_t cap)
{
	DIR *dir = opendir(APPS);
	struct dirent *de;
	bool found = false;

	while (dir != NULL && !found && (de = readdir(dir)) != NULL) {
		char plist[PATH_MAX], other[256];
		CFDictionaryRef d;

		if (de->d_name[0] == '.' || snprintf(plist, sizeof(plist), "%s/%s/Info.plist", APPS, de->d_name) >= (int)sizeof(plist) ||
		    (d = plist_read(plist)) == NULL) {
			continue;
		}
		if (plist_string(d, CFSTR("CFBundleIdentifier"), other, sizeof(other)) && strcmp(other, id) == 0) {
			found = snprintf(path, cap, "%s/%s", APPS, de->d_name) < (int)cap;
		}
		CFRelease(d);
	}
	if (dir != NULL) {
		closedir(dir);
	}
	return found;
}

/* the application's name into name; false: why, into why */
static bool
install(const char *ipa, char *name, size_t name_cap, char *why, size_t why_cap)
{
	static const char stage[] = APPS "/.usbdrop", old[] = APPS "/.usbdrop-old";
	char bundle[PATH_MAX], path[PATH_MAX], target[PATH_MAX], id[256], exe[256], min[32], os[32] = "";
	size_t os_len = sizeof(os) - 1;
	CFDictionaryRef info = NULL;
	struct ipazip z;
	struct statfs fs;
	struct stat st;
	bool ok = false, replaced = false;
	int fd = open(ipa, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);

	snprintf(why, why_cap, "%s", fd < 0 ? strerror(errno) : "");
	if (fd < 0) {
		return false;
	}
	if (ipazip_open(&z, fd) != 0) {
		snprintf(why, why_cap, "%s", z.error);
		close(fd);
		return false;
	}
	(void)remove_tree(stage);
	(void)remove_tree(old);
	if (mkdir(stage, 0755) != 0 || statfs(stage, &fs) != 0) {
		snprintf(why, why_cap, "%s: %s", APPS, strerror(errno));
		goto out;
	}
	if ((uint64_t)fs.f_bavail * fs.f_bsize < ipazip_total(&z) + (200ull << 20)) {
		snprintf(why, why_cap, "%s", T("za mało wolnego miejsca w telefonie", "not enough free space on the phone"));
		goto out;
	}
	if (ipazip_unpack(&z, stage) != 0) {
		snprintf(why, why_cap, "%s", z.error);
		goto out;
	}
	snprintf(bundle, sizeof(bundle), "%s/%s", stage, z.app);
	snprintf(path, sizeof(path), "%s/Info.plist", bundle);
	info = plist_read(path);
	if (!plist_string(info, CFSTR("CFBundleIdentifier"), id, sizeof(id)) || !plist_string(info, CFSTR("CFBundleExecutable"), exe, sizeof(exe)) ||
	    strchr(id, '/') != NULL || id[0] == '.' || strchr(exe, '/') != NULL) {
		snprintf(why, why_cap, "%s", T("brak poprawnego Info.plist", "no usable Info.plist"));
		goto out;
	}
	if (!plist_string(info, CFSTR("CFBundleDisplayName"), name, name_cap) && !plist_string(info, CFSTR("CFBundleName"), name, name_cap)) {
		snprintf(name, name_cap, "%s", id);
	}
	if (strncmp(id, "com.apple.", 10) == 0) {
		snprintf(why, why_cap, "%s", T("to identyfikator aplikacji systemowej", "it has a system application's identifier"));
		goto out;
	}
	(void)sysctlbyname("kern.osproductversion", os, &os_len, NULL, 0);
	if (os[0] != 0 && plist_string(info, CFSTR("MinimumOSVersion"), min, sizeof(min)) && version_compare(min, os) > 0) {
		snprintf(why, why_cap, T("wymaga iOS %s, a telefon ma %s", "it needs iOS %s, the phone has %s"), min, os);
		goto out;
	}
	snprintf(path, sizeof(path), "%s/%s", bundle, exe);
	switch (encrypted(path)) {
	case 1:
		snprintf(why, why_cap, "%s", T("jest zaszyfrowana przez App Store (DRM); potrzebna jest wersja odszyfrowana",
		    "it is encrypted by the App Store (DRM); a decrypted copy is needed"));
		goto out;
	case 0:
		break;
	default:
		snprintf(why, why_cap, "%s", T("nie zawiera programu dla arm64", "there is no arm64 program in it"));
		goto out;
	}
	if (chmod(path, 0755) != 0 || own_tree(bundle) != 0) {
		snprintf(why, why_cap, "%s", strerror(errno));
		goto out;
	}
	/* an update takes the old one's place; another application's directory of the same name is left alone */
	replaced = installed(id, target, sizeof(target));
	if (replaced) {
		(void)uicache("-u", target);    /* it reads the bundle's Info.plist: before the files go */
		if (rename(target, old) != 0) {
			snprintf(why, why_cap, "%s", strerror(errno));
			(void)uicache("-p", target);
			goto out;
		}
	} else {
		snprintf(target, sizeof(target), "%s/%s", APPS, z.app);
		if (lstat(target, &st) == 0) {
			snprintf(target, sizeof(target), "%s/%s.app", APPS, id);
		}
	}
	if (rename(bundle, target) != 0) {
		snprintf(why, why_cap, "%s", strerror(errno));
	} else if (uicache("-p", target) != 0) {
		snprintf(why, why_cap, "%s", T("system nie przyjął rejestracji", "the system did not take the registration"));
		(void)remove_tree(target);
	} else {
		ok = true;
	}
	if (!ok && replaced && rename(old, target) == 0) {
		(void)uicache("-p", target);
	}
out:
	if (info != NULL) {
		CFRelease(info);
	}
	ipazip_close(&z);
	close(fd);
	(void)remove_tree(stage);
	(void)remove_tree(old);
	return ok;
}

#endif /* _USBDROP_INSTALL_H_ */
