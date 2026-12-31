/* SPDX-License-Identifier: MIT-0 */
/*
 * call_volume.h: the volume keys while the call screen is up. Included by call_screen.h, not built alone.
 * iOS would change the "PhoneCall" category's volume, but no program has a phone call's audio session here, and SpringBoard
 * was seen to post nothing (31 December 2026). So SBVolumeControl's own methods are taken for that time: in a call each press is
 * a sixteenth of kern.hakios.call_volume (through telephonyd), which ABOX's driver applies to the voice heard; while it
 * rings, a press silences the ringing, as on an iPhone.
 */
#ifndef CALL_VOLUME_H
#define CALL_VOLUME_H

static int call_volume_steps = 16;      /* of 16; kept from call to call, as the driver keeps it */
static void (*volume_by_delta)(id, SEL, float);
static void (*volume_up)(id, SEL), (*volume_down)(id, SEL);

/* a press; false: no call, it is iOS's */
static bool
call_volume_key(id control, bool up)
{
	SEL hud = sel_registerName("_presentVolumeHUDWithVolume:");
	Method shows;
	char *type;

	if (call_window == nil) {
		return false;
	}
	if (ringing_now != 0) {
		if (ringing_now == 1) {
			call_screen_silence(nil, NULL, nil);
		}
		return true;
	}
	call_volume_steps += up ? 1 : -1;
	call_volume_steps = call_volume_steps < 0 ? 0 : call_volume_steps > 16 ? 16 : call_volume_steps;
	call_ask("volume", NULL, call_volume_steps * 100 / 16, NULL);
	say("hakios: calls: the volume keys: %d%%\n", call_volume_steps * 100 / 16);
	shows = class_getInstanceMethod(object_getClass(control), hud);
	type = shows != NULL ? method_copyArgumentType(shows, 2) : NULL;
	if (type != NULL && strcmp(type, "f") == 0) {
		((void (*)(id, SEL, float))objc_msgSend)(control, hud, (float)call_volume_steps / 16);
	}
	free(type);
	/* (the HUD's window may exist only from the first press) */
	((void (*)(id, SEL, double))objc_msgSend)(call_window, sel_registerName("setWindowLevel:"), call_window_level());
	return true;
}

static void
call_volume_by_delta(id self, SEL cmd, float delta)
{
	if (delta == 0 || !call_volume_key(self, delta > 0)) {
		volume_by_delta(self, cmd, delta);
	}
}

static void
call_volume_up(id self, SEL cmd)
{
	if (!call_volume_key(self, true)) {
		volume_up(self, cmd);
	}
}

static void
call_volume_down(id self, SEL cmd)
{
	if (!call_volume_key(self, false)) {
		volume_down(self, cmd);
	}
}

/* `replacement' put in only if the method is there and its types are the ones meant */
static IMP
call_volume_take(const char *selector, const char *argument, IMP replacement)
{
	Class cls = objc_getClass("SBVolumeControl");
	Method method = cls != Nil ? class_getInstanceMethod(cls, sel_registerName(selector)) : NULL;
	unsigned want = argument != NULL ? 3 : 2;
	char *type = NULL;
	bool same = method != NULL && method_getNumberOfArguments(method) == want;

	if (same && argument != NULL) {
		type = method_copyArgumentType(method, 2);
		same = type != NULL && strcmp(type, argument) == 0;
	}
	free(type);
	say("hakios: calls: -[SBVolumeControl %s] %s: %s\n", selector, method != NULL ? method_getTypeEncoding(method) : "-",
	    same ? "taken in a call" : "not as expected, left alone");
	return same ? method_setImplementation(method, replacement) : NULL;
}

static void
call_volume_hook(void)
{
	/* (the first replaced before the methods that may call it: a press taken by them does not reach it) */
	volume_by_delta = (void (*)(id, SEL, float))call_volume_take("changeVolumeByDelta:", "f", (IMP)call_volume_by_delta);
	volume_up = (void (*)(id, SEL))call_volume_take("increaseVolume", NULL, (IMP)call_volume_up);
	volume_down = (void (*)(id, SEL))call_volume_take("decreaseVolume", NULL, (IMP)call_volume_down);
}

#endif /* CALL_VOLUME_H */
