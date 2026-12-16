/* SPDX-License-Identifier: MIT-0 */
/*
 * sbbright.dylib, installed as /usr/lib/b.dylib (tools/ios27/s9/build-small-libs.sh). Injected into backboardd with sweetinject. Why: on this config CoreBrightness
 * never builds an internal display module (its display discovery wants an IOService matching {IOPropertyMatch:
 * {"backlight-control": true}} that conforms to "AppleARMBacklight" -- the kernel publishes none), so
 * -[BKDisplayBrightnessController setBrightnessLevel:reason:options:] (the brightness slider) goes nowhere. This
 * library wraps the backboardd brightness entry points and writes the S6E3HA8 panel through the kernel's
 * kern.hakios.brightness sysctl (0-255, CTLFLAG_ANYBODY, sbx bit 32 in the kernel). Calls are logged to
 * /private/var/local/oslog/brightness.log (first 400 lines).
 *   panel = 12 + level * factor * 243
 * level  = BKDisplayBrightnessController setBrightnessLevel: (the slider, 0..1)
 * factor = BKDisplayBrightnessUpdateTransactionManager setDisplayBrightness:permanently: (backlight factor, SpringBoard dim)
 */
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <sys/sysctl.h>
#import <sys/time.h>
#import <stdio.h>
#import <stdarg.h>
#import <fcntl.h>
#import <unistd.h>

static float gLevel = -1.0f;   /* unknown until the slider moves or the panel value is read */
static float gFactor = 1.0f;
static int gLast = -2;
static int gLogLines;

static void blog(const char *fmt, ...)
{
	if (gLogLines > 400) return;
	gLogLines++;
	char buf[400];
	struct timeval tv; gettimeofday(&tv, NULL);
	int n = snprintf(buf, sizeof buf, "%ld.%03d ", (long)(tv.tv_sec % 100000), (int)(tv.tv_usec / 1000));
	va_list ap; va_start(ap, fmt);
	n += vsnprintf(buf + n, sizeof buf - n - 1, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof buf - 2) n = sizeof buf - 2;
	buf[n++] = '\n';
	int fd = open("/private/var/local/oslog/brightness.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
	if (fd >= 0) { write(fd, buf, n); close(fd); }
}

static float currentLevel(void)
{
	if (gLevel >= 0) return gLevel;
	int v = -1; size_t sz = sizeof v;
	if (sysctlbyname("kern.hakios.brightness", &v, &sz, NULL, 0) == 0 && v >= 0) gLevel = (v > 12 ? (v - 12) / 243.0f : 0.0f);
	else gLevel = 0.75f;
	if (gLevel > 1) gLevel = 1;
	return gLevel;
}

static void apply(const char *why)
{
	float f = gFactor < 0 ? 0 : gFactor > 1 ? 1 : gFactor;
	int v = (int)(12.5f + currentLevel() * f * 243.0f);
	if (v < 12) v = 12; if (v > 255) v = 255;
	if (v == gLast) return;
	gLast = v;
	int rc = sysctlbyname("kern.hakios.brightness", NULL, NULL, &v, sizeof v);
	blog("%s: level %.3f factor %.3f -> panel %d (sysctl rc %d)", why, currentLevel(), f, v, rc);
}

static int gTries;
static void install(void)
{
	Class bc = objc_getClass("BKDisplayBrightnessController");
	Class tm = objc_getClass("BKDisplayBrightnessUpdateTransactionManager");
	if (!bc || !tm) {
		if (++gTries < 60) dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_global_queue(0, 0), ^{ install(); });
		else blog("install: classes not found");
		return;
	}
	SEL s1 = sel_registerName("setBrightnessLevel:reason:options:");
	Method m1 = class_getInstanceMethod(bc, s1);
	if (m1) {
		IMP o = method_getImplementation(m1);
		method_setImplementation(m1, imp_implementationWithBlock(^void(id self, float level, id reason, unsigned long long opts) {
			((void (*)(id, SEL, float, id, unsigned long long))o)(self, s1, level, reason, opts);
			blog("setBrightnessLevel %.3f reason %s opts %llx", level, reason ? [[reason description] UTF8String] : "-", opts);
			if (level >= 0 && level <= 1) { gLevel = level; apply("slider"); }
		}));
	} else blog("no setBrightnessLevel:reason:options:");
	SEL s2 = sel_registerName("setDisplayBrightness:permanently:");
	Method m2 = class_getInstanceMethod(tm, s2);
	if (m2) {
		IMP o = method_getImplementation(m2);
		method_setImplementation(m2, imp_implementationWithBlock(^void(id self, float v, BOOL perm) {
			((void (*)(id, SEL, float, BOOL))o)(self, s2, v, perm);
			blog("setDisplayBrightness(factor) %.3f permanently %d", v, perm);
			if (v >= 0 && v <= 1) { gFactor = v; apply("factor"); }
		}));
	} else blog("no setDisplayBrightness:permanently:");
	/* the slider reads these for its initial position and may grey out without "level control available" */
	const char *getters[] = { "brightnessLevel", "unentitledBrightnessLevel" };
	for (int i = 0; i < 2; i++) {
		SEL s = sel_registerName(getters[i]);
		Method m = class_getInstanceMethod(bc, s);
		if (m) method_setImplementation(m, imp_implementationWithBlock(^float(id self) { return currentLevel(); }));
	}
	SEL s3 = sel_registerName("isBrightnessLevelControlAvailable");
	Method m3 = class_getInstanceMethod(bc, s3);
	if (m3) method_setImplementation(m3, imp_implementationWithBlock(^BOOL(id self) { return YES; }));
	/* diagnosis: which BrightnessSystem properties backboardd sets */
	SEL s4 = sel_registerName("setProperty:forKey:");
	Method m4 = class_getInstanceMethod(bc, s4);
	if (m4) {
		IMP o = method_getImplementation(m4);
		method_setImplementation(m4, imp_implementationWithBlock(^void(id self, id val, id key) {
			blog("setProperty %s = %s", key ? [[key description] UTF8String] : "?", val ? [[val description] UTF8String] : "nil");
			((void (*)(id, SEL, id, id))o)(self, s4, val, key);
		}));
	}
	blog("installed (controller %p, manager %p)", bc, tm);
}

__attribute__((constructor)) static void sbbright_init(void)
{
	if (strcmp(getprogname(), "backboardd") != 0) return;
	blog("sbbright loaded in backboardd pid %d", getpid());
	dispatch_async(dispatch_get_global_queue(0, 0), ^{ install(); });
}
