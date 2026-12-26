/*
 * hakios-ci-cpu.dylib: Core Image on the processor, for the programs that have no OpenGL ES of ours.
 *
 * With no Metal device Core Image renders through OpenGL ES, and takes the context's function table
 * from -[EAGLContext getMacroContextPrivate]. Only the window server has the port's OpenGL ES
 * (src/eagl.c); everywhere else that answers nil, Core Image does not look, and its first state call
 * (glDisable(GL_DEPTH_TEST)) jumps to address 0. Settings did, drawing an icon through MobileIcons on
 * the page of an application's notifications (26.12, systrace: pc 0, lr CoreImage+0x19c58c).
 *
 * Every context made here is asked for the software renderer instead. A tweak for the port's own
 * loader (src/inject_tweaks.c): /var/jb/usr/lib/TweakInject/hakios-ci-cpu.dylib with a .plist whose
 * Filter names the programs.
 *
 * Built and installed by hand on the running phone (26.12), not by build.sh:
 *   xnu-clang -arch arm64 -isysroot $SDK -O1 -fobjc-arc -dynamiclib -framework Foundation -framework CoreImage \
 *       -install_name /var/jb/usr/lib/TweakInject/hakios-ci-cpu.dylib -o hakios-ci-cpu.dylib tweak_ci_cpu.m
 *   ldid -S hakios-ci-cpu.dylib
 * with hakios-ci-cpu.plist = {Filter = {Executables = (Preferences);};} beside it, both put into
 * /private/var/jb/usr/lib/TweakInject (pushed over the console in a tar and unpacked there).
 */
#import <CoreImage/CoreImage.h>
#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>

/*
 * There is no renderer on the processor any more (16.5's -[CIContext initWithOptions:] turns
 * software_renderer into priority_request_low): a context is Metal's or OpenGL ES's. Asked for Metal
 * alone (kCIContextUseMetalRenderer YES) with no Metal device, it is no context at all -- nil, which
 * the callers live with (an icon not drawn) -- instead of the OpenGL ES one that jumps to 0.
 */
static NSDictionary *
with_software(NSDictionary *options)
{
	NSMutableDictionary *o = options != nil ? [options mutableCopy] : [NSMutableDictionary dictionary];

	o[@"kCIContextUseMetalRenderer"] = @YES;        /* (private: the key is its own name) */
	return o;
}

static IMP old_init_options, old_context_options;

static id
my_init_options(id self, SEL sel, NSDictionary *options)
{
	return ((id (*)(id, SEL, NSDictionary *))old_init_options)(self, sel, with_software(options));
}

static id
my_context_options(id self, SEL sel, NSDictionary *options)
{
	return ((id (*)(id, SEL, NSDictionary *))old_context_options)(self, sel, with_software(options));
}

/* a context asked for on an OpenGL ES context of its own: the same on the processor */
static id
my_context_eagl(id self, SEL sel, id eagl)
{
	return ((id (*)(id, SEL, NSDictionary *))old_context_options)(self, @selector(contextWithOptions:),
	    with_software(nil));
}

static id
my_context_eagl_options(id self, SEL sel, id eagl, NSDictionary *options)
{
	return ((id (*)(id, SEL, NSDictionary *))old_context_options)(self, @selector(contextWithOptions:),
	    with_software(options));
}

static void
replace(Class c, SEL sel, IMP ours, IMP *old)
{
	Method m = class_getInstanceMethod(c, sel);

	if (m == NULL) {
		return;
	}
	if (old != NULL) {
		*old = method_getImplementation(m);
	}
	method_setImplementation(m, ours);
}

__attribute__((constructor)) static void
start(void)
{
	Class ci = objc_getClass("CIContext");

	if (ci == Nil) {
		return;
	}
	Class meta = object_getClass((id)ci);

	replace(ci, @selector(initWithOptions:), (IMP)my_init_options, &old_init_options);
	replace(meta, @selector(contextWithOptions:), (IMP)my_context_options, &old_context_options);
	if (old_context_options != NULL) {
		replace(meta, @selector(contextWithEAGLContext:), (IMP)my_context_eagl, NULL);
		replace(meta, @selector(contextWithEAGLContext:options:), (IMP)my_context_eagl_options, NULL);
	}
	NSLog(@"hakios-ci-cpu: Core Image in %@ renders on the processor", NSProcessInfo.processInfo.processName);
}
