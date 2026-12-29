/*
 * libhakios.sb.dylib: code of ours inside SpringBoard (see inject.c for how it gets there).
 *
 *   - The phone is "activated". SpringBoard asks mobileactivationd, which is not running (and
 *     could not talk to Apple anyway); without an answer it treats the device as bricked and
 *     shows the first-boot setup ("hello") instead of the lock screen.
 *   - The setup assistant is never needed, whatever the reason: nobody is going to go through
 *     it here.
 *   - SpringBoard starts a few seconds late where the kernel's boot-args say so (sb_delay=N;
 *     "xl run" does for the phone). /private/var is empty at every boot, so the applications
 *     are registered anew each time, one after another; one that is registered after
 *     SpringBoard has laid out the home screen ends up on a later page, and which one that is
 *     differs from boot to boot. On the phone that happens; under QEMU, where everything takes
 *     five times as long, it does not -- and there the delay is harmful: for a reason not yet
 *     found the window server then never takes our touch screen service for its own.
 *     (A wrapper program in the launchd job would be the obvious way to wait; launchd panics
 *     the system when a system job runs anything that is not Apple's.)
 *   - The picture SpringBoard keeps of an application that leaves the screen (for the application
 *     switcher and the next launch) is saved as JPEG or PNG, not as an ASTC texture: see
 *     snapshot_output_format().
 *   - Where CoreAnimation draws with its software renderer (QEMU; the phone without gpu=1) the
 *     "vibrant" views draw their content as it is: see plain_vibrancy().
 *   - A press of the side button that is long over is not taken for a long press (Siri) because
 *     SpringBoard was busy waking the display: see lock_long_press().
 *   - A long press on the lock screen's wallpaper does not open the poster switcher, which the
 *     window server here shows as a black screen: see poster_switcher_allowed().
 *   - With brightness_bridge=1 the brightness the user sets reaches the panel, which CoreBrightness
 *     alone never does here: see brightness_bridge().
 *   - The status bar is Apple's notch layout on a screen of any width, not the pink "rdar:45025538"
 *     strip UIKit draws for a screen missing from its table: see status_bar_provider().
 *   - Darwin notifications as a remote control, for scripts (rwtouch notify NAME):
 *       com.hakios.unlock      what the lock screen does after "swipe up to open"
 *       com.hakios.layers      write down the layers SpringBoard has on the screen: see layers()
 *       com.hakios.switcher    open the switcher of running applications: see switcher()
 *     In any other program given this library (INJECT in build.sh) only the last of them is
 *     answered, with that program's layers: its windows' and those of its CoreAnimation contexts
 *     that have no window (chronod's, where the home screen's widgets are drawn: rc.jobs.widgets).
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <IOSurface/IOSurfaceRef.h>
#include <time.h>
#include <CoreGraphics/CGGeometry.h>
#include <IOKit/IOKitLib.h>
#include <Block.h>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <unistd.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <notify.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <os/lock.h>
#include <math.h>
#include <stdarg.h>
#include <signal.h>
#include <sys/ucontext.h>
#include <sys/stat.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include "scion_bootline.h"
#include "../../drivers/soc/exynos/hakios.fptest.h"
#include <unistd.h>

/* where what is said goes: the standard error, which is the console's for SpringBoard (an application's is nowhere) */
static int say_fd = 2;

static void
say(const char *format, ...)
{
	char line[1280];
	va_list ap;
	int n;

	va_start(ap, format);
	n = vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 1) {
		n = sizeof(line) - 1;
	}
	write(say_fd, line, (size_t)n);
}

/*
 * Boot-arg touch_lat=1: a line for every turn of SpringBoard's main run loop -- when it woke up (a
 * touch, a timer, the display link ...), when CoreAnimation's commit of what that turn changed
 * began and when it was done (our observers just before and after its own, of order 2000000), in
 * microseconds of mach_absolute_time, as the other "tl:" lines (tools/latency.py, tools/frames.py),
 * and how much of the turn the main thread spent on a CPU (the rest it waited: on a reply, a lock):
 *   tl: a WOKE COMMIT DONE CPU_US
 * (a commit with nothing in it takes some microseconds; one that sends changes, a good deal more)
 */
#define CA_COMMIT_ORDER 2000000
static uint64_t main_woke, commit_began, main_cpu_woke;
static volatile uint64_t turn_began;    /* mach_absolute_time at the start of the turn; 0 between turns (stall_watch()) */
static uintptr_t main_stack_top, main_stack_bottom;
static mach_timebase_info_data_t timebase;

static uint64_t
now_us(void)
{
	return mach_absolute_time() * timebase.numer / timebase.denom / 1000;
}

/* the calling thread's CPU time, microseconds */
static uint64_t
thread_cpu_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static void
main_loop_turn(__unused CFRunLoopObserverRef observer, CFRunLoopActivity activity, void *info)
{
	if (activity == kCFRunLoopAfterWaiting) {
		main_woke = now_us();
		main_cpu_woke = thread_cpu_us();
		turn_began = mach_absolute_time();
	} else if (activity == kCFRunLoopBeforeWaiting && info == NULL) {
		commit_began = now_us();
	} else if (activity == kCFRunLoopBeforeWaiting && main_woke != 0) {
		say("tl: a %llu %llu %llu %llu\n", main_woke, commit_began, now_us(), thread_cpu_us() - main_cpu_woke);
		main_woke = 0;
		turn_began = 0;
	}
}

/*
 * What SpringBoard's main thread is doing when a turn of its run loop takes long (with touch_lat=1): turns of 100 to 300 ms come
 * 40 to 100 ms after a finger comes down, before their commit, and that is what jerks at the start of a swipe. A thread looks every
 * 10 ms; at 25 ms into a turn, and every 50 ms after, it stops the main thread for the moment of walking its frame pointers.
 * "tl: t MS frame frame ...": an image's name and offset, its symbol if it exports one. mach_msg at the top is a wait for a service.
 */
static void
stall_say(thread_t thread, uint64_t ms)
{
	arm_thread_state64_t state;
	mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;
	uintptr_t pcs[12];
	unsigned depth = 0;
	char line[1024];
	int at;

	if (thread_suspend(thread) != KERN_SUCCESS) {
		return;
	}
	if (thread_get_state(thread, ARM_THREAD_STATE64, (thread_state_t)&state, &count) == KERN_SUCCESS) {
		uintptr_t pc = (uintptr_t)arm_thread_state64_get_pc(state), fp = (uintptr_t)arm_thread_state64_get_fp(state);
		pcs[depth++] = pc;
		while (depth < sizeof(pcs) / sizeof(pcs[0]) && fp >= main_stack_bottom && fp + 16 <= main_stack_top && (fp & 15) == 0) {
			uintptr_t next = ((uintptr_t *)fp)[0], lr = ((uintptr_t *)fp)[1];

			if (lr == 0) {
				break;
			}
			pcs[depth++] = lr;
			if (next <= fp) {
				break;
			}
			fp = next;
		}
	}
	thread_resume(thread);
	at = snprintf(line, sizeof(line), "tl: t %llu", ms);
	for (unsigned i = 0; i < depth && at < (int)sizeof(line) - 96; i++) {
		Dl_info info;

		if (dladdr((void *)pcs[i], &info) != 0 && info.dli_fname != NULL) {
			const char *image = strrchr(info.dli_fname, '/');

			at += info.dli_sname != NULL && pcs[i] - (uintptr_t)info.dli_saddr < 0x4000 ?
			    snprintf(line + at, sizeof(line) - at, " %s", info.dli_sname) :
			    snprintf(line + at, sizeof(line) - at, " %s+%#lx", image != NULL ? image + 1 : info.dli_fname, pcs[i] - (uintptr_t)info.dli_fbase);
		} else {
			at += snprintf(line + at, sizeof(line) - at, " %#lx", pcs[i]);
		}
	}
	say("%s\n", line);
}

static void *
stall_watch(void *argument)
{
	thread_t main_thread = (thread_t)(uintptr_t)argument;
	uint64_t said_turn = 0, next_ms = 25;

	for (;;) {
		uint64_t began = turn_began;

		usleep(10000);
		if (began == 0 || began != turn_began) {
			continue;
		}
		uint64_t ms = (mach_absolute_time() - began) * timebase.numer / timebase.denom / 1000000;

		if (began != said_turn) {
			said_turn = began;
			next_ms = 25;
		}
		if (ms >= next_ms && ms < 2000) {
			stall_say(main_thread, ms);
			next_ms = ms + 50;
		}
	}
	return NULL;
}

static void
watch_main_loop(void)
{
	if (!scion_boot_arg_is("touch_lat", "1")) {
		return;
	}
	mach_timebase_info(&timebase);
	{
		pthread_t watcher;

		main_stack_top = (uintptr_t)pthread_get_stackaddr_np(pthread_self());
		main_stack_bottom = main_stack_top - pthread_get_stacksize_np(pthread_self());
		if (pthread_create(&watcher, NULL, stall_watch, (void *)(uintptr_t)mach_thread_self()) == 0) {
			pthread_detach(watcher);
		}
	}
	CFRunLoopAddObserver(CFRunLoopGetMain(), CFRunLoopObserverCreate(NULL, kCFRunLoopAfterWaiting, true, LONG_MIN,
	    main_loop_turn, NULL), kCFRunLoopCommonModes);
	CFRunLoopAddObserver(CFRunLoopGetMain(), CFRunLoopObserverCreate(NULL, kCFRunLoopBeforeWaiting, true, CA_COMMIT_ORDER - 1,
	    main_loop_turn, NULL), kCFRunLoopCommonModes);
	{
		CFRunLoopObserverContext after = { .info = (void *)1 };

		CFRunLoopAddObserver(CFRunLoopGetMain(), CFRunLoopObserverCreate(NULL, kCFRunLoopBeforeWaiting, true,
		    CA_COMMIT_ORDER + 1, main_loop_turn, &after), kCFRunLoopCommonModes);
	}
}

/* ---- methods of SpringBoard's classes, replaced --------------------------------------------------- */

/*
 * SpringBoard's own frame rate caps (boot-arg sb_fps=0 leaves them as Apple set them). Some of SpringBoard's animations
 * ask CoreAnimation for fewer frames than the panel has, through their settings' frame rate range: the crossfade of the
 * home screen's page dots and the search pill below the icons that follows every page's slide is
 * CAFrameRateRangeMake(20, 30, 0) (-[SBFolderScrollAccessoryView _setUpAnimation], both pageControlFadeInSettings and
 * auxiliaryViewFadeInSettings, Darwin userland 16.5, 20F66). CoreAnimation then gives SpringBoard's display link 30
 * a second for as long as that animation runs: 400 to 700 ms after the finger lifts and again from 800 ms, half of
 * all the refreshes missed in the USB console's swipe test (3 November: SpringBoard's commits 33.3 ms apart there,
 * the swaps' own timestamps 33.3 ms apart, nothing late). On an iPhone the same 30 a second is a power saving. Here
 * the ranges are raised, as they are set, so that they reach at least the panel's rate: a range whose most is under
 * SB_FPS_FLOOR gets that as its most and as its preferred rate; one that already allows it is left alone.
 */
#define SB_FPS_FLOOR    60.0f
typedef struct {
	float minimum, maximum, preferred;
} sb_frame_rate_range;
static unsigned sb_fps_raised;

static sb_frame_rate_range
sb_fps_raise(sb_frame_rate_range range)
{
	if (range.maximum > 0.0f && range.maximum < SB_FPS_FLOOR) {
		range.maximum = SB_FPS_FLOOR;
		range.preferred = SB_FPS_FLOOR;
		__atomic_fetch_add(&sb_fps_raised, 1, __ATOMIC_RELAXED);
	}
	return range;
}

/*
 * -[SBFFluidBehaviorSettings setFrameRateRange:highFrameRateReason:] and -[SBFAnimationSettings ...]: the same, both
 * "v32@0:8{CAFrameRateRange=fff}16I28". (Not their setPreferredFrameRateRange:, which takes the settings object that
 * holds the range, "v24@0:8@16", set through key-value coding from -initWithDefaultValues.)
 */
static void (*original_fluid_set_range)(id self, SEL selector, sb_frame_rate_range range, unsigned reason);
static void (*original_animation_set_range)(id self, SEL selector, sb_frame_rate_range range, unsigned reason);

static void
fluid_set_range(id self, SEL selector, sb_frame_rate_range range, unsigned reason)
{
	original_fluid_set_range(self, selector, sb_fps_raise(range), reason);
}

static void
animation_set_range(id self, SEL selector, sb_frame_rate_range range, unsigned reason)
{
	original_animation_set_range(self, selector, sb_fps_raise(range), reason);
}

static IMP replace_method(const char *class_name, const char *selector, uintptr_t expected, IMP replacement);

static void
sb_fps_hooks(void)
{
	if (scion_boot_arg_is("sb_fps", "0")) {
		say("hakios: SpringBoard's own frame rate caps left as they are (sb_fps=0)\n");
		return;
	}
	original_fluid_set_range = (void (*)(id, SEL, sb_frame_rate_range, unsigned))replace_method("SBFFluidBehaviorSettings",
	    "setFrameRateRange:highFrameRateReason:", 0x18e62906cUL, (IMP)fluid_set_range);
	original_animation_set_range = (void (*)(id, SEL, sb_frame_rate_range, unsigned))replace_method("SBFAnimationSettings",
	    "setFrameRateRange:highFrameRateReason:", 0x18e5f6de8UL, (IMP)animation_set_range);
	say("hakios: SpringBoard's frame rate caps raised to %.0f a second: fluid settings %s, animation settings %s "
	    "(sb_fps=0: as Apple set them)\n", SB_FPS_FLOOR,
	    original_fluid_set_range ? "yes" : "NO", original_animation_set_range ? "yes" : "NO");
}

extern const void *_dyld_get_shared_cache_range(size_t *length);

#define CACHE_BASE 0x180000000UL                /* where the cache was built to be, before the slide */

static uintptr_t slide;

/*
 * Replace -[CLASS SELECTOR] (or +[CLASS SELECTOR]: `kind` is that first character), whose code must now
 * be at the unslid address `expected` (Darwin userland 16.5, 20F66: what a replacement does depends on what the
 * original did). Returns the original.
 * (dyld interposing of the C functions underneath does not reach calls made from inside the
 * shared cache: there one library branches straight into the other.)
 */
static IMP
replace_method_of_kind(char kind, const char *class_name, const char *selector, uintptr_t expected, IMP replacement)
{
	Class cls = objc_getClass(class_name);
	Method method = cls == NULL ? NULL : kind == '+' ? class_getClassMethod(cls, sel_registerName(selector)) :
	    class_getInstanceMethod(cls, sel_registerName(selector));
	IMP original = method ? method_getImplementation(method) : NULL;

	if (original == NULL) {
		say("hakios: %c[%s %s]: not found; left alone\n", kind, class_name, selector);
		return NULL;
	}
	if (expected != 0 && (uintptr_t)original != expected + slide) {
		say("hakios: %c[%s %s]: found %#lx (20F66 expected %#lx); replacing anyway\n", kind, class_name, selector,
		    (uintptr_t)original - slide, expected);
	}
	method_setImplementation(method, replacement);
	return original;
}

static IMP
replace_method(const char *class_name, const char *selector, uintptr_t expected, IMP replacement)
{
	return replace_method_of_kind('-', class_name, selector, expected, replacement);
}

/*
 * -[SBLockdownManager _setupActivationState] asks MobileActivation and keeps the answer in the
 * _state ivar (at +8 on 20F66): 2 = activated, 1 = not, 3 = unknown; it stays 0 when there is no answer.
 */
#define LOCKDOWN_ACTIVATED              2

static void
setup_activation_state(id self, __unused SEL selector)
{
	Ivar ivar = class_getInstanceVariable(object_getClass(self), "_state");
	ptrdiff_t off = ivar != NULL ? ivar_getOffset(ivar) : 8;

	*(int *)((char *)(self) + off) = LOCKDOWN_ACTIVATED;
}

/* -[SBSetupManager _setSetupRequiredReason:]: 0 = no need for the setup assistant */
static void (*original_set_setup_required_reason)(id self, SEL selector, long reason);

static void
set_setup_required_reason(id self, SEL selector, long reason)
{
	if (reason != 0) {
		say("hakios: SpringBoard wants the setup assistant (reason %ld); not here\n", reason);
	}
	original_set_setup_required_reason(self, selector, 0);
}

/*
 * +[XBApplicationSnapshotManifestImpl _outputFormatForSnapshot:] chooses the file format of the picture
 * SpringBoard takes of an application that leaves the screen: 0 = PNG, 1 and 2 = ATX (an ASTC texture),
 * 3 = JPEG. A device with a wide colour display that can decode ASTC gets ATX, and Darwin compresses it on
 * the processor: fast with the vector code of Apple's cores, but here it takes one core more than ten
 * seconds per picture (under QEMU; seconds on the phone) -- and all that time the application waits for
 * the answer, until the watchdog for scene updates (10 s, there is no setting to scale it) kills it:
 * no application survived going to the background. JPEG takes a fraction of a second; it has no
 * transparency, so a picture that needs it becomes a PNG (which is what Darwin itself does on a device
 * without ASTC).
 */
#define SNAPSHOT_FORMAT_PNG             0
#define SNAPSHOT_FORMAT_JPEG            3

static long
snapshot_output_format(__unused id self, __unused SEL selector, id snapshot)
{
	SEL opaque = sel_registerName("isImageOpaque");

	if (snapshot != NULL && class_getInstanceMethod(object_getClass(snapshot), opaque) != NULL &&
	    ((BOOL (*)(id, SEL))objc_msgSend)(snapshot, opaque)) {
		return SNAPSHOT_FORMAT_JPEG;
	}
	return SNAPSHOT_FORMAT_PNG;
}

/* ---- battery state from redwood's Qualcomm charger stack ----------------------------------------- */

/*
 * Darwin reads battery level through UIDevice.batteryLevel and UIDevice.batteryState; SpringBoard's
 * status bar reads it the same way via SBBatteryController. Where the battery has no power source
 * of its own in the kernel (battery=1, the loader's way through Qualcomm's UEFI charger protocols),
 * we hook the UIDevice accessors to return what XNU publishes as kern.hakios.battery_soc (0..100)
 * and kern.hakios.battery_charging.
 * When the sysctl is missing (battery=1 not in boot-args, or the driver never started) we hand
 * back the value the real implementation computed; the status bar then shows whatever Darwin last
 * knew, which is better than crashing.
 * With adsp=1 the battery is a power source (the service HakiosBattery, an IOPMPowerSource:
 * drivers/power/battery/hakios.battery.cpp), which powerd reads like an iPhone's own, and from it Darwin knows
 * everything by itself; once that service is there, the hooks hand everything to Darwin's own code.
 */
static float  (*original_battery_level)(id self, SEL sel);
static long   (*original_battery_state)(id self, SEL sel);
static BOOL   (*original_battery_view_shows_percentage)(id self, SEL sel);
static void   (*original_battery_view_set_shows_percentage)(id self, SEL sel, BOOL shows);
static BOOL   (*original_battery_view_should_show_bolt)(id self, SEL sel);
static double (*original_battery_view_charge_percent)(id self, SEL sel);
static void   (*original_battery_view_set_charge_percent)(id self, SEL sel, double p);
static double (*original_ring_charging_level)(id self, SEL sel);

static int
sysctl_int(const char *name)
{
	int value = -1;
	size_t size = sizeof(value);

	sysctlbyname(name, &value, &size, NULL, 0);
	return value;
}

/* Is the battery a power source that Darwin reads by itself (see above)? Once it is, it stays one. */
static bool
battery_power_source(void)
{
	static bool found;
	io_service_t service;

	if (!found && (service = IOServiceGetMatchingService(0, IOServiceMatching("HakiosBattery"))) != 0) {
		IOObjectRelease(service);
		found = true;
	}
	return found;
}

/* ---- the cellular items of the status bar, from the kernel's modem ------------------------------ */

/*
 * SpringBoard's SBStatusBarStateAggregator fills the raw status bar data from CoreTelephony, which
 * has no baseband here. Its item updaters take the data and a getter and setter for the field
 * (Darwin userland 16.5: -[SBStatusBarStateAggregator _updateSignalStrengthItem:withData:SIMInfo:barsGetter:
 * barsSetter:], and the like for the service string): the signal one is replaced so that, when the
 * kernel's modem is registered (sysctl kern.hakios.cellular_registered, _bars: hakios.mpss.c),
 * the bars are set and the item switched on (-[... _setItem:enabled:]). The aggregator's whole
 * method list is said once in the log, for the posting to be found; and the signal item is asked
 * to update itself every few seconds while the kernel's state changes.
 */
static void (*original_update_signal_item)(id self, SEL sel, long item, void *data, id sim, void *getter, void *setter);
static id cellular_aggregator;
static int cellular_last_bars = -2, cellular_said;

/* The getters and setters are blocks (their type is "@?"): called through the block's own invoke pointer, with the block first.
 * On 16.5 they hold the raw data themselves: a setter takes only the value, a getter nothing (seen 25.12 on the S9: with
 * the data passed too, the bars came out empty and the service string setter took the data object for the string). */
struct block_layout {
	void *isa;
	int flags, reserved;
	void (*invoke)(void *, ...);
};
#define BLOCK_CALL(block, type, ...) ((type)((struct block_layout *)(block))->invoke)((block), __VA_ARGS__)

static void
update_signal_item(id self, SEL sel, long item, void *data, id sim, void *getter, void *setter)
{
	int up = sysctl_int("kern.hakios.cellular_up"), registered = sysctl_int("kern.hakios.cellular_registered");
	int bars = sysctl_int("kern.hakios.cellular_bars"), dbm = sysctl_int("kern.hakios.cellular_dbm");
	int shown;

	cellular_aggregator = self;
	if (original_update_signal_item) {
		original_update_signal_item(self, sel, item, data, sim, getter, setter);
	}
	if (cellular_said++ < 8) {
		say("hakios: cellular: signal item %ld: data %p, SIM info %p, getter %p, setter %p; the kernel says up %d registered %d bars %d dbm %d\n",
		    item, data, (void *)sim, getter, setter, up, registered, bars, dbm);
	}
	/*
	 * Force the signal item on. Darwin hides it unless its own cellular stack (CommCenter, which is
	 * not here) says there is service, so the bars never appear on their own. The kernel knows
	 * the modem's state, so once it is up the item is shown here with the kernel's bars; when the
	 * kernel has a reading but zero bars (a brief "no signal" sample, or a reading just after
	 * registration) at least one bar is forced so the icon is visibly present rather than empty.
	 * modem_bars_off=1 (as a sysctl) is not honoured; set kern.hakios.cellular_up=0 to hide it.
	 */
	/*
	 * The kernel's NAS state alternates between two reports -- "registered, signal not read" and
	 * "not registered, -86 dBm" -- so at the moments it says registered the dBm reads 0. The last
	 * real reading (within a minute) stands in for it.
	 */
	{
		static int last_dbm;
		static time_t last_dbm_at;
		time_t now = time(NULL);

		if (dbm < 0) {
			last_dbm = dbm;
			last_dbm_at = now;
		} else if (last_dbm < 0 && now - last_dbm_at < 60) {
			dbm = last_dbm;
		}
	}
	shown = bars;
	if (shown <= 0 && dbm < 0) {
		shown = dbm >= -95 ? 4 : dbm >= -105 ? 3 : dbm >= -115 ? 2 : 1;   /* derive from dBm when bars is 0 */
	}
	if (shown <= 0 && (up > 0 || registered > 0)) {
		shown = 1;                      /* up but no reading yet: still show the icon */
	}
	if (shown > 5) {
		shown = 5;
	}
	if ((up > 0 || registered > 0) && shown > 0 && setter != NULL && data != NULL) {
		BLOCK_CALL(setter, void (*)(void *, int), shown);
		((void (*)(id, SEL, long, BOOL))objc_msgSend)(self, sel_registerName("_setItem:enabled:"), item, YES);
		if (shown != cellular_last_bars) {
			say("hakios: cellular: %d bars shown (item %ld; kernel bars %d, %d dBm, registered %d)\n", shown, item, bars, dbm, registered);
		}
	}
	cellular_last_bars = shown;
}

static void (*original_update_service_item)(id self, SEL sel, long item, void *data, id sim, id other, void *g1, void *s1, void *g2, void *s2,
    void *g3, void *s3, void *g4, void *s4);

/*
 * The service item ("No SIM", the network's name): once the kernel's modem is registered, the
 * network's name (sysctl kern.hakios.cellular_operator) goes in through the item's string setter
 * and the item is switched on.
 */
static void
update_service_item(id self, SEL sel, long item, void *data, id sim, id other, void *g1, void *s1, void *g2, void *s2, void *g3, void *s3,
    void *g4, void *s4)
{
	static int said;
	static char shown[64];
	char name[64] = "";
	size_t size = sizeof(name) - 1;
	int registered = sysctl_int("kern.hakios.cellular_registered");

	if (original_update_service_item) {
		original_update_service_item(self, sel, item, data, sim, other, g1, s1, g2, s2, g3, s3, g4, s4);
	}
	sysctlbyname("kern.hakios.cellular_operator", name, &size, NULL, 0);
	if (said++ < 4) {
		say("hakios: cellular: service item %ld: data %p, SIM info %p, other %p; string getter %p setter %p, content type getter %p "
		    "setter %p; the kernel's network \"%s\"\n", item, data, (void *)sim, (void *)other, g1, s1, g3, s3, name);
	}
	/*
	 * On the S9 (25.12, cppre13) the string setter was called with the data first and took the data object for the
	 * string ("-[STTelephonyStatusDomainData getCString:maxLength:encoding:]: unrecognized selector"): SpringBoard died
	 * in a loop. The setter takes the string alone. /private/var/local/scion-service-name-off switches the name off.
	 */
	if (registered > 0 && name[0] != 0 && s1 != NULL && data != NULL && access("/private/var/local/scion-service-name-off", F_OK) != 0) {
		CFStringRef string = CFStringCreateWithCString(NULL, name, kCFStringEncodingUTF8);

		if (string != NULL) {
			BLOCK_CALL(s1, void (*)(void *, CFStringRef), string);
			((void (*)(id, SEL, long, BOOL))objc_msgSend)(self, sel_registerName("_setItem:enabled:"), item, YES);
			if (strcmp(shown, name) != 0) {
				snprintf(shown, sizeof(shown), "%s", name);
				say("hakios: cellular: service \"%s\" shown (item %ld)\n", name, item);
			}
			CFRelease(string);
		}
	}
}

/*
 * The bars are drawn by UIKit's signal view, whose "signal mode" says how: inactive (all bars grey),
 * searching, or active (the bars that count dark). Darwin's cellular stack (CommCenter, not here)
 * puts it in active mode once there is service; without it the bars stay grey whatever their
 * number. So for the cellular signal view (not the Wi-Fi one), while the kernel says the modem is
 * registered, the mode is made active. The modes seen are said in the log once each.
 */
static void (*original_set_signal_mode)(id self, SEL sel, long mode);
static long cellular_active_mode = 2;  /* _UIStatusBarSignalView: 0 inactive, 1 searching, 2 active */

static void
set_signal_mode(id self, SEL sel, long mode)
{
	static unsigned said_modes;
	const char *name = object_getClassName(self);
	bool cellular = name != NULL && strstr(name, "Cellular") != NULL;
	long wanted = mode;

	if (cellular && mode < 8 && !(said_modes & (1u << mode))) {
		said_modes |= 1u << mode;
		say("hakios: cellular: %s asked for signal mode %ld\n", name, mode);
	}
	if (cellular && sysctl_int("kern.hakios.cellular_registered") > 0 && mode != cellular_active_mode) {
		wanted = cellular_active_mode;
	}
	original_set_signal_mode(self, sel, wanted);
}

static void
signal_view_hook(void)
{
	static const char *const classes[] = { "_UIStatusBarCellularSignalView", "_UIStatusBarSignalView" };

	for (unsigned c = 0; c < sizeof(classes) / sizeof(classes[0]); c++) {
		Class cls = objc_getClass(classes[c]);
		Method method = cls ? class_getInstanceMethod(cls, sel_registerName("setSignalMode:")) : NULL;

		if (method == NULL) {
			say("hakios: cellular: no -[%s setSignalMode:]\n", classes[c]);
			continue;
		}
		original_set_signal_mode = (void (*)(id, SEL, long))method_getImplementation(method);
		method_setImplementation(method, (IMP)set_signal_mode);
		say("hakios: cellular: -[%s setSignalMode:] replaced (types \"%s\"): active while the kernel says registered\n",
		    classes[c], method_getTypeEncoding(method));
		return;         /* the base class's method serves the subclasses */
	}
}

/*
 * The data network item (the "LTE" beside the bars) and the network activity indicator, from the S9's modem
 * (kern.hakios.cellular_data, _bytes: drivers/modem/shannon/hakios.shannon_sysctl.c). The data network updater is
 * left to do its own work first; when it has put Wi-Fi there (type 5) nothing is changed, else while the kernel's
 * data context is up the type is set to LTE (4, or the number in /private/var/local/scion-lte-type) and the item is
 * switched on. The activity item is the one -_updateActivityItem switches (found the first time it runs, through
 * -_setItem:enabled:); it is switched on while pdp_ip0's byte count moved in the last 2 s.
 */
static void (*original_update_data_item)(id self, SEL sel, long item, void *data, BOOL primary, void *getter, void *setter);
static BOOL (*original_set_item)(id self, SEL sel, long item, BOOL enabled);
static void (*original_update_activity_item)(id self, SEL sel);
static long activity_item = -1;
static int in_activity_update, cellular_moving;

static long
lte_type_value(void)
{
	static long v = -2;
	if (v == -2) {
		FILE *f = fopen("/private/var/local/scion-lte-type", "r");
		v = 4;
		if (f) {
			long n;
			if (fscanf(f, "%ld", &n) == 1 && n >= 0 && n < 32) {
				v = n;
			}
			fclose(f);
		}
	}
	return v;
}

static void
update_data_item(id self, SEL sel, long item, void *data, BOOL primary, void *getter, void *setter)
{
	static int said;
	int on = sysctl_int("kern.hakios.cellular_data");
	long before = -1;

	cellular_aggregator = self;
	if (original_update_data_item) {
		original_update_data_item(self, sel, item, data, primary, getter, setter);
	}
	if (getter != NULL && data != NULL) {
		before = ((long (*)(void *))((struct block_layout *)getter)->invoke)(getter);
	}
	if (said++ < 6 || (on > 0 && said < 16)) {
		say("hakios: cellular: data network item %ld (primary %d): type %ld after the updater; the kernel's data %d\n", item,
		    primary, before, on);
	}
	if (on > 0 && primary && before != 5 && setter != NULL && data != NULL) {
		BLOCK_CALL(setter, void (*)(void *, int), (int)lte_type_value());
		((void (*)(id, SEL, long, BOOL))objc_msgSend)(self, sel_registerName("_setItem:enabled:"), item, YES);
		if (said < 12) {
			said++;
			say("hakios: cellular: data network item %ld: type %ld (LTE) shown\n", item, lte_type_value());
		}
	}
}

static BOOL
set_item(id self, SEL sel, long item, BOOL enabled)
{
	if (in_activity_update && activity_item < 0) {
		activity_item = item;
		say("hakios: cellular: the activity item is %ld (the updater asked for it %s)\n", item, enabled ? "on" : "off");
	}
	if (activity_item >= 0 && item == activity_item && !enabled && cellular_moving) {
		enabled = YES;          /* our packets move: the indicator stays on */
	}
	return original_set_item(self, sel, item, enabled);
}

static void
update_activity_item(id self, SEL sel)
{
	cellular_aggregator = self;
	in_activity_update = 1;
	original_update_activity_item(self, sel);
	in_activity_update = 0;
	if (activity_item >= 0 && cellular_moving) {
		original_set_item(self, sel_registerName("_setItem:enabled:"), activity_item, YES);
	}
}

static void
cellular_ui_hook(void)
{
	Class cls = objc_getClass("SBStatusBarStateAggregator");
	const char *data_selector = "_updateDataNetworkItem:withData:primary:dataNetworkTypeGetter:dataNetworkTypeSetter:";
	Method m;

	if (cls == Nil) {
		return;
	}
	if ((m = class_getInstanceMethod(cls, sel_registerName(data_selector))) != NULL) {
		say("hakios: cellular: -[SBStatusBarStateAggregator %s] types \"%s\": replaced\n", data_selector,
		    method_getTypeEncoding(m));
		original_update_data_item = (void (*)(id, SEL, long, void *, BOOL, void *, void *))method_getImplementation(m);
		method_setImplementation(m, (IMP)update_data_item);
	} else {
		say("hakios: cellular: no -[SBStatusBarStateAggregator %s]\n", data_selector);
	}
	if ((m = class_getInstanceMethod(cls, sel_registerName("_setItem:enabled:"))) != NULL) {
		say("hakios: cellular: -[SBStatusBarStateAggregator _setItem:enabled:] types \"%s\": replaced\n", method_getTypeEncoding(m));
		original_set_item = (BOOL (*)(id, SEL, long, BOOL))method_getImplementation(m);
		method_setImplementation(m, (IMP)set_item);
		if ((m = class_getInstanceMethod(cls, sel_registerName("_updateActivityItem"))) != NULL) {
			original_update_activity_item = (void (*)(id, SEL))method_getImplementation(m);
			method_setImplementation(m, (IMP)update_activity_item);
			say("hakios: cellular: -[SBStatusBarStateAggregator _updateActivityItem] replaced\n");
		}
	}
	/* every second: the data context and the byte count; the items asked to update when they change */
	dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());

	dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), NSEC_PER_SEC, NSEC_PER_SEC / 4);
	dispatch_source_set_event_handler(timer, ^{
		static int last_data = -2, quiet;
		static uint64_t last_bytes;
		uint64_t bytes = 0;
		size_t size = sizeof(bytes);
		int data = sysctl_int("kern.hakios.cellular_data"), moving;

		if (sysctlbyname("kern.hakios.cellular_bytes", &bytes, &size, NULL, 0) != 0) {
			bytes = 0;
		}
		quiet = bytes != last_bytes ? 0 : quiet + 1;
		last_bytes = bytes;
		moving = data > 0 && quiet < 2;
		if (cellular_aggregator == nil) {
			return;
		}
		if (data != last_data) {
			last_data = data;
			SEL s = sel_registerName("_updateDataNetworkItem");
			if (class_getInstanceMethod(object_getClass(cellular_aggregator), s)) {
				((void (*)(id, SEL))objc_msgSend)(cellular_aggregator, s);
			}
			/* the no-argument updater leaves the item alone when CoreTelephony's type has not changed (seen 25.12):
			 * the items themselves (9 primary, 10 secondary on 16.5) asked to update through -updateStatusBarItem: */
			s = sel_registerName("updateStatusBarItem:");
			if (class_getInstanceMethod(object_getClass(cellular_aggregator), s)) {
				((void (*)(id, SEL, int))objc_msgSend)(cellular_aggregator, s, 9);
				((void (*)(id, SEL, int))objc_msgSend)(cellular_aggregator, s, 10);
			}
			s = sel_registerName("_updateServiceItem");
			if (class_getInstanceMethod(object_getClass(cellular_aggregator), s)) {
				((void (*)(id, SEL))objc_msgSend)(cellular_aggregator, s);
			}
			say("hakios: cellular: the kernel's data context %s: the data network item asked to update\n", data > 0 ? "up" : "down");
		}
		if (moving != cellular_moving) {
			static int said_sync;
			cellular_moving = moving;
			if (original_update_activity_item != NULL) {
				((void (*)(id, SEL))objc_msgSend)(cellular_aggregator, sel_registerName("_updateActivityItem"));
			}
			/*
			 * Item 32 alone draws nothing in 16.5's status bar (seen 25.12): the spinner beside the time is the
			 * aggregator's sync activity indicator, and on the home screen its "activity indicator on home screen".
			 * Both follow pdp_ip0's bytes.
			 */
			const char *const sels[] = { "setShowsSyncActivityIndicator:", "setShowsActivityIndicatorOnHomeScreen:" };
			for (unsigned k = 0; k < 2; k++) {
				SEL s = sel_registerName(sels[k]);
				if (class_getInstanceMethod(object_getClass(cellular_aggregator), s)) {
					((void (*)(id, SEL, BOOL))objc_msgSend)(cellular_aggregator, s, moving ? YES : NO);
					if (said_sync < 6) {
						say("hakios: cellular: -[SBStatusBarStateAggregator %s%s]\n", sels[k], moving ? "YES" : "NO");
					}
				} else if (said_sync < 6) {
					say("hakios: cellular: no -[SBStatusBarStateAggregator %s]\n", sels[k]);
				}
			}
			said_sync++;
		}
	});
	dispatch_resume(timer);
}

/*
 * Calls (the kernel's kern.hakios.cellular_call, _caller, _dial, _hangup; hakios.shannon_sysctl.c). There is no CommCenter
 * and no callservicesd here, so SpringBoard itself does what the phone must: an incoming call wakes the screen, rings
 * (a ringtone, again as each play ends) and vibrates every two seconds, with an alert that names the caller and refuses
 * the call; a call that stops ringing unanswered leaves a "missed call" alert; a call made (the Phone application,
 * src/phone_app.m) has an alert with "End". The alerts are CFUserNotifications, which SpringBoard serves itself: made and
 * waited for on a queue of their own, never on the main thread. Numbers are shown, never logged.
 */
typedef void *cf_note_t;
static cf_note_t (*note_create)(CFAllocatorRef, CFTimeInterval, CFOptionFlags, SInt32 *, CFDictionaryRef);
static SInt32 (*note_wait)(cf_note_t, CFTimeInterval, CFOptionFlags *);
static SInt32 (*note_cancel)(cf_note_t);
static void (*sound_play)(uint32_t);
static int32_t (*sound_create)(CFURLRef, uint32_t *);
static int32_t (*sound_dispose)(uint32_t);
static int32_t (*sound_on_end)(uint32_t, CFRunLoopRef, CFStringRef, void (*)(uint32_t, void *), void *);
static dispatch_queue_t call_queue;
static cf_note_t call_note;             /* the alert on screen now (incoming or outgoing), NULL none; main thread's */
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
		sound_on_end = (int32_t (*)(uint32_t, CFRunLoopRef, CFStringRef, void (*)(uint32_t, void *), void *))dlsym(at,
		    "AudioServicesAddSystemSoundCompletion");
	}
	if (cf != NULL) {
		note_create = (cf_note_t (*)(CFAllocatorRef, CFTimeInterval, CFOptionFlags, SInt32 *, CFDictionaryRef))dlsym(cf,
		    "CFUserNotificationCreate");
		note_wait = (SInt32 (*)(cf_note_t, CFTimeInterval, CFOptionFlags *))dlsym(cf, "CFUserNotificationReceiveResponse");
		note_cancel = (SInt32 (*)(cf_note_t))dlsym(cf, "CFUserNotificationCancel");
	}
	call_queue = dispatch_queue_create("hakios.calls", DISPATCH_QUEUE_SERIAL);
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
	if (ring_id != 0 && sound_dispose != NULL) {
		(void)sound_dispose(ring_id);    /* (stops it if it plays) */
	}
	ring_id = 0;
}

/* an alert; with a button that ends the call (hangup: its default button writes kern.hakios.cellular_hangup = 1) */
static void
call_alert(CFStringRef header, CFStringRef message, CFStringRef button, CFStringRef other, bool hangup, bool keep)
{
	if (note_create == NULL) {
		return;
	}
	if (keep && call_note != NULL && note_cancel != NULL) {
		(void)note_cancel(call_note);
		call_note = NULL;
	}
	CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

	CFDictionarySetValue(d, CFSTR("AlertHeader"), header);
	CFDictionarySetValue(d, CFSTR("AlertMessage"), message);
	CFDictionarySetValue(d, CFSTR("DefaultButtonTitle"), button);
	if (other != NULL) {
		CFDictionarySetValue(d, CFSTR("AlternateButtonTitle"), other);
	}
	CFDictionarySetValue(d, CFSTR("SBUserNotificationLockScreenAlertHeader"), header);
	CFDictionarySetValue(d, CFSTR("SBUserNotificationLockScreenAlertMessage"), message);
	CFDictionarySetValue(d, CFSTR("SBUserNotificationDismissOnLock"), kCFBooleanFalse);
	CFDictionarySetValue(d, CFSTR("SBUserNotificationDontDismissOnUnlock"), kCFBooleanTrue);
	CFDictionarySetValue(d, CFSTR("SBUserNotificationAllowMenuButtonDismissal"), kCFBooleanFalse);
	SInt32 err = 0;
	cf_note_t note = note_create(NULL, 0, 3 /* kCFUserNotificationPlainAlertLevel */, &err, d);

	CFRelease(d);
	if (note == NULL) {
		say("hakios: calls: the alert was not made (%d)\n", (int)err);
		return;
	}
	if (keep) {
		call_note = note;
	}
	dispatch_async(call_queue, ^{
		CFOptionFlags flags = 0;
		SInt32 r = note_wait != NULL ? note_wait(note, 0, &flags) : -1;

		if (r == 0 && hangup && (flags & 3) == 0 /* kCFUserNotificationDefaultResponse */) {
			int one = 1;

			say("hakios: calls: \"%s\" pressed: the call ended\n", "default button");
			(void)sysctlbyname("kern.hakios.cellular_hangup", NULL, NULL, &one, sizeof(one));
		}
		bool silence = r == 0 && (flags & 3) == 1;     /* kCFUserNotificationAlternateResponse: "Wycisz" */

		dispatch_async(dispatch_get_main_queue(), ^{
			if (silence && ringing_now) {
				ringing_now = 2;        /* still ringing on the network, quiet here: no sound, no vibration */
				ring_stop();
			}
			if (call_note == note) {
				call_note = NULL;
			}
			CFRelease(note);
		});
	});
}

static __unused void
call_alert_off(void)
{
	if (call_note != NULL && note_cancel != NULL) {
		(void)note_cancel(call_note);
	}
	call_note = NULL;
}

/*
 * The call's screen, laid out as iOS 16.5's own, in a window of SpringBoard's above the lock screen (the phone stays locked):
 * incoming: the number, "Wycisz" where iOS has "Remind Me", red "Odrzuć", green "Odbierz";
 * outgoing: the number, "dzwonię…" then the call's time, the six round buttons, the red end button.
 * "Odbierz" and the six are shown greyed: answering, the microphone, the keypad's tones need the voice path, and without
 * ABOX's firmware the modem dies of it.
 */
static id call_window, call_number_label, call_status_label, call_target, call_grid, call_pad;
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
static void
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
}

static void
call_screen_decline(__unused id self, __unused SEL cmd, __unused id sender)
{
	int one = 1;

	say("hakios: calls: the red button pressed on the call screen: the call ended\n");
	ringing_now = 2;
	ring_stop();
	(void)sysctlbyname("kern.hakios.cellular_hangup", NULL, NULL, &one, sizeof(one));
}

static void
call_screen_silence(__unused id self, __unused SEL cmd, __unused id sender)
{
	say("hakios: calls: \"Wycisz\" pressed on the call screen\n");
	ringing_now = 2;        /* still ringing on the network, quiet here */
	ring_stop();
}

static void
call_screen_answer(__unused id self, __unused SEL cmd, __unused id sender)
{
	int one = 1, r;

	ringing_now = 2;
	ring_stop();
	r = sysctlbyname("kern.hakios.cellular_answer", NULL, NULL, &one, sizeof(one));
	say("hakios: calls: \"Odbierz\" pressed on the call screen: %s (%d)\n", r == 0 ? "answering" : "NOT answered", r == 0 ? 0 : errno);
}

/* a round button of the six shown on (white, its symbol dark) or off (grey, its symbol white) */
static void
call_button_lit(id button, bool on)
{
	((void (*)(id, SEL, id))objc_msgSend)(button, sel_registerName("setBackgroundColor:"),
	    on ? ui_color(1, 1, 1, 1) : ui_color(1, 1, 1, 0.16));
	((void (*)(id, SEL, id))objc_msgSend)(button, sel_registerName("setTintColor:"), on ? ui_color(0, 0, 0, 1) : ui_color(1, 1, 1, 1));
}

static bool
call_switch(const char *name, bool *flag, id button)
{
	int v = !*flag, r = sysctlbyname(name, NULL, NULL, &v, sizeof(v));

	if (r == 0) {
		*flag = v;
		call_button_lit(button, v);
	}
	say("hakios: calls: %s -> %d %s\n", name, v, r == 0 ? "set" : "REFUSED");
	return r == 0;
}

static void
call_screen_mute(__unused id self, __unused SEL cmd, id sender)
{
	(void)call_switch("kern.hakios.call_mute", &call_muted, sender);
}

static void
call_screen_speaker(__unused id self, __unused SEL cmd, id sender)
{
	(void)call_switch("kern.hakios.call_speaker", &call_on_speaker, sender);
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
	int key = (int)((long (*)(id, SEL))objc_msgSend)(sender, sel_registerName("tag")), r;
	size_t n = strlen(call_digits);

	r = sysctlbyname("kern.hakios.call_dtmf", NULL, NULL, &key, sizeof(key));
	if (sound_play != NULL) {
		/* the key's tone here too, as iOS plays it: the system sounds dtmf-0 ... dtmf-9 (1200-1209), star 1210, pound 1211 */
		sound_play(key == '*' ? 1210 : key == '#' ? 1211 : 1200 + (key - '0'));
	}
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
	if (r != 0) {
		say("hakios: calls: a keypad tone NOT sent (%d)\n", errno);
	}
}

static void
call_screen_key_up(__unused id self, __unused SEL cmd, __unused id sender)
{
	int zero = 0;

	(void)sysctlbyname("kern.hakios.call_dtmf", NULL, NULL, &zero, sizeof(zero));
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
	ui_round_button(parent, w * 0.79, h * 0.85, 60, ui_color(0, 0, 0, 0), "chevron.down", 24, CFSTR("ukryj"), "keypad:");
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

/*
 * The volume keys in a call: SpringBoard's AVSystemController changes the "PhoneCall" category's volume, which the audio
 * plug-in never hears (no phone call audio session here); its notification is taken and the volume (0 to 100) written to
 * kern.hakios.call_volume, which ABOX's driver applies to the call's downlink. The window's level is looked at again: the
 * HUD's window may exist only from the first press.
 */
static void
call_volume_changed(__unused CFNotificationCenterRef center, __unused void *observer, __unused CFNotificationName name,
    __unused const void *object, CFDictionaryRef info)
{
	float v = -1;
	char category[64] = "";

	if (info != NULL && CFGetTypeID(info) == CFDictionaryGetTypeID()) {
		CFTypeRef n = CFDictionaryGetValue(info, CFSTR("AVSystemController_AudioVolumeNotificationParameter"));
		CFTypeRef c = CFDictionaryGetValue(info, CFSTR("AVSystemController_AudioCategoryNotificationParameter"));

		if (n != NULL && CFGetTypeID(n) == CFNumberGetTypeID()) {
			(void)CFNumberGetValue((CFNumberRef)n, kCFNumberFloatType, &v);
		}
		if (c != NULL && CFGetTypeID(c) == CFStringGetTypeID()) {
			(void)CFStringGetCString((CFStringRef)c, category, sizeof(category), kCFStringEncodingUTF8);
		}
	}
	if (call_window == nil && strstr(category, "PhoneCall") == NULL) {
		return;
	}
	if (v >= 0 && v <= 1) {
		int pct = (int)(v * 100 + 0.5f);

		(void)sysctlbyname("kern.hakios.call_volume", NULL, NULL, &pct, sizeof(pct));
		say("hakios: calls: the volume keys: %d%% (%s)\n", pct, category);
	}
	if (call_window != nil) {
		((void (*)(id, SEL, double))objc_msgSend)(call_window, sel_registerName("setWindowLevel:"), call_window_level());
	}
}

static void
call_screen_status(CFStringRef text)
{
	if (call_status_label != nil) {
		((void (*)(id, SEL, id))objc_msgSend)(call_status_label, sel_registerName("setText:"), (id)text);
	}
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
	win = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("UIWindow"), sel_registerName("alloc"));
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
	    outgoing ? CFSTR("dzwonię…") : CFSTR("Połączenie przychodzące"), 18, 0.0, 0.6);
	if (!outgoing) {
		ui_round_button(win, w * 0.25, h * 0.665, 44, ui_color(0, 0, 0, 0), "bell.slash.fill", 22, CFSTR("Wycisz"), "silence:");
		ui_round_button(win, w * 0.25, h * 0.815, d, red, "phone.down.fill", 30, CFSTR("Odrzuć"), "decline:");
		ui_round_button(win, w * 0.75, h * 0.815, d, green, "phone.fill", 30, CFSTR("Odbierz"), "answer:");
	} else {
		static const char *symbols[6] = { "mic.slash.fill", "circle.grid.3x3.fill", "speaker.wave.3.fill",
		    "plus", "video.fill", "person.crop.circle" };
		CFStringRef captions[6] = { CFSTR("wycisz"), CFSTR("klawiatura"), CFSTR("głośnik"),
		    CFSTR("dodaj"), CFSTR("FaceTime"), CFSTR("kontakty") };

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

/*
 * The Phone app's "Ostatnie" (recents): iOS's callservicesd writes every call there, we have none, so each call is put in
 * through CallHistory.framework's own CHManager -addToCallHistory: (on call_queue: a store that hangs blocks no screen).
 * status: 1 connected incoming, 2 connected outgoing, 8 missed (CHCallStatus).
 */
static id
ch_msg0(id o, const char *s)
{
	return ((id (*)(id, SEL))objc_msgSend)(o, sel_registerName(s));
}

static id
ch_msg1(id o, const char *s, id a)
{
	return ((id (*)(id, SEL, id))objc_msgSend)(o, sel_registerName(s), a);
}

static bool
ch_has(id o, const char *s)
{
	return o != nil && class_respondsToSelector(object_getClass(o), sel_registerName(s));
}

static void
call_history_add(const char *number, unsigned status, double start, double duration)
{
	struct { char s[48]; } copy;     /* (a block may hold a struct, not an array) */

	strlcpy(copy.s, number, sizeof(copy.s));
	dispatch_async(call_queue, ^{
		static id manager;
		Class call_cls, handle_cls;

		if (dlopen("/System/Library/PrivateFrameworks/CallHistory.framework/CallHistory", RTLD_NOW) == NULL) {
			say("hakios: calls: history: no CallHistory.framework\n");
			return;
		}
		call_cls = objc_getClass("CHRecentCall");
		handle_cls = objc_getClass("CHHandle");
		if (manager == nil && objc_getClass("CHManager") != Nil) {
			manager = ch_msg0((id)ch_msg0((id)objc_getClass("CHManager"), "alloc"), "init");
		}
		if (call_cls == Nil || !ch_has(manager, "addToCallHistory:")) {
			say("hakios: calls: history: CHRecentCall %s, CHManager -addToCallHistory: %s\n", call_cls ? "yes" : "NO",
			    ch_has(manager, "addToCallHistory:") ? "yes" : "NO");
			return;
		}
		id call = ch_msg0((id)ch_msg0((id)call_cls, "alloc"), "init");
		id value = ((id (*)(id, SEL, const char *))objc_msgSend)((id)objc_getClass("NSString"),
		    sel_registerName("stringWithUTF8String:"), copy.s);
		id date = ((id (*)(id, SEL, double))objc_msgSend)((id)objc_getClass("NSDate"),
		    sel_registerName("dateWithTimeIntervalSinceReferenceDate:"), start);

		ch_msg1((id)call, "setCallerId:", value);
		if (handle_cls != Nil && ch_has(call, "setRemoteParticipantHandles:")) {
			id handle = ((id (*)(id, SEL, long, id, id))objc_msgSend)(ch_msg0((id)handle_cls, "alloc"),
			    sel_registerName("initWithType:value:normalizedValue:"), 2 /* phone number */, value, value);

			ch_msg1((id)call, "setRemoteParticipantHandles:", ch_msg1((id)objc_getClass("NSSet"), "setWithObject:", handle));
			ch_msg0((id)handle, "release");
		}
		if (ch_has(call, "setHandleType:")) {
			((void (*)(id, SEL, long))objc_msgSend)(call, sel_registerName("setHandleType:"), 2);
		}
		ch_msg1((id)call, "setDate:", date);
		((void (*)(id, SEL, double))objc_msgSend)(call, sel_registerName("setDuration:"), duration);
		((void (*)(id, SEL, unsigned))objc_msgSend)(call, sel_registerName("setCallStatus:"), status);
		((void (*)(id, SEL, unsigned))objc_msgSend)(call, sel_registerName("setCallType:"), 1 /* telephony */);
		if (ch_has(call, "setMediaType:")) {
			((void (*)(id, SEL, long))objc_msgSend)(call, sel_registerName("setMediaType:"), 1 /* audio */);
		}
		if (ch_has(call, "setServiceProvider:")) {
			ch_msg1((id)call, "setServiceProvider:", (id)CFSTR("com.apple.Telephony"));
		}
		if (ch_has(call, "setIsoCountryCode:")) {
			ch_msg1((id)call, "setIsoCountryCode:", (id)CFSTR("pl"));
		}
		if (ch_has(call, "setUniqueId:")) {
			ch_msg1((id)call, "setUniqueId:", ch_msg0((id)ch_msg0((id)objc_getClass("NSUUID"), "UUID"), "UUIDString"));
		}
		if (ch_has(call, "setRead:")) {
			((void (*)(id, SEL, BOOL))objc_msgSend)(call, sel_registerName("setRead:"), status == 8 ? NO : YES);
		}
		if (status == 8 && ch_has(call, "setUnreadCount:")) {
			((void (*)(id, SEL, unsigned long))objc_msgSend)(call, sel_registerName("setUnreadCount:"), 1);
		}
		ch_msg1((id)manager, "addToCallHistory:", call);
		ch_msg0((id)call, "release");
		say("hakios: calls: history: a call added (status %u, %.0f s)\n", status, duration);
	});
}

static void
call_ui_hook(void)
{
	call_ui_init();
	dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());

	dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 6 * NSEC_PER_SEC), NSEC_PER_SEC / 2, NSEC_PER_SEC / 10);
	dispatch_source_set_event_handler(timer, ^{
		static int last = 0, ticks;
		static char who[48];
		static double started, connected;
		static bool incoming;
		int state = sysctl_int("kern.hakios.cellular_call");
		char caller[48] = "";
		size_t size = sizeof(caller) - 1;

		if (state < 0) {
			state = 0;
		}
		if (state != 0 && sysctlbyname("kern.hakios.cellular_caller", caller, &size, NULL, 0) == 0 && caller[0] != 0) {
			strlcpy(who, caller, sizeof(who));
		}
		char pretty[64];

		call_number_pretty(who[0] != 0 ? who : "nieznany numer", pretty, sizeof(pretty));
		CFStringRef number = CFStringCreateWithCString(NULL, pretty, kCFStringEncodingUTF8);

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
				/* into "Ostatnie": an incoming one never answered is missed; an outgoing one is outgoing, answered or not */
				call_history_add(who[0] != 0 ? who : "", incoming ? (connected ? 1 : 8) : 2, started,
				    connected ? CFAbsoluteTimeGetCurrent() - connected : 0);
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
				if (state == 0) {
					CFStringRef m = CFStringCreateWithFormat(NULL, NULL, CFSTR("%@"), number);

					screen_wake();
					call_alert(CFSTR("Nieodebrane połączenie"), m, CFSTR("OK"), NULL, false, false);
					CFRelease(m);
				}
			}
			if ((state == 1 || state == 2 || state == 3) && (!incoming || state == 3)) {
				call_screen_show(number, true);     /* (an incoming one answered: the same screen as a call made) */
				if (state != 3) {
					call_screen_status(CFSTR("dzwonię…"));
				}
			} else if (state == 0 && (last == 1 || last == 2 || last == 3)) {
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

static void
cellular_hook(void)
{
	signal_view_hook();
	cellular_ui_hook();
	call_ui_hook();
	{
		const char *service_selector = "_updateServiceItem:withData:SIMInfo:otherSIMInfo:serviceStringGetter:serviceStringSetter:"
		    "serviceCrossfadeStringGetter:serviceCrossfadeStringSetter:serviceContentTypeGetter:serviceContentTypeSetter:"
		    "serviceBadgeStringGetter:serviceBadgeStringSetter:";
		Class cls = objc_getClass("SBStatusBarStateAggregator");
		Method method = cls ? class_getInstanceMethod(cls, sel_registerName(service_selector)) : NULL;

		if (method) {
			say("hakios: cellular: -[SBStatusBarStateAggregator %s] at %#lx, types \"%s\": looked at\n", service_selector,
			    (uintptr_t)method_getImplementation(method) - slide, method_getTypeEncoding(method));
			original_update_service_item = (void (*)(id, SEL, long, void *, id, id, void *, void *, void *, void *, void *, void *, void *,
			    void *))method_getImplementation(method);
			method_setImplementation(method, (IMP)update_service_item);
		}
	}
	const char *selector = "_updateSignalStrengthItem:withData:SIMInfo:barsGetter:barsSetter:";
	Class cls = objc_getClass("SBStatusBarStateAggregator");
	Method method = cls ? class_getInstanceMethod(cls, sel_registerName(selector)) : NULL;

	if (method == NULL) {
		say("hakios: cellular: no -[SBStatusBarStateAggregator %s]\n", selector);
		return;
	}
	say("hakios: cellular: -[SBStatusBarStateAggregator %s] at %#lx, types \"%s\": replaced\n", selector,
	    (uintptr_t)method_getImplementation(method) - slide, method_getTypeEncoding(method));
	original_update_signal_item = (void (*)(id, SEL, long, void *, id, void *, void *))method_getImplementation(method);
	method_setImplementation(method, (IMP)update_signal_item);
	{
		/* the whole class, once: which updaters and posters there are */
		unsigned count = 0;
		Method *list = class_copyMethodList(cls, &count);
		char line[1024] = "";
		size_t at = 0;

		for (unsigned i = 0; list && i < count; i++) {
			const char *name = sel_getName(method_getName(list[i]));
			size_t n = strlen(name);

			if (at + n + 2 > sizeof(line)) {
				say("hakios: cellular: aggregator methods: %s\n", line);
				line[0] = 0;
				at = 0;
			}
			memcpy(line + at, name, n);
			at += n;
			line[at++] = ' ';
			line[at] = 0;
		}
		if (at) {
			say("hakios: cellular: aggregator methods: %s\n", line);
		}
		free(list);
	}
	/* every 3 s: when the kernel's registration or bars change, the item is asked to update itself */
	dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());

	dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC), 3 * NSEC_PER_SEC, NSEC_PER_SEC / 2);
	dispatch_source_set_event_handler(timer, ^{
		static int last_registered = -2, last_bars = -2;
		int registered = sysctl_int("kern.hakios.cellular_registered"), bars = sysctl_int("kern.hakios.cellular_bars");

		if ((registered != last_registered || bars != last_bars) && cellular_aggregator != nil) {
			SEL update = sel_registerName("_updateSignalStrengthItem");

			last_registered = registered;
			last_bars = bars;
			if (class_getInstanceMethod(object_getClass(cellular_aggregator), update)) {
				((void (*)(id, SEL))objc_msgSend)(cellular_aggregator, update);
				say("hakios: cellular: the signal item asked to update (registered %d, bars %d)\n", registered, bars);
			}
		}
	});
	dispatch_resume(timer);
}

/* UIDevice.batteryLevel: 0.0..1.0; -1.0 if monitoring not enabled */
static float
battery_level(id self, SEL sel)
{
	int soc = sysctl_int("kern.hakios.battery_soc");

	if (soc < 0 || soc > 100 || battery_power_source()) {
		return original_battery_level ? original_battery_level(self, sel) : -1.0f;
	}
	return (float)soc / 100.0f;
}

/* UIDevice.batteryState: 0=unknown 1=unplugged 2=charging 3=full */
static long
battery_state(id self, SEL sel)
{
	int charging = sysctl_int("kern.hakios.battery_charging");
	int present = sysctl_int("kern.hakios.battery_present");
	int plugged = sysctl_int("kern.hakios.battery_charger_present");
	int soc = sysctl_int("kern.hakios.battery_soc");

	if (charging == -1 || present == -1 || plugged == -1 || soc < 0 || soc > 100 || battery_power_source()) {
		return original_battery_state ? original_battery_state(self, sel) : 0;
	}
	if (!present) return 0;
	if (plugged && soc >= 100) return 3;
	return charging ? 2 : 1;
}

/*
 * UIKitCore's status-bar view has its own presentation policy, separate from UIDevice. With the power
 * source it is Darwin's own again: the switch Battery Percentage in Settings > Battery, which the image
 * turns on (SBShowBatteryPercentage in userland/var/mobile/Library/Preferences/com.apple.springboard.plist).
 */
static BOOL
battery_view_shows_percentage(id self, SEL sel)
{
	int soc = sysctl_int("kern.hakios.battery_soc");

	if (soc >= 0 && soc <= 100 && !battery_power_source()) return YES;
	return original_battery_view_shows_percentage ? original_battery_view_shows_percentage(self, sel) : NO;
}

static void
battery_view_set_shows_percentage(id self, SEL sel, BOOL shows)
{
	int soc = sysctl_int("kern.hakios.battery_soc");

	original_battery_view_set_shows_percentage(self, sel, (soc >= 0 && soc <= 100 && !battery_power_source()) ? YES : shows);
}

static BOOL
battery_view_should_show_bolt(id self, SEL sel)
{
	int charging = sysctl_int("kern.hakios.battery_charging");
	int present = sysctl_int("kern.hakios.battery_present");
	int plugged = sysctl_int("kern.hakios.battery_charger_present");

	if (charging != -1 && present != -1 && plugged != -1 && !battery_power_source()) return charging && present && plugged;
	return original_battery_view_should_show_bolt ? original_battery_view_should_show_bolt(self, sel) : NO;
}

/*
 * The actual number the status bar draws. _UIBatteryView keeps the fill fraction (0.0..1.0) in
 * chargePercent; it is set through setChargePercent: and read back for layout. Darwin feeds it from
 * BatteryCenter / IOPowerSources, which is empty on this phone, so without us it sits near zero
 * (the "1%" the user saw). We override both sides: setChargePercent: so the stored value is ours
 * no matter who writes it, and the getter so any layout path that reads it agrees.
 */
static double
battery_view_charge_percent(id self, SEL sel)
{
	int soc = sysctl_int("kern.hakios.battery_soc");

	if (soc >= 0 && soc <= 100 && !battery_power_source()) return (double)soc / 100.0;
	return original_battery_view_charge_percent ? original_battery_view_charge_percent(self, sel) : 0.0;
}

static void
battery_view_set_charge_percent(id self, SEL sel, double p)
{
	int soc = sysctl_int("kern.hakios.battery_soc");

	original_battery_view_set_charge_percent(self, sel, (soc >= 0 && soc <= 100 && !battery_power_source()) ? (double)soc / 100.0 : p);
}

/* The big charging ring on the lock screen (CoverSheet) reads its fill level the same way. */
static double
ring_charging_level(id self, SEL sel)
{
	int soc = sysctl_int("kern.hakios.battery_soc");

	if (soc >= 0 && soc <= 100 && !battery_power_source()) return (double)soc / 100.0;
	return original_ring_charging_level ? original_ring_charging_level(self, sel) : 0.0;
}

/* Keep SpringBoard's normal battery observers awake while the XNU cache changes. */
static void
battery_post_notifications(void)
{
	Class uidev = objc_getClass("UIDevice");
	Class notification_center = objc_getClass("NSNotificationCenter");
	id device = uidev ? ((id (*)(Class, SEL))objc_msgSend)(uidev, sel_registerName("currentDevice")) : nil;
	id center = notification_center ? ((id (*)(Class, SEL))objc_msgSend)(notification_center,
	    sel_registerName("defaultCenter")) : nil;

	if (center != nil && !battery_power_source()) {
		SEL post = sel_registerName("postNotificationName:object:");
		((void (*)(id, SEL, id, id))objc_msgSend)(center, post,
		    (id)CFSTR("UIDeviceBatteryLevelDidChangeNotification"), device);
		((void (*)(id, SEL, id, id))objc_msgSend)(center, post,
		    (id)CFSTR("UIDeviceBatteryStateDidChangeNotification"), device);
	}
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
		battery_post_notifications();
	});
}

/* ---- the lock screen's clock without a GPU ------------------------------------------------------- */

#define HAKIOS_GL "/redwood/lib/libhakios.gl.dylib"

/* Does the window server draw with OpenGL ES? The same question, asked the same way, as opengl_es() in inject.c. */
static bool
gpu_draws(void)
{
	const char *argument;
	io_service_t gpu;

	/* ... or through Metal (boot-arg metal=1 with the GPU kept: HakiosMetal.bundle, an image built with METAL_PLUGIN) */
	if (access("/redwood/lib/HakiosMetal.bundle/HakiosMetal", R_OK) == 0 &&
	    (argument = scion_boot_arg("metal", NULL)) != NULL && argument[0] != '0') {
		gpu = IOServiceGetMatchingService(0, IOServiceMatching("HakiosGPU"));
		if (gpu != 0) {
			IOObjectRelease(gpu);
			return true;
		}
	}
	if (access(HAKIOS_GL, R_OK) != 0) {
		return false;
	}
	if ((argument = scion_boot_arg("gl", NULL)) != NULL) {
		return argument[0] != '0';
	}
	gpu = IOServiceGetMatchingService(0, IOServiceMatching("HakiosGPU"));
	if (gpu == 0) {
		gpu = IOServiceGetMatchingService(0, IOServiceMatching("HakiosMali"));     /* (the Galaxy S9's) */
	}
	if (gpu != 0) {
		IOObjectRelease(gpu);
	}
	return gpu != 0;
}

/*
 * The clock of the lock screen is a "vibrant" view (BSUIVibrancyEffectView in BaseBoardUI): its
 * digits are not drawn, they are a mask -- a copy of them through a colour matrix that keeps red
 * as alpha -- through which the filter vibrantColorMatrix lets the wallpaper behind come out
 * lighter; and a gradient over the whole screen, red at the top, tones the wallpaper down the
 * same way. On the GPU that is what is seen (eagl.c draws the two filters). CoreAnimation's
 * software renderer shows neither: the digits come out red, and the top of the wallpaper as it
 * was. Why was not found out; that renderer is in QuartzCore, not here.
 * Such views have a switch, the user default BSUIVibrancyEffectViewDisabled: with it they show
 * their content as it is drawn, the clock in plain white. It is set for this run of SpringBoard
 * alone (nothing is written), and only where the software renderer draws.
 */
static void
plain_vibrancy(void)
{
	if (gpu_draws()) {
		return;
	}
	CFPreferencesSetAppValue(CFSTR("BSUIVibrancyEffectViewDisabled"), kCFBooleanTrue, kCFPreferencesCurrentApplication);
	say("hakios: SpringBoard: no GPU draws, vibrant views are plain (the lock screen's clock is white)\n");
}

/*
 * Boot-arg ui_lite=1: the system's own "Reduce Transparency" and "Reduce Motion" (Settings, Accessibility), for this
 * boot and, through var_store, the next. CoreAnimation then draws the dock, folders and widgets' platters in plain
 * colours instead of blurring what is behind them every frame, and opens and closes applications with a fade instead
 * of a zoom of the whole home screen -- the two things the Adreno spends a frame's GPU time on through Metal (2
 * November: 6 to 10 ms a frame in motion, ~30 ms for an application's close). ui_lite=0 turns both off again (what
 * var_store kept from a ui_lite=1 boot); without the boot-arg the settings are left alone.
 */
static void
ui_lite(void)
{
	size_t length = 0;
	const char *argument = scion_boot_arg("ui_lite", &length);
	CFBooleanRef on;

	if (argument == NULL || length == 0) {
		return;
	}
	on = argument[0] == '0' ? kCFBooleanFalse : kCFBooleanTrue;
	CFPreferencesSetValue(CFSTR("EnhancedBackgroundContrastEnabled"), on, CFSTR("com.apple.Accessibility"),
	    kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
	CFPreferencesSetValue(CFSTR("ReduceMotionEnabled"), on, CFSTR("com.apple.Accessibility"),
	    kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
	CFPreferencesSynchronize(CFSTR("com.apple.Accessibility"), kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
	notify_post("com.apple.accessibility.cache.enhance.background.contrast");
	notify_post("com.apple.accessibility.cache.reduce.motion");
	say("hakios: SpringBoard: ui_lite=%c: Reduce Transparency and Reduce Motion %s\n", argument[0], on == kCFBooleanTrue ? "on" : "off");
}

/* ---- the side button's long press ---------------------------------------------------------------- */

/*
 * -[SBLockHardwareButton longPress:] is what the side button's long press recognizer calls: Siri
 * (here, its "turn on Siri" sheet, nobody having turned it on). The recognizer is a timer of
 * SpringBoard's own: started when the main thread sees the press, stopped when it sees the release
 * -- and a release it has not got round to is no release. A press of the side button with the
 * display off wakes the display from inside the handling of that very press, which on an iPhone
 * takes no time. Here it takes as long as the software renderer needs for the first picture of the
 * lock screen: a tenth of a second on the phone, a second under QEMU. That is longer than a long
 * press, so there every wake by the button (and by a tap, which is a press of that button made in
 * inject.c) ended with Siri's sheet over the lock screen, however short the press had been.
 * Where the button's events come from -- inject.c, in backboardd -- it is known whether the button
 * is still held; a long press of a button that is not is dropped here.
 */
#define GESTURE_BEGAN                   1       /* UIGestureRecognizerState */
#define GESTURE_ENDED                   3       /* and cancelled, failed after it */

static void (*original_lock_long_press)(id self, SEL selector, id recognizer);

/* inject.c's com.hakios.button.lock: 1 released, 2 the power key held, 3 Bixby held for Siri; 0 not known */
static uint64_t
lock_button_state(void)
{
	static int token = NOTIFY_TOKEN_INVALID;
	uint64_t state = 0;

	if (token == NOTIFY_TOKEN_INVALID && notify_register_check("com.hakios.button.lock", &token) != NOTIFY_STATUS_OK) {
		token = NOTIFY_TOKEN_INVALID;
		return 0;
	}
	return notify_get_state(token, &state) == NOTIFY_STATUS_OK ? state : 0;
}

/*
 * The power key held: the power-off slider, as Samsung's phones have it (an iPhone X wants the side button and a volume
 * key together, which the S9's keys make awkward). SpringBoard's own action for it, found where it is.
 */
static bool
responds_to(id object, SEL selector)
{
	return object != NULL && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(object, sel_registerName("respondsToSelector:"), selector);
}

static bool
present_power_down(id lock_button)
{
	SEL actions[] = { sel_registerName("performPresentPowerDownTransientOverlayAction"),
		sel_registerName("presentPowerDownTransientOverlay") };
	const char *owners[] = { "SBMainWorkspace", "SBLockScreenManager", "SpringBoard" };

	for (size_t a = 0; a < sizeof(actions) / sizeof(actions[0]); a++) {
		if (responds_to(lock_button, actions[a])) {
			((void (*)(id, SEL))objc_msgSend)(lock_button, actions[a]);
			say("hakios: SpringBoard: the power key held: -[%s %s]\n", object_getClassName(lock_button), sel_getName(actions[a]));
			return true;
		}
		for (size_t o = 0; o < sizeof(owners) / sizeof(owners[0]); o++) {
			Class c = objc_getClass(owners[o]);
			SEL shared = strcmp(owners[o], "SpringBoard") == 0 ? sel_registerName("sharedApplication") :
			    sel_registerName("sharedInstance");
			id owner = c != Nil && responds_to((id)c, shared) ? ((id (*)(id, SEL))objc_msgSend)((id)c, shared) : NULL;

			if (responds_to(owner, actions[a])) {
				((void (*)(id, SEL))objc_msgSend)(owner, actions[a]);
				say("hakios: SpringBoard: the power key held: -[%s %s]\n", owners[o], sel_getName(actions[a]));
				return true;
			}
		}
	}
	say("hakios: SpringBoard: the power key held, but no power-off slider action was found: Siri, as before\n");
	return false;
}

static void
lock_long_press(id self, SEL selector, id recognizer)
{
	static bool dropping;
	SEL state_selector = sel_registerName("state");
	long state = recognizer != NULL && class_getInstanceMethod(object_getClass(recognizer), state_selector) != NULL ?
	    ((long (*)(id, SEL))objc_msgSend)(recognizer, state_selector) : 0;

	if (state == GESTURE_BEGAN) {
		uint64_t button = lock_button_state();

		dropping = button == 1;
		if (dropping) {
			say("hakios: SpringBoard: a long press of the side button, which was released long ago: dropped\n");
		} else if (button == 2 && present_power_down(self)) {
			dropping = true;        /* (the rest of this long press is the slider's, not Siri's) */
		}
	}
	if (dropping) {
		if (state >= GESTURE_ENDED) {
			dropping = false;
		}
		return;
	}
	original_lock_long_press(self, selector, recognizer);
}

/* ---- remote control ------------------------------------------------------------------------------ */

#define UNLOCK_SOURCE_COVER_SHEET       24      /* what the lock screen itself passes */

/*
 * The Galaxy S8's display, kept on (S8-iOS): its panel did not come back from the idle timer's dimming. Boot-arg
 * sb_keep_awake=1 or 0; by default on where the loader is the S8's (loader_platform=dreamlte), off anywhere
 * else -- the Galaxy S9's idle timer and backlight stay as they were.
 */
static void
keep_display_awake(void)
{
	if (scion_boot_arg_number("sb_keep_awake", scion_boot_arg_is("loader_platform", "dreamlte")) == 0) {
		return;
	}
	Class app_cls = objc_getClass("UIApplication");
	id app = app_cls ? ((id (*)(Class, SEL))objc_msgSend)(app_cls, sel_registerName("sharedApplication")) : nil;
	if (app != nil && class_getInstanceMethod(object_getClass(app), sel_registerName("setIdleTimerDisabled:")) != NULL) {
		((void (*)(id, SEL, BOOL))objc_msgSend)(app, sel_registerName("setIdleTimerDisabled:"), YES);
	}
	Class bl_cls = objc_getClass("SBBacklightController");
	if (bl_cls != Nil && class_getClassMethod(bl_cls, sel_registerName("sharedInstance")) != NULL) {
		id bl = ((id (*)(Class, SEL))objc_msgSend)(bl_cls, sel_registerName("sharedInstance"));
		SEL wake_sel = sel_registerName("turnOnScreenFullyWithBacklightSource:");
		if (bl != nil && class_getInstanceMethod(object_getClass(bl), wake_sel) != NULL) {
			((void (*)(id, SEL, long))objc_msgSend)(bl, wake_sel, 1);
			say("hakios: SpringBoard: keep_display_awake: turnOnScreenFullyWithBacklightSource:1\n");
		}
	}
}

static void
unlock(void)
{
	keep_display_awake();
	Class cls = objc_getClass("SBLockScreenManager");
	SEL shared = sel_registerName("sharedInstance"), locked = sel_registerName("isUILocked");
	SEL unlock_ui = sel_registerName("unlockUIFromSource:withOptions:");
	id manager;

	if (cls == NULL || class_getClassMethod(cls, shared) == NULL || class_getInstanceMethod(cls, locked) == NULL ||
	    class_getInstanceMethod(cls, unlock_ui) == NULL) {
		say("hakios: unlock: SBLockScreenManager is not what it was\n");
		return;
	}
	manager = ((id (*)(Class, SEL))objc_msgSend)(cls, shared);
	if (manager == NULL) {
		say("hakios: unlock: no lock screen manager yet\n");
	} else if (!((BOOL (*)(id, SEL))objc_msgSend)(manager, locked)) {
		say("hakios: unlock: not locked\n");
	} else {
		BOOL done = ((BOOL (*)(id, SEL, long, id))objc_msgSend)(manager, unlock_ui, UNLOCK_SOURCE_COVER_SHEET, NULL);

		say("hakios: unlock: asked, answer %d\n", done);
	}
}

/*
 * The poster switcher: on Darwin userland 16 a long press on the lock screen's wallpaper shrinks it into a
 * row of posters to choose from or customize. The row is PosterBoard's, an application scene of
 * that process which the lock screen hosts (CSPosterSwitcherViewController, a CALayerHost of the
 * context of PosterBoard's window over an opaque black layer). PosterBoard does lay it out -- its
 * window has the posters, "Customize" and "+", the hosted context is that window's, the scene is
 * in the foreground -- but the window server draws nothing of that context, with either
 * renderer, so what is left is the black layer under it, until a swipe up takes the switcher
 * away. Why is not known: the display is not in secure mode, SpringBoard counts the user as
 * authenticated, the same nesting of hosted contexts works for the wallpaper itself.
 * Until it is, the switcher is not offered, the way SpringBoard itself withholds it where it has
 * none (an iPad, Guided Access): its policy says the capability is not there, and the long press
 * does nothing.
 */
static BOOL
poster_switcher_allowed(__unused id self, __unused SEL selector, id *explanation)
{
	if (explanation != NULL) {
		*explanation = (id)CFSTR("the poster switcher is not shown here (see inject_sb.c)");
	}
	return NO;
}

/*
 * What SpringBoard has put on the screen, as CoreAnimation has it: every layer of every window, a
 * line each -- class and name, place, opacity, what it shows (an image, a colour, another
 * process's layers), and what is done to it: its filters by type with their inputs, in order,
 * the compositing filter, the mask. That is where a picture that comes out wrong on one renderer
 * and right on another is described: the same description goes to both.
 */
#define SEND(type, object, name)        ((type (*)(id, SEL))objc_msgSend)((id)(object), sel_registerName(name))
#define SEND1(type, object, name, argument_type, argument) \
	((type (*)(id, SEL, argument_type))objc_msgSend)((id)(object), sel_registerName(name), argument)

static const char *layers_of = "";               /* in another program than SpringBoard: " of" and its name */

static const char *
text_of(id object)
{
	id text = object ? SEND(id, object, "description") : NULL;

	return text ? SEND(const char *, text, "UTF8String") : "-";
}

/*
 * Boot-arg wallpaper_cache=1: the window that shows the wallpaper rasterized by the window server (CALayer's
 * shouldRasterize), drawn from one texture instead of composed again every frame. iOS 16's Collections poster is
 * eight to twelve full-screen layers blended together (textures of 1271 x 1823, 1326 x 1326, 1326 x 1160, ...), 1.5 to
 * 2.4 ms each on the Adreno through Metal: 15 to 20 ms of every frame in which something moves over it (2 November,
 * metal_fps=mainpass), for a picture that does not change -- nothing here moves it (no parallax without a gyroscope).
 * Looked for every 15 s from 20 s on, for windows whose class names a wallpaper or a poster.
 */
static void
wallpaper_cache_pass(void)
{
	static unsigned listed;
	id app = SEND(id, objc_getClass("UIApplication"), "sharedApplication");
	id windows = app != NULL ? SEND(id, app, "windows") : NULL;
	unsigned long count = windows != NULL ? SEND(unsigned long, windows, "count") : 0;
	id screen = SEND(id, objc_getClass("UIScreen"), "mainScreen");
	double scale = screen != NULL ? ((double (*)(id, SEL))objc_msgSend)(screen, sel_registerName("scale")) : 3.0;

	for (unsigned long i = 0; i < count; i++) {
		id window = ((id (*)(id, SEL, unsigned long))objc_msgSend)(windows, sel_registerName("objectAtIndex:"), i);
		const char *name = object_getClassName(window);
		id layer = SEND(id, window, "layer");

		if (listed < 12) {
			id sub = SEND(id, layer, "sublayers");
			say("hakios: SpringBoard: window %lu of %lu: %s, layer %s with %lu sublayers%s\n", i, count, name,
			    layer != NULL ? object_getClassName(layer) : "-", sub != NULL ? SEND(unsigned long, sub, "count") : 0UL,
			    layer != NULL && SEND(BOOL, layer, "shouldRasterize") ? ", rasterized" : "");
		}
		if ((strcasestr(name, "wallpaper") != NULL || strcasestr(name, "poster") != NULL) && layer != NULL &&
		    !SEND(BOOL, layer, "shouldRasterize")) {
			((void (*)(id, SEL, BOOL))objc_msgSend)(layer, sel_registerName("setShouldRasterize:"), YES);
			((void (*)(id, SEL, double))objc_msgSend)(layer, sel_registerName("setRasterizationScale:"), scale);
			say("hakios: SpringBoard: %s rasterized at %g (wallpaper_cache=1)\n", name, scale);
		}
	}
	listed++;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
		wallpaper_cache_pass();
	});
}

/*
 * Boot-arg wallpaper_freeze=1: the wallpaper as one still picture. Rasterizing its window (wallpaper_cache=1) did not
 * keep it from being composed again: the poster is another process's layers (PosterBoard's, through a layer host), and
 * its gradients (a 256 x 1 half-float ramp and a 32 x 32 dither each) were still drawn 3509 times in a run at 0.6 ms
 * each, the rasterized copy 1460 times at 1.2 to 3.2 ms (3 November, metal_fps=draws). The home button's animation came
 * at 28 frames a second with it and 78 with the wallpaper hidden (wallpaper_freeze=2).
 *
 * -drawViewHierarchyInRect: answers one colour for it here, secure window or not. So the picture is what is really on
 * the panel: at the home screen, with the window of the icons hidden for a moment (they blink once per boot), the pixels of the IOSurface the window server last showed (kern.hakios.fb_surface) become one opaque view in
 * the wallpaper's window, and what was there is hidden. What that gives up: the wallpaper does not change until the
 * next boot, and the lock screen shows the same picture.
 */
typedef struct { double x, y, width, height; } hk_rect;

static bool wallpaper_hide_only;        /* wallpaper_freeze=2: no picture, the wallpaper hidden (what it costs, measured) */
static const void *wallpaper_frozen_key = &wallpaper_frozen_key;

static id
wallpaper_window(void)
{
	id app = SEND(id, objc_getClass("UIApplication"), "sharedApplication");
	id windows = app != NULL ? SEND(id, app, "windows") : NULL;
	unsigned long count = windows != NULL ? SEND(unsigned long, windows, "count") : 0;

	for (unsigned long i = 0; i < count; i++) {
		id window = ((id (*)(id, SEL, unsigned long))objc_msgSend)(windows, sel_registerName("objectAtIndex:"), i);
		const char *name = object_getClassName(window);

		if (strcasestr(name, "wallpaper") != NULL || strcasestr(name, "poster") != NULL) {
			return window;
		}
	}
	return NULL;
}

/*
 * The picture is kept in /private/var (var_store keeps that across boots), for a screen of another class (fbscale=2
 * fbsubtype=1792: 1.85 times fewer pixels for the GPU), on which the poster draws nothing at all: black.
 */
#define WALLPAPER_KEPT "/var/mobile/Library/hakios-wallpaper.raw"
struct wallpaper_kept { uint32_t magic, width, height, row; };
#define WALLPAPER_MAGIC 0x57504b31

static void
wallpaper_keep(const uint8_t *pixels, size_t width, size_t height, size_t row)
{
	struct wallpaper_kept head = { WALLPAPER_MAGIC, (uint32_t)width, (uint32_t)height, (uint32_t)row };
	int fd = open(WALLPAPER_KEPT ".new", O_WRONLY | O_CREAT | O_TRUNC, 0644);

	if (fd < 0) {
		say("hakios: SpringBoard: wallpaper_freeze: %s cannot be written\n", WALLPAPER_KEPT);
		return;
	}
	bool whole = write(fd, &head, sizeof(head)) == (ssize_t)sizeof(head) &&
	    write(fd, pixels, row * height) == (ssize_t)(row * height);
	close(fd);
	if (whole) {
		rename(WALLPAPER_KEPT ".new", WALLPAPER_KEPT);
		say("hakios: SpringBoard: wallpaper_freeze: the picture kept, %zux%zu\n", width, height);
	}
}

/* The picture kept, redrawn at this screen's pixels (a texture of the screen's own size to sample); NULL: none. */
static id
wallpaper_kept_picture(double width_points, double height_points, double scale)
{
	struct wallpaper_kept head;
	int fd = open(WALLPAPER_KEPT, O_RDONLY);
	id image = NULL;

	if (fd < 0) {
		return NULL;
	}
	if (read(fd, &head, sizeof(head)) == (ssize_t)sizeof(head) && head.magic == WALLPAPER_MAGIC && head.width != 0 && head.height != 0 &&
	    head.row >= head.width * 4 && head.height < 16384) {
		size_t bytes = (size_t)head.row * head.height;
		uint8_t *pixels = malloc(bytes);

		if (pixels != NULL && read(fd, pixels, bytes) == (ssize_t)bytes) {
			size_t w = (size_t)(width_points * scale + 0.5), h = (size_t)(height_points * scale + 0.5);
			CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
			CGBitmapInfo info = kCGBitmapByteOrder32Little | kCGImageAlphaNoneSkipFirst;
			CFDataRef data = CFDataCreateWithBytesNoCopy(NULL, pixels, bytes, kCFAllocatorNull);
			CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
			CGImageRef kept = CGImageCreate(head.width, head.height, 8, 32, head.row, space, info, provider, NULL, false, kCGRenderingIntentDefault);
			CGContextRef context = CGBitmapContextCreate(NULL, w, h, 8, 0, space, info);

			if (kept != NULL && context != NULL) {
				CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
				CGContextDrawImage(context, CGRectMake(0, 0, (CGFloat)w, (CGFloat)h), kept);
				CGImageRef made = CGBitmapContextCreateImage(context);

				if (made != NULL) {
					image = ((id (*)(id, SEL, CGImageRef, double, long))objc_msgSend)((id)objc_getClass("UIImage"),
					    sel_registerName("imageWithCGImage:scale:orientation:"), made, scale, 0L);
					CGImageRelease(made);
				}
			}
			say("hakios: SpringBoard: wallpaper_freeze: the picture kept (%ux%u) drawn at %zux%zu: %s\n", head.width, head.height, w, h,
			    image != NULL ? "yes" : "NO");
			if (context != NULL) CGContextRelease(context);
			if (kept != NULL) CGImageRelease(kept);
			CGDataProviderRelease(provider);
			CFRelease(data);
			CGColorSpaceRelease(space);
		}
		free(pixels);
	}
	close(fd);
	return image;
}

/* A picture of the surface on the panel, opaque, in points of the screen's scale; NULL: none, or all one colour. */
static id
wallpaper_picture(double scale)
{
	uint32_t sid = 0;
	size_t size = sizeof(sid);
	IOSurfaceRef surface;
	id image = NULL;

	if (sysctlbyname("kern.hakios.fb_surface", &sid, &size, NULL, 0) != 0 || sid == 0 ||
	    (surface = IOSurfaceLookup(sid)) == NULL) {
		say("hakios: SpringBoard: wallpaper_freeze=1: no surface on the panel to read (%u)\n", sid);
		return NULL;
	}
	size_t width = IOSurfaceGetWidth(surface), height = IOSurfaceGetHeight(surface), row = IOSurfaceGetBytesPerRow(surface);

	IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL);
	CFDataRef pixels = CFDataCreate(NULL, IOSurfaceGetBaseAddress(surface), (CFIndex)(row * height));
	IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL);
	unsigned distinct = 0;
	if (pixels != NULL) {
		const uint8_t *at = CFDataGetBytePtr(pixels);
		uint32_t first = *(const uint32_t *)at;

		for (unsigned k = 0; k < 97; k++) {
			distinct += *(const uint32_t *)(at + (height * k / 97) * row + (width * k / 97) * 4) != first;
		}
	}
	say("hakios: SpringBoard: wallpaper_freeze=1: surface %u, %zux%zu, %zu bytes a row, format %#x: %u of 97 samples unlike the first (%#x)\n",
	    sid, width, height, row, IOSurfaceGetPixelFormat(surface), distinct, pixels != NULL ? *(const uint32_t *)CFDataGetBytePtr(pixels) : 0);
	if (pixels != NULL && distinct >= 10) {
		wallpaper_keep(CFDataGetBytePtr(pixels), width, height, row);
		CGDataProviderRef provider = CGDataProviderCreateWithCFData(pixels);
		CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
		CGImageRef cg = CGImageCreate(width, height, 8, 32, row, space, kCGBitmapByteOrder32Little | kCGImageAlphaNoneSkipFirst,
		    provider, NULL, false, kCGRenderingIntentDefault);

		if (cg != NULL) {
			image = ((id (*)(id, SEL, CGImageRef, double, long))objc_msgSend)((id)objc_getClass("UIImage"),
			    sel_registerName("imageWithCGImage:scale:orientation:"), cg, scale, 0L);
			CGImageRelease(cg);
		}
		CGColorSpaceRelease(space);
		CGDataProviderRelease(provider);
	}
	if (pixels != NULL) {
		CFRelease(pixels);
	}
	CFRelease(surface);
	return image;
}

/* The picture into the wallpaper's window, in place of what was shown there (none: only hidden). */
static void
wallpaper_put(id window, id image)
{
	id layer = SEND(id, window, "layer");
	id sublayers = SEND(id, SEND(id, layer, "sublayers"), "copy");
	unsigned long count = sublayers != NULL ? SEND(unsigned long, sublayers, "count") : 0;
	hk_rect bounds = ((hk_rect (*)(id, SEL))objc_msgSend)(window, sel_registerName("bounds"));

	if (image != NULL) {
		id view = ((id (*)(id, SEL, id))objc_msgSend)(SEND(id, objc_getClass("UIImageView"), "alloc"),
		    sel_registerName("initWithImage:"), image);

		((void (*)(id, SEL, hk_rect))objc_msgSend)(view, sel_registerName("setFrame:"), bounds);
		((void (*)(id, SEL, BOOL))objc_msgSend)(view, sel_registerName("setOpaque:"), YES);
		((void (*)(id, SEL, id))objc_msgSend)(window, sel_registerName("addSubview:"), view);
		objc_setAssociatedObject(window, wallpaper_frozen_key, view, OBJC_ASSOCIATION_RETAIN);
	} else {
		objc_setAssociatedObject(window, wallpaper_frozen_key, window, OBJC_ASSOCIATION_ASSIGN);
	}
	for (unsigned long k = 0; k < count; k++) {
		id sub = ((id (*)(id, SEL, unsigned long))objc_msgSend)(sublayers, sel_registerName("objectAtIndex:"), k);

		((void (*)(id, SEL, BOOL))objc_msgSend)(sub, sel_registerName("setHidden:"), YES);
	}
	say("hakios: SpringBoard: wallpaper_freeze: %s %s (%lu layers hidden)\n", object_getClassName(window),
	    image != NULL ? "is one picture now" : "hidden", count);
}

/* Whether the home screen is what is showing: unlocked, no application in front. */
static bool
wallpaper_home_showing(void)
{
	Class manager = objc_getClass("SBLockScreenManager");
	id shared = manager != NULL ? SEND(id, manager, "sharedInstance") : NULL;
	id app = SEND(id, objc_getClass("UIApplication"), "sharedApplication");

	if (shared == NULL || SEND(BOOL, shared, "isUILocked")) {
		return false;
	}
	/* (a selector nobody answers would abort SpringBoard: unlocked is then all that is known) */
	if (app == NULL || !class_respondsToSelector(object_getClass(app), sel_registerName("_accessibilityFrontMostApplication"))) {
		return app != NULL;
	}
	return SEND(id, app, "_accessibilityFrontMostApplication") == NULL;
}

static void
wallpaper_freeze_pass(unsigned attempt)
{
	id window = wallpaper_window();
	id screen = SEND(id, objc_getClass("UIScreen"), "mainScreen");
	double scale = screen != NULL ? ((double (*)(id, SEL))objc_msgSend)(screen, sel_registerName("scale")) : 3.0;

	if (window != NULL && objc_getAssociatedObject(window, wallpaper_frozen_key) != NULL) {
		return;
	}
	if (window != NULL && !wallpaper_hide_only) {
		hk_rect bounds = ((hk_rect (*)(id, SEL))objc_msgSend)(window, sel_registerName("bounds"));

		if (bounds.width != 375 || bounds.height != 812 || scale != 3.0) {
			id image = wallpaper_kept_picture(bounds.width, bounds.height, scale);

			if (image != NULL) {
				wallpaper_put(window, image);
				return;
			}
			say("hakios: SpringBoard: wallpaper_freeze: no picture kept for this screen (%gx%g at %g): a boot at the iPhone X's screen first\n",
			    bounds.width, bounds.height, scale);
			return;
		}
	}
	if (window == NULL || !wallpaper_home_showing()) {
		if (attempt < 720) {
			dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
				wallpaper_freeze_pass(attempt + 1);
			});
		}
		return;
	}
	if (wallpaper_hide_only) {
		wallpaper_put(window, NULL);
		return;
	}
	/* a screen of another class than the iPhone X's: no poster to read off the panel, the picture kept instead */
	{
		hk_rect bounds = ((hk_rect (*)(id, SEL))objc_msgSend)(window, sel_registerName("bounds"));

		if (bounds.width != 375 || bounds.height != 812 || scale != 3.0) {
			id image = wallpaper_kept_picture(bounds.width, bounds.height, scale);

			if (image != NULL) {
				wallpaper_put(window, image);
			} else {
				say("hakios: SpringBoard: wallpaper_freeze: no picture kept for this screen: a boot at the iPhone X's first\n");
			}
			return;
		}
	}
	/* the icons out of the way until the window server has drawn the wallpaper without them */
	id app = SEND(id, objc_getClass("UIApplication"), "sharedApplication");
	id windows = SEND(id, app, "windows");
	unsigned long count = SEND(unsigned long, windows, "count");
	CFMutableArrayRef hidden = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);

	for (unsigned long i = 0; i < count; i++) {
		id other = ((id (*)(id, SEL, unsigned long))objc_msgSend)(windows, sel_registerName("objectAtIndex:"), i);

		/*
		 * Only the window of the icons and the dock: with SpringBoard's other windows hidden as well the screen was all
		 * black (0xff000000 in all 97 samples, 4 November), the wallpaper gone with them.
		 */
		if (strcmp(object_getClassName(other), "SBHomeScreenWindow") == 0 && !SEND(BOOL, other, "isHidden")) {
			((void (*)(id, SEL, BOOL))objc_msgSend)(other, sel_registerName("setHidden:"), YES);
			CFArrayAppendValue(hidden, other);
		}
	}
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 300 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
		id image = wallpaper_picture(scale);

		for (CFIndex i = 0; i < CFArrayGetCount(hidden); i++) {
			((void (*)(id, SEL, BOOL))objc_msgSend)((id)CFArrayGetValueAtIndex(hidden, i), sel_registerName("setHidden:"), NO);
		}
		CFRelease(hidden);
		if (image != NULL) {
			wallpaper_put(window, image);
		} else if (attempt < 720) {
			dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
				wallpaper_freeze_pass(attempt + 1);
			});
		}
	});
}

static void
wallpaper_freeze_say(unsigned times)
{
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
		id window = wallpaper_window();

		say("hakios: SpringBoard: wallpaper_freeze: the wallpaper's window %s is %s\n", window != NULL ? object_getClassName(window) : "(none)",
		    window != NULL && objc_getAssociatedObject(window, wallpaper_frozen_key) != NULL ? "one picture" : "not frozen");
		if (times > 1) {
			wallpaper_freeze_say(times - 1);
		}
	});
}

static void
wallpaper_freeze(void)
{
	int freeze = (int)scion_boot_arg_number("wallpaper_freeze", 0);

	if (freeze != 1 && freeze != 2) {
		return;
	}
	wallpaper_hide_only = freeze == 2;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
		wallpaper_freeze_pass(0);
	});
	/* (said again and again: the log of a long run keeps its beginning and its end) */
	wallpaper_freeze_say(15);
}

/*
 * The iPhone X's 375 x 812 points at 2 pixels a point (fbscale=2: the layout as it is at 3, with fewer pixels to draw):
 * UIKit has no status bar for that and shows its fallback, a red bar reading rdar://45025538; nor for this panel's own
 * 360 x 800 points at 3 (fbwidth=1080 fbheight=2400, a pixel of the picture for a pixel of the panel). The status bar of the
 * iPhone of about that width does for it, it goes by points: the fallback class answers its class methods as that
 * iPhone's does, and what is allocated of it is that iPhone's (the red bar is gone with this, 4 November; a hook on
 * +visualProviderSubclassForScreen:visualProviderInfo: alone left it).
 */
static Class status_bar_split;

static id
status_bar_fallback_alloc(id self __unused, SEL selector)
{
	static unsigned said;

	if (said++ < 2) {
		say("hakios: SpringBoard: the status bar's fallback asked for: %s it is\n", class_getName(status_bar_split));
	}
	return ((id (*)(Class, SEL))objc_msgSend)(status_bar_split, selector);
}

static id
status_bar_fallback_alloc_zone(id self __unused, SEL selector, void *zone)
{
	return ((id (*)(Class, SEL, void *))objc_msgSend)(status_bar_split, selector, zone);
}

static void
status_bar_fallback_is_split(void)
{
	Class fallback = objc_getClass("_UIStatusBarVisualProvider_Fallback");
	/* (no UIScreen here: this runs in the library's constructor, before UIKit is up -- +[UIScreen mainScreen] asserted) */
	unsigned width = (unsigned)scion_boot_arg_number("fbwidth", 1125);
	status_bar_split = objc_getClass(width == 1080 ? "_UIStatusBarVisualProvider_Split1080" : "_UIStatusBarVisualProvider_Split1125");
	if (fallback == NULL || status_bar_split == NULL) {
		say("hakios: SpringBoard: no status bar fallback or split provider class (%p %p)\n", (void *)fallback, (void *)status_bar_split);
		return;
	}
	/* the class methods from the split provider up to what the two have in common, the nearest last to win */
	Class chain[8];
	unsigned depth = 0, moved = 0;

	for (Class c = status_bar_split; c != NULL && depth < 8; c = class_getSuperclass(c)) {
		bool common = false;

		for (Class f = fallback; f != NULL; f = class_getSuperclass(f)) {
			common = common || f == c;
		}
		if (common) {
			say("hakios: SpringBoard: the status bar's providers have %s in common, the fallback's parent is %s\n", class_getName(c),
			    class_getName(class_getSuperclass(fallback)));
			break;
		}
		chain[depth++] = c;
	}
	while (depth-- > 0) {
		unsigned count = 0;
		Method *methods = class_copyMethodList(object_getClass((id)chain[depth]), &count);

		for (unsigned i = 0; i < count; i++) {
			const char *name = sel_getName(method_getName(methods[i]));

			if (strcmp(name, "load") != 0 && strcmp(name, "initialize") != 0 && strcmp(name, "alloc") != 0 && strcmp(name, "allocWithZone:") != 0) {
				class_replaceMethod(object_getClass((id)fallback), method_getName(methods[i]), method_getImplementation(methods[i]),
				    method_getTypeEncoding(methods[i]));
				moved++;
			}
		}
		free(methods);
	}
	class_replaceMethod(object_getClass((id)fallback), sel_registerName("alloc"), (IMP)status_bar_fallback_alloc, "@16@0:8");
	class_replaceMethod(object_getClass((id)fallback), sel_registerName("allocWithZone:"), (IMP)status_bar_fallback_alloc_zone, "@24@0:8^v16");
	say("hakios: SpringBoard: the status bar's fallback provider is %s from now on (%u class methods)\n", class_getName(status_bar_split), moved);
}


static void
wallpaper_cache(void)
{
	if (!scion_boot_arg_is("wallpaper_cache", "1")) {
		return;
	}
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
		wallpaper_cache_pass();
	});
}

/*
 * The switcher of running applications lays a wash of wallpaper over every card behind the front
 * one, above the dimming: -[SBAppSwitcherPageView _createOrDestroyWallpaperOverlayView] makes it,
 * PaperBoardUI fills it from the image provider of the wallpaper, and the result is drawn at about
 * fifteen per cent (the layer tree: SBWallpaperEffectView at opacity 0.1497 -> PBUIFakeBlurView ->
 * PBUIWallpaperView -> PBUISnapshotReplicaView -> a UIImageView).
 *
 * Here there is no picture of the wallpaper to put in it. The wallpaper itself is drawn live by
 * PosterBoard, in another process, and hosted into SpringBoard's layer tree; SpringBoard has no
 * bitmap of it, and nothing ever bakes one -- after three and a half minutes of an idle phone
 * /var/mobile/Library holds sixty directories and not one of them is PaperBoard, PosterBoard or
 * Wallpaper. So the provider hands over a placeholder: 846 x 1827 pixels of one colour,
 * (179, 77, 179), which CoreAnimation compresses to ASTC and draws over the two cards on the left
 * at 14.9 per cent. That is what made them purple instead of merely dimmed.
 *
 * The dimming itself is right and stays: two draws of a flat black at 11.4 per cent, which is the
 * shadow one expects to see. Only the wash is left out, because a wash of a colour that is not the
 * wallpaper's is worse than no wash at all. When something here can give PaperBoardUI a real
 * picture of the wallpaper, this hook is what should go -- and until then switcher_wallpaper=1
 * among the boot-args puts it back as Darwin asks for it, so that whoever works on the wallpaper can
 * see at once whether their picture arrives, without rebuilding an image to find out.
 */
static void (*original_switcher_wallpaper_overlay)(id self, SEL selector);

static void
switcher_wallpaper_overlay(id self, SEL selector)
{
	static int wanted = -1;         /* boot-arg switcher_wallpaper=1: have it back, placeholder and all */
	static unsigned told;

	if (wanted < 0) {
		wanted = scion_boot_arg_is("switcher_wallpaper", "1");
	}
	if (told++ == 0) {
		say("hakios: the switcher's wash of wallpaper is %s\n", wanted ?
		    "drawn as Darwin asks (switcher_wallpaper=1)" : "left out: there is no picture of the wallpaper for it");
	}
	if (wanted) {
		original_switcher_wallpaper_overlay(self, selector);
	}
}

/*
 * SIRI'S ORB, which is where SpringBoard dies on this port.
 *
 * -[SpringBoard applicationDidFinishLaunching:] builds the banner manager, which builds
 * SBAssistantController, which builds Siri's presentation controller, whose -prewarmOrbViewShaders
 * makes a SUICOrbView whose -_updateMetalTextureRasterSize: asks Metal for something Metal will not
 * give: _MTLReportFailure, then abort. 48 times in the boot of 21 October, every 8.3 seconds, with
 * backboardd alive throughout for the first time.
 *
 * The message Metal reported is in none of our logs -- SpringBoard's own os_log output never
 * reaches them, where backboardd's did -- so this stands one frame above the fall and says what the
 * process has to work with: whether MTLCreateSystemDefaultDevice() answers in SpringBoard at all,
 * and with which class. That one line separates two very different diseases: our device never
 * reaching this process, and our device reaching it and refusing something.
 *
 * With siri_orb=0 among the boot-args the prewarm is skipped. That fixes nothing and is not meant
 * to: it asks what SpringBoard does NEXT, which is the only way to see the wall behind this one
 * while this one still stands.
 */
static void (*original_prewarm_orb_view_shaders)(id self, SEL selector);

static void
prewarm_orb_view_shaders(id self, SEL selector)
{
	static int skip = -1;
	id (*create)(void) = (id (*)(void))dlsym(RTLD_DEFAULT, "MTLCreateSystemDefaultDevice");
	id device = create ? create() : nil;

	if (skip < 0) {
		skip = scion_boot_arg_is("siri_orb", "0");
	}
	if (create == NULL) {
		say("hakios: Siri's orb: MTLCreateSystemDefaultDevice is not even a symbol here\n");
	} else {
		say("hakios: Siri's orb prewarms its shaders; MTLCreateSystemDefaultDevice() = %s\n",
		    device ? object_getClassName(device) : "nil");
	}
	if (skip) {
		say("hakios: Siri's orb: the prewarm is skipped (siri_orb=0), so what follows is the next wall\n");
		return;
	}
	original_prewarm_orb_view_shaders(self, selector);
	say("hakios: Siri's orb: the prewarm RETURNED -- it did not abort this time\n");
}

/*
 * Deleting sideloaded applications: an IPA unpacked by hand into /var/jb/Applications and
 * registered with uicache -p has no installer behind it -- the real uninstall goes through
 * MIS/installation_proxy, which knows nothing of these -- so every gate that asks "can this be
 * uninstalled?" answers NO and the long-press menu shows only "Remove from Home Screen". Two
 * kinds of hook fix that. Gates: -[SBApplication isUninstallSupported] (the question the
 * application record itself answers, reached from iconSupportsUninstall:) and
 * -[SBIconController isUninstallSupportedForIcon:] (the aggregator the long-press menu asks,
 * through isUninstallOrHideSupportedForIcon:inLocation:; without this one the icon's own
 * -[SBSpringBoardApplicationIcon isUninstallSupported], hardcoded NO on 20F66, hides the item).
 * Funnels: both executors -- -[SBApplicationController
 * requestUninstallApplicationWithBundleIdentifier:options:withCompletion:] (the App Library,
 * folder and dock path) and -[SBHApplicationDataSource
 * uninstallApplicationWithBundleIdentifier:options:completion:] (the home-screen menu path; its
 * ...:completion: sibling forwards here, so one hook covers both) -- intercept a bundle id that
 * lives under /var/jb/Applications and do the removal themselves: uicache -u first (it reads
 * Info.plist from the path, so it must run before the files go), then a hand-rolled rm -rf (this
 * process has no shell to borrow), then the completion block with YES on the main queue -- which
 * is what the caller's wantsUninstall block tests (bit 0 of its second argument). Everything
 * else tail-calls the original. Sideloaded means: the bundle's path is under
 * /var/jb/Applications -- gate A reads it from the application's bundleURL, the others resolve
 * the bundle id through the Info.plist of every directory there (Foundation is not linked into
 * this library: CoreFoundation only). Before any of it the user is asked: sideload_ask().
 */
#define SIDELOAD_APPS_DIR "/var/jb/Applications"
#define SIDELOAD_UICACHE  "/var/jb/usr/bin/uicache"

static bool uninstall_hooks_done;
static int uninstall_gate_says;                 /* the gate lines are capped, like aplib-diag's */

/* Is this path one of the ones we unpacked by hand? (/var is a symlink to /private/var.) */
static BOOL
sideload_path_is_ours(const char *path)
{
	static const char *const roots[] = { SIDELOAD_APPS_DIR "/", "/private" SIDELOAD_APPS_DIR "/" };

	for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
		if (strncmp(path, roots[i], strlen(roots[i])) == 0) {
			return YES;
		}
	}
	return NO;
}

/* The bundle id of an icon, whichever way its class spells it (nil when the icon is no application). */
static id
sb_icon_bundle_id(id icon)
{
	Class cls = icon == NULL ? NULL : object_getClass(icon);

	if (cls == NULL) {
		return NULL;
	}
	if (class_respondsToSelector(cls, sel_registerName("applicationBundleID"))) {
		return SEND(id, icon, "applicationBundleID");
	}
	if (class_respondsToSelector(cls, sel_registerName("application"))) {
		id application = SEND(id, icon, "application");

		if (application != NULL) {
			return SEND(id, application, "bundleIdentifier");
		}
	}
	/* Last resort: an application icon's leaf identifier IS its bundle id (initWithLeafIdentifier:...). */
	if (class_respondsToSelector(cls, sel_registerName("leafIdentifier"))) {
		return SEND(id, icon, "leafIdentifier");
	}
	return NULL;
}

/* Does this Info.plist name this bundle id? */
static BOOL
sideload_plist_names_bundle(const char *plist_path, const char *bundle_id)
{
	struct stat st;
	int fd = open(plist_path, O_RDONLY);

	if (fd < 0 || fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > 1024 * 1024) {
		if (fd >= 0) {
			close(fd);
		}
		return NO;
	}
	char *bytes = malloc((size_t)st.st_size);
	size_t got = 0;

	if (bytes == NULL) {
		close(fd);
		return NO;
	}
	while (got < (size_t)st.st_size) {
		ssize_t n = read(fd, bytes + got, (size_t)st.st_size - got);

		if (n <= 0) {
			break;
		}
		got += (size_t)n;
	}
	close(fd);
	BOOL match = NO;

	if (got == (size_t)st.st_size) {
		CFDataRef data = CFDataCreateWithBytesNoCopy(kCFAllocatorDefault, (const UInt8 *)bytes, got,
		                                                 kCFAllocatorNull);
		CFPropertyListRef plist = data == NULL ? NULL
		 : CFPropertyListCreateWithData(kCFAllocatorDefault, data, kCFPropertyListImmutable, NULL, NULL);

		if (data != NULL) {
			CFRelease(data);
		}
		if (plist != NULL && CFGetTypeID(plist) == CFDictionaryGetTypeID()) {
			CFStringRef id_in_plist = CFDictionaryGetValue((CFDictionaryRef)plist, CFSTR("CFBundleIdentifier"));

			if (id_in_plist != NULL && CFGetTypeID(id_in_plist) == CFStringGetTypeID()) {
				char said[512];

				if (CFStringGetCString(id_in_plist, said, sizeof(said), kCFStringEncodingUTF8)) {
					match = strcmp(said, bundle_id) == 0;
				}
			}
		}
		if (plist != NULL) {
			CFRelease(plist);
		}
	}
	free(bytes);
	return match;
}

/* The path of the bundle with this id under /var/jb/Applications, or NULL (caller frees). */
static char *
sideload_path_for_bundle_id(id bundle_id)
{
	if (bundle_id == NULL) {
		return NULL;
	}
	char wanted[512];

	if (!CFStringGetFileSystemRepresentation((CFStringRef)bundle_id, wanted, sizeof(wanted))) {
		return NULL;
	}
	DIR *dir = opendir(SIDELOAD_APPS_DIR);
	struct dirent *entry;
	char *found = NULL;

	while (dir != NULL && (entry = readdir(dir)) != NULL) {
		char app[640], plist[700];
		struct stat st;

		if (entry->d_name[0] == '.') {
			continue;
		}
		if (snprintf(app, sizeof(app), "%s/%s", SIDELOAD_APPS_DIR, entry->d_name) >= (int)sizeof(app)) {
			continue;
		}
		if (lstat(app, &st) != 0 || !S_ISDIR(st.st_mode)) {
			continue;
		}
		if (snprintf(plist, sizeof(plist), "%s/Info.plist", app) >= (int)sizeof(plist)) {
			continue;
		}
		if (sideload_plist_names_bundle(plist, wanted)) {
			found = strdup(app);
			break;
		}
	}
	if (dir != NULL) {
		closedir(dir);
	}
	return found;
}

/* rm -rf without a shell: opendir/lstat/unlink/rmdir, depth first. The first failures are logged
 * (capped, reset per uninstall): when a delete fails, the log names the entry that blocked it. */
static int uninstall_rm_fail_says;

static void
sideload_rm_say_failure(const char *what, const char *path)
{
	if (uninstall_rm_fail_says++ < 6) {
		say("hakios: uninstall: rm: %s %s: %s\n", what, path, strerror(errno));
	}
}

static int
sideload_remove_tree(const char *path)
{
	struct stat st;

	if (lstat(path, &st) != 0) {
		sideload_rm_say_failure("lstat", path);
		return -1;
	}
	if (!S_ISDIR(st.st_mode)) {
		if (unlink(path) != 0) {
			sideload_rm_say_failure("unlink", path);
			return -1;
		}
		return 0;
	}
	DIR *dir = opendir(path);
	struct dirent *entry;
	int failed = 0;

	if (dir == NULL) {
		sideload_rm_say_failure("opendir", path);
		return -1;
	}
	while ((entry = readdir(dir)) != NULL) {
		char child[1024];

		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
			continue;
		}
		if (snprintf(child, sizeof(child), "%s/%s", path, entry->d_name) >= (int)sizeof(child)) {
			sideload_rm_say_failure("name too long", entry->d_name);
			failed = 1;
			continue;
		}
		if (sideload_remove_tree(child) != 0) {
			failed = 1;
		}
	}
	closedir(dir);
	if (failed) {
		return -1;
	}
	if (rmdir(path) != 0) {
		sideload_rm_say_failure("rmdir", path);
		return -1;
	}
	return 0;
}

/* uicache -u the way jb_seed runs uicache -p: fork, execve with the prefix's PATH, wait. */
static void
sideload_uicache_unregister(const char *path)
{
	static char *const envp[] = { "PATH=/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/var/jb/sbin:/usr/bin:/bin:/usr/sbin:/sbin",
		                      "HOME=/var/root", NULL };
	char *const argv[] = { (char *)SIDELOAD_UICACHE, "-u", (char *)path, NULL };
	pid_t pid = fork();
	int status = 0;

	if (pid == 0) {
		execve(argv[0], argv, envp);
		_exit(127);
	}
	if (pid < 0 || waitpid(pid, &status, 0) != pid) {
		say("hakios: uninstall: uicache could not be started: %s\n", strerror(errno));
	} else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		say("hakios: uninstall: uicache -u %s: status %d (removing anyway)\n", path, status);
	} else {
		say("hakios: uninstall: uicache -u %s: ok\n", path);
	}
}

/*
 * What both funnels do once they know the bundle lives under /var/jb/Applications.
 *
 * After the user's "Delete App" (sideload_ask() below) SpringBoard is told that the application is deleted, and takes the
 * icon away itself; five seconds later, off the main thread, uicache -u and only then rm -rf: uicache reads Info.plist from
 * the path, and with the files gone it left the LaunchServices record, a ghost in the App Library (delete10).
 * The delay keeps the removal clear of whatever SpringBoard's teardown still touches
 * (delete5 crashed instantly on an rm with no delay; delete8 ~19 ms after "rm: gone").
 *
 * The deleting flag in the recent table covers the whole window: a re-entry for the same
 * bundle does not reach the original.
 */
static void sideload_uninstall_mark_deleting(const char *path, int deleting);

#define UNINSTALL_RM_DELAY_NS (5 * NSEC_PER_SEC)

static void
sideload_uninstall_schedule_rm(const char *path)
{
	char *owned = strdup(path);
	struct stat before;
	const bool known = lstat(path, &before) == 0;
	const ino_t inode = known ? before.st_ino : 0;

	uninstall_rm_fail_says = 0;

	/* From this point a re-entry for this path is caught by the recent table. */
	sideload_uninstall_mark_deleting(path, 1);
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, UNINSTALL_RM_DELAY_NS),
	    dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		struct stat now;
		int rc;

		/* put back within the delay (an update by usbdropd takes the same place): the new one is not what was to go */
		if (known && lstat(owned, &now) == 0 && now.st_ino != inode) {
			say("hakios: uninstall: %s was installed again meanwhile: kept\n", owned);
			dispatch_async(dispatch_get_main_queue(), ^{
				sideload_uninstall_mark_deleting(owned, 0);
				free(owned);
			});
			return;
		}
		/* delete11: uicache FIRST, rm second. delete10 ran rm first; uicache then
		 * could not read Info.plist from the gone path, printed its own error
		 * ("Nie można wyrejestrować", pl_PL) and still exited 0 -- our status check
		 * logged "ok" while the LaunchServices record survived => App Library ghost. */
		sideload_uicache_unregister(owned);
		rc = sideload_remove_tree(owned);

		say("hakios: uninstall: rm -rf %s: %s\n", owned, rc == 0 ? "gone" : "FAILED");
		/* The deletion is over: from here the path itself tells a re-entry (gone) from the same application
		 * installed again (there). With the flag left set, an application put back could not be deleted
		 * until SpringBoard's next start: "Remove App" did nothing. (The table is the main thread's.) */
		dispatch_async(dispatch_get_main_queue(), ^{
			sideload_uninstall_mark_deleting(owned, 0);
			free(owned);
		});
	});
}


/* The bundle id as a C string for the log lines (empty when there is none). */
static const char *
sb_bundle_id_c_string(id bundle_id, char *buffer, size_t size)
{
	if (bundle_id != NULL && CFStringGetFileSystemRepresentation((CFStringRef)bundle_id, buffer, (CFIndex)size)) {
		return buffer;
	}
	buffer[0] = '\0';
	return buffer;
}

/*
 * Memory of bundles whose files this library deleted in this session. After our completion(YES)
 * SpringBoard's own uninstall pipeline carries on and can ask for the same bundle to be uninstalled
 * again; by then the files are gone, so a funnel would fall through to the original, which acts on
 * an app record that no longer exists -- that crashed SpringBoard synchronously inside the
 * completion (SIGSEGV ~19 ms after "rm: gone", with no second funnel line). A remembered id whose
 * recorded path is really gone is a genuine re-entry: answer completion(YES) directly and never
 * reach the original. When the path exists again (the same bundle sideloaded anew) the memory is
 * dropped and the request is handled normally. Only the main thread touches this table (both
 * funnels run there, and so does the completion).
 */
#define UNINSTALL_RECENT_MAX 8
#define UNINSTALL_REENTRY_MAX 2

static struct {
	char bundle[512];
	char path[640];
	int deleting;	/* 1 = completion already fired, files about to be removed */
} uninstall_recent[UNINSTALL_RECENT_MAX];
static int uninstall_recent_count;
static int uninstall_recent_next;
static int uninstall_reentry_depth;

static void
sideload_uninstall_recent_add(const char *bundle, const char *path)
{
	int slot = uninstall_recent_count < UNINSTALL_RECENT_MAX ? uninstall_recent_count++ : uninstall_recent_next;

	uninstall_recent_next = (uninstall_recent_next + 1) % UNINSTALL_RECENT_MAX;
	snprintf(uninstall_recent[slot].bundle, sizeof(uninstall_recent[slot].bundle), "%s", bundle);
	snprintf(uninstall_recent[slot].path, sizeof(uninstall_recent[slot].path), "%s", path);
	uninstall_recent[slot].deleting = 0;
}

/* Mark a remembered bundle as mid-deletion: from this point until the files are gone,
 * any re-entry for the same bundle is a re-entry even though the path still exists. */
static void
sideload_uninstall_mark_deleting(const char *path, int deleting)
{
	for (int i = 0; i < uninstall_recent_count; i++) {
		/* (an entry whose application was installed again has no bundle any more: not that one) */
		if (uninstall_recent[i].bundle[0] != '\0' && strcmp(uninstall_recent[i].path, path) == 0) {
			uninstall_recent[i].deleting = deleting;
			return;
		}
	}
}

/* The remembered path when this bundle was deleted by us and its files are still gone (a re-entry);
 * NULL otherwise -- a memory whose path exists again is dropped (the bundle was put back).
 * While a deletion is in flight (deleting flag set) the entry is a re-entry even though the
 * files are still on disk -- the completion has already fired and the rm is pending. */
static const char *
sideload_uninstall_recent_reentry(id bundle_id)
{
	char wanted[512];
	struct stat st;

	if (bundle_id == NULL ||
	    !CFStringGetFileSystemRepresentation((CFStringRef)bundle_id, wanted, sizeof(wanted))) {
		return NULL;
	}
	for (int i = 0; i < uninstall_recent_count; i++) {
		if (strcmp(uninstall_recent[i].bundle, wanted) != 0) {
			continue;
		}
		if (uninstall_recent[i].deleting) {
			return uninstall_recent[i].path;
		}
		if (lstat(uninstall_recent[i].path, &st) != 0) {
			return uninstall_recent[i].path;
		}
		uninstall_recent[i].bundle[0] = '\0';
		return NULL;
	}
	return NULL;
}

/* The same bundle asked for again while its files are being removed, or after: it is deleted, and the original, which would act
 * on a record that is gone, is not reached. */
static void
sideload_uninstall_answer_reentry(const char *where, id bundle_id, id completion)
{
	char said[512];

	say("hakios: uninstall: %s: %s already deleted by us\n", where, sb_bundle_id_c_string(bundle_id, said, sizeof(said)));
	if (completion != NULL && uninstall_reentry_depth < UNINSTALL_REENTRY_MAX) {
		uninstall_reentry_depth++;
		((void (^)(BOOL, BOOL, id))completion)(YES, NO, NULL);
		uninstall_reentry_depth--;
	}
}

/* Gate A: the application record itself; its bundleURL says whether it is one of ours. */
static BOOL (*original_sb_application_is_uninstall_supported)(id, SEL);

static BOOL
sb_application_is_uninstall_supported(id self, SEL _cmd)
{
	CFURLRef url = SEND(CFURLRef, self, "bundleURL");

	if (url != NULL) {
		CFStringRef fs_path = CFURLCopyFileSystemPath(url, kCFURLPOSIXPathStyle);

		if (fs_path != NULL) {
			char repr[1024];
			BOOL ours = CFStringGetFileSystemRepresentation(fs_path, repr, sizeof(repr)) && sideload_path_is_ours(repr);

			CFRelease(fs_path);
			if (ours) {
				if (uninstall_gate_says++ < 8) {
					say("hakios: uninstall: gate A: %s lives under %s -> YES\n", repr, SIDELOAD_APPS_DIR);
				}
				return YES;
			}
		}
	}
	return original_sb_application_is_uninstall_supported(self, _cmd);
}

/* Gate C: the aggregator the long-press menu goes through; the icon's own answer is hardcoded NO. */
static BOOL (*original_sb_icon_uninstall_supported_for_icon)(id, SEL, id);

static BOOL
sb_icon_uninstall_supported_for_icon(id self, SEL _cmd, id icon)
{
	id bundle_id = sb_icon_bundle_id(icon);
	char *path = sideload_path_for_bundle_id(bundle_id);

	if (path != NULL) {
		char said[512];

		if (uninstall_gate_says++ < 8) {
			say("hakios: uninstall: gate C: icon for %s lives at %s -> YES\n",
			    sb_bundle_id_c_string(bundle_id, said, sizeof(said)), path);
		}
		free(path);
		return YES;
	}
	return original_sb_icon_uninstall_supported_for_icon(self, _cmd, icon);
}

/*
 * Gates D+E: the icon classes themselves, in case the menu asks one directly instead of going
 * through the aggregator above. -[SBSpringBoardApplicationIcon isUninstallSupported] is hardcoded
 * NO on 20F66 (mov w0,#0; ret); -[SBLeafIcon isUninstallSupported] defers to its data source when
 * there is one. Both get the same treatment: YES when the bundle is ours, the original otherwise.
 */
static BOOL (*original_sb_icon_is_uninstall_supported)(id, SEL);

static BOOL
sb_icon_is_uninstall_supported(id self, SEL _cmd)
{
	id bundle_id = sb_icon_bundle_id(self);
	char *path = sideload_path_for_bundle_id(bundle_id);

	if (path != NULL) {
		char said[512];

		if (uninstall_gate_says++ < 8) {
			say("hakios: uninstall: gate D/E (%s): %s lives at %s -> YES\n",
			    class_getName(object_getClass(self)), sb_bundle_id_c_string(bundle_id, said, sizeof(said)), path);
		}
		free(path);
		return YES;
	}
	return original_sb_icon_is_uninstall_supported(self, _cmd);
}

/* the same for the class with the hardcoded answer: an application that is not ours gets that answer, not SBLeafIcon's */
static BOOL (*original_sb_application_icon_is_uninstall_supported)(id, SEL);

static BOOL
sb_application_icon_is_uninstall_supported(id self, SEL _cmd)
{
	char *path = sideload_path_for_bundle_id(sb_icon_bundle_id(self));

	if (path != NULL) {
		free(path);
		return YES;
	}
	return original_sb_application_icon_is_uninstall_supported(self, _cmd);
}

/*
 * What the callers of both funnels hand us: not a block of one BOOL but of three arguments (read off 20F66:
 * -[SBApplicationController requestUninstall...]'s block_invoke_2 calls it, -[SBIconController
 * iconManager:wantsUninstallForIcon:location:]'s block takes it): deleted; else whether the icon alone is to go from the
 * Home Screen; and an assertion that holds LaunchServices' callouts back, which the block invalidates (nil: nothing to).
 * The crashes of delete4, 9 and 10 were this block called with one argument, so that it retained whatever x3 held.
 */
typedef void (^sideload_answer_t)(BOOL deleted, BOOL hide, id callouts);

enum { SIDELOAD_KEEP, SIDELOAD_HIDE, SIDELOAD_DELETE };

/* "Remove App" on an application of ours: iOS's own question comes from the installer, which does not know the application and
 * offers "Remove from Home Screen" alone. So it is asked here, and nothing is touched before the answer. Never blocks. */
static bool sideload_asking;            /* (the main thread's) */

static bool
sideload_ask(const char *path, bool may_hide, void (^then)(int what))
{
	typedef struct __CFUserNotification *note_t;
	note_t (*create)(CFAllocatorRef, CFTimeInterval, CFOptionFlags, SInt32 *, CFDictionaryRef) =
	    (note_t (*)(CFAllocatorRef, CFTimeInterval, CFOptionFlags, SInt32 *, CFDictionaryRef))dlsym(RTLD_DEFAULT, "CFUserNotificationCreate");
	SInt32 (*wait)(note_t, CFTimeInterval, CFOptionFlags *) =
	    (SInt32 (*)(note_t, CFTimeInterval, CFOptionFlags *))dlsym(RTLD_DEFAULT, "CFUserNotificationReceiveResponse");
	CFArrayRef languages = CFLocaleCopyPreferredLanguages();
	bool polish = languages != NULL && CFArrayGetCount(languages) > 0 &&
	    CFStringHasPrefix((CFStringRef)CFArrayGetValueAtIndex(languages, 0), CFSTR("pl"));
	CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), true);
	CFDictionaryRef info = url != NULL ? CFBundleCopyInfoDictionaryInDirectory(url) : NULL;
	CFTypeRef name = info != NULL ? CFDictionaryGetValue(info, CFSTR("CFBundleDisplayName")) : NULL;
	SInt32 error = 0;
	note_t note = NULL;

	if (name == NULL && info != NULL) {
		name = CFDictionaryGetValue(info, CFSTR("CFBundleName"));
	}
	if (name == NULL || CFGetTypeID(name) != CFStringGetTypeID()) {
		name = CFSTR("?");
	}
	if (create != NULL && wait != NULL) {
		CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		CFStringRef title = CFStringCreateWithFormat(NULL, NULL, polish ? CFSTR("Usunąć „%@”?") : CFSTR("Remove “%@”?"), name);

		CFDictionarySetValue(d, CFSTR("AlertHeader"), title);
		CFDictionarySetValue(d, CFSTR("AlertMessage"), !may_hide ?
		    (polish ? CFSTR("Aplikacja zostanie usunięta z telefonu.") : CFSTR("The app will be deleted from the phone.")) :
		    polish ? CFSTR("Usunięcie aplikacji kasuje ją z telefonu. Usunięcie z ekranu początkowego zostawia ją w bibliotece aplikacji.") :
		    CFSTR("Deleting the app removes it from the phone. Removing it from the Home Screen keeps it in the App Library."));
		/* (SpringBoard shows the alternate button first and the default one last, or on the right: as iOS has them) */
		CFDictionarySetValue(d, CFSTR("AlternateButtonTitle"), polish ? CFSTR("Usuń aplikację") : CFSTR("Delete App"));
		CFDictionarySetValue(d, CFSTR("DefaultButtonTitle"), polish ? CFSTR("Anuluj") : CFSTR("Cancel"));
		if (may_hide) {
			CFDictionarySetValue(d, CFSTR("OtherButtonTitle"),
			    polish ? CFSTR("Usuń z ekranu początkowego") : CFSTR("Remove from Home Screen"));
		}
		note = create(NULL, 0, 3 /* kCFUserNotificationPlainAlertLevel */, &error, d);
		CFRelease(title);
		CFRelease(d);
	}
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
		say("hakios: uninstall: the question could not be shown (%d): nothing is removed\n", (int)error);
		if (note != NULL) {
			CFRelease(note);
		}
		return false;
	}
	void (^kept)(int) = Block_copy(then);

	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		CFOptionFlags flags = 3;
		SInt32 r = wait(note, 0, &flags);
		int what = r != 0 ? SIDELOAD_KEEP : (flags & 3) == 1 ? SIDELOAD_DELETE : (flags & 3) == 2 ? SIDELOAD_HIDE : SIDELOAD_KEEP;

		CFRelease(note);
		dispatch_async(dispatch_get_main_queue(), ^{
			kept(what);
			Block_release(kept);
		});
	});
	return true;
}

/* Both funnels, for a bundle of ours at path: ask, and tell SpringBoard what came of it as its own code would. */
static void
sideload_uninstall_begin(const char *where, id bundle_id, const char *path, bool may_hide, id completion)
{
	char said[512], *owned, *bundle;
	sideload_answer_t answer = completion != NULL ? (sideload_answer_t)Block_copy((sideload_answer_t)completion) : NULL;

	say("hakios: uninstall: %s: asking about %s at %s\n", where, sb_bundle_id_c_string(bundle_id, said, sizeof(said)), path);
	owned = strdup(path);
	bundle = strdup(said);
	void (^finish)(int) = ^(int what) {
		struct stat st;

		sideload_asking = false;
		say("hakios: uninstall: %s: the answer: %s\n", where,
		    what == SIDELOAD_DELETE ? "delete" : what == SIDELOAD_HIDE ? "from the Home Screen" : "keep");
		if (what == SIDELOAD_DELETE && lstat(owned, &st) == 0) {
			sideload_uninstall_recent_add(bundle, owned);
			sideload_uninstall_schedule_rm(owned);
		}
		if (answer != NULL) {
			answer(what == SIDELOAD_DELETE, what == SIDELOAD_HIDE, NULL);
			Block_release(answer);
		}
		free(owned);
		free(bundle);
	};
	if (sideload_asking) {
		finish(SIDELOAD_KEEP);
		sideload_asking = true;         /* the first question is still there */
	} else {
		sideload_asking = true;
		if (!sideload_ask(path, may_hide, finish)) {
			finish(SIDELOAD_KEEP);
		}
	}
}

/* Funnel B1: the App Library, folder and dock path. */
static void (*original_sb_request_uninstall)(id, SEL, id, id, id);

static void
sb_request_uninstall(id self, SEL _cmd, id bundle_id, id options, id completion)
{
	const char *reentry = sideload_uninstall_recent_reentry(bundle_id);

	if (reentry != NULL) {
		sideload_uninstall_answer_reentry("funnel B1", bundle_id, completion);
		return;
	}
	char *path = sideload_path_for_bundle_id(bundle_id);

	if (path != NULL) {
		sideload_uninstall_begin("funnel B1 (SBApplicationController)", bundle_id, path, ((uintptr_t)options & 1) != 0, completion);
		free(path);
		return;
	}
	original_sb_request_uninstall(self, _cmd, bundle_id, options, completion);
}

/* Funnel B2: the home-screen menu path. */
static void (*original_sb_happds_uninstall)(id, SEL, id, id, id);

static void
sb_happds_uninstall(id self, SEL _cmd, id bundle_id, id options, id completion)
{
	const char *reentry = sideload_uninstall_recent_reentry(bundle_id);

	if (reentry != NULL) {
		sideload_uninstall_answer_reentry("funnel B2", bundle_id, completion);
		return;
	}
	char *path = sideload_path_for_bundle_id(bundle_id);

	if (path != NULL) {
		sideload_uninstall_begin("funnel B2 (SBHApplicationDataSource)", bundle_id, path, false /* (its caller takes "deleted" alone) */, completion);
		free(path);
		return;
	}
	original_sb_happds_uninstall(self, _cmd, bundle_id, options, completion);
}

/*
 * A witness for SIGSEGV inside SpringBoard itself. This port has no crash-reporting daemon, so a
 * fault leaves nothing behind but launchd's "exited due to SIGSEGV" -- no address, no registers.
 * This handler writes the faulting thread's state straight to the console with write(2) only
 * (no stdio, no ObjC, no allocation: a signal handler may call little else), then gives whatever
 * handled the signal before its turn and dies the way the system would have, so launchd sees the
 * same crash it always saw. With pc and the slides, the faulting instruction maps to a 20F66
 * address -- that turns the next diagnosis from bisecting into reading.
 *
 * The context mirror below is byte-identical to the prefix of __darwin_mcontext64 whether that
 * struct is built opaque or not (same fields, same widths, same order); reading it as raw
 * uint64_t avoids depending on which mode the SDK headers pick.
 */
struct hakios_segv_context {
	uint64_t far;              /* +0   virtual fault address */
	uint32_t esr;              /* +8   exception syndrome register */
	uint32_t exception;        /* +12  exception number */
	uint64_t x[29];            /* +16  x0-x28 */
	uint64_t fp;               /* +248 frame pointer x29 */
	uint64_t lr;               /* +256 link register x30 */
	uint64_t sp;               /* +264 stack pointer */
	uint64_t pc;               /* +272 program counter */
};

static struct sigaction segv_old_action, bus_old_action;
static bool segv_witness_installed;
static uintptr_t segv_cache_slide, segv_program_slide;

static void
segv_put(char **pp, const char *s)
{
	while (*s != '\0') {
		*(*pp)++ = *s++;
	}
}

static void
segv_put_hex(char **pp, uint64_t v)
{
	static const char digits[] = "0123456789abcdef";
	char *p = *pp;

	*p++ = '0';
	*p++ = 'x';
	for (int i = 15; i >= 0; i--) {
		*p++ = digits[(v >> (i * 4)) & 0xf];
	}
	*pp = p;
}

static void
segv_put_dec(char **pp, unsigned v)
{
	char tmp[12];
	char *t = tmp + sizeof(tmp) - 1;

	*t = '\0';
	if (v == 0) {
		*--t = '0';
	} else {
		while (v != 0) {
			*--t = (char)('0' + (v % 10));
			v /= 10;
		}
	}
	while (*t != '\0') {
		*(*pp)++ = *t++;
	}
}

static void
segv_witness(int sig, siginfo_t *si, void *ucontext_arg)
{
	ucontext_t *uc = (ucontext_t *)ucontext_arg;
	const struct hakios_segv_context *m = (const struct hakios_segv_context *)uc->uc_mcontext;
	char line[2048];
	char *p = line;
	size_t n;

	segv_put(&p, "hakios: crash witness: sig=0x");
	segv_put_hex(&p, (uint64_t)sig);
	segv_put(&p, " addr=");
	segv_put_hex(&p, (uint64_t)(uintptr_t)si->si_addr);
	segv_put(&p, " far=");
	segv_put_hex(&p, m->far);
	segv_put(&p, " esr=");
	segv_put_hex(&p, m->esr);
	segv_put(&p, " exc=");
	segv_put_hex(&p, m->exception);
	*p++ = '\n';
	segv_put(&p, "hakios: crash witness: pc=");
	segv_put_hex(&p, m->pc);
	segv_put(&p, " lr=");
	segv_put_hex(&p, m->lr);
	segv_put(&p, " sp=");
	segv_put_hex(&p, m->sp);
	segv_put(&p, " fp=");
	segv_put_hex(&p, m->fp);
	segv_put(&p, " cache_slide=");
	segv_put_hex(&p, segv_cache_slide);
	segv_put(&p, " program_slide=");
	segv_put_hex(&p, segv_program_slide);
	*p++ = '\n';
	for (int row = 0; row < 3; row++) {
		segv_put(&p, "hakios: crash witness:");
		for (int i = row * 10; i < (row + 1) * 10; i++) {
			if (i >= 29) {
				break;
			}
			segv_put(&p, " x");
			segv_put_dec(&p, (unsigned)i);
			segv_put(&p, "=");
			segv_put_hex(&p, m->x[i]);
		}
		*p++ = '\n';
	}
	n = (size_t)(p - line);
	if (write(say_fd, line, n) < 0) {
		/* nothing left to try; the console is the only witness there is */
	}

	/* Whatever handled this before gets its turn; then die as the system would have. */
	{
		struct sigaction *old = sig == SIGBUS ? &bus_old_action : &segv_old_action;

		if ((old->sa_flags & SA_SIGINFO) != 0 && old->sa_sigaction != NULL) {
			old->sa_sigaction(sig, si, ucontext_arg);
		} else if (old->sa_handler != SIG_DFL && old->sa_handler != SIG_IGN) {
			old->sa_handler(sig);
		}
	}
	{
		struct sigaction dfl;
		int die = sig == SIGBUS ? SIGBUS : SIGSEGV;

		memset(&dfl, 0, sizeof(dfl));
		dfl.sa_handler = SIG_DFL;
		sigemptyset(&dfl.sa_mask);
		sigaction(die, &dfl, NULL);
		raise(die);              /* default disposition ends the process; does not return */
	}
	_exit(sig == SIGBUS ? 135 : 139);   /* should never get here; end it anyway */
}

static void
uninstall_segv_witness_install(void)
{
	struct sigaction sa;

	if (segv_witness_installed) {
		return;
	}
	segv_witness_installed = true;
	segv_cache_slide = slide;
	segv_program_slide = (uintptr_t)_dyld_get_image_vmaddr_slide(0);
	memset(&sa, 0, sizeof(sa));
	sa.sa_sigaction = segv_witness;
	sa.sa_flags = SA_SIGINFO;
	sigemptyset(&sa.sa_mask);
	if (sigaction(SIGSEGV, &sa, &segv_old_action) == 0) {
		bool had_one = (segv_old_action.sa_flags & SA_SIGINFO) != 0 ||
			(segv_old_action.sa_handler != SIG_DFL && segv_old_action.sa_handler != SIG_IGN);

		say("hakios: crash witness: SIGSEGV handler installed; previous: %s\n", had_one ? "chained" : "none");
	}
	if (sigaction(SIGBUS, &sa, &bus_old_action) == 0) {
		bool had_one = (bus_old_action.sa_flags & SA_SIGINFO) != 0 ||
			(bus_old_action.sa_handler != SIG_DFL && bus_old_action.sa_handler != SIG_IGN);

		say("hakios: crash witness: SIGBUS handler installed; previous: %s\n", had_one ? "chained" : "none");
	}
}


/*
 * The two gate classes live in SpringBoard itself and are there when this runs; SBH's data source
 * may arrive with a later image, so what is missing is retried from image_added (the notifier runs
 * once per image already loaded and once per image afterwards). The addresses are the unslid ones
 * of Darwin userland 16.5 (20F66), as everywhere else in this file.
 */
static void
uninstall_hooks_install(void)
{
	static bool waiting_said;

	if (uninstall_hooks_done) {
		return;
	}
	if (objc_getClass("SBApplication") == NULL || objc_getClass("SBIconController") == NULL ||
	    objc_getClass("SBApplicationController") == NULL || objc_getClass("SBHApplicationDataSource") == NULL ||
	    objc_getClass("SBLeafIcon") == NULL || objc_getClass("SBSpringBoardApplicationIcon") == NULL) {
		if (!waiting_said) {
			waiting_said = true;
			say("hakios: uninstall: a class is not there yet; the hooks wait for it\n");
		}
		return;
	}
	waiting_said = false;
	original_sb_application_is_uninstall_supported = (BOOL (*)(id, SEL))replace_method("SBApplication",
	    "isUninstallSupported", 0x1c4b23b40UL, (IMP)sb_application_is_uninstall_supported);
	original_sb_icon_uninstall_supported_for_icon = (BOOL (*)(id, SEL, id))replace_method("SBIconController",
	    "isUninstallSupportedForIcon:", 0x1c4be8084UL, (IMP)sb_icon_uninstall_supported_for_icon);
	original_sb_icon_is_uninstall_supported = (BOOL (*)(id, SEL))replace_method("SBLeafIcon",
	    "isUninstallSupported", 0x1c4550844UL, (IMP)sb_icon_is_uninstall_supported);
	original_sb_application_icon_is_uninstall_supported = (BOOL (*)(id, SEL))replace_method("SBSpringBoardApplicationIcon",
	    "isUninstallSupported", 0x1c4f501d4UL, (IMP)sb_application_icon_is_uninstall_supported);
	original_sb_request_uninstall = (void (*)(id, SEL, id, id, id))replace_method("SBApplicationController",
	    "requestUninstallApplicationWithBundleIdentifier:options:withCompletion:", 0x1c4c606c4UL,
	    (IMP)sb_request_uninstall);
	original_sb_happds_uninstall = (void (*)(id, SEL, id, id, id))replace_method("SBHApplicationDataSource",
	    "uninstallApplicationWithBundleIdentifier:options:completion:", 0x1c45a6c40UL, (IMP)sb_happds_uninstall);
	uninstall_hooks_done = true;
	say("hakios: uninstall: gates A=%s C=%s D=%s, funnels B1=%s B2=%s\n",
	    original_sb_application_is_uninstall_supported ? "on" : "off",
	    original_sb_icon_uninstall_supported_for_icon ? "on" : "off",
	    original_sb_icon_is_uninstall_supported ? "on" : "off",
	    original_sb_request_uninstall ? "on" : "off", original_sb_happds_uninstall ? "on" : "off");
}

/*
 * SiriUIActivation arrives only when SpringBoard first wants Siri, which is after everything else
 * this library replaces at startup. So this waits for the class rather than for a named image: the
 * notifier runs once per image already loaded and once per image afterwards, and the first time the
 * class is there the replacement goes in.
 */
static void
image_added(__unused const struct mach_header *header, __unused intptr_t image_slide)
{
	static bool told;

	uninstall_hooks_install();         /* SBH's data source may arrive with a later image */
	if (original_prewarm_orb_view_shaders != NULL || objc_getClass("SiriPresentationViewController") == NULL) {
		return;
	}
	original_prewarm_orb_view_shaders = (void (*)(id, SEL))replace_method("SiriPresentationViewController",
	    "prewarmOrbViewShaders", 0x1f0144c30UL, (IMP)prewarm_orb_view_shaders);
	if (!told++) {
		say("hakios: Siri's orb: the prewarm is %s\n",
		    original_prewarm_orb_view_shaders ? "watched" : "NOT watched (the address moved)");
	}
}

static void
layer_filter(id filter, const char *what, int depth)
{
	static const char *const inputs[] = { "inputColorMatrix", "inputRadius", "inputAmount", "inputColor", "inputAngle",
		                              "inputPremultipliedValues", "inputNormalizeEdges", "inputReversed" };
	char line[1024];
	size_t n;

	if (!class_respondsToSelector(object_getClass(filter), sel_registerName("type"))) {
		say("hakios: layers%s: %*s  %s %s\n", layers_of, 2 * depth, "", what, text_of(filter));     /* a name alone */
		return;
	}
	n = (size_t)snprintf(line, sizeof(line), "%s %s \"%s\"%s", what, text_of(SEND(id, filter, "type")),
	    text_of(SEND(id, filter, "name")), SEND(BOOL, filter, "isEnabled") ? "" : " (disabled)");
	for (size_t i = 0; i < sizeof(inputs) / sizeof(inputs[0]) && n < sizeof(line); i++) {
		id key = SEND1(id, objc_getClass("NSString"), "stringWithUTF8String:", const char *, inputs[i]);
		id value = SEND1(id, filter, "valueForKey:", id, key);
		float m[20];

		if (value == NULL) {
			continue;
		}
		if (i == 0 && class_respondsToSelector(object_getClass(value), sel_registerName("CAColorMatrixValue"))) {
			SEND1(void, value, "getValue:", void *, m);
			n += (size_t)snprintf(line + n, sizeof(line) - n, " %s [%.3g %.3g %.3g %.3g %.3g | %.3g %.3g %.3g %.3g %.3g | "
			    "%.3g %.3g %.3g %.3g %.3g | %.3g %.3g %.3g %.3g %.3g]", inputs[i], m[0], m[1], m[2], m[3], m[4], m[5], m[6],
			    m[7], m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15], m[16], m[17], m[18], m[19]);
		} else {
			n += (size_t)snprintf(line + n, sizeof(line) - n, " %s %s", inputs[i], text_of(value));
		}
	}
	say("hakios: layers%s: %*s  %s\n", layers_of, 2 * depth, "", line);
}

/* (what snprintf says it would have written, held to the buffer: else the next size left wraps round) */
#define HELD_MORE(n) ((n) = (n) >= sizeof(more) ? sizeof(more) - 1 : (n))
/*
 * How deep layer_line() goes: each level is a frame of more than a kilobyte and a half (more, flat) on the main
 * thread's stack, which is 1 MB; a tree (or a chain of masks) deeper than this is said to be, not walked.
 */
#define LAYERS_DEPTH_MAX 128

static void
layer_line(id layer, const char *role, int depth)
{
	struct { double x, y, w, h; } frame = SEND(typeof(frame), layer, "frame");
	const char *class_name = object_getClassName(layer);
	id contents = SEND(id, layer, "contents"), filters = SEND(id, layer, "filters"), mask = SEND(id, layer, "mask");
	id compositing = SEND(id, layer, "compositingFilter"), sublayers = SEND(id, layer, "sublayers");
	id background = SEND(id, layer, "backgroundFilters");
	void *colour = SEND(void *, layer, "backgroundColor");
	char more[1024] = "";
	size_t n = 0;

	if (SEND(BOOL, layer, "isHidden")) {
		n += (size_t)snprintf(more + n, sizeof(more) - n, " HIDDEN"); HELD_MORE(n);
	}
	if (contents != NULL) {
		id text = (id)CFCopyDescription((CFTypeRef)contents);
		const char *from = text_of(text);
		char flat[300];
		size_t k = 0;

		/*
		 * What a CGImage says about itself runs over several lines -- its colour space, how big
		 * it is, how its pixels are laid out -- and all of that is worth having on the one line,
		 * because the size and the colour space are the first things to look at when a picture
		 * comes out wrong. Every run of spaces and newlines becomes one space.
		 */
		while (from != NULL && *from != 0 && k + 1 < sizeof(flat)) {
			if (*from == ' ' || *from == '\n' || *from == '\t' || *from == '\r') {
				if (k > 0 && flat[k - 1] != ' ') {
					flat[k++] = ' ';
				}
				from++;
				continue;
			}
			flat[k++] = *from++;
		}
		flat[k] = 0;
		n += (size_t)snprintf(more + n, sizeof(more) - n, " contents %s", flat); HELD_MORE(n);
		CFRelease((CFTypeRef)text);
	}
	if (contents != NULL && class_respondsToSelector(object_getClass(layer), sel_registerName("contentsMultiplyColor")) &&
	    SEND(void *, layer, "contentsMultiplyColor") != NULL) {
		id text = (id)CFCopyDescription(SEND(void *, layer, "contentsMultiplyColor"));
		const char *numbers = strstr(text_of(text), "( ");

		n += (size_t)snprintf(more + n, sizeof(more) - n, " times %.40s", numbers ? numbers : "?"); HELD_MORE(n);
		CFRelease((CFTypeRef)text);
	}
	if (colour != NULL) {
		id text = (id)CFCopyDescription(colour);
		const char *numbers = strstr(text_of(text), "( ");

		n += (size_t)snprintf(more + n, sizeof(more) - n, " colour %.40s", numbers ? numbers : "?"); HELD_MORE(n);
		CFRelease((CFTypeRef)text);
	}
	if (strcmp(class_name, "CAPortalLayer") == 0) {
		n += (size_t)snprintf(more + n, sizeof(more) - n, " PORTAL of %p%s%s", (void *)SEND(id, layer, "sourceLayer"),
		    SEND(BOOL, layer, "hidesSourceLayer") ? " (hides it)" : "", SEND(BOOL, layer, "matchesOpacity") ? " (its opacity)" : ""); HELD_MORE(n);
	} else if (strcmp(class_name, "CABackdropLayer") == 0) {
		n += (size_t)snprintf(more + n, sizeof(more) - n, " BACKDROP group \"%s\" scale %g%s", text_of(SEND(id, layer, "groupName")),
		    SEND(double, layer, "scale"), SEND(BOOL, layer, "captureOnly") ? " (capture only)" : ""); HELD_MORE(n);
	} else if (strcmp(class_name, "CAGradientLayer") == 0) {
		struct { double x, y; } from = SEND(typeof(from), layer, "startPoint"), to = SEND(typeof(to), layer, "endPoint");
		id colours = SEND(id, layer, "colors");

		n += (size_t)snprintf(more + n, sizeof(more) - n, " GRADIENT %s from %g,%g to %g,%g at %.40s:", text_of(SEND(id, layer, "type")),
		    from.x, from.y, to.x, to.y, text_of(SEND(id, layer, "locations"))); HELD_MORE(n);
		for (long i = 0; colours != NULL && i < SEND(long, colours, "count") && n < sizeof(more); i++) {
			id text = (id)CFCopyDescription((CFTypeRef)SEND1(id, colours, "objectAtIndex:", long, i));
			const char *numbers = strstr(text_of(text), "( ");

			n += (size_t)snprintf(more + n, sizeof(more) - n, " %.30s", numbers ? numbers : "?"); HELD_MORE(n);
			CFRelease((CFTypeRef)text);
		}
	} else if (strcmp(class_name, "CAShapeLayer") == 0) {
		void *stroke = SEND(void *, layer, "strokeColor"), *fill = SEND(void *, layer, "fillColor");
		id text_stroke = stroke ? (id)CFCopyDescription(stroke) : NULL, text_fill = fill ? (id)CFCopyDescription(fill) : NULL;
		const char *ns = text_stroke ? strstr(text_of(text_stroke), "( ") : NULL, *nf = text_fill ? strstr(text_of(text_fill), "( ") : NULL;

		n += (size_t)snprintf(more + n, sizeof(more) - n, " SHAPE line %g stroke %.30s fill %.30s ends %g-%g", SEND(double, layer,
		    "lineWidth"), ns ? ns : "-", nf ? nf : "-", SEND(double, layer, "strokeStart"), SEND(double, layer, "strokeEnd")); HELD_MORE(n);
		if (text_stroke != NULL) {
			CFRelease((CFTypeRef)text_stroke);
		}
		if (text_fill != NULL) {
			CFRelease((CFTypeRef)text_fill);
		}
	} else if (strcmp(class_name, "CALayerHost") == 0) {
		n += (size_t)snprintf(more + n, sizeof(more) - n, " HOST of context %#x%s%s", SEND(unsigned, layer, "contextId"),
		    SEND(BOOL, layer, "inheritsSecurity") ? " (inherits security)" : "",
		    SEND(BOOL, layer, "rendersAsynchronously") ? " (asynchronously)" : ""); HELD_MORE(n);
	}
	{
		/* the view a layer belongs to, which is the only thing that names a layer UIKit left
		   unnamed -- and the switcher's wash of wallpaper is such a layer */
		id delegate = SEND(id, layer, "delegate");

		if (delegate != NULL) {
			n += (size_t)snprintf(more + n, sizeof(more) - n, " of %s", object_getClassName(delegate)); HELD_MORE(n);
		}
	}
	{
		id keys = SEND(id, layer, "animationKeys");

		if (SEND(BOOL, layer, "shouldRasterize")) {
			n += (size_t)snprintf(more + n, sizeof(more) - n, " RASTERIZED"); HELD_MORE(n);
		}
		for (long i = 0; keys != NULL && i < SEND(long, keys, "count") && n < sizeof(more); i++) {
			n += (size_t)snprintf(more + n, sizeof(more) - n, "%s%s", i == 0 ? " ANIMATIONS " : ",",
			    text_of(SEND1(id, keys, "objectAtIndex:", long, i))); HELD_MORE(n);
		}
	}
	say("hakios: layers%s: %*s%s%s %p \"%s\" %g,%g %gx%g opacity %g%s\n", layers_of, 2 * depth, "", role, class_name, (void *)layer,
	    text_of(SEND(id, layer, "name")), frame.x, frame.y, frame.w, frame.h, (double)SEND(float, layer, "opacity"), more);
	for (long i = 0; filters != NULL && i < SEND(long, filters, "count"); i++) {
		layer_filter(SEND1(id, filters, "objectAtIndex:", long, i), "filter", depth);
	}
	for (long i = 0; background != NULL && i < SEND(long, background, "count"); i++) {
		layer_filter(SEND1(id, background, "objectAtIndex:", long, i), "background filter", depth);
	}
	if (compositing != NULL) {
		layer_filter(compositing, "compositing filter", depth);
	}
	if (depth >= LAYERS_DEPTH_MAX && (mask != NULL || (sublayers != NULL && SEND(long, sublayers, "count") > 0))) {
		say("hakios: layers%s: %*s  (its mask and sublayers left out: deeper than %d)\n", layers_of, 2 * depth, "",
		    LAYERS_DEPTH_MAX);
		return;
	}
	if (mask != NULL) {
		layer_line(mask, "MASK ", depth + 1);
	}
	for (long i = 0; sublayers != NULL && i < SEND(long, sublayers, "count"); i++) {
		layer_line(SEND1(id, sublayers, "objectAtIndex:", long, i), "", depth + 1);
	}
}

/* Every WKWebView under a view: whether WebKit takes it for one in the background, its web process and whether that answers. */
static void
web_views(id view, int depth)
{
	Class web = objc_getClass("WKWebView");
	id subviews;
	bool is_web = false;

	if (view == NULL || depth > 40) {
		return;
	}

	for (Class c = object_getClass(view); web != NULL && c != NULL && !is_web; c = class_getSuperclass(c)) {
		is_web = c == web;
	}
	if (is_web) {
		SEL background = sel_registerName("_isBackground"), pid = sel_registerName("_webProcessIdentifier");
		SEL responsive = sel_registerName("_webProcessIsResponsive");

		say("hakios: layers%s: a WKWebView %p: in the background %s, web process %d, responsive %s, in a window %s, hidden %s\n",
		    layers_of, (void *)view, class_respondsToSelector(object_getClass(view), background) ?
		    (SEND(BOOL, view, "_isBackground") ? "YES" : "no") : "?", class_respondsToSelector(object_getClass(view), pid) ?
		    SEND(int, view, "_webProcessIdentifier") : -1, class_respondsToSelector(object_getClass(view), responsive) ?
		    (SEND(BOOL, view, "_webProcessIsResponsive") ? "yes" : "NO") : "?", SEND(id, view, "window") ? "yes" : "NO",
		    SEND(BOOL, view, "isHidden") ? "YES" : "no");
	}
	subviews = SEND(id, view, "subviews");
	for (long i = 0; subviews != NULL && i < SEND(long, subviews, "count"); i++) {
		web_views(SEND1(id, subviews, "objectAtIndex:", long, i), depth + 1);
	}
}

/*
 * The CoreAnimation contexts of this process that no window above has shown, each with its layer tree.
 * A program that is not a UIKit application has no UIWindow at all, and its layers still reach the
 * screen through a context of its own, hosted by another process (a CALayerHost in SpringBoard's tree,
 * "HOST of context 0x..."). chronod is one: the home screen's widgets are drawn in its context
 * (backboardd's touch statistics name "chronod.N contextID ..." as a destination), so what a blank
 * widget holds -- no layer, an empty one, a picture -- is only seen from inside chronod.
 * +[CAContext allContexts] and -[CAContext layer] are asked only where they answer.
 */
static void
contexts(const unsigned *shown, long count)
{
	Class context_class = objc_getClass("CAContext");
	id all = context_class != NULL && class_getClassMethod(context_class, sel_registerName("allContexts")) != NULL ?
	    SEND(id, context_class, "allContexts") : NULL;
	long total = all != NULL ? SEND(long, all, "count") : -1;

	say("hakios: layers%s: %ld CoreAnimation contexts in all\n", layers_of, total);
	for (long i = 0; i < total; i++) {
		id context = SEND1(id, all, "objectAtIndex:", long, i);
		unsigned id_of = class_respondsToSelector(object_getClass(context), sel_registerName("contextId")) ?
		    SEND(unsigned, context, "contextId") : 0;
		id layer = class_respondsToSelector(object_getClass(context), sel_registerName("layer")) ? SEND(id, context, "layer") : NULL;
		bool seen = false;

		for (long k = 0; k < count && !seen; k++) {
			seen = shown[k] == id_of && id_of != 0;
		}
		if (seen) {
			continue;               /* its window's tree is above */
		}
		say("hakios: layers%s: context %#x (%ssecure, %u commits), no window: %s\n", layers_of, id_of,
		    class_respondsToSelector(object_getClass(context), sel_registerName("isSecure")) && SEND(BOOL, context, "isSecure") ?
		    "" : "not ", class_respondsToSelector(object_getClass(context), sel_registerName("commitId")) ?
		    (unsigned)SEND(unsigned long long, context, "commitId") : 0, layer != NULL ? "its layers" : "NO LAYER");
		if (layer != NULL) {
			layer_line(layer, "", 1);
		}
	}
}

/*
 * Which of the libraries that draw a SwiftUI view are in this process, and whether Metal gives it a
 * device. RenderBox draws with Metal where there is a device; with none (every process here but
 * metal_test, without boot-arg metal=2) it has to take another way or draw nothing, and this says
 * which situation a process is in. Metal is asked only when it is already loaded: this must not be
 * what brings it in.
 */
static void
renderers(void)
{
	static const char *const names[] = { "/RenderBox", "/SwiftUI", "/ChronoKit", "/ChronoCore", "/WidgetKit", "/Metal" };
	char found[200] = "";
	size_t n = 0;
	void *metal;

	for (uint32_t i = 0; i < _dyld_image_count(); i++) {
		const char *path = _dyld_get_image_name(i), *base = path != NULL ? strrchr(path, '/') : NULL;

		for (size_t k = 0; base != NULL && k < sizeof(names) / sizeof(names[0]) && n < sizeof(found); k++) {
			if (strcmp(base, names[k]) == 0) {
				n += (size_t)snprintf(found + n, sizeof(found) - n, " %s", base + 1);
			}
		}
	}
	say("hakios: layers%s: drawing libraries loaded:%s\n", layers_of, n ? found : " none of them");
	if ((metal = dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_NOLOAD | RTLD_LAZY)) != NULL) {
		id (*create)(void) = (id (*)(void))dlsym(metal, "MTLCreateSystemDefaultDevice");
		id device = create != NULL ? create() : NULL;

		say("hakios: layers%s: MTLCreateSystemDefaultDevice() = %s\n", layers_of, device ? object_getClassName(device) : "nil");
	}
}

static void
layers(void)
{
	Class window = objc_getClass("UIWindow");
	SEL all = sel_registerName("allWindowsIncludingInternalWindows:onlyVisibleWindows:");
	id windows = window && class_getClassMethod(window, all) ? ((id (*)(Class, SEL, BOOL, BOOL))objc_msgSend)(window, all, 1, 1) : NULL;
	id application = SEND(id, objc_getClass("UIApplication"), "sharedApplication");
	id authentication = application && class_respondsToSelector(object_getClass(application),
	    sel_registerName("authenticationController")) ? SEND(id, application, "authenticationController") : NULL;

	unsigned shown[64];
	long shown_count = 0;

	say("hakios: layers%s: %ld windows\n", layers_of, windows ? SEND(long, windows, "count") : 0L);
	renderers();
	if (authentication != NULL) {
		say("hakios: layers: the user is %sauthenticated, %s passcode, the display %sin secure mode\n",
		    SEND(BOOL, authentication, "isAuthenticated") ? "" : "NOT ", SEND(BOOL, authentication, "hasPasscodeSet") ? "a" : "no",
		    SEND(BOOL, authentication, "inSecureDisplayMode") ? "" : "not ");
	}
	for (long i = 0; windows != NULL && i < SEND(long, windows, "count"); i++) {
		id w = SEND1(id, windows, "objectAtIndex:", long, i);
		id scene = class_respondsToSelector(object_getClass(w), sel_registerName("windowScene")) ? SEND(id, w, "windowScene") : NULL;
		id context = class_respondsToSelector(object_getClass(w), sel_registerName("_boundContext")) ? SEND(id, w, "_boundContext") : NULL;

		say("hakios: layers%s: window %s level %g, context %#x (%ssecure, %u commits), scene %s (activation state %ld)\n",
		    layers_of, object_getClassName(w), SEND(double, w, "windowLevel"), context ? SEND(unsigned, context, "contextId") : 0,
		    context && SEND(BOOL, context, "isSecure") ? "" : "not ", context ? (unsigned)SEND(unsigned long long, context, "commitId") : 0,
		    scene ? text_of(SEND(id, scene, "_persistenceIdentifier")) : "none", scene ? SEND(long, scene, "activationState") : -1L);
		if (context != NULL && shown_count < (long)(sizeof(shown) / sizeof(shown[0]))) {
			shown[shown_count++] = SEND(unsigned, context, "contextId");
		}
		layer_line(SEND(id, w, "layer"), "", 1);
	}
	contexts(shown, shown_count);
	if (application != NULL) {
		say("hakios: layers%s: the application's state %ld (0 active, 1 inactive, 2 in the background)\n", layers_of,
		    SEND(long, application, "applicationState"));
	}
	for (long i = 0; windows != NULL && i < SEND(long, windows, "count"); i++) {
		web_views(SEND1(id, windows, "objectAtIndex:", long, i), 0);
	}
	say("hakios: layers%s: end\n", layers_of);
}

/*
 * The switcher of running applications, on the notification com.hakios.switcher (rwtouch notify).
 * A drag up from the bottom edge is the way to it on a phone, but the touches a script puts in do
 * not reach Darwin's system gestures -- nothing comes of such a drag, not even going home -- and two
 * presses of the home button only go home (there is no home button on a phone of this shape, and
 * what is sent as one goes home and no more). SpringBoard opens it itself for anything that is
 * not a gesture (a hardware keyboard, accessibility): SBMainSwitcherControllerCoordinator, which
 * is one for the whole program, takes "activate the main switcher not interactively, from this
 * source". The source is an analytics label; zero is "none", which is what the ones that have no
 * gesture behind them pass.
 * As it stands this is not enough: with three applications running it answers that it took the
 * request (source 0, animated and not animated alike) and the screen does not change -- the
 * application in front stays, and SpringBoard says nothing more. So the switcher still cannot be
 * reached from a script; what is left to try is the transition with a window scene
 * (_activateSwitcherValidatorWithEventLabel:animated:windowScene:), which is what its own
 * gestures use.
 */
static void
switcher(void)
{
	Class coordinator = objc_getClass("SBMainSwitcherControllerCoordinator");
	SEL activate = sel_registerName("activateMainSwitcherNoninteractivelyWithSource:animated:");
	/* (any program can post the notification: what this build's SpringBoard has not got is not asked of it) */
	id shared = coordinator != NULL && class_getClassMethod(coordinator, sel_registerName("sharedInstance")) != NULL ?
	    SEND(id, coordinator, "sharedInstance") : NULL;
	Method method = shared != NULL ? class_getInstanceMethod(object_getClass(shared), activate) : NULL;
	char source_type[2] = "", animated_type[2] = "";

	if (method == NULL) {
		say("hakios: the switcher: %s has no %s\n",
		    coordinator != NULL ? "SBMainSwitcherControllerCoordinator" : "nothing", sel_getName(activate));
		return;
	}
	/* the source is passed as an integer and animated as a BOOL: a method that takes anything else is left alone */
	method_getArgumentType(method, 2, source_type, sizeof(source_type));
	method_getArgumentType(method, 3, animated_type, sizeof(animated_type));
	if (method_getNumberOfArguments(method) != 4 || source_type[0] == 0 || strchr("qQlLiI", source_type[0]) == NULL ||
	    (animated_type[0] != 'B' && animated_type[0] != 'c')) {
		say("hakios: the switcher: %s takes %s here; left alone\n", sel_getName(activate),
		    method_getTypeEncoding(method) != NULL ? method_getTypeEncoding(method) : "?");
		return;
	}
	say("hakios: the switcher: opening it (%s, %s)\n", object_getClassName(shared),
	    method_getTypeEncoding(method) != NULL ? method_getTypeEncoding(method) : "?");
	/*
	 * It answers whether it took the request. The source is an analytics label and not every one
	 * of them is allowed from every state, so they are tried in turn until one is taken.
	 */
	/*
	 * Not animated: the animated one is taken and then nothing comes of it -- the transition it
	 * starts is the gesture's to carry, and there is no gesture here.
	 */
	for (long source = 0; source < 10; source++) {
		BOOL taken = ((BOOL (*)(id, SEL, long, BOOL))objc_msgSend)(shared, activate, source, NO);

		say("hakios: the switcher: from source %ld: %s\n", source, taken ? "taken" : "refused");
		if (taken) {
			return;
		}
	}
}

/*
 * Control Center's glyphs whole from its first frames. Its modules and their parts fade in as it
 * comes down: opacity animations, mostly springs that take up to a second to settle at 1. While a
 * layer's opacity is below 1, the window server's OpenGL ES renderer draws the vibrant glyphs in it
 * from a flattened copy that lacks the strokes composited against what is behind them, and draws them
 * whole only at full opacity: the strokes of the media controls, orientation lock, screen mirroring
 * and Focus came in only when the springs had settled, at the end of the presentation. (On an iPhone
 * they are whole all along.) So in Control Center's window an opacity animation is replaced with an
 * eased-out fade of cc_fade=MS between the same values: the modules still fade in and out, and are at
 * full opacity, glyphs whole, after a few frames. Off by default (Darwin's own animations stay as they
 * are; the real fix belongs in the drawing, not in the animations): a workaround, for checks only.
 */
#define CC_FADE_MS      0
static void (*original_add_animation_cc)(id self, SEL selector, id animation, id key);
static double cc_fade_s = CC_FADE_MS / 1000.0;
static unsigned cc_fades;

static bool
in_control_center(id layer)
{
	for (int depth = 0; layer != NULL && depth < 64; depth++) {
		id delegate = SEND(id, layer, "delegate");

		if (delegate != NULL && strcmp(object_getClassName(delegate), "SBControlCenterWindow") == 0) {
			return true;
		}
		layer = SEND(id, layer, "superlayer");
	}
	return false;
}

static void
add_animation_cc(id self, SEL selector, id animation, id key)
{
	Class basic = objc_getClass("CABasicAnimation");
	id path = animation != NULL && class_respondsToSelector(object_getClass(animation), sel_registerName("keyPath")) ?
	    SEND(id, animation, "keyPath") : NULL;

	if (path != NULL && strcmp(text_of(path), "opacity") == 0 &&
	    class_respondsToSelector(object_getClass(animation), sel_registerName("fromValue")) && in_control_center(self)) {
		id fade = SEND1(id, basic, "animationWithKeyPath:", id, path);
		id ease = SEND1(id, objc_getClass("CAMediaTimingFunction"), "functionWithName:", id,
		    SEND1(id, objc_getClass("NSString"), "stringWithUTF8String:", const char *, "easeOut"));

		SEND1(void, fade, "setFromValue:", id, SEND(id, animation, "fromValue"));
		SEND1(void, fade, "setToValue:", id, SEND(id, animation, "toValue"));
		SEND1(void, fade, "setByValue:", id, SEND(id, animation, "byValue"));
		SEND1(void, fade, "setAdditive:", BOOL, SEND(BOOL, animation, "isAdditive"));
		SEND1(void, fade, "setBeginTime:", double, SEND(double, animation, "beginTime"));
		SEND1(void, fade, "setFillMode:", id, SEND(id, animation, "fillMode"));
		SEND1(void, fade, "setRemovedOnCompletion:", BOOL, SEND(BOOL, animation, "isRemovedOnCompletion"));
		SEND1(void, fade, "setDelegate:", id, SEND(id, animation, "delegate"));
		SEND1(void, fade, "setDuration:", double, cc_fade_s);
		SEND1(void, fade, "setTimingFunction:", id, ease);
		if (cc_fades++ < 3) {
			say("hakios: Control Center: an opacity animation of %.3f s (%s) made a fade of %.3f s\n",
			    SEND(double, animation, "duration"), object_getClassName(animation), cc_fade_s);
		}
		animation = fade;
	}
	original_add_animation_cc(self, selector, animation, key);
}

static void
control_center_fades(const char *arguments)
{
	const char *setting = scion_boot_arg_in(arguments, "cc_fade", NULL);
	Method add = class_getInstanceMethod(objc_getClass("CALayer"), sel_registerName("addAnimation:forKey:"));

	if (setting != NULL) {
		cc_fade_s = atof(setting) / 1000.0;
	}
	if (cc_fade_s <= 0 || add == NULL) {
		return;
	}
	original_add_animation_cc = (void (*)(id, SEL, id, id))method_getImplementation(add);
	method_setImplementation(add, (IMP)add_animation_cc);
}

/*
 * The frame rates SpringBoard's display links ask for. After a page of the home screen settles, something of
 * SpringBoard's goes on drawing at exactly 30 a second for most of a second (its run loop and the window server's
 * frames 33.3 ms apart, tl: a and tl: g). It is UIKit's: the display link of UIViewInProcessAnimationManager, which
 * runs the animations done in the application's own process, asks for 20..30. With dl_max=1 (off by default here; HakiOS has it on) the rates
 * asked of that one are dropped and it runs at the panel's rate; on an iPhone with ProMotion the lower rate saves
 * power, here the panel refreshes at 120 whatever is drawn. The other display links keep what they ask (the clock's
 * 10 and 60, the motion effects' 32): run at 120 they woke SpringBoard six times as often for nothing.
 * With touch_lat=1 every display link made and every rate asked of one is said ("hakios: display link ...").
 */
typedef struct {
	float minimum, maximum, preferred;
} frame_rate_range;

static id (*original_display_link_with)(id self, SEL selector, id target, SEL action);
static void (*original_set_fps)(id self, SEL selector, long fps);
static void (*original_set_range)(id self, SEL selector, frame_rate_range range);
static bool dl_say, dl_max;             /* (Scion: dl_max is off unless dl_max=1 is given; upstream HakiOS has it on) */
static unsigned dl_said;
#define DL_SAY_MAX 300
#define DL_FULL_FOR "UIViewInProcessAnimationManager"
static char dl_full;                    /* the key of the mark a display link made for DL_FULL_FOR carries */

/* (a mark on the link itself: UIKit makes one of these for every animation, and a list of them filled up at once) */
static bool
full_rate(id link)
{
	return dl_max && objc_getAssociatedObject(link, &dl_full) != NULL;
}

static const char *
caller(const void *address, char *buffer, size_t size)
{
	Dl_info info;
	const char *image;

	if (dladdr(address, &info) == 0 || info.dli_fname == NULL) {
		snprintf(buffer, size, "%p", address);
		return buffer;
	}
	image = strrchr(info.dli_fname, '/') ? strrchr(info.dli_fname, '/') + 1 : info.dli_fname;
	snprintf(buffer, size, "%s+%#lx", image, (unsigned long)((uintptr_t)address - (uintptr_t)info.dli_fbase));
	return buffer;
}

static id
display_link_with(id self, SEL selector, id target, SEL action)
{
	id link = original_display_link_with(self, selector, target, action);
	char who[256];

	if (link != NULL && target != NULL && strcmp(object_getClassName(target), DL_FULL_FOR) == 0) {
		objc_setAssociatedObject(link, &dl_full, (id)kCFBooleanTrue, OBJC_ASSOCIATION_ASSIGN);
	}
	if (dl_say && dl_said++ < DL_SAY_MAX) {
		say("hakios: display link %p made for -[%s %s] by %s\n", (void *)link, target ? object_getClassName(target) : "nil",
		    action ? sel_getName(action) : "", caller(__builtin_return_address(0), who, sizeof(who)));
	}
	return link;
}

static void
set_fps(id self, SEL selector, long fps)
{
	char who[256];

	if (dl_say && dl_said++ < DL_SAY_MAX) {
		say("hakios: display link %p asked for %ld a second%s by %s\n", (void *)self, fps, full_rate(self) ? " (dropped)" : "",
		    caller(__builtin_return_address(0), who, sizeof(who)));
	}
	original_set_fps(self, selector, full_rate(self) ? 0 : fps);
}

static void
set_range(id self, SEL selector, frame_rate_range range)
{
	char who[256];

	if (dl_say && dl_said++ < DL_SAY_MAX) {
		say("hakios: display link %p asked for %.0f..%.0f, %.0f a second%s by %s\n", (void *)self, range.minimum,
		    range.maximum, range.preferred, full_rate(self) ? " (dropped)" : "", caller(__builtin_return_address(0), who, sizeof(who)));
	}
	if (full_rate(self)) {
		range = (frame_rate_range){ 0, 0, 0 };
	}
	original_set_range(self, selector, range);
}

/*
 * The animations SpringBoard hands the window server (an application opening from its icon and closing to it, the
 * home screen coming back, folders): the window server moves them at the rate each asks for (CAAnimation's
 * preferredFrameRateRange). Through Metal (METAL_PLUGIN=ca) it keeps to that, and what asks for nothing went at 24 a
 * second -- frames exactly 41.7 ms apart with the GPU 0.3 ms busy each; through OpenGL ES it did not. With anim_max=1
 * every animation added to a layer of SpringBoard's asks for 80..120 (a copy of it: one already added is read-only,
 * and setting it raised). touch_lat=1 says the first ones and what they asked.
 */
static void (*original_add_animation)(id self, SEL selector, id animation, id key);
static unsigned anim_said;

static void
add_animation_full_rate(id self, SEL selector, id animation, id key)
{
	SEL range_of = sel_registerName("preferredFrameRateRange"), set_range_of = sel_registerName("setPreferredFrameRateRange:");

	if (animation != NULL && class_respondsToSelector(object_getClass(animation), set_range_of)) {
		frame_rate_range asked = ((frame_rate_range (*)(id, SEL))objc_msgSend)(animation, range_of);

		if (dl_say && anim_said++ < 40) {
			say("hakios: animation %s (%s) asked for %.0f..%.0f, %.0f a second\n", object_getClassName(animation),
			    key != NULL ? text_of(key) : "", asked.minimum, asked.maximum, asked.preferred);
		}
		if (asked.maximum == 0 || asked.maximum < 120 || asked.minimum < 80) {
			id copy = SEND(id, animation, "copy");

			((void (*)(id, SEL, frame_rate_range))objc_msgSend)(copy, set_range_of, (frame_rate_range){ 80, 120, 120 });
			original_add_animation(self, selector, copy, key);
			SEND(void, copy, "release");
			return;
		}
	}
	original_add_animation(self, selector, animation, key);
}

static void
animation_rates(const char *arguments)
{
	Method add = class_getInstanceMethod(objc_getClass("CALayer"), sel_registerName("addAnimation:forKey:"));

	if (!scion_boot_arg_is_in(arguments, "anim_max", "1") || add == NULL) {
		return;
	}
	original_add_animation = (void (*)(id, SEL, id, id))method_setImplementation(add, (IMP)add_animation_full_rate);
	say("hakios: SpringBoard's animations ask for 80..120 a second (anim_max=1)\n");
}

static void
display_link_rates(void)
{
	const char *arguments = scion_boot_line();
	Class link = objc_getClass("CADisplayLink");
	Method made, fps, range;

	if (link == NULL) {
		return;
	}
	dl_say = scion_boot_arg_is_in(arguments, "touch_lat", "1");
	dl_max = scion_boot_arg_is_in(arguments, "dl_max", "1");
	animation_rates(arguments);
	if (!dl_say && !dl_max) {
		return;
	}
	if ((made = class_getClassMethod(link, sel_registerName("displayLinkWithTarget:selector:"))) != NULL) {
		original_display_link_with = (id (*)(id, SEL, id, SEL))method_setImplementation(made, (IMP)display_link_with);
	}
	if ((fps = class_getInstanceMethod(link, sel_registerName("setPreferredFramesPerSecond:"))) != NULL) {
		original_set_fps = (void (*)(id, SEL, long))method_setImplementation(fps, (IMP)set_fps);
	}
	if ((range = class_getInstanceMethod(link, sel_registerName("setPreferredFrameRateRange:"))) != NULL) {
		original_set_range = (void (*)(id, SEL, frame_rate_range))method_setImplementation(range, (IMP)set_range);
	}
	say("hakios: display links: made %s, fps %s, range %s%s\n", made ? "ok" : "NO", fps ? "ok" : "NO", range ? "ok" : "NO",
	    dl_max ? "; " DL_FULL_FOR "'s at the panel's rate (dl_max=1)" : "");
}

/*
 * Boot-args ax_rt=0|1 and ax_rm=0|1: Settings' Reduce Transparency and Reduce Motion, set as SpringBoard starts
 * (libAccessibility's own setters, which keep them in its preferences as Settings does). Without them nothing is
 * set. Reduce Transparency puts plain colours where CoreAnimation would blur what is behind (the dock, folders, an
 * application opening over the home screen): the blurs are what the GPU spends most of an application's opening on.
 */
static void
accessibility_settings(void)
{
	static const struct {
		const char *arg, *setter, *what;
	} settings[] = {
		{ "ax_rt", "_AXSSetEnhanceBackgroundContrastEnabled", "Reduce Transparency" },
		{ "ax_rm", "_AXSSetReduceMotionEnabled", "Reduce Motion" },
	};
	void *library;

	for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) {
		long long value = scion_boot_arg_number(settings[i].arg, -1);
		void (*set)(Boolean);

		if (value < 0) {
			continue;
		}
		if ((library = dlopen("/usr/lib/libAccessibility.dylib", RTLD_NOW)) == NULL ||
		    (set = (void (*)(Boolean))dlsym(library, settings[i].setter)) == NULL) {
			say("hakios: %s: no %s in libAccessibility\n", settings[i].what, settings[i].setter);
			continue;
		}
		set(value != 0);
		say("hakios: %s %s (%s=%lld)\n", settings[i].what, value ? "on" : "off", settings[i].arg, value);
	}
}

/*
 * Open the tweak loader of the package manager's prefix, when there is one. Nothing here depends on
 * it: without a prefix (or without ElleKit in it) the file is not there and this does nothing.
 */
#define HAKIOS_TWEAK_LOADER    "/redwood/lib/libhakios.tweaks.dylib"

static void
load_tweaks(void)
{
	struct stat st;

	if (stat("/var/jb/usr/lib/TweakInject", &st) != 0) {
		return;                 /* no package manager's prefix here, so no tweaks */
	}
	if (dlopen(HAKIOS_TWEAK_LOADER, RTLD_NOW | RTLD_GLOBAL) == NULL) {
		say("hakios: the tweak loader %s: %s\n", HAKIOS_TWEAK_LOADER, dlerror());
	} else {
		say("hakios: tweaks: %s opened\n", HAKIOS_TWEAK_LOADER);
	}
}

/*
 * Boot-arg caenv=NAME=VALUE: CoreAnimation's switches here as in the window server (inject.c), set before QuartzCore
 * reads them. The ones that hold the frame rate back (CA_MINIMUM_FRAME_DURATION and its kind) are read by the
 * process that animates as well as by the one that composes, and SpringBoard animates the home screen.
 */
static void
caenv(void)
{
	size_t length = 0;

	for (const char *argument = scion_boot_arg("caenv", &length); argument != NULL;
	    argument = scion_boot_arg_in(argument + length, "caenv", &length)) {
		char setting[128];
		char *equals;

		if (length == 0 || length >= sizeof(setting)) {
			continue;
		}
		memcpy(setting, argument, length);
		setting[length] = 0;
		if ((equals = strchr(setting, '=')) != NULL) {
			*equals = 0;
			/* a fraction is written 0p25: the boot-arguments lose what follows a "." of a number (0.008 came as 0) */
			for (char *point = equals + 1; *point != 0; point++) {
				if (*point == 'p' && point > equals + 1 && point[-1] >= '0' && point[-1] <= '9' && point[1] >= '0' && point[1] <= '9') {
					*point = '.';
					break;
				}
			}
			setenv(setting, equals + 1, 1);
			say("hakios: caenv: %s=%s for SpringBoard\n", setting, equals + 1);
		}
	}
}

/*
 * Boot-arg brightness_bridge=1: the brightness the user sets (Control Center's slider, Settings) is
 * taken to the panel. CoreBrightness in backboardd keeps the level but never reaches a display
 * here (no AppleARMBacklight it knows, no ambient light sensor), and never even takes the level
 * the slider sets: BKSDisplayBrightnessGetCurrent() stays at 0.5 whatever the user does. So the
 * level is caught where it is set, in SpringBoard, which runs Control Center:
 *   -[CCUIDisplayModuleViewController _setBacklightLevel:]   Control Center's slider (DisplayModule.bundle,
 *                                                            loaded when Control Center is first opened)
 *   -[SBBrightnessController setBrightnessLevel:] and _setBrightnessLevel:showHUD:   SpringBoard's own
 *   -[BrightnessSystemClient setProperty:forKey:]           CoreBrightness, key DisplayBrightness
 *   BKSDisplayBrightnessSet(float, NSInteger)               BackBoardServices; its calls are rebound only in
 *                                                            the libraries outside the shared cache (inside it
 *                                                            one library branches straight into the other)
 * Each passes the level on and then does what it did. Control Center's slider would then jump
 * back to 0.5 when it is opened again (it asks -[... _backlightLevel], which asks
 * BKSDisplayBrightnessGetCurrent), so once the user has set a level, that is what it is told.
 * The old way stays beside them: the level is asked for four times a second --
 * BKSDisplayBrightnessGetCurrent() of BackBoardServices, or failing that CoreBrightness's own
 * BrightnessSystemClient (property DisplayBrightness) -- and taken when it changes (only then, so
 * a level that stays at 0.5 does not undo the user's).
 * A level goes to the panel driver's sysctl kern.hakios.brightness (0-255; the Galaxy S9's
 * hakios.s6e3ha8.c) on a square curve with a floor, so a slider at zero is dim and never black:
 *     level = 8 + 247 * b * b      (b = 0.0 ... 1.0)
 * brightness_bridge=2 also takes the panel to 0 (its lowest level, still lit) while SpringBoard
 * says the screen is blanked (notification state com.apple.springboard.hasBlankedScreen), and back
 * to the user's level as soon as it is not. Which hooks are in is said once; a hook's first call is
 * said, and a change of level at most once a second, with where it came from ("hakios:
 * brightness: ..."). Whatever is not found is said once and only that part is left out; nothing
 * here can stop SpringBoard.
 */
#define BRIGHTNESS_FLOOR 8

static float (*bks_brightness_get)(void);
static void (*bks_brightness_set)(float level, long unknown);
static id brightness_client;            /* a BrightnessSystemClient, when BackBoardServices has not the function */
static dispatch_queue_t brightness_queue;
static int brightness_blanked_token = NOTIFY_TOKEN_INVALID;
/* on brightness_queue only: */
static int brightness_written = -2, brightness_said = -2, brightness_writes, brightness_calls;
static float brightness_value = -1, brightness_polled = -2;
static const char *brightness_source = "";
static uint64_t brightness_said_at;
/* what the user set through a hook (-1: nothing yet), for Control Center's slider when it asks */
static volatile float brightness_user = -1;

static bool
brightness_read(float *value)
{
	if (bks_brightness_get != NULL) {
		*value = bks_brightness_get();
		return true;
	}
	if (brightness_client != nil) {
		CFTypeRef property = ((CFTypeRef (*)(id, SEL, CFStringRef))objc_msgSend)(brightness_client,
		    sel_registerName("copyPropertyForKey:"), CFSTR("DisplayBrightness"));
		bool found = false;

		if (property != NULL && CFGetTypeID(property) == CFDictionaryGetTypeID()) {
			CFTypeRef inner = CFDictionaryGetValue((CFDictionaryRef)property, CFSTR("Brightness"));

			if (inner != NULL && CFGetTypeID(inner) == CFNumberGetTypeID()) {
				found = CFNumberGetValue((CFNumberRef)inner, kCFNumberFloatType, value);
			}
		} else if (property != NULL && CFGetTypeID(property) == CFNumberGetTypeID()) {
			found = CFNumberGetValue((CFNumberRef)property, kCFNumberFloatType, value);
		}
		if (property != NULL) {
			CFRelease(property);
		}
		return found;
	}
	return false;
}

static float
brightness_clamp(float value)
{
	return !(value >= 0.0f) ? 0.0f : value > 1.0f ? 1.0f : value;      /* (a NaN is 0) */
}

/* the level now (brightness_value, and the blanked screen) to the panel; on brightness_queue */
static void
brightness_push(void)
{
	float value = brightness_value;
	uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
	int level, blanked = 0;
	uint64_t state = 0;

	if (value < 0.0f) {
		return;                                 /* nothing yet: the panel keeps what it has */
	}
	if (brightness_blanked_token != NOTIFY_TOKEN_INVALID &&
	    notify_get_state(brightness_blanked_token, &state) == NOTIFY_STATUS_OK && state != 0) {
		blanked = 1;
	}
	level = blanked ? 0 : BRIGHTNESS_FLOOR + (int)((255 - BRIGHTNESS_FLOOR) * value * value + 0.5f);
	if (!blanked && level < BRIGHTNESS_FLOOR) {
		level = BRIGHTNESS_FLOOR;
	}
	if (level != brightness_written) {
		int error = sysctlbyname("kern.hakios.brightness", NULL, NULL, &level, sizeof(level)) == 0 ? 0 : errno;

		if (error != 0) {
			if (brightness_written != -3) {
				say("hakios: brightness: kern.hakios.brightness=%d refused (%s); is the panel driver on (panel=1)?\n",
				    level, strerror(error));
			}
			brightness_written = -3;
			return;
		}
		brightness_written = level;
		brightness_writes++;
	}
	if (brightness_written != brightness_said && now - brightness_said_at >= 1000000) {
		say("hakios: brightness: slider %.3f from %s%s -> kern.hakios.brightness=%d (%d writes, %d hook calls)\n",
		    value, brightness_source, blanked ? ", screen blanked" : "", brightness_written, brightness_writes,
		    brightness_calls);
		brightness_said = brightness_written;
		brightness_said_at = now;
		brightness_writes = 0;
		brightness_calls = 0;
	}
}

static void
brightness_tick(void)
{
	float value;

	if (brightness_read(&value)) {
		value = brightness_clamp(value);
		if (value != brightness_polled) {       /* (taken only when it changes: see above) */
			brightness_polled = value;
			brightness_value = value;
			brightness_source = bks_brightness_get ? "BKSDisplayBrightnessGetCurrent" : "BrightnessSystemClient";
		}
	}
	brightness_push();
}

/* a level the user set, caught by a hook (any thread): to the panel at once */
static void
brightness_from_hook(float value, const char *source, bool *said)
{
	if (brightness_queue == NULL) {
		return;
	}
	value = brightness_clamp(value);
	brightness_user = value;
	dispatch_async(brightness_queue, ^{
		if (!*said) {
			*said = true;
			say("hakios: brightness: %s called (%.3f): the first time\n", source, value);
		}
		brightness_calls++;
		brightness_value = value;
		brightness_source = source;
		brightness_push();
	});
}

/* -[CCUIDisplayModuleViewController _setBacklightLevel:], _backlightLevel and currentBrightness */
static void (*original_cc_set_level)(id self, SEL selector, float level);
static float (*original_cc_level)(id self, SEL selector);
static float (*original_cc_current)(id self, SEL selector);
static bool said_cc_set;

static void
cc_set_level(id self, SEL selector, float level)
{
	brightness_from_hook(level, "-[CCUIDisplayModuleViewController _setBacklightLevel:]", &said_cc_set);
	original_cc_set_level(self, selector, level);
}

static void brightness_unlock(id controller, const char *where);

/* (asked when the slider is made and whenever it is updated: the moment to make it operative again too) */
static float
cc_level(id self, SEL selector)
{
	float user = brightness_user;

	brightness_unlock(self, "_backlightLevel");
	return user >= 0.0f ? user : original_cc_level(self, selector);
}

static float
cc_current(id self, SEL selector)
{
	float user = brightness_user;

	return user >= 0.0f ? user : original_cc_current(self, selector);
}

/* -[SBBrightnessController setBrightnessLevel:] and -_setBrightnessLevel:showHUD: */
static void (*original_sb_set_level)(id self, SEL selector, float level);
static void (*original_sb_set_level_hud)(id self, SEL selector, float level, BOOL hud);
static bool said_sb_set, said_sb_set_hud;

static void
sb_set_level(id self, SEL selector, float level)
{
	brightness_from_hook(level, "-[SBBrightnessController setBrightnessLevel:]", &said_sb_set);
	original_sb_set_level(self, selector, level);
}

static void
sb_set_level_hud(id self, SEL selector, float level, BOOL hud)
{
	brightness_from_hook(level, "-[SBBrightnessController _setBrightnessLevel:showHUD:]", &said_sb_set_hud);
	original_sb_set_level_hud(self, selector, level, hud);
}

/* -[BrightnessSystemClient setProperty:forKey:], key DisplayBrightness: a number, or {Brightness: number} */
static BOOL (*original_bsc_set_property)(id self, SEL selector, id property, id key);
static bool said_bsc_set;

static BOOL
bsc_set_property(id self, SEL selector, id property, id key)
{
	float value;

	if (key != nil && CFGetTypeID((CFTypeRef)key) == CFStringGetTypeID() &&
	    CFStringCompare((CFStringRef)key, CFSTR("DisplayBrightness"), 0) == kCFCompareEqualTo && property != nil) {
		CFTypeRef number = (CFTypeRef)property;

		if (CFGetTypeID(number) == CFDictionaryGetTypeID()) {
			number = CFDictionaryGetValue((CFDictionaryRef)number, CFSTR("Brightness"));
		}
		if (number != NULL && CFGetTypeID(number) == CFNumberGetTypeID() &&
		    CFNumberGetValue((CFNumberRef)number, kCFNumberFloatType, &value)) {
			brightness_from_hook(value, "-[BrightnessSystemClient setProperty:forKey:] DisplayBrightness", &said_bsc_set);
		}
	}
	return original_bsc_set_property(self, selector, property, key);
}

/* BKSDisplayBrightnessSet(level, unknown), where a library outside the shared cache calls it */
static bool said_bks_set;

static void
bks_set(float level, long unknown)
{
	brightness_from_hook(level, "BKSDisplayBrightnessSet", &said_bks_set);
	bks_brightness_set(level, unknown);
}

/*
 * Replace -[CLASS SELECTOR] whatever its address, when its types are `types` (the return type and those of the
 * arguments after self and _cmd, as the runtime writes them: "vf" for -(void)x:(float)). Returns the original, or
 * NULL (and says so once) when the class or the method is not there or is not of that kind. With `own`, a method the
 * class only inherits (UIView's, UIControl's) is not replaced where it is defined but added to this class alone,
 * the original being the inherited one: so only this class's objects come through the hook.
 */
static IMP
brightness_hook_in(const char *class_name, const char *selector, const char *types, IMP replacement, bool own)
{
	Class cls = objc_getClass(class_name);
	SEL sel = sel_registerName(selector);
	Method method = cls == Nil ? NULL : class_getInstanceMethod(cls, sel);
	Class super_class = cls == Nil ? Nil : class_getSuperclass(cls);
	char kind[32];
	unsigned n;

	if (method == NULL) {
		say("hakios: brightness: -[%s %s] %s; not hooked\n", class_name, selector,
		    cls == Nil ? "(no such class)" : "is not there");
		return NULL;
	}
	method_getReturnType(method, kind, sizeof(kind));
	n = method_getNumberOfArguments(method);
	if (kind[0] != types[0] || n != strlen(types) + 1) {
		say("hakios: brightness: -[%s %s] is not of the kind expected ('%s', %u arguments); not hooked\n", class_name,
		    selector, kind, n);
		return NULL;
	}
	for (unsigned i = 2; i < n; i++) {
		method_getArgumentType(method, i, kind, sizeof(kind));
		if (kind[0] != types[i - 1]) {
			say("hakios: brightness: -[%s %s] takes '%s' where '%c' was expected; not hooked\n", class_name,
			    selector, kind, types[i - 1]);
			return NULL;
		}
	}
	if (own && super_class != Nil && class_getInstanceMethod(super_class, sel) == method) {
		IMP inherited = method_getImplementation(method);

		return class_addMethod(cls, sel, replacement, method_getTypeEncoding(method)) ? inherited : NULL;
	}
	return method_setImplementation(method, replacement);
}

static IMP
brightness_hook(const char *class_name, const char *selector, const char *types, IMP replacement)
{
	return brightness_hook_in(class_name, selector, types, replacement, false);
}

/*
 * iOS 16.5's Control Center slider, and why it did not move. Public class dumps of DisplayModule (iOS 17 and 18;
 * the 16 ones are not public, but 14 has the same view controller without the first three of these) show:
 *   -_updateBrightnessControlAvailability   [sliderView setInoperative:![self _canAdjustBrightness]], from
 *                                           -viewWillAppear: and whenever CoreBrightness says something changed
 *   -_canAdjustBrightness                   one call into BackBoardServices (backboardd: is the brightness
 *                                           controllable?), which here has nothing to control
 *   -_sliderEditingDidBegin:                 BKSDisplayBrightnessTransactionCreate()
 *   -_sliderPresentationValueDidChange:      (16+; 14's -_sliderValueDidChange:) -> -_setBacklightLevel: ONLY while
 *                                           that transaction is not NULL
 * An inoperative CCUIContinuousSliderView is drawn dimmed and does not follow the finger: the slider "doesn't go up
 * or down", and -_setBacklightLevel: is never called. So:
 *   - _canAdjustBrightness answers YES (what it would have said is logged once, with the function it calls);
 *   - after _updateBrightnessControlAvailability, -viewWillAppear: and _backlightLevel the slider is made operative
 *     (and enabled) again, and -[CCUIContinuousSliderView setInoperative:YES] is refused for the brightness slider
 *     (the one the module holds, or the one named "cc-brightness-slider");
 *   - the slider's value is read straight from it in each of the module's slider actions and in the slider's own
 *     -sendAction:to:forEvent:, so a level is taken even when the transaction is NULL and _setBacklightLevel: is
 *     never reached.
 * Each candidate's first call is logged ("hakios: brightness: ... first call ..."), and so are the CoreBrightness
 * properties SpringBoard asks for and registers for, so that one run on the phone shows the path 16.5 takes.
 */
static void *brightness_slider;                         /* the module's CCUIContinuousSliderView (compared only) */
static void (*original_slider_set_inoperative)(id self, SEL selector, BOOL inoperative);
static void (*original_slider_set_enabled)(id self, SEL selector, BOOL enabled);

/* the first call of something, said once; `flag` is that something's own */
#define BRIGHTNESS_FIRST(flag, ...) do { static bool flag; if (!flag) { flag = true; say(__VA_ARGS__); } } while (0)

static bool
brightness_responds(id object, const char *selector)
{
	return object != nil && class_respondsToSelector(object_getClass(object), sel_registerName(selector));
}

/* a float or double getter with no argument */
static bool
brightness_get_float(id object, const char *getter, float *value)
{
	SEL sel = sel_registerName(getter);
	Method method = object == nil ? NULL : class_getInstanceMethod(object_getClass(object), sel);
	char kind[8];

	if (method == NULL || method_getNumberOfArguments(method) != 2) {
		return false;
	}
	method_getReturnType(method, kind, sizeof(kind));
	if (kind[0] == 'f') {
		*value = ((float (*)(id, SEL))objc_msgSend)(object, sel);
	} else if (kind[0] == 'd') {
		*value = (float)((double (*)(id, SEL))objc_msgSend)(object, sel);
	} else {
		return false;
	}
	return true;
}

static bool
brightness_get_bool(id object, const char *getter, const char *other, BOOL *value)
{
	const char *name = brightness_responds(object, getter) ? getter : brightness_responds(object, other) ? other : NULL;

	if (name == NULL) {
		return false;
	}
	*value = SEND(BOOL, object, name);
	return true;
}

static bool
is_brightness_slider(id slider)
{
	id name;

	if (slider == nil) {
		return false;
	}
	if ((void *)slider == brightness_slider) {
		return true;
	}
	name = brightness_responds(slider, "accessibilityIdentifier") ? SEND(id, slider, "accessibilityIdentifier") : nil;
	return name != nil && CFGetTypeID((CFTypeRef)name) == CFStringGetTypeID() &&
	       CFStringCompare((CFStringRef)name, CFSTR("cc-brightness-slider"), 0) == kCFCompareEqualTo;
}

/* the module's slider, noted */
static id
brightness_slider_of(id controller)
{
	id slider = brightness_responds(controller, "sliderView") ? SEND(id, controller, "sliderView") : nil;

	if (slider != nil) {
		brightness_slider = (void *)slider;
	}
	return slider;
}

/* the module's slider made operative and enabled again, if it is not; said the first time each is needed */
static void
brightness_unlock(id controller, const char *where)
{
	id slider = brightness_slider_of(controller);
	BOOL state;

	if (slider == nil) {
		return;
	}
	if (brightness_get_bool(slider, "isInoperative", "inoperative", &state) && state) {
		if (original_slider_set_inoperative != NULL) {
			original_slider_set_inoperative(slider, sel_registerName("setInoperative:"), NO);
		} else {
			SEND1(void, slider, "setInoperative:", BOOL, NO);
		}
		BRIGHTNESS_FIRST(said_unlock, "hakios: brightness: the slider was inoperative (CoreBrightness: no brightness "
		    "control); made operative, after %s\n", where);
	}
	if (brightness_get_bool(slider, "isEnabled", "enabled", &state) && !state) {
		SEND1(void, slider, "setEnabled:", BOOL, YES);
		BRIGHTNESS_FIRST(said_enable, "hakios: brightness: the slider was disabled; enabled, after %s\n", where);
	}
}

/* the slider's value now (presentationValue: what is drawn while it is dragged; else value), to the panel */
static void
brightness_from_slider(id slider, const char *source, bool *said)
{
	float value;

	if (slider != nil && (brightness_get_float(slider, "presentationValue", &value) ||
	    brightness_get_float(slider, "value", &value))) {
		brightness_from_hook(value, source, said);
	}
}

/* Where the code at `imp` goes first: its first branch, through a stub if it is one, named by dladdr. */
static const char *
brightness_callee(IMP imp)
{
	const uint32_t *code = (const uint32_t *)(uintptr_t)imp;
	uintptr_t target = 0, x16 = 0;
	Dl_info info;

	for (int i = 0; i < 12 && code != NULL && target == 0; i++) {
		uint32_t insn = code[i];

		if ((insn & 0x7C000000u) == 0x14000000u) {              /* B / BL imm26 */
			int64_t offset = (int64_t)(int32_t)((insn & 0x03FFFFFFu) << 6) >> 4;   /* imm26 * 4, signed */

			target = (uintptr_t)&code[i] + (uintptr_t)offset;
		} else if ((insn & 0xFFFFFC1Fu) == 0xD61F0000u || (insn & 0xFFFFF800u) == 0xD71F0800u ||
		    (insn & 0xFFFFFBE0u) == 0xD61F0BE0u) {
			return "(an indirect branch first)";             /* BR / BRAA / BRAAZ: not followed */
		}
	}
	/* a stub: ADRP x16; ADD x16, x16, #imm or LDR x16, [x16, #imm]; BR x16 */
	for (int hops = 0; hops < 2 && target != 0; hops++) {
		const uint32_t *stub = (const uint32_t *)target;
		uint32_t adrp = stub[0], next = stub[1];

		if ((adrp & 0x9F00001Fu) != 0x90000010u) {
			break;
		}
		int64_t page = (int64_t)(int32_t)((((adrp >> 29) & 3u) | (((adrp >> 5) & 0x7FFFFu) << 2)) << 11) >> 11;

		x16 = (target & ~(uintptr_t)0xFFF) + (uintptr_t)(page << 12);
		if ((next & 0xFFC003FFu) == 0x91000210u) {                     /* ADD x16, x16, #imm12 */
			target = x16 + ((next >> 10) & 0xFFFu);
		} else if ((next & 0xFFC003FFu) == 0xF9400210u) {              /* LDR x16, [x16, #imm12 * 8] */
			target = *(const uintptr_t *)(x16 + ((next >> 10) & 0xFFFu) * 8) & 0x0000007FFFFFFFFFULL;
		} else {
			break;
		}
	}
	if (target != 0 && dladdr((const void *)target, &info) && info.dli_sname != NULL) {
		return info.dli_sname;
	}
	return target != 0 ? "(a function with no name)" : "(no branch in its first instructions)";
}

/* -[CCUIDisplayModuleViewController _canAdjustBrightness]: YES */
static BOOL (*original_cc_can_adjust)(id self, SEL selector);

static BOOL
cc_can_adjust(id self, SEL selector)
{
	static bool said;

	if (!said) {
		said = true;
		say("hakios: brightness: -[CCUIDisplayModuleViewController _canAdjustBrightness] first call: it would say %s "
		    "(it calls %s); YES is answered\n", original_cc_can_adjust(self, selector) ? "YES" : "NO",
		    brightness_callee((IMP)original_cc_can_adjust));
	}
	return YES;
}

/* -_updateBrightnessControlAvailability, -_updateBrightnessControlInteractionEnabled, -viewWillAppear: */
static void (*original_cc_update_availability)(id self, SEL selector);
static void (*original_cc_update_interaction)(id self, SEL selector);
static void (*original_cc_will_appear)(id self, SEL selector, BOOL animated);

static void
cc_update_availability(id self, SEL selector)
{
	BOOL inoperative = NO;

	brightness_slider_of(self);
	original_cc_update_availability(self, selector);
	(void)brightness_get_bool(brightness_slider_of(self), "isInoperative", "inoperative", &inoperative);
	BRIGHTNESS_FIRST(said, "hakios: brightness: -[CCUIDisplayModuleViewController _updateBrightnessControlAvailability] "
	    "first call (the slider %s after it)\n", inoperative ? "inoperative" : "operative");
	brightness_unlock(self, "_updateBrightnessControlAvailability");
}

static void
cc_update_interaction(id self, SEL selector)
{
	id slider;
	BOOL interactive = NO;

	original_cc_update_interaction(self, selector);
	slider = brightness_slider_of(self);
	interactive = slider != nil && SEND(BOOL, slider, "isUserInteractionEnabled");
	BRIGHTNESS_FIRST(said, "hakios: brightness: -[CCUIDisplayModuleViewController "
	    "_updateBrightnessControlInteractionEnabled] first call: the slider takes touches: %s\n", interactive ? "yes" :
	    "no");
}

static void
cc_will_appear(id self, SEL selector, BOOL animated)
{
	original_cc_will_appear(self, selector, animated);
	BRIGHTNESS_FIRST(said, "hakios: brightness: Control Center's display module appears (first time)\n");
	brightness_unlock(self, "viewWillAppear:");
}

/* the module's slider actions: 14's _sliderValueDidChange:, 16+'s _sliderPresentationValueDidChange:, editing */
static void (*original_cc_value_changed)(id self, SEL selector, id slider);
static void (*original_cc_presentation_changed)(id self, SEL selector, id slider);
static void (*original_cc_editing_began)(id self, SEL selector, id slider);
static void (*original_cc_editing_ended)(id self, SEL selector, id slider);
static bool said_cc_value, said_cc_presentation, said_cc_began, said_cc_ended;

static void
cc_value_changed(id self, SEL selector, id slider)
{
	brightness_from_slider(slider, "-[CCUIDisplayModuleViewController _sliderValueDidChange:]", &said_cc_value);
	original_cc_value_changed(self, selector, slider);
}

static void
cc_presentation_changed(id self, SEL selector, id slider)
{
	brightness_from_slider(slider, "-[CCUIDisplayModuleViewController _sliderPresentationValueDidChange:]",
	    &said_cc_presentation);
	original_cc_presentation_changed(self, selector, slider);
}

static void
cc_editing_began(id self, SEL selector, id slider)
{
	original_cc_editing_began(self, selector, slider);
	brightness_from_slider(slider, "-[CCUIDisplayModuleViewController _sliderEditingDidBegin:]", &said_cc_began);
}

static void
cc_editing_ended(id self, SEL selector, id slider)
{
	brightness_from_slider(slider, "-[CCUIDisplayModuleViewController _sliderEditingDidEnd:]", &said_cc_ended);
	original_cc_editing_ended(self, selector, slider);
}

/* CCUIContinuousSliderView: setInoperative:YES refused for the brightness slider; setEnabled:NO likewise */
static void
slider_set_inoperative(id self, SEL selector, BOOL inoperative)
{
	if (inoperative && is_brightness_slider(self)) {
		BRIGHTNESS_FIRST(said, "hakios: brightness: -[CCUIContinuousSliderView setInoperative:YES] for the "
		    "brightness slider (first call): refused, it stays operative\n");
		inoperative = NO;
	}
	original_slider_set_inoperative(self, selector, inoperative);
}

static void
slider_set_enabled(id self, SEL selector, BOOL enabled)
{
	if (!enabled && is_brightness_slider(self)) {
		BRIGHTNESS_FIRST(said, "hakios: brightness: -[CCUIContinuousSliderView setEnabled:NO] for the brightness "
		    "slider (first call): refused\n");
		enabled = YES;
	}
	original_slider_set_enabled(self, selector, enabled);
}

/* setUserInteractionEnabled: logged only (the module turns touches off while it is hidden, as it should) */
static void (*original_slider_set_interaction)(id self, SEL selector, BOOL enabled);

static void
slider_set_interaction(id self, SEL selector, BOOL enabled)
{
	if (!enabled && is_brightness_slider(self)) {
		BRIGHTNESS_FIRST(said, "hakios: brightness: -[CCUIContinuousSliderView setUserInteractionEnabled:NO] for "
		    "the brightness slider (first call; left as it is)\n");
	}
	original_slider_set_interaction(self, selector, enabled);
}

/* every action the brightness slider sends (UIControl -sendAction:to:forEvent:): the first few named, the value taken */
static void (*original_slider_send_action)(id self, SEL selector, SEL action, id target, id event);
static bool said_slider_action;

static void
slider_send_action(id self, SEL selector, SEL action, id target, id event)
{
	static SEL said[8];
	static unsigned n_said;

	if (is_brightness_slider(self)) {
		unsigned i;

		for (i = 0; i < n_said && said[i] != action; i++) {
		}
		if (i == n_said && n_said < sizeof(said) / sizeof(said[0])) {
			float value = -1;

			said[n_said++] = action;
			(void)brightness_get_float(self, "value", &value);
			say("hakios: brightness: the slider sends -[%s %s] (first time; value %.3f)\n",
			    target ? object_getClassName(target) : "(responder chain)", action ? sel_getName(action) : "?",
			    value);
		}
		brightness_from_slider(self, "-[CCUIContinuousSliderView sendAction:to:forEvent:]", &said_slider_action);
	}
	original_slider_send_action(self, selector, action, target, event);
}

/* -setValue:animated: of the slider, float or double: who sets it back, and to what (the first few, logged) */
static void (*original_slider_set_value_f)(id self, SEL selector, float value, BOOL animated);
static void (*original_slider_set_value_d)(id self, SEL selector, double value, BOOL animated);
static unsigned said_set_value;

static void
slider_set_value_f(id self, SEL selector, float value, BOOL animated)
{
	if (said_set_value < 4 && is_brightness_slider(self)) {
		say("hakios: brightness: the slider set to %.3f (setValue:animated:, %u of the first 4)\n", value,
		    ++said_set_value);
	}
	original_slider_set_value_f(self, selector, value, animated);
}

static void
slider_set_value_d(id self, SEL selector, double value, BOOL animated)
{
	if (said_set_value < 4 && is_brightness_slider(self)) {
		say("hakios: brightness: the slider set to %.3f (setValue:animated:, %u of the first 4)\n", value,
		    ++said_set_value);
	}
	original_slider_set_value_d(self, selector, value, animated);
}

/* CoreBrightness, what SpringBoard asks of it: each property the first time, with its answer, and what it watches */
static id (*original_bsc_copy_property)(id self, SEL selector, id key);
static void (*original_bsc_register)(id self, SEL selector, id block, id properties);

static id
bsc_copy_property(id self, SEL selector, id key)
{
	static CFStringRef said[24];
	static unsigned n_said;
	static os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;
	id result = original_bsc_copy_property(self, selector, key);
	bool first = false;

	if (key != nil && CFGetTypeID((CFTypeRef)key) == CFStringGetTypeID()) {
		os_unfair_lock_lock(&lock);
		unsigned i;

		for (i = 0; i < n_said && !CFEqual(said[i], (CFStringRef)key); i++) {
		}
		if (i == n_said && n_said < sizeof(said) / sizeof(said[0])) {
			said[n_said++] = CFStringCreateCopy(NULL, (CFStringRef)key);
			first = true;
		}
		os_unfair_lock_unlock(&lock);
	}
	if (first) {
		char text[160];

		strlcpy(text, text_of(result), sizeof(text));
		for (char *c = text; *c != 0; c++) {
			*c = *c == '\n' ? ' ' : *c;
		}
		say("hakios: brightness: CoreBrightness asked for %s (first time): %s\n", text_of(key), text);
	}
	return result;
}

static void
bsc_register(id self, SEL selector, id block, id properties)
{
	static unsigned said;

	if (said++ < 4) {
		char text[300];

		strlcpy(text, text_of(properties), sizeof(text));
		for (char *c = text; *c != 0; c++) {
			*c = *c == '\n' ? ' ' : *c;
		}
		say("hakios: brightness: CoreBrightness: notifications asked for %s\n", text);
	}
	original_bsc_register(self, selector, block, properties);
}

/* which of the names backboardd's "can the brightness be set" might have BackBoardServices exports (presence only) */
static void
brightness_say_bks_names(void)
{
	static const char *const names[] = {
		"BKSDisplayBrightnessIsBrightnessLevelControlAvailable", "BKSDisplayBrightnessIsBrightnessControlAvailable",
		"BKSDisplayBrightnessIsAvailable", "BKSDisplayBrightnessControlAvailable",
		"BKSDisplayBrightnessGetIsBrightnessControlAvailable", "BKSDisplayBrightnessTransactionCreate",
		"BKSDisplayBrightnessSetAutoBrightnessEnabled", "BKSDisplayBrightnessRestoreSystemBrightness",
	};
	char line[600];
	size_t n = 0;

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && n < sizeof(line); i++) {
		n += (size_t)snprintf(line + n, sizeof(line) - n, "%s%s %s", i ? ", " : "", names[i],
		    dlsym(RTLD_DEFAULT, names[i]) ? "yes" : "no");
	}
	say("hakios: brightness: BackBoardServices exports: %s\n", line);
}

static void
brightness_hook_control_center(void)
{
	static bool done;
	static const char *const slider_classes[] = { "CCUIContinuousSliderView", "CCUIModuleSliderView" };
	const char *slider_class = NULL;
	IMP original;

	if (done || objc_getClass("CCUIDisplayModuleViewController") == Nil) {
		return;
	}
	done = true;
	/* the slider's own class first, so the module's hooks below can use the original setters */
	for (size_t i = 0; i < sizeof(slider_classes) / sizeof(slider_classes[0]) && slider_class == NULL; i++) {
		slider_class = objc_getClass(slider_classes[i]) != Nil ? slider_classes[i] : NULL;
	}
	if (slider_class != NULL) {
		Method set_value = class_getInstanceMethod(objc_getClass(slider_class), sel_registerName("setValue:animated:"));
		char kind[8] = "";

		original_slider_set_inoperative = (void (*)(id, SEL, BOOL))brightness_hook(slider_class, "setInoperative:",
		    "vB", (IMP)slider_set_inoperative);
		original_slider_set_enabled = (void (*)(id, SEL, BOOL))brightness_hook_in(slider_class, "setEnabled:", "vB",
		    (IMP)slider_set_enabled, true);
		original_slider_set_interaction = (void (*)(id, SEL, BOOL))brightness_hook_in(slider_class,
		    "setUserInteractionEnabled:", "vB", (IMP)slider_set_interaction, true);
		original_slider_send_action = (void (*)(id, SEL, SEL, id, id))brightness_hook_in(slider_class,
		    "sendAction:to:forEvent:", "v:@@", (IMP)slider_send_action, true);
		if (set_value != NULL) {
			method_getArgumentType(set_value, 2, kind, sizeof(kind));
		}
		if (kind[0] == 'd') {
			original_slider_set_value_d = (void (*)(id, SEL, double, BOOL))brightness_hook_in(slider_class,
			    "setValue:animated:", "vdB", (IMP)slider_set_value_d, true);
		} else {
			original_slider_set_value_f = (void (*)(id, SEL, float, BOOL))brightness_hook_in(slider_class,
			    "setValue:animated:", "vfB", (IMP)slider_set_value_f, true);
		}
	} else {
		say("hakios: brightness: neither CCUIContinuousSliderView nor CCUIModuleSliderView is here: the slider's "
		    "own hooks left out\n");
	}

	if ((original = brightness_hook("CCUIDisplayModuleViewController", "_setBacklightLevel:", "vf", (IMP)cc_set_level))) {
		original_cc_set_level = (void (*)(id, SEL, float))original;
	}
	original_cc_level = (float (*)(id, SEL))brightness_hook("CCUIDisplayModuleViewController", "_backlightLevel", "f",
	    (IMP)cc_level);
	original_cc_current = (float (*)(id, SEL))brightness_hook("CCUIDisplayModuleViewController", "currentBrightness",
	    "f", (IMP)cc_current);
	original_cc_can_adjust = (BOOL (*)(id, SEL))brightness_hook("CCUIDisplayModuleViewController",
	    "_canAdjustBrightness", "B", (IMP)cc_can_adjust);
	original_cc_update_availability = (void (*)(id, SEL))brightness_hook("CCUIDisplayModuleViewController",
	    "_updateBrightnessControlAvailability", "v", (IMP)cc_update_availability);
	original_cc_update_interaction = (void (*)(id, SEL))brightness_hook("CCUIDisplayModuleViewController",
	    "_updateBrightnessControlInteractionEnabled", "v", (IMP)cc_update_interaction);
	original_cc_will_appear = (void (*)(id, SEL, BOOL))brightness_hook_in("CCUIDisplayModuleViewController",
	    "viewWillAppear:", "vB", (IMP)cc_will_appear, true);
	original_cc_value_changed = (void (*)(id, SEL, id))brightness_hook("CCUIDisplayModuleViewController",
	    "_sliderValueDidChange:", "v@", (IMP)cc_value_changed);
	original_cc_presentation_changed = (void (*)(id, SEL, id))brightness_hook("CCUIDisplayModuleViewController",
	    "_sliderPresentationValueDidChange:", "v@", (IMP)cc_presentation_changed);
	original_cc_editing_began = (void (*)(id, SEL, id))brightness_hook("CCUIDisplayModuleViewController",
	    "_sliderEditingDidBegin:", "v@", (IMP)cc_editing_began);
	original_cc_editing_ended = (void (*)(id, SEL, id))brightness_hook("CCUIDisplayModuleViewController",
	    "_sliderEditingDidEnd:", "v@", (IMP)cc_editing_ended);
	say("hakios: brightness: Control Center's slider hooked: _setBacklightLevel: %s, _backlightLevel %s, "
	    "currentBrightness %s, _canAdjustBrightness %s, _updateBrightnessControlAvailability %s, viewWillAppear: %s, "
	    "_sliderValueDidChange: %s, _sliderPresentationValueDidChange: %s, editing began/ended %s/%s; %s: "
	    "setInoperative: %s, setEnabled: %s, sendAction:to:forEvent: %s, setValue:animated: %s\n",
	    original_cc_set_level ? "yes" : "no", original_cc_level ? "yes" : "no", original_cc_current ? "yes" : "no",
	    original_cc_can_adjust ? "yes" : "no", original_cc_update_availability ? "yes" : "no",
	    original_cc_will_appear ? "yes" : "no", original_cc_value_changed ? "yes" : "no",
	    original_cc_presentation_changed ? "yes" : "no", original_cc_editing_began ? "yes" : "no",
	    original_cc_editing_ended ? "yes" : "no", slider_class ? slider_class : "no slider class",
	    original_slider_set_inoperative ? "yes" : "no", original_slider_set_enabled ? "yes" : "no",
	    original_slider_send_action ? "yes" : "no",
	    (original_slider_set_value_f || original_slider_set_value_d) ? "yes" : "no");
}

/* in one image outside the shared cache, its imports of BKSDisplayBrightnessSet pointed at bks_set */
static int
brightness_rebind(const struct mach_header_64 *header, intptr_t image_slide)
{
	const struct load_command *command = (const struct load_command *)(header + 1);
	const struct segment_command_64 *linkedit = NULL;
	const struct symtab_command *symtab = NULL;
	const struct dysymtab_command *dysymtab = NULL;
	int rebound = 0;

	if (header->magic != MH_MAGIC_64) {
		return 0;
	}
	for (uint32_t i = 0; i < header->ncmds; i++, command = (const void *)((const char *)command + command->cmdsize)) {
		if (command->cmd == LC_SEGMENT_64 &&
		    strcmp(((const struct segment_command_64 *)command)->segname, SEG_LINKEDIT) == 0) {
			linkedit = (const void *)command;
		} else if (command->cmd == LC_SYMTAB) {
			symtab = (const void *)command;
		} else if (command->cmd == LC_DYSYMTAB) {
			dysymtab = (const void *)command;
		}
	}
	if (linkedit == NULL || symtab == NULL || dysymtab == NULL || dysymtab->nindirectsyms == 0) {
		return 0;
	}
	uintptr_t base = (uintptr_t)image_slide + linkedit->vmaddr - linkedit->fileoff;
	const struct nlist_64 *symbols = (const void *)(base + symtab->symoff);
	const char *strings = (const char *)(base + symtab->stroff);
	const uint32_t *indirect = (const uint32_t *)(base + dysymtab->indirectsymoff);

	command = (const struct load_command *)(header + 1);
	for (uint32_t i = 0; i < header->ncmds; i++, command = (const void *)((const char *)command + command->cmdsize)) {
		const struct segment_command_64 *segment = (const void *)command;
		const struct section_64 *section = (const void *)(segment + 1);

		if (command->cmd != LC_SEGMENT_64 || (strcmp(segment->segname, SEG_DATA) != 0 &&
		    strcmp(segment->segname, "__DATA_CONST") != 0)) {
			continue;
		}
		for (uint32_t s = 0; s < segment->nsects; s++, section++) {
			uint32_t type = section->flags & SECTION_TYPE;
			void **pointers = (void **)((uintptr_t)image_slide + section->addr);

			if (type != S_LAZY_SYMBOL_POINTERS && type != S_NON_LAZY_SYMBOL_POINTERS) {
				continue;
			}
			for (uint64_t k = 0; k < section->size / sizeof(void *); k++) {
				uint32_t index = indirect[section->reserved1 + k];
				vm_address_t page;

				if ((index & (INDIRECT_SYMBOL_ABS | INDIRECT_SYMBOL_LOCAL)) != 0 || index >= symtab->nsyms ||
				    strcmp(strings + symbols[index].n_un.n_strx, "_BKSDisplayBrightnessSet") != 0 ||
				    pointers[k] == (void *)bks_set) {
					continue;
				}
				page = (vm_address_t)&pointers[k] & ~(vm_address_t)(vm_page_size - 1);
				if (vm_protect(mach_task_self(), page, vm_page_size, false, VM_PROT_READ | VM_PROT_WRITE |
				    VM_PROT_COPY) != KERN_SUCCESS) {
					continue;
				}
				pointers[k] = (void *)bks_set;
				rebound++;
				if (strcmp(segment->segname, "__DATA_CONST") == 0) {
					(void)vm_protect(mach_task_self(), page, vm_page_size, false, VM_PROT_READ);
				}
			}
		}
	}
	return rebound;
}

/* every image, those there now and each loaded later: Control Center's module, and BKSDisplayBrightnessSet's callers */
static void
brightness_image_added(const struct mach_header *header, intptr_t image_slide)
{
	size_t length = 0;
	uintptr_t cache = (uintptr_t)_dyld_get_shared_cache_range(&length);
	Dl_info info;
	int rebound;

	if (bks_brightness_set != NULL && !(cache != 0 && (uintptr_t)header >= cache && (uintptr_t)header < cache + length) &&
	    (rebound = brightness_rebind((const struct mach_header_64 *)header, image_slide)) > 0) {
		say("hakios: brightness: BKSDisplayBrightnessSet rebound in %s (%d)\n",
		    dladdr(header, &info) && info.dli_fname ? info.dli_fname : "?", rebound);
	}
	if (dladdr(header, &info) && info.dli_fname != NULL && strstr(info.dli_fname, "/DisplayModule.bundle/") != NULL) {
		/*
		 * At once, here (as image_added() does for Siri's orb): Control Center makes the module's view controller
		 * right after the bundle loads, in the same turn of the main queue, so hooks put in from the queue
		 * would miss its first appearance. From the queue as well, in case its classes are not there yet.
		 */
		brightness_hook_control_center();
		dispatch_async(dispatch_get_main_queue(), ^{
			brightness_hook_control_center();
		});
	}
}

static void
brightness_bridge(const char *arguments)
{
	const char *arg = scion_boot_arg_in(arguments, "brightness_bridge", NULL);
	int mode;
	void *library;
	dispatch_source_t timer;
	IMP original;

	if (arg == NULL || (mode = atoi(arg)) <= 0) {
		return;
	}
	library = dlopen("/System/Library/PrivateFrameworks/BackBoardServices.framework/BackBoardServices", RTLD_LAZY);
	bks_brightness_get = library ? (float (*)(void))dlsym(library, "BKSDisplayBrightnessGetCurrent") : NULL;
	bks_brightness_set = library ? (void (*)(float, long))dlsym(library, "BKSDisplayBrightnessSet") : NULL;
	dlopen("/System/Library/PrivateFrameworks/CoreBrightness.framework/CoreBrightness", RTLD_LAZY);
	if (bks_brightness_get == NULL) {
		Class cls = objc_getClass("BrightnessSystemClient");

		if (cls != Nil && class_getInstanceMethod(cls, sel_registerName("copyPropertyForKey:")) != NULL) {
			brightness_client = ((id (*)(id, SEL))objc_msgSend)(((id (*)(Class, SEL))objc_msgSend)(cls,
			    sel_registerName("alloc")), sel_registerName("init"));
		}
	}
	if (mode >= 2 && notify_register_check("com.apple.springboard.hasBlankedScreen", &brightness_blanked_token) !=
	    NOTIFY_STATUS_OK) {
		brightness_blanked_token = NOTIFY_TOKEN_INVALID;
	}
	brightness_queue = dispatch_queue_create("com.hakios.brightness", DISPATCH_QUEUE_SERIAL);
	say("hakios: brightness: brightness_bridge=%d: the level set in SpringBoard, and %s asked four times a second, "
	    "to kern.hakios.brightness (now %d), floor %d%s\n", mode, bks_brightness_get ? "BKSDisplayBrightnessGetCurrent" :
	    brightness_client ? "BrightnessSystemClient" : "nothing (neither BKSDisplayBrightnessGetCurrent nor "
	    "BrightnessSystemClient is here)", sysctl_int("kern.hakios.brightness"), BRIGHTNESS_FLOOR,
	    brightness_blanked_token != NOTIFY_TOKEN_INVALID ? ", 0 while the screen is blanked" : "");

	/* the hooks: SpringBoard's own, CoreBrightness's, then Control Center's module whenever it is loaded */
	if ((original = brightness_hook("SBBrightnessController", "setBrightnessLevel:", "vf", (IMP)sb_set_level))) {
		original_sb_set_level = (void (*)(id, SEL, float))original;
	}
	if ((original = brightness_hook("SBBrightnessController", "_setBrightnessLevel:showHUD:", "vfB",
	    (IMP)sb_set_level_hud))) {
		original_sb_set_level_hud = (void (*)(id, SEL, float, BOOL))original;
	}
	if ((original = brightness_hook("BrightnessSystemClient", "setProperty:forKey:", "B@@", (IMP)bsc_set_property))) {
		original_bsc_set_property = (BOOL (*)(id, SEL, id, id))original;
	}
	if (bks_brightness_set == NULL) {
		say("hakios: brightness: BKSDisplayBrightnessSet is not there; not hooked\n");
	}
	brightness_say_bks_names();
	if ((original = brightness_hook("BrightnessSystemClient", "copyPropertyForKey:", "@@", (IMP)bsc_copy_property))) {
		original_bsc_copy_property = (id (*)(id, SEL, id))original;
	}
	if ((original = brightness_hook("BrightnessSystemClient", "registerNotificationBlock:forProperties:", "v@@",
	    (IMP)bsc_register))) {
		original_bsc_register = (void (*)(id, SEL, id, id))original;
	}
	if (objc_getClass("CCUIDisplayModuleViewController") == Nil) {
		say("hakios: brightness: Control Center's display module is not loaded yet; hooked when it is\n");
	}
	_dyld_register_func_for_add_image(brightness_image_added);
	dispatch_async(dispatch_get_main_queue(), ^{
		brightness_hook_control_center();
	});

	timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, brightness_queue);
	dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), 250 * NSEC_PER_MSEC,
	    50 * NSEC_PER_MSEC);
	dispatch_source_set_event_handler(timer, ^{
		brightness_tick();
	});
	dispatch_resume(timer);
}

/*
 * The status bar's layout, for a screen of whatever width the kernel gives us.
 *
 * UIKit picks the status bar of a phone with a notch from a table of Apple's screens
 * (+[_UIStatusBarVisualProvider_Split visualProviderSubclassForScreen:visualProviderInfo:], 20F66):
 * a _UIStatusBarVisualProvider_SplitNNNN is taken only if the screen is exactly NNNN pixels wide
 * (_nativeDisplayBounds, to 1e-4) AND the notch it was drawn around is exactly the screen's exclusion
 * area. Ours is the iPhone X's (artwork subtype 2436: 209 x 30 points), so the one entry that can
 * ever match is Split1125 -- and only on a screen 1125 pixels wide. On any other width nothing
 * matches, and with the "Jindo" feature on there is no generic answer either; +[_UIStatusBar ...]
 * then logs "No status bar visual provider for screen ... Please see rdar://45025538." and draws
 * _UIStatusBarVisualProvider_Fallback: a pink strip with a flushed face and "rdar:45025538" where
 * the time should be. That is what a framebuffer of the S9's own shape (1188 or 1242 pixels wide)
 * showed on the home screen. It is not an internal build being detected; it is a screen that is not
 * in the table.
 *
 * Before the table, for the built-in screen, UIKit reads UIStatusBarVisualProviderClassName from
 * the defaults of com.apple.UIKit (which take the global domain too) and uses that class as it is,
 * on any build (the os_variant check there only adds the command line's arguments). So: on the
 * iPhone X's own 1125 x 2436 the key is removed and Apple's own choice stands; on any other, it names
 * the Split layout of Apple's phone nearest in width (in points, at the same scale) -- 1242 pixels
 * at 3x is the iPhone XS Max's, 414 points; 1080 at 3x is the mini's layout, which UIKit draws
 * at 0.96 and so spans 360 points. 1125 wide but not 2436 tall names Split1125 too: left to itself UIKit
 * drew the pink strip there as well (1125 x 2313 on the S9, 3 November). The size is the framebuffer's own (the active pixels
 * of its timing, TimingElements, which is what the window server and so UIKit get), not
 * MobileGestalt's main-screen-width: MobileGestalt answers from the cache it keeps on /var, and on
 * a kept data volume that still says 1125 after a kernel with another size. Written to the global domain because an application in
 * a container reads com.apple.UIKit from its container but the global domain from mobile's own;
 * written at every start, so a kernel with another screen size is followed and a stale choice
 * never stays behind on a kept data volume. UIKit says "WARNING: Using overridden status bar visual
 * provider class" once per process when the key is there; that is the expected line.
 */
static double screen_width, screen_height, screen_scale;

/*
 * Issue #410: the S9 has no notch, and the Split layouts above squeeze the time and the icons into the "ears" of one. To try
 * a layout without a notch on a phone with no rebuild and no new boot image, a provider can be named instead of the Split
 * choice, in this order:
 *   the file /private/var/local/hakios-status-bar (its first line; read at every start of SpringBoard, so a change takes at
 *   the next one: `killall -9 SpringBoard`), then the boot argument sb_bar=.
 * Its value: "split" (or nothing, or no file: today's choice, unchanged), "legacy" (the 20-point bar of the phones before
 * the X: _UIStatusBarVisualProvider_LegacyPhone, else _UIStatusBarVisualProvider_Phone), "pad" (the rounded-corner iPad's,
 * time at the left and battery at the right: _UIStatusBarVisualProvider_RoundedPad_ForcedCellular, else
 * _UIStatusBarVisualProvider_Pad_ForcedCellular), or the full name of any _UIStatusBarVisualProvider_ class. A name this
 * build of UIKit has no class for is said and today's choice stays: never the pink "rdar:45025538" strip from here.
 * NOT RUN ON A PHONE (9 December 2026). The screen's safe area is not changed: it stays the X's 44 points at the top.
 */
#define STATUS_BAR_SWITCH       "/private/var/local/hakios-status-bar"

static const char *
status_bar_named(void)
{
	static const char *const legacy[] = { "_UIStatusBarVisualProvider_LegacyPhone", "_UIStatusBarVisualProvider_Phone", NULL };
	static const char *const pad[] = { "_UIStatusBarVisualProvider_RoundedPad_ForcedCellular",
		"_UIStatusBarVisualProvider_Pad_ForcedCellular", NULL };
	static char asked[128];
	const char *const *candidates = NULL;
	const char *one[2] = { asked, NULL };
	const char *from = STATUS_BAR_SWITCH;
	int fd = open(STATUS_BAR_SWITCH, O_RDONLY);

	asked[0] = 0;
	if (fd >= 0) {
		ssize_t got = read(fd, asked, sizeof(asked) - 1);

		close(fd);
		asked[got > 0 ? got : 0] = 0;
	}
	if (asked[0] == 0) {
		from = "sb_bar=";
		(void)scion_boot_arg_copy("sb_bar", asked, sizeof(asked));
	}
	asked[strcspn(asked, " \t\r\n")] = 0;
	if (asked[0] == 0 || strcmp(asked, "split") == 0 || strcmp(asked, "auto") == 0) {
		return NULL;
	}
	if (strcmp(asked, "legacy") == 0) {
		candidates = legacy;
	} else if (strcmp(asked, "pad") == 0) {
		candidates = pad;
	} else if (strncmp(asked, "_UIStatusBarVisualProvider_", 27) == 0) {
		candidates = one;
	} else {
		say("hakios: SpringBoard: the status bar: '%s' (%s) is not split, legacy, pad or a provider's name: today's choice stays\n",
		    asked, from);
		return NULL;
	}
	for (unsigned i = 0; candidates[i] != NULL; i++) {
		if (objc_getClass(candidates[i]) != NULL) {
			say("hakios: SpringBoard: the status bar: %s asked for (%s): %s\n", asked, from, candidates[i]);
			return candidates[i];
		}
		say("hakios: SpringBoard: the status bar: %s asked for (%s), but UIKit has no %s\n", asked, from, candidates[i]);
	}
	say("hakios: SpringBoard: the status bar: no class for %s: today's choice stays\n", asked);
	return NULL;
}

static void
status_bar_provider(void)
{
	/*
	 * The points each layout spans on a screen of that scale. Split1080 (the 12 and 13 mini) is laid
	 * out for 375 points and declares +referenceScreenScale 2.88; UIKit draws it at 2.88 / the
	 * screen's native scale (+[_UIStatusBar _effectiveScaleForVisualProviderClass:targetScreen:]),
	 * so on a 3x screen it spans 375 x 0.96 = 360 points -- exactly a 1080-pixel screen at 3x.
	 */
	static const struct { const char *name; double points, scale; } splits[] = {
		{ "_UIStatusBarVisualProvider_Split1080", 360, 3 },    /* iPhone 12, 13 mini, drawn at 0.96 */
		{ "_UIStatusBarVisualProvider_Split1125", 375, 3 },    /* iPhone X, XS, 11 Pro */
		{ "_UIStatusBarVisualProvider_Split1170", 390, 3 },    /* iPhone 12, 13 */
		{ "_UIStatusBarVisualProvider_Split1242", 414, 3 },    /* iPhone XS Max, 11 Pro Max */
		{ "_UIStatusBarVisualProvider_Split1284", 428, 3 },    /* iPhone 12, 13 Pro Max */
		{ "_UIStatusBarVisualProvider_Split828", 414, 2 },     /* iPhone XR, 11 */
	};
	void *gestalt = dlopen("/usr/lib/libMobileGestalt.dylib", RTLD_NOW);
	CFTypeRef (*answer)(CFStringRef) = gestalt != NULL ? (CFTypeRef (*)(CFStringRef))dlsym(gestalt, "MGCopyAnswer") : NULL;
	CFStringRef key = CFSTR("UIStatusBarVisualProviderClassName");
	CFTypeRef s = answer != NULL ? answer(CFSTR("main-screen-scale")) : NULL;
	io_service_t fb = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOMobileFramebuffer"));
	CFTypeRef timings = fb != IO_OBJECT_NULL ? IORegistryEntryCreateCFProperty(fb, CFSTR("TimingElements"), NULL, 0) : NULL;
	double width = 0, height = 0, scale = 0, best = 1e9;
	const char *choice = NULL;

	if (timings != NULL && CFGetTypeID(timings) == CFArrayGetTypeID() && CFArrayGetCount(timings) > 0) {
		CFTypeRef timing = CFArrayGetValueAtIndex(timings, 0);
		CFTypeRef horizontal = CFGetTypeID(timing) == CFDictionaryGetTypeID() ?
		    CFDictionaryGetValue(timing, CFSTR("HorizontalAttributes")) : NULL;
		CFTypeRef active = horizontal != NULL && CFGetTypeID(horizontal) == CFDictionaryGetTypeID() ?
		    CFDictionaryGetValue(horizontal, CFSTR("Active")) : NULL;

		CFTypeRef vertical = CFGetTypeID(timing) == CFDictionaryGetTypeID() ?
		    CFDictionaryGetValue(timing, CFSTR("VerticalAttributes")) : NULL;
		CFTypeRef rows = vertical != NULL && CFGetTypeID(vertical) == CFDictionaryGetTypeID() ?
		    CFDictionaryGetValue(vertical, CFSTR("Active")) : NULL;

		if (active != NULL && CFGetTypeID(active) == CFNumberGetTypeID()) {
			CFNumberGetValue(active, kCFNumberDoubleType, &width);
		}
		if (rows != NULL && CFGetTypeID(rows) == CFNumberGetTypeID()) {
			CFNumberGetValue(rows, kCFNumberDoubleType, &height);
		}
	}
	if (timings != NULL) {
		CFRelease(timings);
	}
	if (fb != IO_OBJECT_NULL) {
		IOObjectRelease(fb);
	}
	if (s != NULL && CFGetTypeID(s) == CFNumberGetTypeID()) {
		CFNumberGetValue(s, kCFNumberDoubleType, &scale);
	}
	if (s != NULL) {
		CFRelease(s);
	}
	if (width <= 0 || scale <= 0) {
		say("hakios: SpringBoard: the status bar: no screen size (framebuffer width %.0f, MobileGestalt scale %.0f); "
		    "UIKit chooses alone\n", width, scale);
		return;
	}
	screen_width = width;
	screen_height = height;
	screen_scale = scale;
	if ((choice = status_bar_named()) != NULL) {
		/* (#410: named by the switch above, not measured) */
	} else if (width != 1125 || height != 2436 || scale != 3) {
		for (unsigned i = 0; i < sizeof(splits) / sizeof(splits[0]); i++) {
			double d = width / scale - splits[i].points;

			if (splits[i].scale == scale && (d < 0 ? -d : d) < best) {
				best = d < 0 ? -d : d;
				choice = splits[i].name;
			}
		}
	}
	if (choice != NULL) {
		CFStringRef value = CFStringCreateWithCString(NULL, choice, kCFStringEncodingUTF8);

		CFPreferencesSetValue(key, value, kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
		CFRelease(value);
	} else {
		CFPreferencesSetValue(key, NULL, kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
	}
	CFPreferencesSynchronize(kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
	say("hakios: SpringBoard: the status bar: screen %.0f x %.0f pixels at %.0fx, %s\n", width, height, scale,
	    choice != NULL ? choice : "UIKit's own choice (Split1125)");
}

/*
 * The home screen and the status bar on the S9's own shape: 1125 x 2313 pixels, 375 x 771 points
 * (the kernel's fb_native; every number below is for that size and build 20F66, and any other size
 * leaves SpringBoard as it is).
 *
 * The layout. SpringBoardHome keeps one screen type, _SBHScreenTypeLookup's answer cached by
 * SBHScreenTypeForCurrentDevice, and takes the home screen's metrics from a table by that type. The lookup
 * wants an exact size or falls down a ladder of sizes: 771 points is under the iPhone X's 812, so
 * the ladder ends on "iPhone X (D22, Zoomed)", the Display Zoom layout of a 320-point screen: icons of
 * 56 points, widgets of 141, side insets of 19. MobileGestalt has no say in
 * this: the lookup measures the screen, so a fresh cache and a kept one (still 1125 x 2436) come
 * out the same, and this goes by the framebuffer as well.
 *
 * So the type is set before anything asks, to 3, "iPhone X (D22)", the layout this phone had when it was
 * stretched. That is the cached value and its dispatch_once token (done is ~0): there are 15 callers of
 * the C function and no method to replace for them. Then the 41 points the X has more of. Rows are spaced by what the
 * insets leave of the list's real height, (height - top - bottom - 6 x 60) / 5; the X's table insets
 * are top 71 (27 + the 44 of the safe area), bottom 206, a row every 95 points. Left at that, 771 gives 86.8, and a small
 * widget's caption (it ends 175 under the widget's top) reaches the third row. Instead, a row every
 * 91, and the rest from the top: top 65, bottom 191. On the X -> here: above the first row 27 -> 21,
 * between rows 35 -> 31, under a widget's caption 15 -> 7, a large widget's caption still clear of the
 * fifth row (345 + 19 under 364), last caption to the Search pill 38 -> 21, pill to dock 15 as it was
 * (pageControlVerticalOffset, measured from the dock). -[SBHDefaultIconListLayoutProvider makeLayoutForIconLocation:] is
 * where the insets are set and the configuration copied into the layout, which reads them from there, so its result is
 * changed, for the two root locations only: the folders', dock's, Today view's and App Library's insets stay the X's.
 *
 * The status bar. Split1125 places itself by the screen's exclusion area, and against the X's own
 * picture at 2436 the bar on this size sits further out (read from screenshots of the same
 * status bar, in points): the time's centre 39 against 47, the battery's right end 10 from the edge
 * against 15, the text's centre 19 from the top against 23, and on the S9's rounded panel the
 * battery ended on the curve. Moved back to the X's place: 7 and 5 in, 4 down,
 * in the two regions' insets (-setupInContainerView: reads them, both ends of a region's constraints, so the
 * regions keep their size). The background activity pill keeps Apple's place. No notch here, but a
 * centred time was not taken: _UIStatusBarVisualProvider_LegacyPhone is a 20-point bar, so its ends
 * sit further into the corners than these, under a safe area that still says 44 (not tried on a phone).
 *
 * The passcode keypad. +[SBFLockScreenMetrics pinNumberPadBaseOffsetFromTopOfScreen:] gives the top of the first row from the
 * top of the screen, and everything of the keypad hangs from it: the entry dots and the title above, the rows, and Emergency
 * and Cancel below (centred 464.8 under the number pad's top; pinNumberPadAncillaryButtonOffset, -[SBUIPasscodeLockNumberPad
 * initWithDefaultSizeAndLightStyle:]). The table answers by height classes, and 771 is in the X's: 293.667, so that row is
 * centred at 750.5, 61.5 above the bottom on the X and 20.5 here, in the home indicator's line, which ran into "Emergency"
 * (seen, 4 November). Moved up by the 41 points the X has more of, for that one number: the row keeps the X's distance from the
 * bottom (centred at 709.5, seen) and the dots and title follow. Portrait only.
 *
 * Every step checks what it is about to change and otherwise says so and leaves it to Apple.
 */
#define SCREEN_TYPE_FUNCTION    0x1c44ec4a8UL   /* SBHScreenTypeForCurrentDevice */
#define SCREEN_TYPE_ONCE        0x1e2549eb8UL   /* its dispatch_once token, __DATA_DIRTY */
#define SCREEN_TYPE_VALUE       0x1e2549ec0UL   /* its answer */
#define SCREEN_TYPE_IPHONE_X    3UL             /* SBHStringForScreenType: "iPhone X (D22)" */
#define HOME_TOP_LESS           6.0
#define HOME_BOTTOM_LESS        15.0
#define BAR_TIME_IN             7.0
#define BAR_BATTERY_IN          5.0
#define BAR_DOWN                4.0
#define KEYPAD_UP               41.0
#define KEYPAD_OFFSET_X         293.667         /* the table's answer for the X's height class */

typedef struct {
	double top, leading, bottom, trailing;
} edge_insets;

static id (*original_make_layout)(id self, SEL selector, id location);
static edge_insets (*original_bar_leading)(id self, SEL selector);
static edge_insets (*original_bar_trailing)(id self, SEL selector);
static id home_root_location, home_root_widgets_location;

static id
make_layout(id self, SEL selector, id location)
{
	static int said;
	SEL is_equal = sel_registerName("isEqualToString:"), configuration_of = sel_registerName("layoutConfiguration");
	SEL get_insets = sel_registerName("portraitLayoutInsets"), set_insets = sel_registerName("setPortraitLayoutInsets:");
	SEL screen_type = sel_registerName("screenType");
	id layout = original_make_layout(self, selector, location);
	id configuration;
	edge_insets insets;

	if (layout == NULL || location == NULL ||
	    (!((BOOL (*)(id, SEL, id))objc_msgSend)(location, is_equal, home_root_location) &&
	    !((BOOL (*)(id, SEL, id))objc_msgSend)(location, is_equal, home_root_widgets_location))) {
		return layout;
	}
	if (!class_respondsToSelector(object_getClass(self), screen_type) ||
	    ((unsigned long (*)(id, SEL))objc_msgSend)(self, screen_type) != SCREEN_TYPE_IPHONE_X ||
	    !class_respondsToSelector(object_getClass(layout), configuration_of)) {
		return layout;
	}
	configuration = ((id (*)(id, SEL))objc_msgSend)(layout, configuration_of);
	if (configuration == NULL || !class_respondsToSelector(object_getClass(configuration), get_insets) ||
	    !class_respondsToSelector(object_getClass(configuration), set_insets)) {
		return layout;
	}
	insets = ((edge_insets (*)(id, SEL))objc_msgSend)(configuration, get_insets);
	if (insets.top < 68 || insets.top > 74 || insets.bottom < 203 || insets.bottom > 209) {
		if (said++ == 0) {
			say("hakios: SpringBoard: home screen: insets top %.1f bottom %.1f are not the X's; left alone\n",
			    insets.top, insets.bottom);
		}
		return layout;
	}
	insets.top -= HOME_TOP_LESS;
	insets.bottom -= HOME_BOTTOM_LESS;
	((void (*)(id, SEL, edge_insets))objc_msgSend)(configuration, set_insets, insets);
	if (said++ == 0) {
		say("hakios: SpringBoard: home screen: insets now top %.1f bottom %.1f\n", insets.top, insets.bottom);
	}
	return layout;
}

static edge_insets
bar_leading(id self, SEL selector)
{
	edge_insets insets = original_bar_leading(self, selector);

	insets.top += BAR_DOWN;
	insets.bottom -= BAR_DOWN;
	insets.leading += BAR_TIME_IN;
	insets.trailing -= BAR_TIME_IN;
	return insets;
}

static edge_insets
bar_trailing(id self, SEL selector)
{
	edge_insets insets = original_bar_trailing(self, selector);

	insets.top += BAR_DOWN;
	insets.bottom -= BAR_DOWN;
	insets.trailing += BAR_BATTERY_IN;
	insets.leading -= BAR_BATTERY_IN;
	return insets;
}

static double (*original_keypad_offset)(id self, SEL selector, bool portrait);

static double
keypad_offset(id self, SEL selector, bool portrait)
{
	double offset = original_keypad_offset(self, selector, portrait);

	/* another answer than the X's portrait one is not what the 41 points were worked out for */
	if (!portrait || offset < KEYPAD_OFFSET_X - 1 || offset > KEYPAD_OFFSET_X + 1) {
		return offset;
	}
	return offset - KEYPAD_UP;
}

/*
 * The Phone app's keypad and the emergency dialer. MobilePhone and InCallService each have their own
 * +[PHUIConfiguration screenSize], a table of native heights behind a dispatch_once: 2313 is not in it, so the answer stays 0,
 * which is also the 4-inch iPhone's, and the keypad sits at the top of the screen (seen, both programs, 4 November). TelephonyUI's
 * -[UIScreen screenSizeCategory] has the same hole, and with it the keys have no padding, their circles touching. The X's
 * height answers 4 in both; that one number is given here, only when the screen is 1125 x 2313 and the table found nothing.
 * PHUIConfiguration's address is the program's own (20F66), so its slide is the program's too.
 */
#define PHONE_SCREEN_SIZE_X     4UL

typedef struct {
	double x, y, width, height;
} screen_rect;

static unsigned long (*original_phone_screen_size)(id self, SEL selector);
static unsigned long (*original_screen_size_category)(id self, SEL selector);

static bool
screen_is_771_points(void)
{
	Class screen_class = objc_getClass("UIScreen");
	id screen;
	screen_rect bounds;

	if (screen_class == NULL) {
		return false;
	}
	screen = ((id (*)(id, SEL))objc_msgSend)((id)screen_class, sel_registerName("mainScreen"));
	if (screen == NULL) {
		return false;
	}
	bounds = ((screen_rect (*)(id, SEL))objc_msgSend)(screen, sel_registerName("nativeBounds"));
	return bounds.width == 1125 && bounds.height == 2313;
}

static unsigned long
phone_screen_size(id self, SEL selector)
{
	unsigned long size = original_phone_screen_size(self, selector);

	return size == 0 && screen_is_771_points() ? PHONE_SCREEN_SIZE_X : size;
}

/* -[UIScreen screenSizeCategory] (TelephonyUI): the same table again, and what the keys' padding goes by */
static unsigned long
screen_size_category(id self, SEL selector)
{
	unsigned long size = original_screen_size_category(self, selector);

	return size == 0 && screen_is_771_points() ? PHONE_SCREEN_SIZE_X : size;
}

static void
phone_layout(const char *name)
{
	uintptr_t expected = strcmp(name, "MobilePhone") == 0 ? 0x100034ac0UL : strcmp(name, "InCallService") == 0 ? 0x100038940UL : 0;
	uintptr_t program_slide = 0;
	Method method;
	IMP found;

	if (expected == 0) {
		return;
	}
	/* the program is not image 0 here: the inserted library and the shared cache's may come first */
	for (uint32_t i = 0; i < _dyld_image_count(); i++) {
		const struct mach_header *header = _dyld_get_image_header(i);

		if (header != NULL && header->filetype == MH_EXECUTE) {
			program_slide = (uintptr_t)_dyld_get_image_vmaddr_slide(i);
			break;
		}
	}
	method = class_getClassMethod(objc_getClass("PHUIConfiguration"), sel_registerName("screenSize"));
	found = method != NULL ? method_getImplementation(method) : NULL;
	if (found == NULL || (uintptr_t)found - program_slide != expected) {
		say("hakios: %s: +[PHUIConfiguration screenSize] at %#lx, expected %#lx; left alone\n", name,
		    found != NULL ? (uintptr_t)found - program_slide : 0, expected);
		return;
	}
	original_phone_screen_size = (unsigned long (*)(id, SEL))found;
	method_setImplementation(method, (IMP)phone_screen_size);
	{
		size_t length = 0;

		slide = (uintptr_t)_dyld_get_shared_cache_range(&length) - CACHE_BASE;
		original_screen_size_category = (unsigned long (*)(id, SEL))replace_method("UIScreen", "screenSizeCategory",
		    0x1b5e59d9cUL, (IMP)screen_size_category);
	}
	say("hakios: %s: the keypad's screen size: the iPhone X's on 1125 x 2313; its spacing %s\n", name,
	    original_screen_size_category != NULL ? "too" : "NOT");
}

/*
 * The Phone app's green button. With no callservicesd here, TelephonyUtilities' -[TUCallCenter dialWithRequest:...] has
 * nobody to give the call to; in MobilePhone (and InCallService) each of its dial methods is replaced: the request's
 * number (its handle's value, or its destination) is written to kern.hakios.cellular_dial and the S9's modem dials it
 * (hakios.shannon_fmt.c, cell_dial; emergency numbers refused there). SpringBoard's alert shows the call and ends it
 * (call_ui_hook). The number is never logged.
 */
static bool
dial_from_request(id request)
{
	id number = nil;
	SEL handle_sel = sel_registerName("handle"), value_sel = sel_registerName("value");
	SEL dest_sel = sel_registerName("destinationID");

	if (request == nil) {
		return false;
	}
	if (class_getInstanceMethod(object_getClass(request), handle_sel) != NULL) {
		id handle = ((id (*)(id, SEL))objc_msgSend)(request, handle_sel);

		if (handle != nil && class_getInstanceMethod(object_getClass(handle), value_sel) != NULL) {
			number = ((id (*)(id, SEL))objc_msgSend)(handle, value_sel);
		}
	}
	if (number == nil && class_getInstanceMethod(object_getClass(request), dest_sel) != NULL) {
		number = ((id (*)(id, SEL))objc_msgSend)(request, dest_sel);
	}
	if (number == nil) {
		say("hakios: phone: a dial request without a number\n");
		return false;
	}
	const char *s = ((const char *(*)(id, SEL))objc_msgSend)(number, sel_registerName("UTF8String"));

	if (s == NULL) {
		return false;
	}
	int r = sysctlbyname("kern.hakios.cellular_dial", NULL, NULL, (void *)s, strlen(s) + 1) == 0 ? 0 : errno;

	say("hakios: phone: the keypad's call given to the modem: %s (%d)\n", r == 0 ? "dialling" : r == EPERM ?
	    "an emergency number, refused" : "NOT dialled", r);
	return r == 0;
}

static id
dial_one(id self, SEL selector, id request)
{
	(void)self; (void)selector;
	(void)dial_from_request(request);
	return nil;
}

static id
dial_two(id self, SEL selector, id request, void *completion)
{
	(void)self; (void)selector;
	bool ok = dial_from_request(request);

	if (completion != NULL) {
		/* the completion's argument is the call made (or an error): nil, the call being SpringBoard's alert's */
		BLOCK_CALL(completion, void (*)(void *, id), nil);
	}
	(void)ok;
	return nil;
}

/*
 * The keypad's green button itself (MobilePhone's DialerController -callButtonPressed: / -_callButtonPressed:): with no
 * call provider, iOS never gets as far as TUCallCenter (pressed, nothing happens, seen 25.12). The number typed is read
 * from the dialer's LCD (dialerView -> lcdView -> text) and dialled here; with nothing typed, iOS's own (the last number).
 */
static IMP original_call_pressed[2];

static id
obj_get(id o, const char *sel)
{
	SEL s = sel_registerName(sel);

	if (o == nil || class_getInstanceMethod(object_getClass(o), s) == NULL) {
		return nil;
	}
	return ((id (*)(id, SEL))objc_msgSend)(o, s);
}

static bool
dial_typed(id self)
{
	id text = obj_get(obj_get(obj_get(self, "dialerView"), "lcdView"), "text");

	if (text == nil) {
		text = obj_get(obj_get(self, "lcdView"), "text");
	}
	if (text == nil || ((unsigned long (*)(id, SEL))objc_msgSend)(text, sel_registerName("length")) == 0) {
		return false;
	}
	static CFAbsoluteTime last;
	CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();

	if (now - last < 2.0) {
		return true;            /* (one press through both selectors: dialled once) */
	}
	last = now;
	const char *s = ((const char *(*)(id, SEL))objc_msgSend)(text, sel_registerName("UTF8String"));
	int r = s != NULL && sysctlbyname("kern.hakios.cellular_dial", NULL, NULL, (void *)s, strlen(s) + 1) == 0 ? 0 : errno;

	say("hakios: phone: the green button: %s (%d)\n", r == 0 ? "dialling" : r == EPERM ? "an emergency number, refused" :
	    "NOT dialled", r);
	return true;
}

static void
call_pressed_0(id self, SEL selector, id sender)
{
	if (!dial_typed(self) && original_call_pressed[0] != NULL) {
		((void (*)(id, SEL, id))original_call_pressed[0])(self, selector, sender);
	}
}

static void
call_pressed_1(id self, SEL selector, id sender)
{
	if (!dial_typed(self) && original_call_pressed[1] != NULL) {
		((void (*)(id, SEL, id))original_call_pressed[1])(self, selector, sender);
	}
}

static IMP original_update_call_button[2];

static void
call_button_enable(id self)
{
	id button = obj_get(obj_get(self, "dialerView"), "callButton");

	if (button == nil) {
		button = obj_get(self, "callButton");
	}
	if (button != nil && class_getInstanceMethod(object_getClass(button), sel_registerName("setEnabled:")) != NULL) {
		((void (*)(id, SEL, BOOL))objc_msgSend)(button, sel_registerName("setEnabled:"), YES);
	}
}

static void
update_call_button_0(id self, SEL selector, BOOL a)
{
	((void (*)(id, SEL, BOOL))original_update_call_button[0])(self, selector, a);
	call_button_enable(self);
}

static void
update_call_button_1(id self, SEL selector, BOOL a, BOOL b)
{
	((void (*)(id, SEL, BOOL, BOOL))original_update_call_button[1])(self, selector, a, b);
	call_button_enable(self);
}

static void
phone_button_hook(const char *name)
{
	static const char *const sels[2] = { "callButtonPressed:", "_callButtonPressed:" };
	Class cls = objc_getClass("DialerController");
	Method m;

	if ((m = class_getInstanceMethod(cls, sel_registerName("_updateCallButtonEnabledState:"))) != NULL) {
		original_update_call_button[0] = method_setImplementation(m, (IMP)update_call_button_0);
	}
	if ((m = class_getInstanceMethod(cls, sel_registerName("_updateCallButtonEnabledState:updateNameNow:"))) != NULL) {
		original_update_call_button[1] = method_setImplementation(m, (IMP)update_call_button_1);
	}
	say("hakios: %s: the green button kept enabled: %s\n", name, original_update_call_button[0] || original_update_call_button[1] ?
	    "yes" : "no such method");

	if (cls == Nil) {
		cls = objc_getClass("PHHandsetDialerViewController");
	}
	if (cls == Nil) {
		say("hakios: %s: no DialerController: the green button stays iOS's\n", name);
		return;
	}
	for (unsigned i = 0; i < 2; i++) {
		Method m = class_getInstanceMethod(cls, sel_registerName(sels[i]));

		if (m != NULL) {
			original_call_pressed[i] = method_setImplementation(m, i == 0 ? (IMP)call_pressed_0 : (IMP)call_pressed_1);
			say("hakios: %s: -[%s %s] goes to the S9's modem\n", name, class_getName(cls), sels[i]);
		}
	}
}

static void
phone_dial_hook(const char *name)
{
	if (strcmp(name, "MobilePhone") == 0) {
		phone_button_hook(name);
	}
	static const char *const one[] = { "dialWithRequest:", NULL };
	static const char *const two[] = { "dialWithRequest:completion:", "_dialWithRequest:completion:",
		"launchAppForDialRequest:completion:", NULL };
	Class cls = objc_getClass("TUCallCenter");
	unsigned done = 0;

	if (strcmp(name, "MobilePhone") != 0 && strcmp(name, "InCallService") != 0) {
		return;
	}
	if (cls == Nil) {
		say("hakios: %s: no TUCallCenter: the keypad's calls stay iOS's\n", name);
		return;
	}
	for (unsigned i = 0; one[i] != NULL; i++) {
		Method m = class_getInstanceMethod(cls, sel_registerName(one[i]));

		if (m != NULL) {
			method_setImplementation(m, (IMP)dial_one);
			done++;
		}
	}
	for (unsigned i = 0; two[i] != NULL; i++) {
		Method m = class_getInstanceMethod(cls, sel_registerName(two[i]));

		if (m != NULL) {
			method_setImplementation(m, (IMP)dial_two);
			done++;
		}
	}
	say("hakios: %s: %u of TUCallCenter's dial methods go to the S9's modem\n", name, done);
}

/* After `slide`, and after status_bar_provider(), which measures the framebuffer. */
static void
home_screen_layout(void)
{
	void *lookup, *root, *root_widgets;
	long *once = (long *)(SCREEN_TYPE_ONCE + slide), *value = (long *)(SCREEN_TYPE_VALUE + slide);

	if (screen_width != 1125 || screen_height != 2313 || screen_scale != 3) {
		return;
	}
	lookup = dlsym(RTLD_DEFAULT, "SBHScreenTypeForCurrentDevice");
	root = dlsym(RTLD_DEFAULT, "SBIconLocationRoot");
	root_widgets = dlsym(RTLD_DEFAULT, "SBIconLocationRootWithWidgets");
	if (lookup == NULL || (uintptr_t)lookup - slide != SCREEN_TYPE_FUNCTION || *once != 0 || *value != 0) {
		say("hakios: SpringBoard: home screen: SBHScreenTypeForCurrentDevice at %#lx, or already asked; screen type left alone\n",
		    lookup != NULL ? (uintptr_t)lookup - slide : 0);
	} else {
		*value = (long)SCREEN_TYPE_IPHONE_X;
		*once = ~0L;
	}
	if (root != NULL && root_widgets != NULL && *(id *)root != NULL && *(id *)root_widgets != NULL) {
		home_root_location = *(id *)root;
		home_root_widgets_location = *(id *)root_widgets;
		original_make_layout = (id (*)(id, SEL, id))replace_method("SBHDefaultIconListLayoutProvider",
		    "makeLayoutForIconLocation:", 0x1c4539588UL, (IMP)make_layout);
	}
	say("hakios: SpringBoard: home screen: insets %s\n",
	    original_make_layout != NULL ? "fitted to 771 points" : "NOT fitted");
	original_bar_leading = (edge_insets (*)(id, SEL))replace_method("_UIStatusBarVisualProvider_FixedSplit",
	    "leadingEdgeInsets", 0x189ab109cUL, (IMP)bar_leading);
	/* the time moved and not the battery would be worse than neither */
	if (original_bar_leading != NULL) {
		original_bar_trailing = (edge_insets (*)(id, SEL))replace_method("_UIStatusBarVisualProvider_FixedSplit",
		    "trailingEdgeInsets", 0x189ab10c4UL, (IMP)bar_trailing);
		if (original_bar_trailing == NULL) {
			Method method = class_getInstanceMethod(objc_getClass("_UIStatusBarVisualProvider_FixedSplit"),
			    sel_registerName("leadingEdgeInsets"));

			method_setImplementation(method, (IMP)original_bar_leading);
		}
	}
	say("hakios: SpringBoard: status bar insets %s\n", original_bar_trailing != NULL ? "moved in" : "left alone");
	original_keypad_offset = (double (*)(id, SEL, bool))replace_method_of_kind('+', "SBFLockScreenMetrics",
	    "pinNumberPadBaseOffsetFromTopOfScreen:", 0x18e64f118UL, (IMP)keypad_offset);
	say("hakios: SpringBoard: passcode keypad %s\n", original_keypad_offset != NULL ? "moved up 41 points" : "left alone");
}

/*
 * The card's clip held through the close gesture's end. When the finger lets go of an app being closed, SpringBoard
 * lays the switcher out for the end of the close -- the card's clipping view (_SBFActualClippingView) goes to its final
 * bounds, 414x414 of the 896 points the card is tall -- and commits that (-[SBFluidSwitcherGestureWorkspaceTransaction
 * handleTransitionRequestForGestureComplete:fromGestureManager:] flushes; else UIKit's next update cycle does); the
 * presentation modifiers that animate the clip there from the whole card are attached only after that commit
 * (BSRunLoopPerformAfterCACommit), by a later update cycle. On an iPhone the clip has modifiers already, from the finger
 * dragging the card. Here, for a close begun right after the app opened, SpringBoard's main thread is still busy with
 * the opening (150-400 ms of processor time a transition, app-open-limits) and the drag never got its modifiers: the
 * window server drew the card clipped to its upper 46% -- the "half" of the close animation, straight across under
 * Bluetooth, 2-4 frames (01.12: 2 of 18 such closes, the commits logged in SpringBoard, the frames recorded). So a
 * clip that jumps with no modifiers and no animation of its own keeps its old bounds and position on screen (an
 * animation from the old value to the old value) until its first modifier comes, 0.6 s at most.
 * Off by default until a phone has run it (9 Dec 2026): the file /private/var/tmp/hakios-clip-hold turns it on (read once
 * per SpringBoard start: touch it, then respring).
 */
#define SB_HOLD_SECONDS 0.6
static void (*sb_uiview_set_bounds)(id, SEL, CGRect);
static void (*sb_uiview_set_center)(id, SEL, CGPoint);
static void (*sb_old_add_modifier)(id, SEL, id);

static bool
sb_hold_off(void)
{
	static int off = -1;
	if (off < 0) off = access("/private/var/tmp/hakios-clip-hold", F_OK) != 0;
	return off;
}

static long
sb_modifier_count(id layer)
{
	id mods = ((id (*)(id, SEL))objc_msgSend)(layer, sel_registerName("presentationModifiers"));
	return mods != nil ? ((long (*)(id, SEL))objc_msgSend)(mods, sel_registerName("count")) : 0;
}

static bool sb_animated(id layer, const char *keyPath);

static void
sb_hold(id layer, const char *keyPath, const void *value, const char *type, size_t size)
{
	(void)size;
	/* (a hold already there is what the screen shows: layout sets the frame several times over, the later old values
	 * are the new ones -- replacing it held the clip at its final 414 points, the very "half") */
	{
		char k[48];
		snprintf(k, sizeof(k), "hakios.hold.%s", keyPath);
		if (sb_animated(layer, k)) return;
	}
	id key = ((id (*)(id, SEL, const char *))objc_msgSend)((id)objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), keyPath);
	char holdKey[48];
	snprintf(holdKey, sizeof(holdKey), "hakios.hold.%s", keyPath);
	id hk = ((id (*)(id, SEL, const char *))objc_msgSend)((id)objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), holdKey);
	id v = ((id (*)(id, SEL, const void *, const char *))objc_msgSend)((id)objc_getClass("NSValue"), sel_registerName("valueWithBytes:objCType:"), value, type);
	id a = ((id (*)(id, SEL, id))objc_msgSend)((id)objc_getClass("CABasicAnimation"), sel_registerName("animationWithKeyPath:"), key);
	((void (*)(id, SEL, id))objc_msgSend)(a, sel_registerName("setFromValue:"), v);
	((void (*)(id, SEL, id))objc_msgSend)(a, sel_registerName("setToValue:"), v);
	((void (*)(id, SEL, double))objc_msgSend)(a, sel_registerName("setDuration:"), SB_HOLD_SECONDS);
	((void (*)(id, SEL, id, id))objc_msgSend)(layer, sel_registerName("addAnimation:forKey:"), a, hk);
}

static bool
sb_animated(id layer, const char *keyPath)
{
	id key = ((id (*)(id, SEL, const char *))objc_msgSend)((id)objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), keyPath);
	return ((id (*)(id, SEL, id))objc_msgSend)(layer, sel_registerName("animationForKey:"), key) != nil;
}

static void
sb_clip_set_bounds(id self, SEL cmd, CGRect b)
{
	id layer = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("layer"));
	CGRect old = ((CGRect (*)(id, SEL))objc_msgSend)(layer, sel_registerName("bounds"));
	long nm = sb_modifier_count(layer);

	sb_uiview_set_bounds(self, cmd, b);
	if (sb_hold_off() || nm != 0 || old.size.height < 100 || fabs(b.size.height - old.size.height) < old.size.height * 0.2 ||
	    sb_animated(layer, "bounds")) {
		return;
	}
	sb_hold(layer, "bounds", &old, "{CGRect={CGPoint=dd}{CGSize=dd}}", sizeof(old));
}

static void
sb_clip_set_center(id self, SEL cmd, CGPoint c)
{
	id layer = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("layer"));
	CGPoint old = ((CGPoint (*)(id, SEL))objc_msgSend)(layer, sel_registerName("position"));
	long nm = sb_modifier_count(layer);
	bool holding = ((id (*)(id, SEL, id))objc_msgSend)(layer, sel_registerName("animationForKey:"),
	    ((id (*)(id, SEL, const char *))objc_msgSend)((id)objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), "hakios.hold.bounds")) != nil;

	sb_uiview_set_center(self, cmd, c);
	/* (with its bounds: the position that went with them) */
	if (sb_hold_off() || nm != 0 || !holding || sb_animated(layer, "position")) {
		return;
	}
	sb_hold(layer, "position", &old, "{CGPoint=dd}", sizeof(old));
}

static void (*sb_uiview_set_frame)(id, SEL, CGRect);

static void
sb_clip_set_frame(id self, SEL cmd, CGRect f)
{
	id layer = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("layer"));
	CGRect old = ((CGRect (*)(id, SEL))objc_msgSend)(layer, sel_registerName("bounds"));
	CGPoint oldp = ((CGPoint (*)(id, SEL))objc_msgSend)(layer, sel_registerName("position"));
	long nm = sb_modifier_count(layer);

	sb_uiview_set_frame(self, cmd, f);
	if (sb_hold_off() || nm != 0 || old.size.height < 100 || fabs(f.size.height - old.size.height) < old.size.height * 0.2 ||
	    sb_animated(layer, "bounds")) {
		return;
	}
	sb_hold(layer, "bounds", &old, "{CGRect={CGPoint=dd}{CGSize=dd}}", sizeof(old));
	if (!sb_animated(layer, "position")) sb_hold(layer, "position", &oldp, "{CGPoint=dd}", sizeof(oldp));
}

static void
sb_add_modifier(id self, SEL cmd, id modifier)
{
	sb_old_add_modifier(self, cmd, modifier);
	for (int k = 0; k < 2; k++) {
		id hk = ((id (*)(id, SEL, const char *))objc_msgSend)((id)objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"),
		    k == 0 ? "hakios.hold.bounds" : "hakios.hold.position");
		if (((id (*)(id, SEL, id))objc_msgSend)(self, sel_registerName("animationForKey:"), hk) != nil) {
			((void (*)(id, SEL, id))objc_msgSend)(self, sel_registerName("removeAnimationForKey:"), hk);
		}
	}
}

static void
sb_clip_hold_install(void)
{
	Class clip = objc_getClass("_SBFActualClippingView"), view = objc_getClass("UIView"), layer = objc_getClass("CALayer");
	Method b = class_getInstanceMethod(view, sel_registerName("setBounds:")), c = class_getInstanceMethod(view, sel_registerName("setCenter:"));
	Method fr = class_getInstanceMethod(view, sel_registerName("setFrame:"));
	Method m = class_getInstanceMethod(layer, sel_registerName("addPresentationModifier:"));

	if (clip == Nil || b == NULL || c == NULL || m == NULL) {
		say("hakios: SpringBoard: the card's clip hold: %s\n", clip == Nil ? "no _SBFActualClippingView" : "a method is missing");
		return;
	}
	sb_uiview_set_bounds = (void (*)(id, SEL, CGRect))method_getImplementation(b);
	sb_uiview_set_center = (void (*)(id, SEL, CGPoint))method_getImplementation(c);
	/* (the clipping view's own setBounds:/setCenter:, calling UIView's: no other view pays for it) */
	class_addMethod(clip, sel_registerName("setBounds:"), (IMP)sb_clip_set_bounds, method_getTypeEncoding(b));
	class_addMethod(clip, sel_registerName("setCenter:"), (IMP)sb_clip_set_center, method_getTypeEncoding(c));
	if (fr != NULL) {
		sb_uiview_set_frame = (void (*)(id, SEL, CGRect))method_getImplementation(fr);
		class_addMethod(clip, sel_registerName("setFrame:"), (IMP)sb_clip_set_frame, method_getTypeEncoding(fr));
	}
	sb_old_add_modifier = (void (*)(id, SEL, id))method_getImplementation(m);
	method_setImplementation(m, (IMP)sb_add_modifier);
}

/*
 * The App Library page -- what 20F66's disassembly actually says (ipsw macho disass of the
 * cache's SpringBoard.framework, December 2026). The page is the trailing custom view
 * controller of the root folder; SBHIconManager asks for it through
 * -[SBIconController libraryViewControllersForIconManager:] -> -[_libraryViewControllers],
 * which on iPhone (no floating dock) answers @[self.overlayLibraryViewController] -- or an
 * EMPTY array while that ivar is nil. The ivar is created by
 * -[_setUpLibraryViewControllerForWindowScene:], called from initWithMainDisplayWindowScene:...
 * and from setModel: behind three gates: isAppLibrarySupported (always YES here),
 * iconManager != nil, and !isModalAppLibrarySupported (true on iPhone, so the gate passes);
 * _setUp itself bails only when iconManager or iconManager.iconModel is nil, else it builds
 * an SBLibraryViewController with no further conditions. -[isAppLibraryAllowed] is consulted
 * ONLY by the present/dismiss paths (the swipe gestures), never by the page wiring -- which
 * is why forcing it to YES (aplib1, below) was necessary but not sufficient. The four
 * aplib-diag wrappers under it watch the chain live: which link fails, and in which order.
 */
static BOOL
sb_app_library_allowed(id self, SEL _cmd)
{
	return YES;
}

/*
 * aplib-diag: one-shot-ish witnesses on the App Library wiring chain, all capped so the
 * serial line stays quiet. iconManager: the first few callers reveal the instance and the
 * state around it (model, overlay VC). setModel:: teardown+rebuild of the overlay VC.
 * _setUpLibraryViewControllerForWindowScene:: the creator itself -- scene in, VC out.
 * _libraryViewControllers: what SBHIconManager actually receives, and when. Plus a late
 * survey 40 s after the constructor, for the steady-state truth.
 */
static int aplib_diag_im_calls, aplib_diag_setup_calls, aplib_diag_lvc_calls, aplib_diag_model_calls;
static id aplib_diag_self;
static id (*original_sb_icon_manager)(id, SEL);
static id (*original_sb_set_model)(id, SEL, id);
static id (*original_sb_setup_lvc)(id, SEL, id);
static id (*original_sb_library_vcs)(id, SEL);

static id
aplib_diag_icon_manager(id self, SEL _cmd)
{
	id im = original_sb_icon_manager(self, _cmd);

	if (aplib_diag_self == NULL) {
		aplib_diag_self = self;
	}
	if (aplib_diag_im_calls++ < 4) {
		id model = NULL;
		id overlay = NULL;
		id im_model = NULL;

		if (im != NULL) {
			im_model = ((id (*)(id, SEL))objc_msgSend)(im, sel_registerName("iconModel"));
		}
		model = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("model"));
		overlay = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("overlayLibraryViewController"));
		say("hakios: aplib-diag: iconManager#%d im=%p im.iconModel=%p model=%p overlayLibVC=%p\n",
		    aplib_diag_im_calls, im, im_model, model, overlay);
	}
	return im;
}

static id
aplib_diag_set_model(id self, SEL _cmd, id model)
{
	id before = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("overlayLibraryViewController"));
	int setups_before = aplib_diag_setup_calls;
	id out = original_sb_set_model(self, _cmd, model);

	if (aplib_diag_model_calls++ < 3) {
		id after = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("overlayLibraryViewController"));
		say("hakios: aplib-diag: setModel#%d model=%p overlayBefore=%p overlayAfter=%p setUpCalls+%d\n",
		    aplib_diag_model_calls, model, before, after, aplib_diag_setup_calls - setups_before);
	}
	return out;
}

static id
aplib_diag_setup_lvc(id self, SEL _cmd, id scene)
{
	int n = ++aplib_diag_setup_calls;
	id vc;

	if (n <= 5) {
		id im = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("iconManager"));
		id im_model = im == NULL ? NULL : ((id (*)(id, SEL))objc_msgSend)(im, sel_registerName("iconModel"));

		say("hakios: aplib-diag: _setUp#%d scene=%p im=%p im.iconModel=%p\n", n, scene, im, im_model);
	}
	vc = original_sb_setup_lvc(self, _cmd, scene);
	if (n <= 5) {
		say("hakios: aplib-diag: _setUp#%d -> %s %p\n", n,
		    vc == NULL ? "(nil)" : class_getName(object_getClass(vc)), vc);
	}
	return vc;
}

static id
aplib_diag_library_vcs(id self, SEL _cmd)
{
	id arr = original_sb_library_vcs(self, _cmd);

	if (aplib_diag_lvc_calls++ < 10) {
		unsigned long count = 0;
		id first = NULL;

		if (arr != NULL) {
			count = ((unsigned long (*)(id, SEL))objc_msgSend)(arr, sel_registerName("count"));
			if (count > 0) {
				first = ((id (*)(id, SEL))objc_msgSend)(arr, sel_registerName("firstObject"));
			}
		}
		say("hakios: aplib-diag: libraryViewControllers#%d count=%lu first=%s\n",
		    aplib_diag_lvc_calls, count, first == NULL ? "-" : class_getName(object_getClass(first)));
	}
	return arr;
}

/* ---- the saved finger opens the phone ------------------------------------------------------------- */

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

static void
finger_opens(void)
{
	static const char attempt[] = "_attemptUnlockWithPasscode:mesa:finishUIUnlock:";
	static const char forget[] = "_invalidateCachedPasscodeLockState";
	id manager = lock_screen_manager(), authentication;
	BOOL done;

	if (!finger_answers(manager, attempt) || !finger_answers(manager, "_userAuthController")) {
		say("hakios: finger: SBLockScreenManager is not what it was: swipe to open\n");
		return;
	}
	/* it may still have the answer "locked" of a moment ago */
	authentication = ((id (*)(id, SEL))objc_msgSend)(manager, sel_registerName("_userAuthController"));
	if (finger_answers(authentication, forget)) {
		((void (*)(id, SEL))objc_msgSend)(authentication, sel_registerName(forget));
	}
	done = ((BOOL (*)(id, SEL, id, BOOL, BOOL))objc_msgSend)(manager, sel_registerName(attempt), NULL, YES, YES);
	say("hakios: finger: the saved one: opening, answer %d\n", done);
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
				/* the kernel matched in the dark, as it may: nothing can be shown until the screen is lit again,
				   and the lock screen needs a moment more than the backlight to be there to open */
				say("hakios: finger: the saved one in the dark: the screen first\n");
				dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)800 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
					screen_wake();
					dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)800 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
						finger_opens();
					});
				});
			} else {
				dispatch_async(dispatch_get_main_queue(), ^{
					finger_opens();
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

__attribute__((constructor))
static void
hakios_springboard_init(void)
{
	const char *name = getprogname();
	size_t length = 0;
	IMP activation, snapshot_format, battery_lvl, battery_st, poster_switcher;
	int token;

	if (name == NULL) {
		return;
	}
	if (strcmp(name, "SpringBoard") != 0) {
		static char who[64];

		snprintf(who, sizeof(who), " of %s", name);
		layers_of = who;
		if ((say_fd = open("/dev/console", O_WRONLY | O_NOCTTY)) < 0) {
			say_fd = 2;
		}
		say("hakios: in %s[%d]: its layers are said on the notification com.hakios.layers\n", name, getpid());
		notify_register_dispatch("com.hakios.layers", &token, dispatch_get_main_queue(), ^(__unused int t) {
			layers();
		});
		phone_layout(name);
		phone_dial_hook(name);
		return;
	}
	caenv();
	status_bar_provider();
	display_link_rates();
	accessibility_settings();
	/*
	 * The tweaks of the package manager's prefix, if one is installed: ElleKit's loader
	 * (/var/jb/usr/lib/TweakLoader.dylib) reads /var/jb/usr/lib/TweakInject and opens the tweaks
	 * whose Filter names this process. The kernel could insert it as well (etc/inject.conf), but
	 * only one inserted library per program is reliable here, and SpringBoard's is this one; so
	 * this one opens it, the way a jailbreak's own hook does.
	 */
	load_tweaks();
	/* the status bar's cellular entry from the S9's modem (src/scion_bars.m): only if the root has it */
	if (access("/redwood/lib/libhakios.bars.dylib", F_OK) == 0 && dlopen("/redwood/lib/libhakios.bars.dylib", RTLD_NOW) == NULL) {
		say("SpringBoard: libhakios.bars.dylib not opened: %s\n", dlerror());
	}
	/*
	 * Everything the Metal driver says, it says with printf, and SpringBoard's standard output
	 * goes nowhere -- so inside this process every refusal our driver prints has been invisible.
	 * That is not a small blindness: the boot of 22 October showed SpringBoard dying in Siri's
	 * orb with MTLCreateSystemDefaultDevice() answering HakiosMetalDevice, which means our
	 * device was there and refused something, and the sentence naming what was written to a
	 * file descriptor that is closed. Pointing stdout at stderr, which IS the console here, is
	 * the whole fix and it costs nothing: the driver keeps its printf, and we get to read it.
	 */
	if (dup2(say_fd, 1) < 0) {
		say("hakios: stdout could not be pointed at the console; the driver's own lines stay lost\n");
	}
	/*
	 * And unbuffered, which is the half of this that is easy to leave out and would waste the
	 * boot it is meant to serve: stdio chose its buffering when stdout was still going nowhere,
	 * so it is fully buffered, and the process we are trying to hear from ABORTS -- the buffer
	 * would go with it, holding exactly the sentence we wanted.
	 */
	setvbuf(stdout, NULL, _IONBF, 0);
	slide = (uintptr_t)_dyld_get_shared_cache_range(&length) - CACHE_BASE;
	home_screen_layout();
	activation = replace_method("SBLockdownManager", "_setupActivationState", 0x1c4bc8dfcUL, (IMP)setup_activation_state);
	_dyld_register_func_for_add_image(image_added);         /* Siri's orb, whose framework comes late */
	original_set_setup_required_reason = (void (*)(id, SEL, long))replace_method("SBSetupManager",
	    "_setSetupRequiredReason:", 0x1c4cdd3a4UL, (IMP)set_setup_required_reason);
	snapshot_format = replace_method_of_kind('+', "XBApplicationSnapshotManifestImpl", "_outputFormatForSnapshot:",
	    0x1f1c91480UL, (IMP)snapshot_output_format);
	plain_vibrancy();
	ui_lite();
	wallpaper_cache();
	status_bar_fallback_is_split();
	wallpaper_freeze();
	original_lock_long_press = (void (*)(id, SEL, id))replace_method("SBLockHardwareButton", "longPress:", 0x1c4f6ab44UL,
	    (IMP)lock_long_press);
	poster_switcher = replace_method("SBMainDisplayPolicyAggregator", "_allowsCapabilityPosterSwitcherWithExplanation:",
	    0x1c507e0fcUL, (IMP)poster_switcher_allowed);
	original_switcher_wallpaper_overlay = (void (*)(id, SEL))replace_method("SBAppSwitcherPageView",
	    "_createOrDestroyWallpaperOverlayView", 0x1c4af7860UL, (IMP)switcher_wallpaper_overlay);
	{
		IMP app_library = replace_method("SBIconController", "isAppLibraryAllowed", 0x1c4bf0748UL,
		    (IMP)sb_app_library_allowed);
		say("hakios: app library: -[SBIconController isAppLibraryAllowed] %s\n",
		    app_library ? "forced to YES" : "NOT replaced");
		/*
		 * aplib-diag: witnesses on the page-wiring chain (see the comment above sb_app_library_allowed).
		 * replace_method returns the ORIGINAL implementation, so the wrappers can tail into it.
		 */
		original_sb_icon_manager = (id (*)(id, SEL))replace_method("SBIconController", "iconManager",
		    0x1c4c00ce0UL, (IMP)aplib_diag_icon_manager);
		original_sb_set_model = (id (*)(id, SEL, id))replace_method("SBIconController", "setModel:",
		    0x1c4bed3f4UL, (IMP)aplib_diag_set_model);
		original_sb_setup_lvc = (id (*)(id, SEL, id))replace_method("SBIconController",
		    "_setUpLibraryViewControllerForWindowScene:", 0x1c4bf08f0UL, (IMP)aplib_diag_setup_lvc);
		original_sb_library_vcs = (id (*)(id, SEL))replace_method("SBIconController", "_libraryViewControllers",
		    0x1c4bfc11cUL, (IMP)aplib_diag_library_vcs);
		say("hakios: aplib-diag: iconManager=%s setModel=%s _setUp=%s _libraryViewControllers=%s\n",
		    original_sb_icon_manager ? "on" : "off", original_sb_set_model ? "on" : "off",
		    original_sb_setup_lvc ? "on" : "off", original_sb_library_vcs ? "on" : "off");
	}
	uninstall_segv_witness_install();  /* a SIGSEGV inside SpringBoard otherwise leaves no trace */
	uninstall_hooks_install();         /* deleting the sideloaded: gates + funnels (see above) */
	/*
	 * Battery hooks on UIDevice: these are the methods every app and SpringBoard itself calls, so
	 * hooking them here in the SpringBoard process covers both the status bar and any app that
	 * reads [UIDevice currentDevice].batteryLevel. The addresses are for Darwin userland 16.5 (20F66).
	 */
	original_battery_level = (float (*)(id, SEL))replace_method("UIDevice", "batteryLevel", 0x1897021b0UL, (IMP)battery_level);
	original_battery_state = (long (*)(id, SEL))replace_method("UIDevice", "batteryState", 0x189209794UL, (IMP)battery_state);
	original_battery_view_shows_percentage = (BOOL (*)(id, SEL))replace_method("_UIBatteryView", "showsPercentage",
	    0x189a9370cUL, (IMP)battery_view_shows_percentage);
	original_battery_view_set_shows_percentage = (void (*)(id, SEL, BOOL))replace_method("_UIBatteryView", "setShowsPercentage:",
	    0x18926e150UL, (IMP)battery_view_set_shows_percentage);
	original_battery_view_should_show_bolt = (BOOL (*)(id, SEL))replace_method("_UIBatteryView", "_shouldShowBolt",
	    0x189203e28UL, (IMP)battery_view_should_show_bolt);
	original_battery_view_charge_percent = (double (*)(id, SEL))replace_method("_UIBatteryView", "chargePercent",
	    0x189a935d8UL, (IMP)battery_view_charge_percent);
	original_battery_view_set_charge_percent = (void (*)(id, SEL, double))replace_method("_UIBatteryView", "setChargePercent:",
	    0x18928d310UL, (IMP)battery_view_set_charge_percent);
	original_ring_charging_level = (double (*)(id, SEL))replace_method("CSBatteryChargingRingView", "batteryChargingLevel",
	    0x1c48c2cf4UL, (IMP)ring_charging_level);
	battery_lvl = (IMP)original_battery_level;
	battery_st  = (IMP)original_battery_state;
	sb_clip_hold_install();
	say("hakios: SpringBoard: activation %s, setup assistant %s, application snapshots %s, the side button's long press %s, "
	    "battery level %s, battery state %s, poster switcher %s\n",
	    activation ? "answered here" : "NOT replaced", original_set_setup_required_reason ? "refused" : "NOT replaced",
	    snapshot_format ? "as JPEG" : "NOT changed", original_lock_long_press ? "checked" : "NOT checked",
	    battery_lvl ? "from QG" : "NOT replaced", battery_st ? "from QG" : "NOT replaced",
	    poster_switcher ? "not offered" : "NOT withheld");
	/*
	 * Cellular, a survey first (the modem's bars come from the kernel: sysctl kern.hakios.cellular_*,
	 * drivers/modem/hakios.mpss.c): where UIKit makes the status bar's cellular entry from the raw data,
	 * and with which signature -- said in the log with the unslid address, for the hook to come.
	 */
	{
		static const char *const classes[] = { "_UIStatusBarDataCellularEntry", "_UIStatusBarData", "_UIStatusBarDataEntry" };
		const char *selector = "_cellularEntryWithData:signalStrengthEnabled:serviceEnabled:dataNetworkEnabled:serviceString:"
		    "serviceCrossfadeString:serviceBadgeString:serviceContentType:dataNetworkType:gsmSignalStrengthRaw:"
		    "gsmSignalStrengthBars:callForwardingType:lowDataModeActive:";

		for (unsigned c = 0; c < sizeof(classes) / sizeof(classes[0]); c++) {
			Class cls = objc_getClass(classes[c]);
			Method plus = cls ? class_getClassMethod(cls, sel_registerName(selector)) : NULL;
			Method minus = cls ? class_getInstanceMethod(cls, sel_registerName(selector)) : NULL;

			if (plus) {
				say("hakios: cellular: +[%s %s] at %#lx, types \"%s\"\n", classes[c], selector,
				    (uintptr_t)method_getImplementation(plus) - slide, method_getTypeEncoding(plus));
			}
			if (minus) {
				say("hakios: cellular: -[%s %s] at %#lx, types \"%s\"\n", classes[c], selector,
				    (uintptr_t)method_getImplementation(minus) - slide, method_getTypeEncoding(minus));
			}
			if (cls && !plus && !minus) {
				say("hakios: cellular: %s has no such method\n", classes[c]);
			}
		}
		say("hakios: cellular: the kernel says up=%d registered=%d bars=%d dbm=%d radio=%d\n", sysctl_int("kern.hakios.cellular_up"),
		    sysctl_int("kern.hakios.cellular_registered"), sysctl_int("kern.hakios.cellular_bars"),
		    sysctl_int("kern.hakios.cellular_dbm"), sysctl_int("kern.hakios.cellular_radio"));
	}
	cellular_hook();
	sb_fps_hooks();
	say("hakios: battery UI: shows%% %s, set-shows%% %s, bolt %s, chargePercent %s, setChargePercent %s, lockscreen ring %s\n",
	    original_battery_view_shows_percentage ? "ok" : "NO",
	    original_battery_view_set_shows_percentage ? "ok" : "NO",
	    original_battery_view_should_show_bolt ? "ok" : "NO",
	    original_battery_view_charge_percent ? "ok" : "NO",
	    original_battery_view_set_charge_percent ? "ok" : "NO",
	    original_ring_charging_level ? "ok" : "NO");
	{
		const char *delay = scion_boot_arg("sb_delay", NULL);

		if (delay != NULL) {
			usleep((useconds_t)(atof(delay) * 1e6));
		}
	}
	/*
	 * UIDevice won't call batteryLevel/batteryState unless monitoring is enabled. Flip it on once
	 * SpringBoard's run loop is running (the dispatch_after fires on the main queue, which means
	 * we are past UIApplication startup).
	 */
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 1 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
		Class uidev = objc_getClass("UIDevice");
		SEL current = sel_registerName("currentDevice");
		SEL monitoring = sel_registerName("setBatteryMonitoringEnabled:");
		id device = uidev ? ((id (*)(Class, SEL))objc_msgSend)(uidev, current) : nil;

		if (device && class_getInstanceMethod(object_getClass(device), monitoring)) {
			((void (*)(id, SEL, BOOL))objc_msgSend)(device, monitoring, YES);
		}
		watch_main_loop();
		keep_display_awake();
		control_center_fades(scion_boot_line());
		say("hakios: battery: SOC=%d%% battery=%d charger=%d charging=%d\n",
		    sysctl_int("kern.hakios.battery_soc"), sysctl_int("kern.hakios.battery_present"),
		    sysctl_int("kern.hakios.battery_charger_present"), sysctl_int("kern.hakios.battery_charging"));
		battery_post_notifications();
		finger_start();
		CFNotificationCenterAddObserver(CFNotificationCenterGetLocalCenter(), NULL, call_volume_changed,
		    CFSTR("AVSystemController_SystemVolumeDidChangeNotification"), NULL, CFNotificationSuspensionBehaviorDeliverImmediately);
	});
	notify_register_dispatch("com.hakios.unlock", &token, dispatch_get_main_queue(), ^(__unused int t) {
		unlock();
	});
	notify_register_dispatch("com.hakios.layers", &token, dispatch_get_main_queue(), ^(__unused int t) {
		layers();
	});
	notify_register_dispatch("com.hakios.switcher", &token, dispatch_get_main_queue(), ^(__unused int t) {
		switcher();
	});
	brightness_bridge(scion_boot_line());
	/*
	 * Belt-and-suspenders unlock. The user can always swipe up to open the home screen -- that
	 * works fine when the touch driver is doing its job. But if touch is still probing, has
	 * failed, or the panel is a FocalTech and the firmware upload is still chewing through
	 * ~114 KB of SPI (that takes a hot second during bring-up), the user ends up staring at a
	 * dark lock screen with nothing to swipe. So we just forcibly dismiss it after 10 seconds
	 * so Darwin always lands on the home screen even in the worst case. Harmless if touch is
	 * already working: the user just doesn't need to swipe themselves.
	 * With autounlock=0 among the kernel's arguments the lock screen stays until it is swiped away
	 * (to show the phone starting the way an iPhone does).
	 */
	if (scion_boot_arg_is("autounlock", "0")) {
		say("hakios: the lock screen stays until it is swiped away (autounlock=0)\n");
		return;
	}
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
		unlock();
	});
}
