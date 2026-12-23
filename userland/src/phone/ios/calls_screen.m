/* SPDX-License-Identifier: MIT-0 */
/*
 * calls_screen.m: the loudspeaker button, inside InCallService (the call's screen). iOS's audio system knows no receiver here, so the
 * screen's list of places for the sound may be empty and the button does nothing. It is given two of ours, the receiver and the
 * loudspeaker; which one is picked goes out as PHONE_NOTE_SPEAKER (phone_ios.h), for whoever switches the sound. What iOS itself
 * offers besides (Bluetooth, a cable) stays, and is picked iOS's way. A call begins on the receiver.
 *
 * What the screen asks for its routes, and that they have to be given to it there, was found by ios-hyper's
 * components/calls/inject_calls.m (APSL-2.0, NOTICE); this file is written anew.
 */
#import "phone_lib.h"
#include <notify.h>
#include "phone_ios.h"

@interface NSObject (PhoneRoute)
- (id)initWithUniqueIdentifier:(NSString *)identifier name:(NSString *)name;
@end

static NSString *const RECEIVER = @"org.scion.phone.receiver", *const SPEAKER = @"org.scion.phone.speaker";

static IMP was_dictionary, was_list, was_picked, was_speaker, was_receiver, was_updated, was_pick, was_pick2, was_pick_name, was_pick_name2;
static bool loud;
static int speaker_note = -1, calls_note = -1;
static __weak id screen;                        /* the TURouteController */

/* is there a call of ours? If not, everything here is as Apple has it */
static bool
ours(void)
{
	uint64_t calls = 0;

	return calls_note != -1 && notify_get_state(calls_note, &calls) == NOTIFY_STATUS_OK && calls != 0;
}

static void
set_flag(id route, const char *method, bool yes)
{
	SEL sel = sel_registerName(method);

	if ([route respondsToSelector:sel]) {
		((void (*)(id, SEL, BOOL))objc_msgSend)(route, sel, yes);
	}
}

static id
route(bool speaker, bool picked)
{
	id r = [[objc_getClass("TURoute") alloc] initWithUniqueIdentifier:speaker ? SPEAKER : RECEIVER name:speaker ? @"Speaker" : @"iPhone"];

	set_flag(r, speaker ? "setSpeaker:" : "setReceiver:", true);
	set_flag(r, "setDefaultRoute:", !speaker);
	set_flag(r, "setCurrentlyPicked:", picked);
	return r;
}

/* iOS's own routes without its receiver and loudspeaker, and ours before them */
static NSArray *
routes(NSArray *theirs)
{
	NSMutableArray *others = [NSMutableArray array];
	bool elsewhere = false;

	for (id r in theirs) {
		if (!ph_flag(r, "isSpeaker") && !ph_flag(r, "isReceiver")) {
			[others addObject:r];
			elsewhere = elsewhere || ph_flag(r, "isCurrentlyPicked");
		}
	}
	return [@[ route(false, !loud && !elsewhere), route(true, loud && !elsewhere) ] arrayByAddingObjectsFromArray:others];
}

static NSDictionary *
by_name(NSDictionary *theirs)
{
	NSMutableDictionary *d = [NSMutableDictionary dictionary];

	for (id r in routes(theirs.allValues)) {
		NSString *name = ph_get(r, "uniqueIdentifier");

		if (name != nil) {
			d[name] = r;
		}
	}
	return d;
}

static id
get_dictionary(id self, SEL _cmd)
{
	id theirs = ((id (*)(id, SEL))was_dictionary)(self, _cmd);

	screen = self;
	return ours() ? by_name(theirs) : theirs;
}

static id
get_list(id self, SEL _cmd)
{
	id theirs = ((id (*)(id, SEL))was_list)(self, _cmd);

	screen = self;
	return ours() ? routes(theirs) : theirs;
}

static id
get_picked(id self, SEL _cmd)
{
	id theirs = ((id (*)(id, SEL))was_picked)(self, _cmd);

	return !ours() || (theirs != nil && !ph_flag(theirs, "isSpeaker") && !ph_flag(theirs, "isReceiver")) ? theirs : route(loud, true);
}

static id
get_speaker(id self, SEL _cmd)
{
	id theirs = ((id (*)(id, SEL))was_speaker)(self, _cmd);

	return ours() ? route(true, loud) : theirs;
}

static id
get_receiver(id self, SEL _cmd)
{
	id theirs = ((id (*)(id, SEL))was_receiver)(self, _cmd);

	return ours() ? route(false, !loud) : theirs;
}

static void
updated(id self, SEL _cmd, id theirs)
{
	((void (*)(id, SEL, id))was_updated)(self, _cmd, ours() ? by_name(theirs) : theirs);
}

static void
tell_screen(void)
{
	id c = screen;

	if (c != nil && was_updated != NULL && was_dictionary != NULL) {
		id theirs = ((id (*)(id, SEL))was_dictionary)(c, sel_registerName("routesByUniqueIdentifier"));

		updated(c, sel_registerName("handleRoutesByUniqueIdentifierUpdated:"), theirs);
	}
}

static void
pick(bool speaker)
{
	loud = speaker;
	(void)notify_set_state(speaker_note, speaker);
	(void)notify_post(PHONE_NOTE_SPEAKER);
	ph_say("the sound goes to the %s", speaker ? "loudspeaker" : "receiver");
	tell_screen();
}

/* one of ours was picked; callservicesd knows no such route, so it is not told */
static bool
picked(NSString *name)
{
	if (![name isEqual:SPEAKER] && ![name isEqual:RECEIVER]) {
		return false;
	}
	pick([name isEqual:SPEAKER]);
	return true;
}

static void
pick_route(id self, SEL _cmd, id r)
{
	if (!picked(ph_get(r, "uniqueIdentifier"))) {
		((void (*)(id, SEL, id))was_pick)(self, _cmd, r);
	}
}

static void
pick_route2(id self, SEL _cmd, id r, long long from)
{
	if (!picked(ph_get(r, "uniqueIdentifier"))) {
		((void (*)(id, SEL, id, long long))was_pick2)(self, _cmd, r, from);
	}
}

static void
pick_name(id self, SEL _cmd, id name)
{
	if (!picked(name)) {
		((void (*)(id, SEL, id))was_pick_name)(self, _cmd, name);
	}
}

static void
pick_name2(id self, SEL _cmd, id name, long long from)
{
	if (!picked(name)) {
		((void (*)(id, SEL, id, long long))was_pick_name2)(self, _cmd, name, from);
	}
}

void
ph_screen_start(void)
{
	static const char *const class = "TURouteController";

	if (notify_register_check(PHONE_NOTE_SPEAKER, &speaker_note) != NOTIFY_STATUS_OK ||
	    notify_register_dispatch(PHONE_NOTE_CALLS, &calls_note, dispatch_get_main_queue(), ^(int token) {
		uint64_t calls = 0;

		if (loud && notify_get_state(token, &calls) == NOTIFY_STATUS_OK && calls == 0) {
			pick(false);                    /* the next call begins on the receiver */
		}
	    }) != NOTIFY_STATUS_OK) {
		ph_say("no notifications: the loudspeaker button does nothing");
		return;
	}
	if (objc_getClass("TURoute") == Nil || !ph_replace(class, "routesByUniqueIdentifier", (IMP)get_dictionary, &was_dictionary)) {
		ph_say("this iOS is another one: the loudspeaker button does nothing");
		return;
	}
	(void)ph_replace(class, "routes", (IMP)get_list, &was_list);
	(void)ph_replace(class, "pickedRoute", (IMP)get_picked, &was_picked);
	(void)ph_replace(class, "speakerRoute", (IMP)get_speaker, &was_speaker);
	(void)ph_replace(class, "receiverRoute", (IMP)get_receiver, &was_receiver);
	(void)ph_replace(class, "handleRoutesByUniqueIdentifierUpdated:", (IMP)updated, &was_updated);
	(void)ph_replace(class, "pickRoute:", (IMP)pick_route, &was_pick);
	(void)ph_replace(class, "pickRoute:routeSelectionProvenance:", (IMP)pick_route2, &was_pick2);
	(void)ph_replace(class, "pickRouteWithUniqueIdentifier:", (IMP)pick_name, &was_pick_name);
	(void)ph_replace(class, "pickRouteWithUniqueIdentifier:routeSelectionProvenance:", (IMP)pick_name2, &was_pick_name2);
}
