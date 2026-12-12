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
 * 60 keep their minimum and maximum. No other process is touched, and nothing of Apple's is copied (public selectors,
 * replaced through the Objective-C runtime).
 *
 * ON by default. Off (requests as Apple made them): boot-arg sb_fps=0, or the file /private/var/local/sb_fps_off
 * (read when SpringBoard starts: `touch` it, then `killall SpringBoard`). One console line says which:
 * "SBFPS[pid]: raised to 60 ..." or "SBFPS[pid]: off (...)"; every 30 s while ranges were raised, a count.
 */
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#include <objc/runtime.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "../../../userland/src/scion_bootline.h"

#define SBFPS_FLOOR 60.0f
#define SBFPS_OFF_FILE "/private/var/local/sb_fps_off"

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

static void (*o_link_range)(id, SEL, sbfps_range);
static void h_link_range(id self, SEL sel, sbfps_range r) { o_link_range(self, sel, sbfps_raise(r)); }

static void (*o_link_fps)(id, SEL, long);
static void h_link_fps(id self, SEL sel, long fps)
{
	__atomic_fetch_add(&sbfps_seen, 1, __ATOMIC_RELAXED);
	if (fps > 0 && fps < (long)SBFPS_FLOOR) {
		fps = (long)SBFPS_FLOOR;
		__atomic_fetch_add(&sbfps_raised, 1, __ATOMIC_RELAXED);
	}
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
	int a = sbfps_hook("CADisplayLink", "setPreferredFrameRateRange:", "v28@0:8{CAFrameRateRange=fff}16",
	    (IMP)h_link_range, (IMP *)&o_link_range);
	int b = sbfps_hook("CADisplayLink", "setPreferredFramesPerSecond:", "v24@0:8q16", (IMP)h_link_fps, (IMP *)&o_link_fps);
	int c = sbfps_hook("CAAnimation", "setPreferredFrameRateRange:", "v28@0:8{CAFrameRateRange=fff}16",
	    (IMP)h_anim_range, (IMP *)&o_anim_range);
	int d = sbfps_hook("SBFFluidBehaviorSettings", "setFrameRateRange:highFrameRateReason:",
	    "v32@0:8{CAFrameRateRange=fff}16I28", (IMP)h_fluid_range, (IMP *)&o_fluid_range);
	int e = sbfps_hook("SBFAnimationSettings", "setFrameRateRange:highFrameRateReason:",
	    "v32@0:8{CAFrameRateRange=fff}16I28", (IMP)h_settings_range, (IMP *)&o_settings_range);
	char line[200];
	snprintf(line, sizeof(line), "raised to 60 a second (sb_fps=0 or %s: off): display link range %s fps %s, animation %s, "
	    "fluid settings %s, animation settings %s", SBFPS_OFF_FILE, a ? "yes" : "NO", b ? "yes" : "NO", c ? "yes" : "NO",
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
