/*
 * sbfps (part of sbmtlc.dylib / m.dylib): SpringBoard's frame rate requests raised to the panel's 60 a second.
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
 * What it does, in SpringBoard only: a frame rate range (CADisplayLink, CAAnimation, SBFFluidBehaviorSettings,
 * SBFAnimationSettings) whose most is under 60 gets 60 as its most and preferred rate; one whose preferred rate is under
 * 60 gets 60 as preferred; -[CADisplayLink setPreferredFramesPerSecond:] under 60 becomes 60. Ranges already allowing
 * 60 keep their minimum and maximum. Display links calling a class in sbfps_keep (the Clock icon's second hand) are
 * left as asked, so an idle home screen is not composed 60 times a second. No other process is touched, and nothing of
 * Apple's is copied (public selectors, replaced through the Objective-C runtime).
 *
 * ON by default. Off (requests as Apple made them): boot-arg sb_fps=0, or the file /private/var/local/sb_fps_off
 * (read when SpringBoard starts: `touch` it, then `killall SpringBoard`). One console line says which:
 * "SBFPS[pid]: raised to 60 ..." or "SBFPS[pid]: off (...)"; every 30 s while ranges were raised, a count.
 * The first raised display link of each target class is named on the console ("display link of CLASS asked ...").
 * /private/var/local/sb_fps_links_off (read at SpringBoard's start) leaves display links as asked and raises the rest.
 */
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#include <dlfcn.h>
#include <libgen.h>
#include <objc/runtime.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "../../../userland/src/scion_bootline.h"

#define SBFPS_FLOOR 60.0f
#define SBFPS_OFF_FILE "/private/var/local/sb_fps_off"
#define SBFPS_LINKS_OFF_FILE "/private/var/local/sb_fps_links_off"
#define SBFPS_TOLD_MAX 16

typedef struct { float minimum, maximum, preferred; } sbfps_range;   /* CAFrameRateRange's layout */

static unsigned sbfps_raised, sbfps_seen, sbfps_said;

static void sbfps_say(const char *text)
{
	int fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK);
	if (fd >= 0) {
		dprintf(fd, "SBFPS[%d]: %s\n", getpid(), text);
		close(fd);
	}
}

static sbfps_range sbfps_raise(sbfps_range r)
{
	int changed = 0;
	__atomic_fetch_add(&sbfps_seen, 1, __ATOMIC_RELAXED);
	if (r.maximum > 0.0f && r.maximum < SBFPS_FLOOR) {
		r.maximum = SBFPS_FLOOR;
		r.preferred = SBFPS_FLOOR;
		changed = 1;
	}
	if (r.preferred > 0.0f && r.preferred < SBFPS_FLOOR) {
		r.preferred = SBFPS_FLOOR;
		changed = 1;
	}
	if (changed)
		__atomic_fetch_add(&sbfps_raised, 1, __ATOMIC_RELAXED);
	return r;
}

/*
 * Which object a display link calls: noted when SpringBoard makes the link, so that the console can say, once per class,
 * whose request was raised. A link left running on an idle home screen at 60 makes backboardd compose 60 frames a second
 * for nothing (the Clock icon's second hand: 600 frames in 10 s raised, 100 as asked, phone 1, 19 December 2026).
 */
static char sbfps_link_key;
static const char *sbfps_told[SBFPS_TOLD_MAX];
static unsigned sbfps_ntold;

/* The first SBFPS_TRACE_MAX display-link requests after SpringBoard's start, one console line each (asked -> given). */
#define SBFPS_TRACE_MAX 48
static unsigned sbfps_traced;

/* Where a call came from, as image+offset (and the nearest exported symbol): names the caller of a link whose target was not seen. */
static void sbfps_where(const void *ra, char *out, size_t n)
{
	Dl_info di;
	if (ra == NULL || dladdr(ra, &di) == 0 || di.dli_fname == NULL) {
		snprintf(out, n, "%p", ra);
		return;
	}
	char path[256];
	strlcpy(path, di.dli_fname, sizeof(path));
	snprintf(out, n, "%s+0x%lx%s%s", basename(path), (unsigned long)((const char *)ra - (const char *)di.dli_fbase),
	    di.dli_sname ? " near " : "", di.dli_sname ? di.dli_sname : "");
}

static void sbfps_trace(id link, const char *what, sbfps_range asked, sbfps_range given, const void *ra)
{
	if (__atomic_fetch_add(&sbfps_traced, 1, __ATOMIC_RELAXED) >= SBFPS_TRACE_MAX)
		return;
	NSString *who = objc_getAssociatedObject(link, &sbfps_link_key);
	char from[160], l[360];
	sbfps_where(ra, from, sizeof(from));
	snprintf(l, sizeof(l), "link %p (%s) %s %.0f..%.0f/%.0f -> %.0f..%.0f/%.0f from %s", (__bridge void *)link,
	    who != nil ? who.UTF8String : "?", what, asked.minimum, asked.maximum, asked.preferred, given.minimum, given.maximum,
	    given.preferred, from);
	sbfps_say(l);
}

static void sbfps_note_target(id link, id target, SEL action, const void *ra)
{
	if (link == nil || target == nil)
		return;
	objc_setAssociatedObject(link, &sbfps_link_key, NSStringFromClass(object_getClass(target)), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
	sbfps_range none = { 0, 0, 0 };
	sbfps_trace(link, sel_getName(action), none, none, ra);
}

static id (*o_link_make)(id, SEL, id, SEL);
static id h_link_make(id self, SEL sel, id target, SEL action)
{
	id link = o_link_make(self, sel, target, action);
	sbfps_note_target(link, target, action, __builtin_return_address(0));
	return link;
}

/* +[CADisplayLink displayLinkWithDisplay:target:selector:], the path of -[UIScreen displayLinkWithTarget:selector:] */
static id (*o_link_make_disp)(id, SEL, id, id, SEL);
static id h_link_make_disp(id self, SEL sel, id display, id target, SEL action)
{
	id link = o_link_make_disp(self, sel, display, target, action);
	if (link != nil && objc_getAssociatedObject(link, &sbfps_link_key) == nil)
		sbfps_note_target(link, target, action, __builtin_return_address(0));
	return link;
}

static void sbfps_tell(id link, const char *what, float lo, float hi, float pref)
{
	NSString *who = objc_getAssociatedObject(link, &sbfps_link_key);
	const char *name = who != nil ? who.UTF8String : "(target not seen)";
	for (unsigned i = 0; i < sbfps_ntold; i++)
		if (strcmp(sbfps_told[i], name) == 0)
			return;
	if (sbfps_ntold == SBFPS_TOLD_MAX)
		return;
	sbfps_told[sbfps_ntold++] = strdup(name);
	char l[200];
	snprintf(l, sizeof(l), "display link of %s asked %s %.0f..%.0f preferring %.0f", name, what, lo, hi, pref);
	sbfps_say(l);
}

/*
 * Display links left as asked, by the class of the object they call. SBUIPreciseClockTimer drives the Clock icon's second
 * hand and runs whenever the icon is on screen: as asked (15..120 preferring 15) an idle home screen composes ~10 frames a
 * second, raised ~60 (backboardd 600 frames in 10 s against 100, phone 2, 19 December 2026). A second hand does not need
 * the panel's every refresh, and the flicks it would help never involve it.
 */
static const char *const sbfps_keep[] = { "SBUIPreciseClockTimer" };

static int sbfps_kept(id link)
{
	NSString *who = objc_getAssociatedObject(link, &sbfps_link_key);
	if (who == nil)
		return 0;
	for (size_t i = 0; i < sizeof(sbfps_keep) / sizeof(sbfps_keep[0]); i++)
		if (strcmp(who.UTF8String, sbfps_keep[i]) == 0)
			return 1;
	return 0;
}

static void (*o_link_range)(id, SEL, sbfps_range);
static void h_link_range(id self, SEL sel, sbfps_range r)
{
	if (sbfps_kept(self)) {
		sbfps_tell(self, "range (kept)", r.minimum, r.maximum, r.preferred);
		sbfps_trace(self, "range", r, r, __builtin_return_address(0));
		o_link_range(self, sel, r);
		return;
	}
	sbfps_range up = sbfps_raise(r);
	if (up.maximum != r.maximum || up.preferred != r.preferred)
		sbfps_tell(self, "range", r.minimum, r.maximum, r.preferred);
	sbfps_trace(self, "range", r, up, __builtin_return_address(0));
	o_link_range(self, sel, up);
}

static void (*o_link_fps)(id, SEL, long);
static void h_link_fps(id self, SEL sel, long fps)
{
	__atomic_fetch_add(&sbfps_seen, 1, __ATOMIC_RELAXED);
	sbfps_range asked = { 0, (float)fps, (float)fps };
	if (sbfps_kept(self)) {
		sbfps_tell(self, "fps (kept)", 0, (float)fps, (float)fps);
		sbfps_trace(self, "fps", asked, asked, __builtin_return_address(0));
		o_link_fps(self, sel, fps);
		return;
	}
	if (fps > 0 && fps < (long)SBFPS_FLOOR) {
		sbfps_tell(self, "fps", 0, (float)fps, (float)fps);
		fps = (long)SBFPS_FLOOR;
		__atomic_fetch_add(&sbfps_raised, 1, __ATOMIC_RELAXED);
	}
	sbfps_range given = { 0, (float)fps, (float)fps };
	sbfps_trace(self, "fps", asked, given, __builtin_return_address(0));
	o_link_fps(self, sel, fps);
}

static void (*o_anim_range)(id, SEL, sbfps_range);
static void h_anim_range(id self, SEL sel, sbfps_range r) { o_anim_range(self, sel, sbfps_raise(r)); }

static void (*o_fluid_range)(id, SEL, sbfps_range, unsigned);
static void h_fluid_range(id self, SEL sel, sbfps_range r, unsigned why) { o_fluid_range(self, sel, sbfps_raise(r), why); }

static void (*o_settings_range)(id, SEL, sbfps_range, unsigned);
static void h_settings_range(id self, SEL sel, sbfps_range r, unsigned why) { o_settings_range(self, sel, sbfps_raise(r), why); }

/* Replace -[CLASS SELECTOR] when its type encoding is the one these replacements were written for; else leave it. */
static int sbfps_hook(const char *cls, const char *sel, const char *types, IMP repl, IMP *orig)
{
	Class c = objc_getClass(cls);
	Method m = c ? class_getInstanceMethod(c, sel_registerName(sel)) : NULL;
	if (!m || strcmp(method_getTypeEncoding(m), types) != 0)
		return 0;
	*orig = method_setImplementation(m, repl);
	return 1;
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
	/* the encodings of iOS 27 24B156 (read at run time on the S9, 12 December 2026); a method with another is left alone */
	int a = 0, b = 0, links = access(SBFPS_LINKS_OFF_FILE, F_OK) != 0;
	if (links) {
		Method make = class_getClassMethod(objc_getClass("CADisplayLink"), sel_registerName("displayLinkWithTarget:selector:"));
		if (make != NULL && strcmp(method_getTypeEncoding(make), "@32@0:8@16:24") == 0)
			o_link_make = (id (*)(id, SEL, id, SEL))method_setImplementation(make, (IMP)h_link_make);
		Method mk2 = class_getClassMethod(objc_getClass("CADisplayLink"), sel_registerName("displayLinkWithDisplay:target:selector:"));
		if (mk2 != NULL && strcmp(method_getTypeEncoding(mk2), "@40@0:8@16@24:32") == 0)
			o_link_make_disp = (id (*)(id, SEL, id, id, SEL))method_setImplementation(mk2, (IMP)h_link_make_disp);
		a = sbfps_hook("CADisplayLink", "setPreferredFrameRateRange:", "v28@0:8{CAFrameRateRange=fff}16",
		    (IMP)h_link_range, (IMP *)&o_link_range);
		b = sbfps_hook("CADisplayLink", "setPreferredFramesPerSecond:", "v24@0:8q16", (IMP)h_link_fps, (IMP *)&o_link_fps);
	}
	int c = sbfps_hook("CAAnimation", "setPreferredFrameRateRange:", "v28@0:8{CAFrameRateRange=fff}16",
	    (IMP)h_anim_range, (IMP *)&o_anim_range);
	int d = sbfps_hook("SBFFluidBehaviorSettings", "setFrameRateRange:highFrameRateReason:",
	    "v32@0:8{CAFrameRateRange=fff}16I28", (IMP)h_fluid_range, (IMP *)&o_fluid_range);
	int e = sbfps_hook("SBFAnimationSettings", "setFrameRateRange:highFrameRateReason:",
	    "v32@0:8{CAFrameRateRange=fff}16I28", (IMP)h_settings_range, (IMP *)&o_settings_range);
	char line[240];
	snprintf(line, sizeof(line), "raised to 60 a second (sb_fps=0 or %s: off): display link range %s fps %s, animation %s, "
	    "fluid settings %s, animation settings %s", SBFPS_OFF_FILE, links ? (a ? "yes" : "NO") : "off (file)",
	    links ? (b ? "yes" : "NO") : "off (file)", c ? "yes" : "NO",
	    d ? "yes" : "NO", e ? "yes" : "NO");
	sbfps_say(line);
	static dispatch_source_t t;
	t = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
	dispatch_source_set_timer(t, dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC), 30 * NSEC_PER_SEC, NSEC_PER_SEC);
	dispatch_source_set_event_handler(t, ^{
		unsigned r = __atomic_load_n(&sbfps_raised, __ATOMIC_RELAXED), s = __atomic_load_n(&sbfps_seen, __ATOMIC_RELAXED);
		if (r != sbfps_said) {
			char l[96];
			snprintf(l, sizeof(l), "%u of %u frame rate requests raised so far", r, s);
			sbfps_say(l);
			sbfps_said = r;
		}
	});
	dispatch_resume(t);
}
