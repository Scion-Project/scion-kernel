/*
 * finger_unlock.h: the part of inject_sb.c for the Galaxy S9's fingerprint reader at the lock screen (docs/fingerprint-unlock.md).
 * From jacobjjcc's s9-ios-fingerprint, ported by baxino (NOTICE). Included by inject_sb.c alone, after say() and replace_method().
 */
#ifndef _FINGER_UNLOCK_H_
#define _FINGER_UNLOCK_H_

#include "../../drivers/soc/exynos/hakios.fptest.h"

/*
 * The Galaxy S9's fingerprint reader at the lock screen, the way an iPhone 8 with "Rest Finger to Open" does it: the saved finger opens
 * to where the phone was, another one shakes the lock and from the third on brings the keypad. docs/fingerprint-unlock.md.
 *
 * The kernel does the work (hakios.exynos_tee.c): it looks for the finger while the phone is locked and lit, and it has unlocked the key
 * store by the time this hears of it. So nothing here can unlock anything, and nothing here is told to iOS as Touch ID: SpringBoard is
 * asked for what it does itself after a fingerprint, -[SBLockScreenManager _attemptUnlockWithPasscode:mesa:finishUIUnlock:] with no
 * passcode, which looks whether the device is unlocked and does nothing if it is not. The passcode's own way is not touched.
 *
 * Settings' page (touchid_settings.m) has the switch: "unlock" in com.hakios.touchid, on when absent, and posts com.hakios.touchid.changed.
 * The state of com.hakios.touchid.canunlock tells it that this is here.
 */
#define FINGER_PREFERENCES      CFSTR("com.hakios.touchid")
#define FINGER_SHOW_PASSCODE    3u              /* other fingers in a row; iOS's own numbers: -[CSLockScreenMesaSettings setDefaultValues] */

static id
lock_screen_manager(void)
{
	Class cls = objc_getClass("SBLockScreenManager");
	SEL shared = sel_registerName("sharedInstance");

	return cls != NULL && class_getClassMethod(cls, shared) != NULL ? ((id (*)(Class, SEL))objc_msgSend)(cls, shared) : NULL;
}

static bool
finger_answers(id object, const char *name)
{
	return object != NULL && class_getInstanceMethod(object_getClass(object), sel_registerName(name)) != NULL;
}

static BOOL
finger_opens(void)
{
	static const char attempt[] = "_attemptUnlockWithPasscode:mesa:finishUIUnlock:";
	static const char forget[] = "_invalidateCachedPasscodeLockState";
	id manager = lock_screen_manager(), authentication;
	BOOL done;

	if (!finger_answers(manager, attempt) || !finger_answers(manager, "_userAuthController")) {
		say("hakios: finger: SBLockScreenManager is not what it was: swipe to open\n");
		return YES;             /* (asking again changes nothing) */
	}
	/* it may still have the answer "locked" of a moment ago */
	authentication = ((id (*)(id, SEL))objc_msgSend)(manager, sel_registerName("_userAuthController"));
	if (finger_answers(authentication, forget)) {
		((void (*)(id, SEL))objc_msgSend)(authentication, sel_registerName(forget));
	}
	done = ((BOOL (*)(id, SEL, id, BOOL, BOOL))objc_msgSend)(manager, sel_registerName(attempt), NULL, YES, YES);
	say("hakios: finger: the saved one: opening, answer %d\n", done);
	return done;
}

/*
 * ... and what it says there, as an iPhone with a Touch ID sensor does. iOS 16.5 still has the words and draws them itself; what it lacks
 * is the answer that there is such a sensor, which it takes from BiometricKit for everything at once. So only the words are changed, by
 * what the kernel says of the finger at that moment:
 *   -[CSTeachableMomentsContainerViewController _updateText:]  the line at the bottom: "Rest finger to open" for "Swipe up to unlock"
 *   -[CSTeachableMomentsContainerViewController _addTextAnimation]  ... which then stays, where the swipe's fades in and out
 *   -[SBUIPasscodeLockViewBase _defaultStatusText]             the keypad's title: "Touch ID or Enter Passcode", or why it is the passcode
 */
#define TRY_AGAIN_SECONDS       2
#define BOTTOM_UP               (-33.0)         /* points: the last value of -[... _textPositionAnimationWithDuration:beginTime:] */

static void (*original_bottom_text)(id self, SEL selector, id text);
static void (*original_bottom_animation)(id self, SEL selector);
static id (*original_keypad_title)(id self, SEL selector);
static bool bottom_stays;                       /* the line at the bottom is ours now */
static id bottom_line, keypad;                  /* weak: the ones on the display, main thread only */
static bool try_again;                          /* another finger was there a moment ago */
static unsigned try_again_count;

/* enum finger_may; FINGER_M_OFF where the kernel does not answer */
static uint32_t
finger_may_open(void)
{
	struct hakios_finger_unlock now;
	size_t size = sizeof(now);

	return sysctlbyname("kern.hakios.finger_event", &now, &size, NULL, 0) == 0 && size >= sizeof(now) &&
	    now.version == FINGER_UNLOCK_VERSION ? now.may : FINGER_M_OFF;
}

/* A text of SpringBoardUIServices, in the phone's language. NULL if it is not there. */
static id
keypad_text(const char *name)
{
	Class cls = objc_getClass("SBUIPasscodeLockViewBase"), strings = objc_getClass("NSString");
	SEL make = sel_registerName("stringWithUTF8String:");
	id bundle = cls != NULL ? ((id (*)(Class, SEL, Class))objc_msgSend)(objc_getClass("NSBundle"), sel_registerName("bundleForClass:"), cls) : NULL;
	id key = ((id (*)(Class, SEL, const char *))objc_msgSend)(strings, make, name), text;

	if (bundle == NULL) {
		return NULL;
	}
	text = ((id (*)(id, SEL, id, id, id))objc_msgSend)(bundle, sel_registerName("localizedStringForKey:value:table:"), key, NULL,
	    ((id (*)(Class, SEL, const char *))objc_msgSend)(strings, make, "SpringBoardUIServices"));
	return text != NULL && !((BOOL (*)(id, SEL, id))objc_msgSend)(text, sel_registerName("isEqualToString:"), key) ? text : NULL;
}

/*
 * The view around the line has no alpha of its own (0) and rests on the bar at the bottom; iOS's animations add to both. So a line that
 * stays has to be lit, and put where they end.
 */
struct transform {
	double m[16];           /* CATransform3D */
};
static void
finger_bottom_alpha(id self)
{
	id view = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("teachableMomentsContainerView"));

	if (finger_answers(view, "callToActionLabelContainerView")) {
		view = ((id (*)(id, SEL))objc_msgSend)(view, sel_registerName("callToActionLabelContainerView"));
		if (view != NULL) {
			struct transform up = { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, bottom_stays ? BOTTOM_UP : 0, 0, 1 } };

			((void (*)(id, SEL, double))objc_msgSend)(view, sel_registerName("setAlpha:"), bottom_stays ? 1 : 0);
			view = ((id (*)(id, SEL))objc_msgSend)(view, sel_registerName("layer"));
			((void (*)(id, SEL, struct transform))objc_msgSend)(view, sel_registerName("setSublayerTransform:"), up);
		}
	}
}

static void
finger_bottom_text(id self, SEL selector, id text)
{
	id ours = NULL;

	objc_storeWeak(&bottom_line, self);
	if (text != NULL && finger_may_open() == FINGER_M_YES) {
		ours = try_again ? keypad_text("PASSCODE_ENTRY_PROMPT_RETRY") : NULL;
		if (ours == NULL) {
			ours = ((id (*)(Class, SEL, const char *))objc_msgSend)(objc_getClass("NSString"),
			    sel_registerName("stringWithUTF8String:"), "Rest finger to open");
		}
	}
	original_bottom_text(self, selector, ours != NULL ? ours : text);
	bottom_stays = ours != NULL;
	finger_bottom_alpha(self);
}

/* Some seconds after each wake, and again and again. */
static void
finger_bottom_animation(id self, SEL selector)
{
	if (bottom_stays != (finger_may_open() == FINGER_M_YES)) {
		((void (*)(id, SEL))objc_msgSend)(self, sel_registerName("_updateTextLabel"));
	}
	if (!bottom_stays) {
		original_bottom_animation(self, selector);
	}
}

static id
finger_keypad_title(id self, SEL selector)
{
	const char *name;
	id ours;

	objc_storeWeak(&keypad, self);
	switch (finger_may_open()) {
	case FINGER_M_YES:
		name = try_again ? "PASSCODE_ENTRY_PROMPT_RETRY" : "PASSCODE_MESA_ENTRY_PROMPT";
		break;
	case FINGER_M_NEW:
	case FINGER_M_TOO_MANY:
	case FINGER_M_TOO_LONG:
		name = "MESA_NEEDS_PASSCODE";
		break;
	default:                /* after a restart too: iOS says that itself, under "Enter Passcode" */
		return original_keypad_title(self, selector);
	}
	ours = keypad_text(name);
	return ours != NULL ? ours : original_keypad_title(self, selector);
}

/* The words again, where they are on the display. */
static void
finger_words(void)
{
	id line = objc_loadWeak(&bottom_line), pad = objc_loadWeak(&keypad);

	if (finger_answers(line, "_updateTextLabel")) {
		((void (*)(id, SEL))objc_msgSend)(line, sel_registerName("_updateTextLabel"));
	}
	if (finger_answers(pad, "updateStatusTextAnimated:")) {
		((void (*)(id, SEL, BOOL))objc_msgSend)(pad, sel_registerName("updateStatusTextAnimated:"), YES);
	}
}

static void
finger_says_try_again(void)
{
	unsigned count = ++try_again_count;

	try_again = true;
	finger_words();
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, TRY_AGAIN_SECONDS * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
		if (count == try_again_count) {
			try_again = false;
			finger_words();
		}
	});
}

static void
finger_words_start(void)
{
	original_bottom_text = (void (*)(id, SEL, id))replace_method("CSTeachableMomentsContainerViewController", "_updateText:",
	    0x1c4863ed0UL, (IMP)finger_bottom_text);
	if (original_bottom_text != NULL) {
		original_bottom_animation = (void (*)(id, SEL))replace_method("CSTeachableMomentsContainerViewController",
		    "_addTextAnimation", 0x1c48d8d34UL, (IMP)finger_bottom_animation);
	}
	original_keypad_title = (id (*)(id, SEL))replace_method("SBUIPasscodeLockViewBase", "_defaultStatusText",
	    0x1a33b70c4UL, (IMP)finger_keypad_title);
	finger_words();
}

static void
finger_refused(unsigned misses)
{
	static const char show[] = "_handleAuthenticationFeedback:";
	Class cls = objc_getClass("SBAuthenticationFeedback");
	SEL make = sel_registerName("initForFailureShowingPasscode:");
	id manager = lock_screen_manager(), feedback;
	Ivar vibrates;

	say("hakios: finger: another one, %u in a row\n", misses);
	finger_says_try_again();
	if (!finger_answers(manager, show) || !finger_answers(manager, "isUILocked") || cls == NULL || class_getInstanceMethod(cls, make) == NULL ||
	    !((BOOL (*)(id, SEL))objc_msgSend)(manager, sel_registerName("isUILocked"))) {
		return;
	}
	feedback = ((id (*)(id, SEL, BOOL))objc_msgSend)(((id (*)(Class, SEL))objc_msgSend)(cls, sel_registerName("alloc")), make,
	    misses >= FINGER_SHOW_PASSCODE);
	if (feedback == NULL) {
		return;
	}
	vibrates = class_getInstanceVariable(cls, "_vibrate");
	if (vibrates != NULL) {
		*((char *)feedback + ivar_getOffset(vibrates)) = misses >= FINGER_SHOW_PASSCODE;
	}
	((void (*)(id, SEL, id))objc_msgSend)(manager, sel_registerName(show), feedback);
	((void (*)(id, SEL))objc_msgSend)(feedback, sel_registerName("release"));
}

/* The switch, from the preferences to the kernel. False: this kernel has no such thing. */
static bool
finger_switch(void)
{
	Boolean there = false, on;
	int value;

	CFPreferencesAppSynchronize(FINGER_PREFERENCES);
	on = CFPreferencesGetAppBooleanValue(CFSTR("unlock"), FINGER_PREFERENCES, &there);
	value = !there || on;
	if (sysctlbyname("kern.hakios.finger_unlock", NULL, NULL, &value, sizeof(value)) != 0) {
		say("hakios: finger: kern.hakios.finger_unlock: %s\n", strerror(errno));
		return false;
	}
	say("hakios: finger: unlocking is %s\n", value ? "on" : "off");
	return true;
}

/* The dark screen lit, as SpringBoard does it for a key. */
static void
finger_lights(void)
{
	Class cls = objc_getClass("SBBacklightController");
	SEL shared = sel_registerName("sharedInstance"), light = sel_registerName("turnOnScreenFullyWithBacklightSource:");
	id backlight = cls != NULL && class_getClassMethod(cls, shared) != NULL ? ((id (*)(Class, SEL))objc_msgSend)(cls, shared) : NULL;

	if (backlight == NULL || class_getInstanceMethod(object_getClass(backlight), light) == NULL) {
		say("hakios: finger: SBBacklightController is not what it was: the screen stays dark\n");
		return;
	}
	((void (*)(id, SEL, long))objc_msgSend)(backlight, light, 1);
}

/*
 * After a finger in the dark: the screen lit, and the lock screen opened as soon as it lets itself be. It needs a moment after the
 * backlight and says no until then, so it is asked again, a second and a half in all.
 */
#define DARK_FIRST_MS           250
#define DARK_AGAIN_MS           150
#define DARK_TRIES              9

static void
finger_opens_soon(unsigned wait, unsigned tries)
{
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)wait * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
		if (!finger_opens() && tries > 1) {
			finger_opens_soon(DARK_AGAIN_MS, tries - 1);
		}
	});
}

/* The kernel answers when something happened. A finger that opened the phone is acted on at once or not at all. */
static void *
finger_watch(__unused void *argument)
{
	struct hakios_finger_unlock now;
	size_t size = sizeof(now);
	uint32_t seen;

	pthread_setname_np("hakios finger");
	if (sysctlbyname("kern.hakios.finger_event", &now, &size, NULL, 0) != 0 || size < sizeof(now) || now.version != FINGER_UNLOCK_VERSION) {
		say("hakios: finger: kern.hakios.finger_event is not the one known here\n");
		return NULL;
	}
	for (seen = now.events;;) {
		size = sizeof(now);
		if (sysctlbyname("kern.hakios.finger_event", &now, &size, &seen, sizeof(seen)) != 0) {
			if (errno != EINTR) {
				say("hakios: finger: kern.hakios.finger_event: %s\n", strerror(errno));
				sleep(5);
			}
			continue;
		}
		if (now.events == seen) {
			continue;
		}
		seen = now.events;
		if (now.last == FINGER_E_OPENED) {
			if (now.dark != 0) {
				/* the kernel matched in the dark, as it may: nothing can be shown until the screen is lit */
				say("hakios: finger: the saved one in the dark: the screen first\n");
				dispatch_async(dispatch_get_main_queue(), ^{
					finger_lights();
					finger_opens_soon(DARK_FIRST_MS, DARK_TRIES);
				});
			} else {
				dispatch_async(dispatch_get_main_queue(), ^{
					(void)finger_opens();
				});
			}
		} else if (now.last == FINGER_E_OTHER) {
			unsigned misses = now.misses;

			dispatch_async(dispatch_get_main_queue(), ^{
				finger_refused(misses);
			});
		}
	}
	return NULL;
}

static void
finger_start(void)
{
	static int changed, can;
	pthread_t thread;

	if (!finger_switch() || pthread_create(&thread, NULL, finger_watch, NULL) != 0) {
		return;
	}
	pthread_detach(thread);
	finger_words_start();
	notify_register_dispatch("com.hakios.touchid.changed", &changed, dispatch_get_main_queue(), ^(__unused int t) {
		finger_switch();
	});
	if (notify_register_check("com.hakios.touchid.canunlock", &can) == NOTIFY_STATUS_OK) {
		notify_set_state(can, 1);
		notify_post("com.hakios.touchid.canunlock");
	}
}

#endif
