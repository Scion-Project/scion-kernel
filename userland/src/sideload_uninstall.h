/* SPDX-License-Identifier: MIT-0 */
/*
 * sideload_uninstall.h: "Remove App" on applications that were put into /var/jb/Applications (usbdropd, a package manager).
 * Part of inject_sb.c, in SpringBoard; Darwin userland 16.5 (20F66).
 *
 * Such an application has no installer behind it. SpringBoard asks the installer whether it can be uninstalled, gets "no", and
 * the menu offers to take the icon off the Home Screen and nothing else. So, for a bundle that lives there and for no other:
 *
 *  - the four methods that answer "can this be uninstalled?" say yes: -[SBApplication isUninstallSupported],
 *    -[SBIconController isUninstallSupportedForIcon:] (the menu asks this one), and the icons' own, -[SBLeafIcon ...] and
 *    -[SBSpringBoardApplicationIcon ...];
 *  - the two that start an uninstallation, -[SBApplicationController requestUninstallApplicationWithBundleIdentifier:options:
 *    withCompletion:] and -[SBHApplicationDataSource uninstallApplicationWithBundleIdentifier:options:completion:], ask here
 *    (delete, only off the Home Screen, or cancel) and tell SpringBoard the answer the way its own code would.
 *
 * SpringBoard then takes the icon away itself. The files go five seconds later, clear of its teardown: uicache -u first, which
 * reads the bundle's Info.plist, then the directory. (The other way round LaunchServices kept its record.)
 */
#ifndef _SIDELOAD_UNINSTALL_H_
#define _SIDELOAD_UNINSTALL_H_

#include <dirent.h>
#include <spawn.h>
#include <sys/wait.h>
#include "tree_at.h"

#define SIDELOAD_APPS           "/var/jb/Applications"
#define SIDELOAD_UICACHE        "/var/jb/usr/bin/uicache"
#define SIDELOAD_DELAY_NS       (5 * NSEC_PER_SEC)

/*
 * The completion block of both starting methods, read off 20F66 (the block_invoke_2 of the first calls it, the block of
 * -[SBIconController iconManager:wantsUninstallForIcon:location:] takes it): deleted; if not, whether the icon is to go from
 * the Home Screen; an assertion on LaunchServices' callouts for the block to invalidate, nil for none. Called with fewer
 * arguments it retains whatever the third register holds, and SpringBoard dies.
 */
typedef void (^sideload_answer_t)(BOOL deleted, BOOL hide, id callouts);

enum sideload_choice { SIDELOAD_KEEP, SIDELOAD_HIDE, SIDELOAD_DELETE };

/* The applications deleted since SpringBoard's start: identifier to the inode of the bundle that went, or is about to. SpringBoard
 * may ask for the same one again while it takes the icon away; its own code would then work on a record that is gone. An
 * application installed again has another inode. The main thread's, as is the flag. */
static CFMutableDictionaryRef sideload_deleted;
static bool sideload_asking;

/* the directory in SIDELOAD_APPS of the application with this identifier, if it is a real one that this process may delete (a
 * package's, root's, is the package manager's to remove); the caller frees it. NULL: it is not one of these */
static char *
sideload_find(id bundle_id)
{
	DIR *dir = bundle_id != NULL ? opendir(SIDELOAD_APPS) : NULL;
	struct dirent *entry;
	char *found = NULL;

	while (dir != NULL && found == NULL && (entry = readdir(dir)) != NULL) {
		char path[1024];
		CFURLRef url;
		CFDictionaryRef info;
		CFTypeRef name;
		struct stat st;

		if (entry->d_name[0] == '.' || snprintf(path, sizeof(path), "%s/%s", SIDELOAD_APPS, entry->d_name) >= (int)sizeof(path) ||
		    lstat(path, &st) != 0 || !S_ISDIR(st.st_mode) || access(path, W_OK) != 0 ||
		    (url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), true)) == NULL) {
			continue;
		}
		if ((info = CFBundleCopyInfoDictionaryInDirectory(url)) != NULL) {
			name = CFDictionaryGetValue(info, kCFBundleIdentifierKey);
			if (name != NULL && CFEqual(name, (CFTypeRef)bundle_id)) {
				found = strdup(path);
			}
			CFRelease(info);
		}
		CFRelease(url);
	}
	if (dir != NULL) {
		closedir(dir);
	}
	return found;
}

static uint64_t
sideload_inode(const char *path)
{
	struct stat st;

	return lstat(path, &st) == 0 ? (uint64_t)st.st_ino : 0;
}

static bool
sideload_is_ours(id bundle_id)
{
	char *path = sideload_find(bundle_id);

	free(path);
	return path != NULL;
}

static id
sideload_icon_bundle_id(id icon)
{
	return icon != NULL && class_respondsToSelector(object_getClass(icon), sel_registerName("applicationBundleID")) ?
	       SEND(id, icon, "applicationBundleID") : NULL;
}

/* ---- "can this be uninstalled?" ---- */

static BOOL (*original_application_uninstallable)(id, SEL);
static BOOL (*original_icon_uninstallable_for)(id, SEL, id);
static BOOL (*original_leaf_icon_uninstallable)(id, SEL);
static BOOL (*original_application_icon_uninstallable)(id, SEL);

static BOOL
application_uninstallable(id self, SEL selector)
{
	return sideload_is_ours(SEND(id, self, "bundleIdentifier")) || original_application_uninstallable(self, selector);
}

static BOOL
icon_uninstallable_for(id self, SEL selector, id icon)
{
	return sideload_is_ours(sideload_icon_bundle_id(icon)) || original_icon_uninstallable_for(self, selector, icon);
}

static BOOL
leaf_icon_uninstallable(id self, SEL selector)
{
	return sideload_is_ours(sideload_icon_bundle_id(self)) || original_leaf_icon_uninstallable(self, selector);
}

static BOOL
application_icon_uninstallable(id self, SEL selector)
{
	return sideload_is_ours(sideload_icon_bundle_id(self)) || original_application_icon_uninstallable(self, selector);
}

/* ---- the deletion ---- */

/* the bundle at path, if it still is that inode, and nothing outside SIDELOAD_APPS (tree_at.h); 0 or -1 */
static int
sideload_remove(const char *path, uint64_t inode)
{
	int apps = open(SIDELOAD_APPS, O_RDONLY | O_DIRECTORY | O_CLOEXEC), result, error;

	if (apps < 0) {
		return -1;
	}
	result = tree_remove_at(apps, strrchr(path, '/') + 1, inode);
	error = errno;
	close(apps);
	errno = error;
	return result;
}

static void
sideload_unregister(const char *path)
{
	char *const argv[] = { "uicache", "-u", (char *)path, NULL };
	char *const envp[] = { "PATH=/var/jb/usr/bin:/var/jb/bin:/usr/bin:/bin:/usr/sbin:/sbin", "HOME=/var/mobile", NULL };
	pid_t pid;
	int status = -1, r = posix_spawn(&pid, SIDELOAD_UICACHE, NULL, NULL, argv, envp);

	while (r == 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	say("hakios: uninstall: uicache -u %s: %s %d\n", path, r != 0 ? "error" : "status", r != 0 ? r : status);
}

static void
sideload_delete_later(CFStringRef bundle_id, const char *path)
{
	const uint64_t inode = sideload_inode(path);
	CFNumberRef number = CFNumberCreate(NULL, kCFNumberSInt64Type, &inode);
	CFStringRef key = CFStringCreateCopy(NULL, bundle_id);
	char *going = strdup(path);

	CFDictionarySetValue(sideload_deleted, key, number);
	CFRelease(number);
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, SIDELOAD_DELAY_NS), dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		const uint64_t there = sideload_inode(going);

		if (there != inode) {           /* installed again meanwhile, in the same place: that one is not to go */
			say("hakios: uninstall: %s: %s\n", going, there != 0 ? "installed again meanwhile, kept" : "gone already");
		} else {
			sideload_unregister(going);
			if (sideload_remove(going, inode) == 0) {
				say("hakios: uninstall: %s: deleted\n", going);
			} else {
				say("hakios: uninstall: %s: not all of it could be deleted (%s)\n", going, strerror(errno));
				dispatch_async(dispatch_get_main_queue(), ^{
					CFDictionaryRemoveValue(sideload_deleted, key);         /* it can be asked for again */
					CFRelease(key);
				});
				free(going);
				return;
			}
		}
		CFRelease(key);
		free(going);
	});
}

/* ---- the question ---- */

/* false: it could not be shown, and then() is not called. Otherwise then() is, once, on the main thread. Never blocks */
static bool
sideload_ask(const char *path, bool may_hide, void (^then)(enum sideload_choice))
{
	typedef struct __CFUserNotification *note_t;            /* (in iOS's CoreFoundation, but not in its SDK) */
	typedef note_t (*create_t)(CFAllocatorRef, CFTimeInterval, CFOptionFlags, SInt32 *, CFDictionaryRef);
	typedef SInt32 (*wait_t)(note_t, CFTimeInterval, CFOptionFlags *);
	create_t create = (create_t)dlsym(RTLD_DEFAULT, "CFUserNotificationCreate");
	wait_t wait = (wait_t)dlsym(RTLD_DEFAULT, "CFUserNotificationReceiveResponse");
	CFArrayRef languages = CFLocaleCopyPreferredLanguages();
	bool polish = languages != NULL && CFArrayGetCount(languages) > 0 && CFStringHasPrefix(CFArrayGetValueAtIndex(languages, 0), CFSTR("pl"));
	CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), true);
	CFDictionaryRef info = url != NULL ? CFBundleCopyInfoDictionaryInDirectory(url) : NULL;
	CFTypeRef name = info != NULL ? CFDictionaryGetValue(info, CFSTR("CFBundleDisplayName")) : NULL;
	CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFStringRef title;
	SInt32 error = 0;
	note_t note = NULL;

	if (name == NULL && info != NULL) {
		name = CFDictionaryGetValue(info, kCFBundleNameKey);
	}
	if (name == NULL || CFGetTypeID(name) != CFStringGetTypeID()) {
		name = CFSTR("?");
	}
	title = CFStringCreateWithFormat(NULL, NULL, polish ? CFSTR("Usunąć „%@”?") : CFSTR("Remove “%@”?"), name);
	CFDictionarySetValue(d, CFSTR("AlertHeader"), title);
	CFRelease(title);
	/* SpringBoard shows the alternate button first and the default one last: the order of iOS's own question */
	CFDictionarySetValue(d, CFSTR("AlternateButtonTitle"), polish ? CFSTR("Usuń aplikację") : CFSTR("Delete App"));
	CFDictionarySetValue(d, CFSTR("DefaultButtonTitle"), polish ? CFSTR("Anuluj") : CFSTR("Cancel"));
	if (may_hide) {
		CFDictionarySetValue(d, CFSTR("OtherButtonTitle"), polish ? CFSTR("Usuń z ekranu początkowego") : CFSTR("Remove from Home Screen"));
		CFDictionarySetValue(d, CFSTR("AlertMessage"), polish ?
		    CFSTR("Usunięcie aplikacji kasuje ją z telefonu. Usunięcie z ekranu początkowego zostawia ją w bibliotece aplikacji.") :
		    CFSTR("Deleting the app removes it from the phone. Removing it from the Home Screen keeps it in the App Library."));
	} else {
		CFDictionarySetValue(d, CFSTR("AlertMessage"), polish ? CFSTR("Aplikacja zostanie usunięta z telefonu.") :
		    CFSTR("The app will be deleted from the phone."));
	}
	if (create != NULL && wait != NULL) {
		note = create(NULL, 0, 3 /* kCFUserNotificationPlainAlertLevel */, &error, d);
	}
	CFRelease(d);
	if (info != NULL) {
		CFRelease(info);
	}
	if (url != NULL) {
		CFRelease(url);
	}
	if (languages != NULL) {
		CFRelease(languages);
	}
	if (note == NULL || error != 0) {
		say("hakios: uninstall: the question could not be shown (%d)\n", (int)error);
		if (note != NULL) {
			CFRelease(note);
		}
		return false;
	}
	then = Block_copy(then);
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		CFOptionFlags flags = 3;
		SInt32 r = wait(note, 0, &flags);
		enum sideload_choice choice = r != 0 ? SIDELOAD_KEEP : (flags & 3) == 1 ? SIDELOAD_DELETE : (flags & 3) == 2 ? SIDELOAD_HIDE : SIDELOAD_KEEP;

		CFRelease(note);
		dispatch_async(dispatch_get_main_queue(), ^{
			then(choice);
			Block_release(then);
		});
	});
	return true;
}

/* true: the request was one of ours and has been, or will be, answered. false: it is for SpringBoard's own code */
static bool
sideload_request(id bundle_id, bool may_hide, id completion)
{
	char *path = sideload_find(bundle_id);
	CFNumberRef number = bundle_id != NULL ? CFDictionaryGetValue(sideload_deleted, bundle_id) : NULL;
	uint64_t inode = 0;

	if (number != NULL) {
		(void)CFNumberGetValue(number, kCFNumberSInt64Type, &inode);
		if (path == NULL || sideload_inode(path) == inode) {    /* the one that is deleted, asked for again */
			free(path);
			if (completion != NULL) {
				((sideload_answer_t)completion)(YES, NO, NULL);
			}
			return true;
		}
		CFDictionaryRemoveValue(sideload_deleted, bundle_id);
	}
	if (path == NULL) {
		return false;
	}

	sideload_answer_t answer = completion != NULL ? Block_copy((sideload_answer_t)completion) : NULL;
	CFStringRef wanted = CFStringCreateCopy(NULL, (CFStringRef)bundle_id);
	void (^finish)(enum sideload_choice) = ^(enum sideload_choice choice) {
		if (choice == SIDELOAD_DELETE && sideload_inode(path) != 0) {
			sideload_delete_later(wanted, path);
		}
		if (answer != NULL) {
			answer(choice == SIDELOAD_DELETE, choice == SIDELOAD_HIDE, NULL);
			Block_release(answer);
		}
		CFRelease(wanted);
		free(path);
	};

	if (sideload_asking) {                  /* one question at a time */
		finish(SIDELOAD_KEEP);
		return true;
	}
	sideload_asking = true;
	if (!sideload_ask(path, may_hide, ^(enum sideload_choice choice) {
		sideload_asking = false;
		say("hakios: uninstall: %s: %s\n", path, choice == SIDELOAD_DELETE ? "delete" : choice == SIDELOAD_HIDE ? "off the Home Screen" : "keep");
		finish(choice);
	})) {
		sideload_asking = false;
		finish(SIDELOAD_KEEP);
	}
	return true;
}

static void (*original_request_uninstall)(id, SEL, id, id, id);
static void (*original_source_uninstall)(id, SEL, id, id, id);

static void
request_uninstall(id self, SEL selector, id bundle_id, id options, id completion)
{
	/* (options: a bit mask; bit 0: the icon is on the Home Screen, so that it can be taken off) */
	if (!sideload_request(bundle_id, ((uintptr_t)options & 1) != 0, completion)) {
		original_request_uninstall(self, selector, bundle_id, options, completion);
	}
}

static void
source_uninstall(id self, SEL selector, id bundle_id, id options, id completion)
{
	if (!sideload_request(bundle_id, false /* (its caller looks at "deleted" alone) */, completion)) {
		original_source_uninstall(self, selector, bundle_id, options, completion);
	}
}

/*
 * From the constructor, and again as images come: SpringBoardHome's classes may be later than this library. All six or none:
 * what is known of the arguments and of the completion block is 20F66's, so another method in one of these places (another
 * Darwin userland, a tweak) leaves Remove App as Apple made it.
 */
static void
sideload_uninstall_install(void)
{
	static const struct {
		const char *class_name, *selector;
		uintptr_t at;
		IMP ours;
	} methods[] = {
		{ "SBApplication", "isUninstallSupported", 0x1c4b23b40UL, (IMP)application_uninstallable },
		{ "SBIconController", "isUninstallSupportedForIcon:", 0x1c4be8084UL, (IMP)icon_uninstallable_for },
		{ "SBLeafIcon", "isUninstallSupported", 0x1c4550844UL, (IMP)leaf_icon_uninstallable },
		{ "SBSpringBoardApplicationIcon", "isUninstallSupported", 0x1c4f501d4UL, (IMP)application_icon_uninstallable },
		{ "SBApplicationController", "requestUninstallApplicationWithBundleIdentifier:options:withCompletion:", 0x1c4c606c4UL,
		  (IMP)request_uninstall },
		{ "SBHApplicationDataSource", "uninstallApplicationWithBundleIdentifier:options:completion:", 0x1c45a6c40UL,
		  (IMP)source_uninstall },
	};
	enum { METHODS = sizeof(methods) / sizeof(methods[0]) };
	static bool looked;
	IMP theirs[METHODS];

	if (looked) {
		return;
	}
	for (size_t i = 0; i < METHODS; i++) {
		if (objc_getClass(methods[i].class_name) == NULL) {
			return;
		}
	}
	looked = true;
	for (size_t i = 0; i < METHODS; i++) {
		Method method = class_getInstanceMethod(objc_getClass(methods[i].class_name), sel_registerName(methods[i].selector));

		theirs[i] = method != NULL ? method_getImplementation(method) : NULL;
		if (theirs[i] == NULL || (uintptr_t)theirs[i] != methods[i].at + slide) {
			say("hakios: uninstall: -[%s %s] is not 20F66's: Remove App left as it is\n", methods[i].class_name, methods[i].selector);
			return;
		}
	}
	original_application_uninstallable = (BOOL (*)(id, SEL))theirs[0];
	original_icon_uninstallable_for = (BOOL (*)(id, SEL, id))theirs[1];
	original_leaf_icon_uninstallable = (BOOL (*)(id, SEL))theirs[2];
	original_application_icon_uninstallable = (BOOL (*)(id, SEL))theirs[3];
	original_request_uninstall = (void (*)(id, SEL, id, id, id))theirs[4];
	original_source_uninstall = (void (*)(id, SEL, id, id, id))theirs[5];
	sideload_deleted = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	for (size_t i = 0; i < METHODS; i++) {
		(void)replace_method(methods[i].class_name, methods[i].selector, methods[i].at, methods[i].ours);
	}
}

#endif /* _SIDELOAD_UNINSTALL_H_ */
