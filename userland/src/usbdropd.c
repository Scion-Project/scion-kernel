/* SPDX-License-Identifier: MIT-0 */
/*
 * usbdropd: files over the USB cable, as on an Android phone. When a computer has configured the phone's USB port, the phone
 * asks "Charge only" or "Transfer files" (a system alert). With the second the computer gets a disk (the kernel's usb_msc=1,
 * drivers/usb/function/hakios.usb_msc.c: Windows, macOS and Linux need nothing installed), and that disk is the folder
 * HAKIOS under "On My iPhone" in the Files app: what is in the folder is on the disk, and what the computer puts there
 * comes into the folder while the cable is still in (usbdrop_share.h). An .ipa that arrives is offered for installation.
 *
 * What it cannot do: the disk lives in memory (usb_msc_mb), so it is for hundreds of megabytes, not for a whole library; and
 * what the phone adds to the folder while a computer has the disk is on the disk from the next connection on.
 *
 * Installing: the bundle into /var/jb/Applications, owned by mobile (SpringBoard
 * deletes it as mobile), registered with uicache. An application still under Apple's DRM or made for a later iOS is refused.
 *
 * A launchd job, root (com.hakios.usbdropd.plist). Without the function in the kernel it ends at once.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <sys/mount.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include "ipazip.h"
#include "usbdrop_share.h"

#define APPS            "/private/var/jb/Applications"
#define UICACHE         "/private/var/jb/usr/bin/uicache"
#define GROUPS          "/private/var/mobile/Containers/Shared/AppGroup"
#define FOLDER          "HAKIOS"
#define MOBILE          501
#define TICK_MS         300
#define QUIET_MS        2000            /* no write for so long: the computer is through with a file */
#define RETRY_MS        10000           /* what could not be brought over is tried again after so long */
#define GONE_MS         3000            /* the port unconfigured for so long: unplugged, and no mere bus reset */

/* CoreFoundation's alerts: in iOS's CoreFoundation, but the SDK's header keeps them for the Mac (as in phone/ios/phone_ask.c) */
typedef struct __CFUserNotification *alert_t;
extern alert_t alert_make(CFAllocatorRef, CFTimeInterval, CFOptionFlags, SInt32 *, CFDictionaryRef) __asm("_CFUserNotificationCreate");
extern SInt32 alert_answer(alert_t, CFTimeInterval, CFOptionFlags *) __asm("_CFUserNotificationReceiveResponse");
extern SInt32 alert_cancel(alert_t) __asm("_CFUserNotificationCancel");
extern const CFStringRef key_title __asm("_kCFUserNotificationAlertHeaderKey");
extern const CFStringRef key_text __asm("_kCFUserNotificationAlertMessageKey");
extern const CFStringRef key_button __asm("_kCFUserNotificationDefaultButtonTitleKey");
extern const CFStringRef key_button2 __asm("_kCFUserNotificationAlternateButtonTitleKey");
extern const CFStringRef key_top __asm("_kCFUserNotificationAlertTopMostKey");
#define ALERT_PLAIN     1ul
#define ALERT_NO_BUTTON 32ul            /* kCFUserNotificationNoDefaultButtonFlag */

extern char **environ;

static struct share share;
static char folder[PATH_MAX];
static bool polish;
static uint64_t wrote_at_sync;
static bool unsynced;                   /* the last sync did not bring everything over */
static char *arrived[64];               /* .ipa files that came, not offered yet */
static unsigned n_arrived;

static void
say(const char *format, ...)
{
	va_list ap;

	va_start(ap, format);
	fputs("usbdropd: ", stdout);
	vprintf(format, ap);
	fputc('\n', stdout);
	fflush(stdout);
	va_end(ap);
}

#define T(pl, en)       (polish ? (pl) : (en))

static uint64_t
now_ms(void)
{
	return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000000;
}

static uint64_t
number(const char *name)
{
	uint8_t raw[8] = { 0 };
	size_t len = sizeof(raw);
	uint64_t v = 0;

	if (sysctlbyname(name, raw, &len, NULL, 0) != 0) {
		return 0;
	}
	memcpy(&v, raw, len);
	return v;
}

static int
set(const char *name, int v)
{
	int r = sysctlbyname(name, NULL, NULL, &v, sizeof(v));

	if (r != 0) {
		say("%s=%d: %s", name, v, strerror(errno));
	}
	return r;
}

static bool
configured(void)
{
	char state[32] = "";
	size_t len = sizeof(state) - 1;

	return sysctlbyname("kern.hakios.usb.state", state, &len, NULL, 0) == 0 && strcmp(state, "configured") == 0;
}

/* ---- the volume, through the kernel ---- */

static int
volume_read(void *ctx, uint64_t offset, void *to, size_t len)
{
	(void)ctx;
	while (len != 0) {
		size_t n = len < 512 * 1024 ? len : 512 * 1024, got = n;

		if (sysctlbyname("kern.hakios.usb_msc_data", to, &got, &offset, sizeof(offset)) != 0 || got != n) {
			return -1;
		}
		offset += n;
		to = (uint8_t *)to + n;
		len -= n;
	}
	return 0;
}

static int
volume_write(void *ctx, uint64_t offset, const void *from, size_t len)
{
	static struct { uint64_t at; uint8_t data[256 * 1024]; } __attribute__((packed)) piece;

	(void)ctx;
	while (len != 0) {
		size_t n = len < sizeof(piece.data) ? len : sizeof(piece.data);

		piece.at = offset;
		memcpy(piece.data, from, n);
		if (sysctlbyname("kern.hakios.usb_msc_data", NULL, NULL, &piece, sizeof(piece.at) + n) != 0) {
			return -1;
		}
		offset += n;
		from = (const uint8_t *)from + n;
		len -= n;
	}
	return 0;
}

static char *
name_nfc(const char *name)
{
	CFStringRef s = CFStringCreateWithCString(NULL, name, kCFStringEncodingUTF8);
	CFMutableStringRef m = s != NULL ? CFStringCreateMutableCopy(NULL, 0, s) : NULL;
	char out[1100];
	bool ok = false;

	if (m != NULL) {
		CFStringNormalize(m, kCFStringNormalizationFormC);
		ok = CFStringGetCString(m, out, sizeof(out), kCFStringEncodingUTF8);
		CFRelease(m);
	}
	if (s != NULL) {
		CFRelease(s);
	}
	return ok ? strdup(out) : NULL;
}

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

/* ---- alerts ---- */

static alert_t
alert_open(const char *title, const char *text, const char *button, const char *button2, CFTimeInterval lasts)
{
	CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const CFStringRef keys[] = { key_title, key_text, key_button, key_button2 };
	const char *const values[] = { title, text, button, button2 };
	SInt32 error = 0;
	CFStringRef v;
	alert_t a;

	for (int i = 0; i < 4; i++) {
		v = values[i] != NULL ? CFStringCreateWithCString(NULL, values[i], kCFStringEncodingUTF8) : NULL;

		if (v != NULL) {
			CFDictionarySetValue(d, keys[i], v);
			CFRelease(v);
		}
	}
	CFDictionarySetValue(d, key_top, kCFBooleanTrue);
	/* SpringBoard's own keys: on the lock screen as well (the cable goes in while the phone is locked), and there until answered */
	if ((v = CFStringCreateWithCString(NULL, title, kCFStringEncodingUTF8)) != NULL) {
		CFDictionarySetValue(d, CFSTR("SBUserNotificationLockScreenAlertHeader"), v);
		CFRelease(v);
	}
	if ((v = CFStringCreateWithCString(NULL, text, kCFStringEncodingUTF8)) != NULL) {
		CFDictionarySetValue(d, CFSTR("SBUserNotificationLockScreenAlertMessage"), v);
		CFRelease(v);
	}
	CFDictionarySetValue(d, CFSTR("SBUserNotificationDismissOnLock"), kCFBooleanFalse);
	CFDictionarySetValue(d, CFSTR("SBUserNotificationDontDismissOnUnlock"), kCFBooleanTrue);
	CFDictionarySetValue(d, CFSTR("SBUserNotificationAllowMenuButtonDismissal"), kCFBooleanFalse);
	a = alert_make(NULL, lasts, ALERT_PLAIN | (button == NULL ? ALERT_NO_BUTTON : 0), &error, d);
	CFRelease(d);
	if (a != NULL && error != 0) {
		CFRelease(a);
		a = NULL;
	}
	return a;
}

static void
alert_close(alert_t a)
{
	if (a != NULL) {
		(void)alert_cancel(a);
		CFRelease(a);
	}
}

/* something to be read: closes itself, and nobody waits for it */
static void
tell(const char *title, const char *text)
{
	static alert_t last;

	say("%s: %s", title, text);
	alert_close(last);
	last = alert_open(title, text, "OK", NULL, 60);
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

/* ---- the space ---- */

/* the Files app's own storage ("On My iPhone"): the app group of its file provider, found by its container's record */
static bool
find_folder(void)
{
	DIR *dir = opendir(GROUPS);
	struct dirent *de;
	bool found = false;

	while (dir != NULL && !found && (de = readdir(dir)) != NULL) {
		char path[PATH_MAX], id[256];
		CFDictionaryRef d;

		if (de->d_name[0] == '.' ||
		    snprintf(path, sizeof(path), "%s/%s/.com.apple.mobile_container_manager.metadata.plist", GROUPS, de->d_name) >= (int)sizeof(path) ||
		    (d = plist_read(path)) == NULL) {
			continue;
		}
		if (plist_string(d, CFSTR("MCMMetadataIdentifier"), id, sizeof(id)) && strcmp(id, "group.com.apple.FileProvider.LocalStorage") == 0) {
			snprintf(path, sizeof(path), "%s/%s/File Provider Storage", GROUPS, de->d_name);
			if (mkdir(path, 0755) == 0) {
				(void)lchown(path, MOBILE, MOBILE);
			}
			snprintf(folder, sizeof(folder), "%s/%s", path, FOLDER);
			found = true;
		}
		CFRelease(d);
	}
	if (dir != NULL) {
		closedir(dir);
	}
	if (found) {
		struct stat st;

		if (mkdir(folder, 0755) == 0) {
			(void)lchown(folder, MOBILE, MOBILE);
		}
		found = lstat(folder, &st) == 0 && S_ISDIR(st.st_mode);
	}
	return found;
}

static void
changed(void *ctx, const char *path)
{
	size_t n = strlen(path);

	(void)ctx;
	say("came: %s", path + strlen(folder) + 1);
	if (n < 4 || strcasecmp(path + n - 4, ".ipa") != 0) {
		return;
	}
	for (unsigned i = 0; i < n_arrived; i++) {
		if (strcmp(arrived[i], path) == 0) {
			return;
		}
	}
	if (n_arrived < sizeof(arrived) / sizeof(arrived[0]) && (arrived[n_arrived] = strdup(path)) != NULL) {
		n_arrived++;
	}
}

static bool
still(void *ctx)
{
	(void)ctx;
	return number("kern.hakios.usb_msc_wrote") == wrote_at_sync;
}

static void
sync_now(void)
{
	int r = 1;

	for (int i = 0; r == 1 && i < 3; i++) {
		wrote_at_sync = number("kern.hakios.usb_msc_wrote");
		r = share_sync(&share, still);
	}
	unsynced = r != 0;
	if (unsynced) {
		say("the folder is not up to date yet (%d, %u entries)", r, share.failed);
	}
}

static bool
open_space(void)
{
	alert_t wait = alert_open(T("Przesyłanie plików", "File transfer"), T("Przygotowuję dysk HAKIOS…", "Preparing the HAKIOS disk…"), NULL, NULL, 120);
	bool ok = false;

	if (!find_folder()) {
		tell(T("Przesyłanie plików", "File transfer"), T("Nie ma jeszcze pamięci aplikacji Pliki. Otwórz ją raz i podłącz kabel ponownie.",
		    "The Files app has no storage yet. Open it once and plug the cable in again."));
	} else if (set("kern.hakios.usb_msc_format", 1) != 0) {
		tell(T("Przesyłanie plików", "File transfer"), T("Nie udało się przygotować dysku. Podłącz kabel ponownie.",
		    "The disk could not be prepared. Plug the cable in again."));
	} else {
		share.folder = folder;
		share.budget = share.volume_bytes / 2;          /* the other half is for what the computer brings */
		ok = share_build(&share) == 0;
		if (!ok) {
			say("the folder could not be laid out: an empty disk");
			share_forget(&share);
			ok = set("kern.hakios.usb_msc_format", 1) == 0;
		}
		say("%zu entries on the disk, %u left out", share.n_items, share.skipped);
		wrote_at_sync = number("kern.hakios.usb_msc_wrote");
		unsynced = false;
		ok = ok && set("kern.hakios.usb_msc_media", 1) == 0;
	}
	alert_close(wait);
	if (ok && share.skipped != 0) {
		char text[256];

		snprintf(text, sizeof(text), T("Na dysku nie zmieściło się plików: %u. Są nadal w aplikacji Pliki.",
		    "Files that did not fit on the disk: %u. They are still in the Files app."), share.skipped);
		tell(T("Przesyłanie plików", "File transfer"), text);
	}
	return ok;
}

static void
close_space(void)
{
	(void)set("kern.hakios.usb_msc_media", 0);
	for (int i = 0; i < 20 && number("kern.hakios.usb_msc_present") != 0 && configured(); i++) {
		usleep(50000);
	}
	if (number("kern.hakios.usb_msc_wrote") != wrote_at_sync || unsynced) {
		sync_now();
	}
	if (unsynced) {                 /* the last chance: the disk goes now */
		tell(T("Przesyłanie plików", "File transfer"), T("Nie wszystko zostało przesłane: kabel odłączono w trakcie kopiowania albo w telefonie brakuje miejsca. "
		    "Skopiuj brakujące pliki ponownie.", "Not everything was transferred: the cable was pulled out while copying, or the phone is full. "
		    "Copy what is missing again."));
		unsynced = false;
	}
	share_forget(&share);
	(void)set("kern.hakios.usb_msc_format", 1);     /* the memory goes back */
}

/* ---- what is asked ---- */

enum asked { NOTHING, HOW, INSTALL };

static alert_t question;
static enum asked asked;

/* last: the volume is gone, so a file that is not whole now never will be */
static void
offer_next(bool last)
{
	while (question == NULL && n_arrived != 0) {
		char text[900], *path = arrived[0];
		struct ipazip z;
		int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
		bool whole = fd >= 0 && ipazip_open(&z, fd) == 0;

		if (fd >= 0) {
			close(fd);
		}
		if (whole) {
			ipazip_close(&z);
			snprintf(text, sizeof(text), "%s", strrchr(path, '/') + 1);
			question = alert_open(T("Zainstalować aplikację?", "Install the application?"), text, T("Zainstaluj", "Install"),
			    T("Nie teraz", "Not now"), 0);
			asked = INSTALL;
			return;                 /* (no alert yet: SpringBoard is not there; asked again at the next tick) */
		}
		if (!last) {
			return;                 /* still being copied: it is looked at again after the next sync */
		}
		if (fd >= 0) {
			snprintf(text, sizeof(text), "%s: %s", strrchr(path, '/') + 1, z.error);
			tell(T("Tego pliku nie da się zainstalować", "This file cannot be installed"), text);
		}
		free(path);
		memmove(arrived, arrived + 1, --n_arrived * sizeof(arrived[0]));
	}
}

static void
answered_install(bool yes)
{
	char name[256] = "", why[256], text[700], *path = arrived[0];

	memmove(arrived, arrived + 1, --n_arrived * sizeof(arrived[0]));
	if (yes) {
		alert_t wait = alert_open(T("Instaluję…", "Installing…"), strrchr(path, '/') + 1, NULL, NULL, 600);
		bool ok = install(path, name, sizeof(name), why, sizeof(why));

		alert_close(wait);
		if (ok) {
			tell(T("Zainstalowano", "Installed"), name);
		} else {
			snprintf(text, sizeof(text), "%s: %s", name[0] != 0 ? name : strrchr(path, '/') + 1, why);
			tell(T("Nie udało się zainstalować", "Not installed"), text);
		}
	}
	free(path);
}

int
main(int argc, char **argv)
{
	uint64_t seen_at = 0, moved_at = 0, wrote = 0;
	bool plugged = false, open_now = false;
	CFDictionaryRef globals;
	int ejects;

	if (argc == 3 && strcmp(argv[1], "install") == 0) {     /* by hand: usbdropd install FILE.ipa */
		char name[256] = "", why[256];
		bool ok = install(argv[2], name, sizeof(name), why, sizeof(why));

		printf("%s: %s\n", name, ok ? "installed" : why);
		return ok ? 0 : 1;
	}
	share = (struct share){ .read = volume_read, .write = volume_write, .volume_bytes = number("kern.hakios.usb_msc_size"), .uid = MOBILE,
	    .gid = MOBILE, .changed = changed, .name_nfc = name_nfc };
	if (share.volume_bytes == 0) {
		return 0;                       /* no usb_msc=1 */
	}
	signal(SIGPIPE, SIG_IGN);
	if ((globals = plist_read("/private/var/mobile/Library/Preferences/.GlobalPreferences.plist")) != NULL) {
		CFArrayRef a = CFDictionaryGetValue(globals, CFSTR("AppleLanguages"));

		if (a != NULL && CFGetTypeID(a) == CFArrayGetTypeID() && CFArrayGetCount(a) > 0) {
			CFStringRef first = CFArrayGetValueAtIndex(a, 0);

			polish = CFGetTypeID(first) == CFStringGetTypeID() && CFStringHasPrefix(first, CFSTR("pl"));
		}
		CFRelease(globals);
	}
	say("a disk of %llu MB is there to be offered", share.volume_bytes >> 20);
	ejects = (int)number("kern.hakios.usb_msc_ejects");
	(void)find_folder();                    /* the folder is in the Files app before the first cable */
	if (number("kern.hakios.usb_msc_media") != 0) {
		(void)set("kern.hakios.usb_msc_media", 0);      /* a run before this one ended with it open */
	}
	for (;; usleep((plugged || n_arrived != 0 ? TICK_MS : 1000) * 1000)) {   /* no hurry, and less battery, without a cable */
		uint64_t now = now_ms(), w;
		CFOptionFlags flags = 0;

		if (configured()) {
			seen_at = now;
			if (!plugged) {
				plugged = true;
				asked = HOW;
				alert_close(question);
				question = NULL;
			}
		} else if (plugged && now - seen_at > GONE_MS) {
			say("unplugged");
			plugged = false;
			if (asked == HOW) {
				alert_close(question);
				question = NULL;
				asked = NOTHING;
			}
			if (open_now) {
				open_now = false;
				close_space();
			}
		}
		if (asked == HOW && question == NULL) {
			question = alert_open(T("Połączono z komputerem", "Connected to a computer"),
			    T("Do czego użyć połączenia USB?", "What is the USB connection for?"), T("Tylko ładowanie", "Charge only"),
			    T("Przesył plików", "Transfer files"), 0);
		}
		if (question != NULL && alert_answer(question, 0.05, &flags) == 0) {
			bool second = (flags & 3) == 1, first = (flags & 3) == 0;
			enum asked what = asked;

			CFRelease(question);
			question = NULL;
			asked = NOTHING;
			if (what == HOW) {
				say("chosen: %s (%lx)", second ? "files" : first ? "charging" : "nothing", (unsigned long)flags);
				open_now = second && open_space();
				ejects = (int)number("kern.hakios.usb_msc_ejects");
				wrote = wrote_at_sync;
			} else if (what == INSTALL && n_arrived != 0) {
				answered_install(first);
			}
		}
		if (open_now) {
			if ((int)number("kern.hakios.usb_msc_ejects") != ejects) {
				say("ejected by the computer");
				open_now = false;
				close_space();
			} else if ((w = number("kern.hakios.usb_msc_wrote")) != wrote) {
				wrote = w;
				moved_at = now;
			} else if ((w != wrote_at_sync && now - moved_at > QUIET_MS) || (unsynced && now - moved_at > RETRY_MS)) {
				sync_now();
				moved_at = now_ms();
				continue;               /* (now is from before it) */
			}
		}
		if (asked == NOTHING || question == NULL) {
			if (asked != HOW) {
				offer_next(!open_now);
			}
		}
	}
}
