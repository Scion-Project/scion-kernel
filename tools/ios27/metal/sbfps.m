/*
 * sbfps (part of sbmtlc.dylib / m.dylib): SpringBoard's frame rate requests raised to the panel's 60 a second while the
 * phone is in use, and an idle home screen left (nearly) still.
 *
 * A deliberate deviation from Apple's design. iOS 27's SpringBoard asks CoreAnimation for fewer frames than the panel
 * has for much of its own motion: its home screen display link registers 15..120 preferring 15 (some launches 20..120
 * preferring 30), and several of its fluid / animation settings carry ranges whose most is 20 or 30 (the fades after a
 * page's slide, as on the 16.5 line, userland/src/inject_sb.c's sb_fps). On an iPhone with ProMotion that is a power
 * saving; on this 60 Hz panel it is a third of the frames of a home screen flick missing. Measured on the S9 (iOS 27
 * 24B156, native mali-metal, docs/ios27/PACING.md): with the requests as asked ~85 % of the refreshes without a new
 * picture during a flick were ticks at which SpringBoard committed nothing, and flicks ran at ~44 frames a second;
 * raised, ~58.
 *
 * What it does, in SpringBoard only (the rules are tools/ios27/metal/sbfps_policy.h, tested on the host by
 * tools/ios27/metal/sbfps-policy-test.sh):
 * - CAAnimation, SBFFluidBehaviorSettings and SBFAnimationSettings frame rate ranges: raised (most under 60 -> 60 as most and
 *   preferred; preferred under 60 -> 60). These only run while something moves.
 * - Display links run whether or not anything moves, so they are raised only while the phone is in use: an event (touch or
 *   press) less than SBFPS_HOLD_MS ago. Every display link SpringBoard asks a rate of is remembered with what it asked;
 *   when the phone becomes idle each gets its own request back, and the first event raises them all again. Raised at
 *   all times (as before), the Clock icon's second-hand link alone made backboardd compose 60 frames a second on an
 *   idle home screen (600 in 10 s against 100 as asked, 19 December 2026).
 * - The Clock icon's second-hand link (target SBUIPreciseClockTimer) is never raised and, idle, gets at most
 *   SBFPS_IDLE_FPS frames a second.
 * No other process is touched, and nothing of Apple's is copied (public selectors, replaced through the Objective-C
 * runtime).
 *
 * ON by default. Off (requests as Apple made them): boot-arg sb_fps=0, or the file /private/var/local/sb_fps_off
 * (read when SpringBoard starts: `touch` it, then `killall SpringBoard`). One console line says
 * which: "SBFPS[pid]: raised to 60 ..." or "SBFPS[pid]: off (...)"; every 30 s, when it changed, a count.
 *
 * The idle rule for display links (raised only while in use, the Clock capped) is OFF by default until its phone test
 * passes: on with the file /private/var/local/sb_fps_idle (read when SpringBoard starts); without it display links are
 * raised at all times, as before.
 */
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#include <objc/runtime.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "../../../userland/src/scion_bootline.h"
#include "sbfps_policy.h"

#define SBFPS_OFF_FILE "/private/var/local/sb_fps_off"
#define SBFPS_IDLE_FILE "/private/var/local/sb_fps_idle"

static unsigned sbfps_raised, sbfps_seen, sbfps_said, sbfps_idles, sbfps_uses;

static void sbfps_say(const char *text)
{
	int fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK);
	if (fd >= 0) {
		dprintf(fd, "SBFPS[%d]: %s\n", getpid(), text);
		close(fd);
	}
}

static sbfps_range sbfps_count(sbfps_range asked, sbfps_range given)
{
	__atomic_fetch_add(&sbfps_seen, 1, __ATOMIC_RELAXED);
	if (sbfps_changed(asked, given))
		__atomic_fetch_add(&sbfps_raised, 1, __ATOMIC_RELAXED);
	return given;
}

/* --- in use: an event in the last SBFPS_HOLD_MS (main thread only) ------------------------------------------------- */
static int sbfps_links_always, sbfps_touched, sbfps_using, sbfps_check_pending;
static uint64_t sbfps_touch_ms;

static uint64_t sbfps_now_ms(void) { return (uint64_t)(CACurrentMediaTime() * 1000.0); }

/* --- display links: what each asked, and whether it only shows the time ------------------------------------------ */
static char sbfps_asked_key, sbfps_clock_key;
static NSHashTable *sbfps_links;        /* weak: every display link SpringBoard asked a rate of */
enum { SBFPS_ASKED_RANGE = 1, SBFPS_ASKED_FPS = 2 };

static void (*o_link_range)(id, SEL, sbfps_range);
static void (*o_link_fps)(id, SEL, long);

static int sbfps_clock_only(id link) { return objc_getAssociatedObject(link, &sbfps_clock_key) != nil; }

/* The link's rate now: what the rules give for what it asked, set through the original setter of the kind it used. */
static void sbfps_apply(id link)
{
	NSData *d = objc_getAssociatedObject(link, &sbfps_asked_key);
	if (d == nil || d.length != sizeof(sbfps_range) + sizeof(int))
		return;
	sbfps_range asked;
	int kind;
	memcpy(&asked, d.bytes, sizeof(asked));
	memcpy(&kind, (const char *)d.bytes + sizeof(asked), sizeof(kind));
	sbfps_range given = sbfps_link_range(asked, sbfps_links_always || sbfps_using, sbfps_clock_only(link));
	if (kind == SBFPS_ASKED_FPS && given.minimum == 0.0f && given.maximum == given.preferred)
		o_link_fps(link, @selector(setPreferredFramesPerSecond:), (long)given.preferred);
	else
		o_link_range(link, @selector(setPreferredFrameRateRange:), given);
}

static void sbfps_remember(id link, sbfps_range asked, int kind)
{
	char b[sizeof(sbfps_range) + sizeof(int)];
	memcpy(b, &asked, sizeof(asked));
	memcpy(b + sizeof(asked), &kind, sizeof(kind));
	objc_setAssociatedObject(link, &sbfps_asked_key, [NSData dataWithBytes:b length:sizeof(b)], OBJC_ASSOCIATION_RETAIN_NONATOMIC);
	@synchronized ([CADisplayLink class]) {
		if (sbfps_links == nil)
			sbfps_links = [NSHashTable weakObjectsHashTable];
		[sbfps_links addObject:link];
	}
}

static void sbfps_apply_all(void)
{
	NSArray *all;
	@synchronized ([CADisplayLink class]) {
		all = sbfps_links != nil ? sbfps_links.allObjects : @[];
	}
	for (id link in all)
		sbfps_apply(link);
}

/* Idle once SBFPS_HOLD_MS passed since the last event: every link gets its own request back (one check pending at most). */
static void sbfps_check_idle(void)
{
	uint64_t now = sbfps_now_ms();
	if (sbfps_in_use(now, sbfps_touch_ms, sbfps_touched)) {
		uint64_t left = SBFPS_HOLD_MS - (now - sbfps_touch_ms);
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(left + 20) * NSEC_PER_MSEC), dispatch_get_main_queue(),
		    ^{ sbfps_check_idle(); });
		return;
	}
	sbfps_check_pending = 0;
	if (sbfps_using) {
		sbfps_using = 0;
		sbfps_idles++;
		sbfps_apply_all();
	}
}

/* An event reached SpringBoard: in use from now; the first one after idle raises every link at once. */
static void sbfps_event(void)
{
	if (![NSThread isMainThread])
		return;
	sbfps_touch_ms = sbfps_now_ms();
	sbfps_touched = 1;
	if (!sbfps_using) {
		sbfps_using = 1;
		sbfps_uses++;
		sbfps_apply_all();
	}
	if (!sbfps_check_pending) {
		sbfps_check_pending = 1;
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(SBFPS_HOLD_MS + 20) * NSEC_PER_MSEC), dispatch_get_main_queue(),
		    ^{ sbfps_check_idle(); });
	}
}

static void (*o_app_event)(id, SEL, id);
static void h_app_event(id self, SEL sel, id event) { sbfps_event(); o_app_event(self, sel, event); }
static void (*o_win_event)(id, SEL, id);
static void h_win_event(id self, SEL sel, id event) { sbfps_event(); o_win_event(self, sel, event); }

/* Which links only show the time: noted when SpringBoard makes the link, by the class of the object it calls. */
static const char *const sbfps_clock_targets[] = { "SBUIPreciseClockTimer" };

static void sbfps_note_target(id link, id target)
{
	if (link == nil || target == nil || sbfps_links_always)   /* idle rule off: every link raised, the Clock's too */
		return;
	const char *cls = object_getClassName(target);
	for (size_t i = 0; i < sizeof(sbfps_clock_targets) / sizeof(sbfps_clock_targets[0]); i++)
		if (strcmp(cls, sbfps_clock_targets[i]) == 0) {
			objc_setAssociatedObject(link, &sbfps_clock_key, @YES, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
			sbfps_remember(link, (sbfps_range){ 0, 0, 0 }, SBFPS_ASKED_RANGE);   /* capped even before it asks a rate */
			if ([NSThread isMainThread])
				sbfps_apply(link);
		}
}

static id (*o_link_make)(id, SEL, id, SEL);
static id h_link_make(id self, SEL sel, id target, SEL action)
{
	id link = o_link_make(self, sel, target, action);
	sbfps_note_target(link, target);
	return link;
}

static id (*o_link_make_disp)(id, SEL, id, id, SEL);
static id h_link_make_disp(id self, SEL sel, id display, id target, SEL action)
{
	id link = o_link_make_disp(self, sel, display, target, action);
	sbfps_note_target(link, target);
	return link;
}

static void h_link_range(id self, SEL sel, sbfps_range r)
{
	(void)sel;
	sbfps_remember(self, r, SBFPS_ASKED_RANGE);
	sbfps_count(r, sbfps_link_range(r, sbfps_links_always || sbfps_using, sbfps_clock_only(self)));
	sbfps_apply(self);
}

static void h_link_fps(id self, SEL sel, long fps)
{
	(void)sel;
	sbfps_range r = { 0, (float)(fps > 0 ? fps : 0), (float)(fps > 0 ? fps : 0) };
	sbfps_remember(self, r, SBFPS_ASKED_FPS);
	sbfps_count(r, sbfps_link_range(r, sbfps_links_always || sbfps_using, sbfps_clock_only(self)));
	sbfps_apply(self);
}

static void (*o_anim_range)(id, SEL, sbfps_range);
static void h_anim_range(id self, SEL sel, sbfps_range r) { o_anim_range(self, sel, sbfps_count(r, sbfps_raise(r))); }

static void (*o_fluid_range)(id, SEL, sbfps_range, unsigned);
static void h_fluid_range(id self, SEL sel, sbfps_range r, unsigned why) { o_fluid_range(self, sel, sbfps_count(r, sbfps_raise(r)), why); }

static void (*o_settings_range)(id, SEL, sbfps_range, unsigned);
static void h_settings_range(id self, SEL sel, sbfps_range r, unsigned why) { o_settings_range(self, sel, sbfps_count(r, sbfps_raise(r)), why); }

/* Replace -[CLASS SELECTOR] (or +, class_method) when its type encoding is the one these replacements were written for. */
static int sbfps_hook_m(const char *cls, const char *sel, const char *types, IMP repl, IMP *orig, int class_method)
{
	Class c = objc_getClass(cls);
	Method m = c == Nil ? NULL : class_method ? class_getClassMethod(c, sel_registerName(sel)) : class_getInstanceMethod(c, sel_registerName(sel));
	if (!m || strcmp(method_getTypeEncoding(m), types) != 0)
		return 0;
	*orig = method_setImplementation(m, repl);
	return 1;
}
static int sbfps_hook(const char *cls, const char *sel, const char *types, IMP repl, IMP *orig)
{
	return sbfps_hook_m(cls, sel, types, repl, orig, 0);
}

__attribute__((constructor)) static void sbfps_start(void)
{
	if (strcmp(getprogname(), "SpringBoard") != 0)
		return;
	if (scion_boot_arg_is("sb_fps", "0")) {
		sbfps_say("off (boot-arg sb_fps=0): frame rate requests as Apple made them");
		return;
	}
	if (access(SBFPS_OFF_FILE, F_OK) == 0) {
		sbfps_say("off (" SBFPS_OFF_FILE "): frame rate requests as Apple made them");
		return;
	}
	sbfps_links_always = access(SBFPS_IDLE_FILE, F_OK) != 0;   /* OFF by default until its phone test passes */
	/* the encodings of iOS 27 24B156 (read at run time on the S9, 12 December 2026); a method with another is left alone */
	int a = sbfps_hook("CADisplayLink", "setPreferredFrameRateRange:", "v28@0:8{CAFrameRateRange=fff}16",
	    (IMP)h_link_range, (IMP *)&o_link_range);
	int b = sbfps_hook("CADisplayLink", "setPreferredFramesPerSecond:", "v24@0:8q16", (IMP)h_link_fps, (IMP *)&o_link_fps);
	if (a != b) {   /* sbfps_apply() needs both originals: put back the one replaced */
		if (a)
			method_setImplementation(class_getInstanceMethod(objc_getClass("CADisplayLink"),
			    @selector(setPreferredFrameRateRange:)), (IMP)o_link_range);
		if (b)
			method_setImplementation(class_getInstanceMethod(objc_getClass("CADisplayLink"),
			    @selector(setPreferredFramesPerSecond:)), (IMP)o_link_fps);
		a = b = 0;
	}
	int k = 0, ev = 0;
	if (a && b) {
		k = sbfps_hook_m("CADisplayLink", "displayLinkWithTarget:selector:", "@32@0:8@16:24", (IMP)h_link_make,
		    (IMP *)&o_link_make, 1);
		k += sbfps_hook_m("CADisplayLink", "displayLinkWithDisplay:target:selector:", "@40@0:8@16@24:32",
		    (IMP)h_link_make_disp, (IMP *)&o_link_make_disp, 1);
		ev = sbfps_hook("UIApplication", "sendEvent:", "v24@0:8@16", (IMP)h_app_event, (IMP *)&o_app_event);
		ev += sbfps_hook("UIWindow", "sendEvent:", "v24@0:8@16", (IMP)h_win_event, (IMP *)&o_win_event);
		if (ev == 0)
			sbfps_links_always = 1;   /* no way to see use: keep display links raised, as before */
	}
	int c = sbfps_hook("CAAnimation", "setPreferredFrameRateRange:", "v28@0:8{CAFrameRateRange=fff}16",
	    (IMP)h_anim_range, (IMP *)&o_anim_range);
	int d = sbfps_hook("SBFFluidBehaviorSettings", "setFrameRateRange:highFrameRateReason:",
	    "v32@0:8{CAFrameRateRange=fff}16I28", (IMP)h_fluid_range, (IMP *)&o_fluid_range);
	int e = sbfps_hook("SBFAnimationSettings", "setFrameRateRange:highFrameRateReason:",
	    "v32@0:8{CAFrameRateRange=fff}16I28", (IMP)h_settings_range, (IMP *)&o_settings_range);
	char line[300];
	snprintf(line, sizeof(line), "raised to 60 a second (sb_fps=0 or %s: off): display links %s (makers %d, event hooks %d), "
	    "animation %s, fluid settings %s, animation settings %s", SBFPS_OFF_FILE,
	    !(a && b) ? "NO" : sbfps_links_always ? "always" : "while in use, clock capped idle", k, ev, c ? "yes" : "NO",
	    d ? "yes" : "NO", e ? "yes" : "NO");
	sbfps_say(line);
	static dispatch_source_t t;
	t = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
	dispatch_source_set_timer(t, dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC), 30 * NSEC_PER_SEC, NSEC_PER_SEC);
	dispatch_source_set_event_handler(t, ^{
		unsigned r = __atomic_load_n(&sbfps_raised, __ATOMIC_RELAXED), s = __atomic_load_n(&sbfps_seen, __ATOMIC_RELAXED);
		if (r != sbfps_said) {
			char l[128];
			snprintf(l, sizeof(l), "%u of %u frame rate requests changed so far; in use %u times, idle %u times", r, s,
			    sbfps_uses, sbfps_idles);
			sbfps_say(l);
			sbfps_said = r;
		}
	});
	dispatch_resume(t);
}
