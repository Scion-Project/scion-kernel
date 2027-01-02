/* SPDX-License-Identifier: MIT-0 */
/*
 * call_screen.h: the part of inject_sb.c for the Galaxy S9's calls. There is no CommCenter and no callservicesd in the 16.5 image, so
 * SpringBoard itself does what the phone must: an incoming call wakes the screen, rings and vibrates and has a screen of its own over
 * the lock screen; a call made in the Phone app (phone_dial.h) has one too; one that nobody took leaves an alert; each goes into the
 * Phone app's list. The call's state is read from the kernel twice a second (kern.hakios.cellular_call), and everything else is asked of
 * telephonyd (call_client.h). Numbers are shown, never logged. Included by inject_sb.c alone, after replace_method() and call_client.h.
 */
#ifndef CALL_SCREEN_H
#define CALL_SCREEN_H

#include "call_history.h"

typedef void *cf_note_t;
static cf_note_t (*note_create)(CFAllocatorRef, CFTimeInterval, CFOptionFlags, SInt32 *, CFDictionaryRef);
static SInt32 (*note_wait)(cf_note_t, CFTimeInterval, CFOptionFlags *);
static void (*sound_play)(uint32_t);
static int32_t (*sound_create)(CFURLRef, uint32_t *);
static int32_t (*sound_dispose)(uint32_t);
static int32_t (*sound_stop)(uint32_t, bool);   /* private; what TUSoundPlayer stops a ringtone with */
static int32_t (*sound_on_end)(uint32_t, CFRunLoopRef, CFStringRef, void (*)(uint32_t, void *), void *);
static uint32_t ring_id;                /* the ringtone's system sound while it rings, 0 none */
static int ringing_now;

static const char *const ringtones[] = { "/Library/Ringtones/Opening.m4r", "/Library/Ringtones/Reflection.m4r",
	"/Library/Ringtones/Marimba.m4r", "/System/Library/Audio/UISounds/alarm.caf", NULL };

static void
call_ui_init(void)
{
	void *at = dlopen("/System/Library/Frameworks/AudioToolbox.framework/AudioToolbox", RTLD_LAZY);
	void *cf = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_LAZY);

	if (at != NULL) {
		sound_play = (void (*)(uint32_t))dlsym(at, "AudioServicesPlaySystemSound");
		sound_create = (int32_t (*)(CFURLRef, uint32_t *))dlsym(at, "AudioServicesCreateSystemSoundID");
		sound_dispose = (int32_t (*)(uint32_t))dlsym(at, "AudioServicesDisposeSystemSoundID");
		sound_stop = (int32_t (*)(uint32_t, bool))dlsym(at, "AudioServicesStopSystemSound");
		sound_on_end = (int32_t (*)(uint32_t, CFRunLoopRef, CFStringRef, void (*)(uint32_t, void *), void *))dlsym(at,
		    "AudioServicesAddSystemSoundCompletion");
	}
	if (cf != NULL) {
		note_create = (cf_note_t (*)(CFAllocatorRef, CFTimeInterval, CFOptionFlags, SInt32 *, CFDictionaryRef))dlsym(cf,
		    "CFUserNotificationCreate");
		note_wait = (SInt32 (*)(cf_note_t, CFTimeInterval, CFOptionFlags *))dlsym(cf, "CFUserNotificationReceiveResponse");
	}
	say("hakios: calls: sounds %s, alerts %s\n", sound_play && sound_create ? "yes" : "NO", note_create && note_wait ? "yes" : "NO");
}

static void
screen_wake(void)
{
	Class bl_cls = objc_getClass("SBBacklightController");
	SEL wake_sel = sel_registerName("turnOnScreenFullyWithBacklightSource:");

	if (bl_cls != Nil && class_getClassMethod(bl_cls, sel_registerName("sharedInstance")) != NULL) {
		id bl = ((id (*)(Class, SEL))objc_msgSend)(bl_cls, sel_registerName("sharedInstance"));

		if (bl != nil && class_getInstanceMethod(object_getClass(bl), wake_sel) != NULL) {
			((void (*)(id, SEL, long))objc_msgSend)(bl, wake_sel, 1);
			say("hakios: calls: the screen woken (SBBacklightController)\n");
			return;
		}
	}
	/* 16.5 without that controller: the kernel's side button, but only when the screen is dark (a press would darken it) */
	int dark = sysctl_int("kern.hakios.screen_dark");

	say("hakios: calls: no SBBacklightController wake; the screen %s\n", dark > 0 ? "dark: the side button pressed" :
	    dark == 0 ? "lit" : "state unknown");
	if (dark > 0) {
		int one = 1;

		(void)sysctlbyname("kern.hakios.press_lock", NULL, NULL, &one, sizeof(one));
	}
}

static void ring_again(uint32_t id, void *unused);

static void
ring_start(void)
{
	if (sound_create == NULL || sound_play == NULL) {
		return;
	}
	for (unsigned i = 0; ring_id == 0 && ringtones[i] != NULL; i++) {
		if (access(ringtones[i], R_OK) == 0) {
			CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)ringtones[i], (CFIndex)strlen(ringtones[i]), false);

			if (url != NULL) {
				uint32_t id = 0;

				if (sound_create(url, &id) == 0 && id != 0) {
					ring_id = id;
					say("hakios: calls: ringtone %s\n", ringtones[i]);
				}
				CFRelease(url);
			}
		}
	}
	if (ring_id == 0) {
		say("hakios: calls: no ringtone file: the alarm sound 1005\n");
		sound_play(1005);
		return;
	}
	if (sound_on_end != NULL) {
		(void)sound_on_end(ring_id, CFRunLoopGetMain(), kCFRunLoopCommonModes, ring_again, NULL);
	}
	sound_play(ring_id);
}

static void
ring_again(uint32_t id, __unused void *unused)
{
	if (ringing_now == 1 && id == ring_id && sound_play != NULL) {
		sound_play(id);
	}
}

static void
ring_stop(void)
{
	uint32_t id = ring_id;

	ring_id = 0;            /* first: ring_again() must not start it anew */
	if (id == 0) {
		return;
	}
	if (sound_stop != NULL) {       /* disposing alone lets a sound that plays go on to its end */
		int32_t err = sound_stop(id, true);

		say("hakios: calls: the ringtone stopped (%d)\n", (int)err);
	} else {
		say("hakios: calls: no AudioServicesStopSystemSound: the ringtone plays to its end\n");
	}
	if (sound_dispose != NULL) {
		(void)sound_dispose(id);
	}
}

/* an alert with OK, over the lock screen too; `seen` once OK was pressed */
static void
call_alert(CFStringRef header, CFStringRef message, void (^seen)(void))
{
	CFMutableDictionaryRef d;
	SInt32 err = 0;
	cf_note_t note;

	if (note_create == NULL || note_wait == NULL) {
		return;
	}
	d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFDictionarySetValue(d, CFSTR("AlertHeader"), header);
	CFDictionarySetValue(d, CFSTR("AlertMessage"), message);
	CFDictionarySetValue(d, CFSTR("DefaultButtonTitle"), CFSTR("OK"));
	CFDictionarySetValue(d, CFSTR("SBUserNotificationLockScreenAlertHeader"), header);
	CFDictionarySetValue(d, CFSTR("SBUserNotificationLockScreenAlertMessage"), message);
	CFDictionarySetValue(d, CFSTR("SBUserNotificationDismissOnLock"), kCFBooleanFalse);
	CFDictionarySetValue(d, CFSTR("SBUserNotificationDontDismissOnUnlock"), kCFBooleanTrue);
	CFDictionarySetValue(d, CFSTR("SBUserNotificationAllowMenuButtonDismissal"), kCFBooleanFalse);
	note = note_create(NULL, 0, 3 /* kCFUserNotificationPlainAlertLevel */, &err, d);
	CFRelease(d);
	if (note == NULL) {
		say("hakios: calls: the alert was not made (%d)\n", (int)err);
		return;
	}
	/* a thread's worth of waiting each: one alert must not hold up the history or the next one */
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
		CFOptionFlags flags = 0;

		if (note_wait(note, 0, &flags) == 0 && seen != NULL) {
			seen();
		}
		CFRelease(note);
	});
}

/* said once on each phone, before anybody needs one: the first time that the modem has a network */
static void
call_no_emergency_once(void)
{
	static CFStringRef const key = CFSTR("NoEmergencyCallsSeen"), app = CFSTR("com.hakios.calls");
	static bool asked;

	if (asked || sysctl_int("kern.hakios.cellular_registered") <= 0) {
		return;
	}
	asked = true;
	if (!CFPreferencesGetAppBooleanValue(key, app, NULL)) {
		call_alert(NO_EMERGENCY_TITLE, NO_EMERGENCY_TEXT, ^{
			CFPreferencesSetAppValue(key, kCFBooleanTrue, app);
			(void)CFPreferencesAppSynchronize(app);
		});
	}
}

/*
 * The call's screen, laid out as iOS 16.5's own, in a window of SpringBoard's above the lock screen (the phone stays locked):
 * incoming: the number, "Silence" where iOS has "Remind Me", red "Decline", green "Accept";
 * outgoing or answered: the number, "calling..." then the call's time, the six round buttons (three of them greyed), the red end button.
 */
static unsigned call_windows;           /* how many there have been: which one a late answer is for */
static id call_window, call_number_label, call_status_label, call_target, call_grid, call_pad;
static id call_silence_button;          /* the incoming screen's, nil without one */
static bool call_silenced;              /* by that button or a volume key: the button can undo it */
static int call_window_outgoing;
static bool call_muted, call_on_speaker;
static char call_digits[40];            /* the keypad's keys pressed in this call, shown where the number is */

static id
ui_make(const char *cls, CGRect frame)
{
	id o = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass(cls), sel_registerName("alloc"));

	return ((id (*)(id, SEL, CGRect))objc_msgSend)(o, sel_registerName("initWithFrame:"), frame);
}

static id
ui_color(double r, double g, double b, double a)
{
	return ((id (*)(id, SEL, double, double, double, double))objc_msgSend)((id)objc_getClass("UIColor"),
	    sel_registerName("colorWithRed:green:blue:alpha:"), r, g, b, a);
}

static id
ui_font(double size, double weight)
{
	return ((id (*)(id, SEL, double, double))objc_msgSend)((id)objc_getClass("UIFont"),
	    sel_registerName("systemFontOfSize:weight:"), size, weight);
}

static id
ui_label(id parent, CGRect frame, CFStringRef text, double size, double weight, double alpha)
{
	id label = ui_make("UILabel", frame);

	((void (*)(id, SEL, id))objc_msgSend)(label, sel_registerName("setText:"), (id)text);
	((void (*)(id, SEL, id))objc_msgSend)(label, sel_registerName("setTextColor:"), ui_color(1, 1, 1, alpha));
	((void (*)(id, SEL, id))objc_msgSend)(label, sel_registerName("setFont:"), ui_font(size, weight));
	((void (*)(id, SEL, long))objc_msgSend)(label, sel_registerName("setTextAlignment:"), 1 /* center */);
	((void (*)(id, SEL, BOOL))objc_msgSend)(label, sel_registerName("setAdjustsFontSizeToFitWidth:"), YES);
	((void (*)(id, SEL, id))objc_msgSend)(parent, sel_registerName("addSubview:"), label);
	((void (*)(id, SEL))objc_msgSend)(label, sel_registerName("release"));
	return label;
}

/* a round button around its centre: d across, an SF Symbol in it (white), its caption under it; no action: greyed */
static id
ui_round_button(id parent, double cx, double cy, double d, id color, const char *symbol, double symbol_size,
    CFStringRef caption, const char *action)
{
	id button = ((id (*)(id, SEL, long))objc_msgSend)((id)objc_getClass("UIButton"), sel_registerName("buttonWithType:"), 0);
	id layer, image = nil;
	Class image_cls = objc_getClass("UIImage"), config_cls = objc_getClass("UIImageSymbolConfiguration");
	id name = ((id (*)(id, SEL, const char *))objc_msgSend)((id)objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), symbol);

	((void (*)(id, SEL, CGRect))objc_msgSend)(button, sel_registerName("setFrame:"), CGRectMake(cx - d / 2, cy - d / 2, d, d));
	((void (*)(id, SEL, id))objc_msgSend)(button, sel_registerName("setBackgroundColor:"), color);
	layer = ((id (*)(id, SEL))objc_msgSend)(button, sel_registerName("layer"));
	((void (*)(id, SEL, double))objc_msgSend)(layer, sel_registerName("setCornerRadius:"), d / 2);
	if (config_cls != Nil && class_getClassMethod(image_cls, sel_registerName("systemImageNamed:withConfiguration:")) != NULL) {
		id config = ((id (*)(id, SEL, double))objc_msgSend)((id)config_cls, sel_registerName("configurationWithPointSize:"), symbol_size);

		image = ((id (*)(id, SEL, id, id))objc_msgSend)((id)image_cls, sel_registerName("systemImageNamed:withConfiguration:"), name, config);
	}
	if (image != nil) {
		((void (*)(id, SEL, id, unsigned long))objc_msgSend)(button, sel_registerName("setImage:forState:"), image, 0);
		((void (*)(id, SEL, id))objc_msgSend)(button, sel_registerName("setTintColor:"), ui_color(1, 1, 1, 1));
	}
	if (action != NULL) {
		((void (*)(id, SEL, id, SEL, unsigned long))objc_msgSend)(button, sel_registerName("addTarget:action:forControlEvents:"),
		    call_target, sel_registerName(action), 1UL << 6 /* UIControlEventTouchUpInside */);
	} else {
		((void (*)(id, SEL, BOOL))objc_msgSend)(button, sel_registerName("setEnabled:"), NO);
		((void (*)(id, SEL, double))objc_msgSend)(button, sel_registerName("setAlpha:"), 0.4);
	}
	((void (*)(id, SEL, id))objc_msgSend)(parent, sel_registerName("addSubview:"), button);
	if (caption != NULL) {
		ui_label(parent, CGRectMake(cx - d / 2 - 24, cy + d / 2 + 6, d + 48, 20), caption, 14, 0.0, action != NULL ? 1.0 : 0.45);
	}
	return button;
}

static void
call_screen_decline(__unused id self, __unused SEL cmd, __unused id sender)
{
	say("hakios: calls: the red button pressed on the call screen: the call ended\n");
	call_silenced = false;
	ringing_now = 2;
	ring_stop();
	call_ask("hangup", NULL, 1, NULL);
}

static void
call_screen_answer(__unused id self, __unused SEL cmd, __unused id sender)
{
	call_silenced = false;
	ringing_now = 2;
	ring_stop();
	call_ask("answer", NULL, 1, ^(int error, __unused const char *number) {
		say("hakios: calls: \"Accept\" pressed on the call screen: %s (%d)\n", error == 0 ? "answering" : "NOT answered", error);
	});
}

/* a round button of the six shown on (white, its symbol dark) or off (grey, its symbol white) */
static void
call_button_lit(id button, bool on)
{
	((void (*)(id, SEL, id))objc_msgSend)(button, sel_registerName("setBackgroundColor:"),
	    on ? ui_color(1, 1, 1, 1) : ui_color(1, 1, 1, 0.16));
	((void (*)(id, SEL, id))objc_msgSend)(button, sel_registerName("setTintColor:"), on ? ui_color(0, 0, 0, 1) : ui_color(1, 1, 1, 1));
}

/* the button silences the ringing and, pressed again, lets it ring; a volume key (no sender) only silences, as on an iPhone */
static void
call_screen_silence(__unused id self, __unused SEL cmd, id sender)
{
	bool silence = ringing_now == 1;

	if (!silence && (!call_silenced || sender == nil)) {
		return;
	}
	say("hakios: calls: the ringing %s\n", silence ? "silenced" : "on again");
	call_silenced = silence;
	ringing_now = silence ? 2 : 1;  /* 2: still ringing on the network, quiet here */
	(silence ? ring_stop : ring_start)();
	if (call_silence_button != nil) {
		call_button_lit(call_silence_button, silence);
	}
	if (call_status_label != nil) {
		((void (*)(id, SEL, id))objc_msgSend)(call_status_label, sel_registerName("setText:"), (id)(silence ?
		    call_word(CFSTR("Incoming call – silenced"), CFSTR("Połączenie przychodzące – wyciszone")) :
		    call_word(CFSTR("Incoming call"), CFSTR("Połączenie przychodzące"))));
	}
}

/* the button lit once it is done; the call, and its window with the button, may be over by then */
static void
call_switch(const char *op, bool *flag, id button)
{
	bool on = !*flag;
	unsigned window = call_windows;

	call_ask(op, NULL, on, ^(int error, __unused const char *number) {
		if (error == 0 && call_window != nil && call_windows == window) {
			*flag = on;
			call_button_lit(button, on);
		}
		say("hakios: calls: %s %d: %d\n", op, on, error);
	});
}

static void
call_screen_mute(__unused id self, __unused SEL cmd, id sender)
{
	call_switch("mute", &call_muted, sender);
}

static void
call_screen_speaker(__unused id self, __unused SEL cmd, id sender)
{
	call_switch("speaker", &call_on_speaker, sender);
}

static void
call_screen_keypad(__unused id self, __unused SEL cmd, __unused id sender)
{
	bool show = call_pad != nil && ((BOOL (*)(id, SEL))objc_msgSend)(call_pad, sel_registerName("isHidden"));

	if (call_pad == nil || call_grid == nil) {
		return;
	}
	((void (*)(id, SEL, BOOL))objc_msgSend)(call_pad, sel_registerName("setHidden:"), !show);
	((void (*)(id, SEL, BOOL))objc_msgSend)(call_grid, sel_registerName("setHidden:"), show);
	if (show && call_digits[0] != 0 && call_number_label != nil) {
		CFStringRef t = CFStringCreateWithCString(NULL, call_digits, kCFStringEncodingUTF8);

		((void (*)(id, SEL, id))objc_msgSend)(call_number_label, sel_registerName("setText:"), (id)t);
		CFRelease(t);
	}
	say("hakios: calls: the keypad %s\n", show ? "shown" : "hidden");
}

static void
call_screen_key_down(__unused id self, __unused SEL cmd, id sender)
{
	int key = (int)((long (*)(id, SEL))objc_msgSend)(sender, sel_registerName("tag"));
	size_t n = strlen(call_digits);

	call_ask("tone", NULL, key, NULL);      /* (heard here too: ABOX's driver adds it to the call's sound) */
	if (n + 1 >= sizeof(call_digits)) {
		memmove(call_digits, call_digits + 1, n);
		n--;
	}
	call_digits[n] = (char)key;
	call_digits[n + 1] = 0;
	if (call_number_label != nil) {
		CFStringRef t = CFStringCreateWithCString(NULL, call_digits, kCFStringEncodingUTF8);

		((void (*)(id, SEL, id))objc_msgSend)(call_number_label, sel_registerName("setText:"), (id)t);
		CFRelease(t);
	}
}

static void
call_screen_key_up(__unused id self, __unused SEL cmd, __unused id sender)
{
	call_ask("tone", NULL, 0, NULL);
}

static id
call_view(id parent, CGRect frame)
{
	id v = ui_make("UIView", frame);

	((void (*)(id, SEL, id))objc_msgSend)(v, sel_registerName("setBackgroundColor:"), ui_color(0, 0, 0, 0));
	((void (*)(id, SEL, id))objc_msgSend)(parent, sel_registerName("addSubview:"), v);
	((void (*)(id, SEL))objc_msgSend)(v, sel_registerName("release"));
	return v;
}

/* the keypad, as iOS's in a call: 1-9, * 0 #, round grey keys with the digit; a tone while held */
static void
call_keypad_make(id parent, double w, double h)
{
	static const char keys[] = "123456789*0#";
	double d = 78;

	for (int i = 0; i < 12; i++) {
		double cx = w * (0.5 + 0.27 * (i % 3 - 1)), cy = h * 0.34 + (i / 3) * (d + 18);
		id b = ((id (*)(id, SEL, long))objc_msgSend)((id)objc_getClass("UIButton"), sel_registerName("buttonWithType:"), 0);
		char t[2] = { keys[i], 0 };
		CFStringRef title = CFStringCreateWithCString(NULL, t, kCFStringEncodingUTF8);

		((void (*)(id, SEL, CGRect))objc_msgSend)(b, sel_registerName("setFrame:"), CGRectMake(cx - d / 2, cy - d / 2, d, d));
		((void (*)(id, SEL, id))objc_msgSend)(b, sel_registerName("setBackgroundColor:"), ui_color(1, 1, 1, 0.16));
		((void (*)(id, SEL, double))objc_msgSend)(((id (*)(id, SEL))objc_msgSend)(b, sel_registerName("layer")),
		    sel_registerName("setCornerRadius:"), d / 2);
		((void (*)(id, SEL, id, unsigned long))objc_msgSend)(b, sel_registerName("setTitle:forState:"), (id)title, 0);
		((void (*)(id, SEL, id, unsigned long))objc_msgSend)(b, sel_registerName("setTitleColor:forState:"), ui_color(1, 1, 1, 1), 0);
		((void (*)(id, SEL, id))objc_msgSend)(((id (*)(id, SEL))objc_msgSend)(b, sel_registerName("titleLabel")),
		    sel_registerName("setFont:"), ui_font(34, 0.0));
		((void (*)(id, SEL, long))objc_msgSend)(b, sel_registerName("setTag:"), (long)keys[i]);
		((void (*)(id, SEL, id, SEL, unsigned long))objc_msgSend)(b, sel_registerName("addTarget:action:forControlEvents:"),
		    call_target, sel_registerName("keyDown:"), 1UL << 0 /* UIControlEventTouchDown */);
		((void (*)(id, SEL, id, SEL, unsigned long))objc_msgSend)(b, sel_registerName("addTarget:action:forControlEvents:"),
		    call_target, sel_registerName("keyUp:"), 1UL << 6 | 1UL << 7 | 1UL << 8 /* up inside, outside, cancelled */);
		((void (*)(id, SEL, id))objc_msgSend)(parent, sel_registerName("addSubview:"), b);
		CFRelease(title);
	}
	ui_round_button(parent, w * 0.79, h * 0.85, 60, ui_color(0, 0, 0, 0), "chevron.down", 24, call_word(CFSTR("hide"), CFSTR("ukryj")), "keypad:");
}

static void call_screen_hide(void);

/*
 * The call screen's window level: just above the lock screen (SBCoverSheetWindow), so that it covers it, and below the
 * volume HUD's window, which must show over it while the keys are pressed (10000 hid it). Every SpringBoard window is
 * looked at; the first time their classes and levels are said.
 */
static double
call_window_level(void)
{
	static bool said;
	double cover = -1, hud = -1, level;
	Class W = objc_getClass("UIWindow");
	SEL every = sel_registerName("allWindowsIncludingInternalWindows:onlyVisibleWindows:");
	id all = nil;
	unsigned long n;

	if (W != Nil && class_getClassMethod(W, every) != NULL) {
		all = ((id (*)(id, SEL, BOOL, BOOL))objc_msgSend)((id)W, every, YES, NO);
	}
	if (all == nil) {
		id app = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("UIApplication"), sel_registerName("sharedApplication"));

		all = app != nil ? ((id (*)(id, SEL))objc_msgSend)(app, sel_registerName("windows")) : nil;
	}
	n = all != nil ? ((unsigned long (*)(id, SEL))objc_msgSend)(all, sel_registerName("count")) : 0;
	for (unsigned long i = 0; i < n; i++) {
		id w = ((id (*)(id, SEL, unsigned long))objc_msgSend)(all, sel_registerName("objectAtIndex:"), i);
		const char *name = object_getClassName(w);
		double l = ((double (*)(id, SEL))objc_msgSend)(w, sel_registerName("windowLevel"));

		if (w == call_window) {
			continue;
		}
		if (!said) {
			say("hakios: calls: window %s at level %.1f\n", name, l);
		}
		if (strstr(name, "CoverSheet") != NULL && l > cover) {
			cover = l;
		}
		if ((strstr(name, "HUD") != NULL || strstr(name, "Volume") != NULL) && (hud < 0 || l < hud)) {
			hud = l;
		}
	}
	said = true;
	level = cover >= 0 ? cover + 1 : 1060;
	if (hud >= 0 && level >= hud) {
		level = hud - 0.5;
	}
	return level;
}

#include "call_volume.h"

static void
call_screen_status(CFStringRef text)
{
	if (call_status_label != nil) {
		((void (*)(id, SEL, id))objc_msgSend)(call_status_label, sel_registerName("setText:"), (id)text);
	}
}

static BOOL
call_window_secure(__unused id self, __unused SEL cmd)
{
	return YES;
}

/*
 * The call's window: a UIWindow that says it is secure, as the lock screen's are. While the phone is locked with a passcode
 * backboardd draws no other ("insecure context ... Cannot host"): the phone vibrated and there was no call to be seen.
 */
static Class
call_window_class(void)
{
	static Class cls;
	static const char *const names[] = { "_isSecure", "_shouldCreateContextAsSecure" };
	Class window = objc_getClass("UIWindow");
	bool known[2] = { false, false };

	if (cls != Nil) {
		return cls;
	}
	cls = objc_allocateClassPair(window, "HKCallWindow", 0);
	if (cls == Nil) {
		return cls = window;
	}
	for (unsigned i = 0; i < 2; i++) {
		SEL s = sel_registerName(names[i]);

		known[i] = class_getInstanceMethod(window, s) != NULL || class_getClassMethod(window, s) != NULL;
		class_addMethod(cls, s, (IMP)call_window_secure, "B16@0:8");
	}
	objc_registerClassPair(cls);
	for (unsigned i = 0; i < 2; i++) {
		class_addMethod(object_getClass((id)cls), sel_registerName(names[i]), (IMP)call_window_secure, "B16@0:8");
	}
	say("hakios: calls: the call's window is secure: UIWindow has %s: %s, %s: %s\n", names[0], known[0] ? "yes" : "NO", names[1],
	    known[1] ? "yes" : "NO");
	return cls;
}

static void
call_screen_show(CFStringRef number, bool outgoing)
{
	if (call_window != nil && call_window_outgoing == (int)outgoing) {
		if (call_pad == nil || ((BOOL (*)(id, SEL))objc_msgSend)(call_pad, sel_registerName("isHidden")) || call_digits[0] == 0) {
			((void (*)(id, SEL, id))objc_msgSend)(call_number_label, sel_registerName("setText:"), (id)number);
		}
		return;
	}
	call_screen_hide();
	if (call_target == nil) {
		Class cls = objc_allocateClassPair(objc_getClass("NSObject"), "HKCallScreenTarget", 0);

		if (cls != Nil) {
			class_addMethod(cls, sel_registerName("decline:"), (IMP)call_screen_decline, "v@:@");
			class_addMethod(cls, sel_registerName("silence:"), (IMP)call_screen_silence, "v@:@");
			class_addMethod(cls, sel_registerName("answer:"), (IMP)call_screen_answer, "v@:@");
			class_addMethod(cls, sel_registerName("mute:"), (IMP)call_screen_mute, "v@:@");
			class_addMethod(cls, sel_registerName("speaker:"), (IMP)call_screen_speaker, "v@:@");
			class_addMethod(cls, sel_registerName("keypad:"), (IMP)call_screen_keypad, "v@:@");
			class_addMethod(cls, sel_registerName("keyDown:"), (IMP)call_screen_key_down, "v@:@");
			class_addMethod(cls, sel_registerName("keyUp:"), (IMP)call_screen_key_up, "v@:@");
			objc_registerClassPair(cls);
		} else {
			cls = objc_getClass("HKCallScreenTarget");
		}
		call_target = ((id (*)(id, SEL))objc_msgSend)(((id (*)(id, SEL))objc_msgSend)((id)cls, sel_registerName("alloc")),
		    sel_registerName("init"));
	}
	id screen = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("UIScreen"), sel_registerName("mainScreen"));
	CGRect bounds = ((CGRect (*)(id, SEL))objc_msgSend)(screen, sel_registerName("bounds"));
	id app = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("UIApplication"), sel_registerName("sharedApplication"));
	id scene = nil, win;

	/* iOS 16: a window shows only in a scene; SpringBoard's own (the one of its key window, else any window scene) */
	if (app != nil) {
		id key = ((id (*)(id, SEL))objc_msgSend)(app, sel_registerName("keyWindow"));

		if (key != nil && class_getInstanceMethod(object_getClass(key), sel_registerName("windowScene")) != NULL) {
			scene = ((id (*)(id, SEL))objc_msgSend)(key, sel_registerName("windowScene"));
		}
		if (scene == nil && class_getInstanceMethod(object_getClass(app), sel_registerName("connectedScenes")) != NULL) {
			id all = ((id (*)(id, SEL))objc_msgSend)(((id (*)(id, SEL))objc_msgSend)(app, sel_registerName("connectedScenes")),
			    sel_registerName("allObjects"));
			unsigned long n = ((unsigned long (*)(id, SEL))objc_msgSend)(all, sel_registerName("count"));

			for (unsigned long i = 0; scene == nil && i < n; i++) {
				id s = ((id (*)(id, SEL, unsigned long))objc_msgSend)(all, sel_registerName("objectAtIndex:"), i);

				if (((BOOL (*)(id, SEL, Class))objc_msgSend)(s, sel_registerName("isKindOfClass:"), objc_getClass("UIWindowScene"))) {
					scene = s;
				}
			}
		}
	}
	win = ((id (*)(id, SEL))objc_msgSend)((id)call_window_class(), sel_registerName("alloc"));
	if (scene != nil) {
		win = ((id (*)(id, SEL, id))objc_msgSend)(win, sel_registerName("initWithWindowScene:"), scene);
		((void (*)(id, SEL, CGRect))objc_msgSend)(win, sel_registerName("setFrame:"), bounds);
	} else {
		win = ((id (*)(id, SEL, CGRect))objc_msgSend)(win, sel_registerName("initWithFrame:"), bounds);
	}
	((void (*)(id, SEL, double))objc_msgSend)(win, sel_registerName("setWindowLevel:"), call_window_level());
	((void (*)(id, SEL, id))objc_msgSend)(win, sel_registerName("setBackgroundColor:"), ui_color(0.09, 0.09, 0.10, 0.98));

	double w = bounds.size.width, h = bounds.size.height, d = 76;
	id red = ui_color(1.0, 0.23, 0.19, 1), green = ui_color(0.20, 0.78, 0.35, 1), grey = ui_color(1, 1, 1, 0.16);

	call_number_label = ui_label(win, CGRectMake(16, h * 0.115, w - 32, 44), number, 32, 0.0, 1.0);
	call_status_label = ui_label(win, CGRectMake(16, h * 0.115 + 46, w - 32, 24),
	    outgoing ? call_word(CFSTR("calling…"), CFSTR("dzwonię…")) : call_word(CFSTR("Incoming call"), CFSTR("Połączenie przychodzące")), 18, 0.0, 0.6);
	if (!outgoing) {
		call_silence_button = ui_round_button(win, w * 0.25, h * 0.665, 44, ui_color(0, 0, 0, 0), "bell.slash.fill", 22, call_word(CFSTR("Silence"), CFSTR("Wycisz")), "silence:");
		ui_round_button(win, w * 0.25, h * 0.815, d, red, "phone.down.fill", 30, call_word(CFSTR("Decline"), CFSTR("Odrzuć")), "decline:");
		ui_round_button(win, w * 0.75, h * 0.815, d, green, "phone.fill", 30, call_word(CFSTR("Accept"), CFSTR("Odbierz")), "answer:");
	} else {
		static const char *symbols[6] = { "mic.slash.fill", "circle.grid.3x3.fill", "speaker.wave.3.fill",
		    "plus", "video.fill", "person.crop.circle" };
		CFStringRef captions[6] = { call_word(CFSTR("mute"), CFSTR("wycisz")), call_word(CFSTR("keypad"), CFSTR("klawiatura")), call_word(CFSTR("speaker"), CFSTR("głośnik")),
		    call_word(CFSTR("add call"), CFSTR("dodaj")), CFSTR("FaceTime"), call_word(CFSTR("contacts"), CFSTR("kontakty")) };

		static const char *actions[6] = { "mute:", "keypad:", "speaker:", NULL, NULL, NULL };

		call_muted = false;
		call_on_speaker = false;
		call_digits[0] = 0;
		call_grid = call_view(win, bounds);
		call_pad = call_view(win, bounds);
		((void (*)(id, SEL, BOOL))objc_msgSend)(call_pad, sel_registerName("setHidden:"), YES);
		for (int i = 0; i < 6; i++) {
			ui_round_button(call_grid, w * (0.5 + 0.27 * (i % 3 - 1)), h * (i < 3 ? 0.42 : 0.56), d, grey, symbols[i], 26,
			    captions[i], actions[i]);
		}
		call_keypad_make(call_pad, w, h);
		ui_round_button(win, w * 0.5, h * 0.85, d, red, "phone.down.fill", 30, NULL, "decline:");
	}
	((void (*)(id, SEL, BOOL))objc_msgSend)(win, sel_registerName("setHidden:"), NO);
	call_window = win;
	call_windows++;
	call_window_outgoing = outgoing;
	say("hakios: calls: the %s call screen shown (%.0fx%.0f, %s scene, level %.1f)\n", outgoing ? "outgoing" : "incoming", w,
	    h, scene != nil ? "in the" : "NO", ((double (*)(id, SEL))objc_msgSend)(win, sel_registerName("windowLevel")));
}

static void
call_screen_hide(void)
{
	if (call_window == nil) {
		return;
	}
	((void (*)(id, SEL, BOOL))objc_msgSend)(call_window, sel_registerName("setHidden:"), YES);
	((void (*)(id, SEL))objc_msgSend)(call_window, sel_registerName("release"));
	call_window = nil;
	call_number_label = nil;
	call_status_label = nil;
	call_silence_button = nil;
	call_silenced = false;
	call_grid = nil;
	call_pad = nil;
	call_muted = false;
	call_on_speaker = false;
	call_digits[0] = 0;
	say("hakios: calls: the call screen hidden\n");
}

/* for the eye only: a Polish number in groups of three, with or without +48; anything else as it is */
static void
call_number_pretty(const char *in, char *out, size_t size)
{
	size_t n = strlen(in), lead = strncmp(in, "+48", 3) == 0 ? 3 : 0;
	bool digits = n - lead == 9;

	for (size_t i = lead; digits && i < n; i++) {
		digits = in[i] >= '0' && in[i] <= '9';
	}
	if (!digits) {
		strlcpy(out, in, size);
		return;
	}
	snprintf(out, size, "%s%s%.3s %.3s %.3s", lead ? "+48" : "", lead ? " " : "", in + lead, in + lead + 3, in + lead + 6);
}

static void
call_ui_hook(void)
{
	call_ui_init();
	call_volume_hook();
	dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());

	dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 6 * NSEC_PER_SEC), NSEC_PER_SEC / 2, NSEC_PER_SEC / 10);
	dispatch_source_set_event_handler(timer, ^{
		static int last = 0, ticks;
		static char who[48];
		static double started, connected;
		static bool incoming;
		int state = sysctl_int("kern.hakios.cellular_call");

		if (state < 0) {
			state = 0;
		}
		if (state != 0 && who[0] == 0 && ticks % 2 == 0) {
			/* (the call list has it a moment after the call; an answer that comes after the call is nobody's) */
			call_ask("caller", NULL, 0, ^(int error, const char *n) {
				if (error == 0 && n != NULL && n[0] != 0 && last != 0) {
					strlcpy(who, n, sizeof(who));
				}
			});
		}
		call_no_emergency_once();
		char pretty[64];

		call_number_pretty(who, pretty, sizeof(pretty));
		CFStringRef number = who[0] != 0 ? CFStringCreateWithCString(NULL, pretty, kCFStringEncodingUTF8) :
		    (CFStringRef)CFRetain(call_word(CFSTR("Unknown number"), CFSTR("nieznany numer")));

		ticks++;
		if (state != last) {
			say("hakios: calls: the call's state %d -> %d\n", last, state);
			if (last == 0) {
				started = CFAbsoluteTimeGetCurrent();
				connected = 0;
				incoming = state == 4;
			}
			if (state == 3 && connected == 0) {
				connected = CFAbsoluteTimeGetCurrent();
			}
			if (state == 0 && last != 0) {
				/* into the list of calls: an incoming one never answered is missed; an outgoing one is outgoing, answered or not */
				call_history_add(who[0] != 0 ? who : "", incoming ? (connected ? 1 : 8) : 2, started,
				    connected ? CFAbsoluteTimeGetCurrent() - connected : 0);
				/* (here, not where the ringing ends: the modem has "ending", 5, between ringing and nothing) */
				if (incoming && connected == 0) {
					screen_wake();
					call_alert(call_word(CFSTR("Missed call"), CFSTR("Nieodebrane połączenie")), number, NULL);
				}
			}
			if (state == 4) {
				ringing_now = 1;
				screen_wake();
				ring_start();
				if (sound_play != NULL) {
					sound_play(4095);       /* kSystemSoundID_Vibrate */
				}
				call_screen_show(number, false);
			} else if (last == 4) {
				ringing_now = 0;
				ring_stop();
				call_screen_hide();
			}
			if ((state == 1 || state == 2 || state == 3) && (!incoming || state == 3)) {
				call_screen_show(number, true);     /* (an incoming one answered: the same screen as a call made) */
				if (state != 3) {
					call_screen_status(call_word(CFSTR("calling…"), CFSTR("dzwonię…")));
				}
			} else if (state == 0 && last != 4) {
				call_screen_hide();
			}
			if (state == 0) {
				who[0] = 0;
			}
			last = state;
		} else if ((state == 1 || state == 2 || state == 3) && (!incoming || state == 3)) {
			call_screen_show(number, true);
			if (state == 3 && connected != 0) {
				int t = (int)(CFAbsoluteTimeGetCurrent() - connected);
				CFStringRef time = CFStringCreateWithFormat(NULL, NULL, CFSTR("%02d:%02d"), t / 60, t % 60);

				call_screen_status(time);
				CFRelease(time);
			}
		} else if (state == 4) {
			call_screen_show(number, false);        /* the number, once the call list has it */
			if (ringing_now == 1 && ticks % 4 == 0 && sound_play != NULL) {
				sound_play(4095);       /* a vibration every two seconds while it rings */
			}
			if (ticks % 10 == 0) {
				screen_wake();          /* the lock screen would darken it after a few seconds */
			}
		}
		CFRelease(number);
	});
	dispatch_resume(timer);
}

#endif /* CALL_SCREEN_H */
