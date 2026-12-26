/* SPDX-License-Identifier: MIT-0 */
/* The device CoreAnimation is given: what the Mac's own says about itself, and what is asked of either. */
#import "compositor.h"

#import <objc/runtime.h>

#include <string.h>

/*
 * CoreAnimation draws in another way for each family of Apple's GPUs: from family 4 on it lets shaders write to a tile and blends in
 * them. The Pixel's driver is family 3 at most. For a picture of the same way the Mac's GPU has to say the same, and no to what only
 * later families have. What family 3 does have it must go on saying yes to (programmable blending, targets without memory): a Mac
 * that denied these too blended in another way, and thousands of pixels looked like a fault of the driver.
 */
void
compositor_pose(id<MTLDevice> device, long family)
{
	Class k = object_getClass(device);
	SEL ask = @selector(supportsFamily:);
	BOOL (*was)(id, SEL, NSInteger) = (BOOL(*)(id, SEL, NSInteger))class_getMethodImplementation(k, ask);
	NSArray *later = @[@"supportsTileShaders", @"supportsImageBlocks", @"supportsExtendedXR10Formats", @"supportsSRGBwrites",
	                   @"supportsLosslessCompression", @"supportsLossyCompression"];

	class_replaceMethod(k, ask, imp_implementationWithBlock(^BOOL(id me, NSInteger asked) {
		bool apple = asked > 1000 && asked < 2000, metal = asked > 5000;

		return (!apple || asked <= 1000 + family) && !metal && was(me, ask, asked);
	}), "B@:q");
	for (NSString *name in later) {
		SEL s = NSSelectorFromString(name);

		if ([device respondsToSelector:s]) {
			class_replaceMethod(k, s, imp_implementationWithBlock(^BOOL(id me) {
				(void)me;
				return NO;
			}), "B@:");
		}
	}
}

/* The methods an object of K answers with, its own and those of what K comes from */
static void
each_method(Class k, void (^one)(SEL, Method))
{
	for (Class c = k; c != Nil; c = class_getSuperclass(c)) {
		unsigned count;
		Method *all = class_copyMethodList(c, &count);

		for (unsigned i = 0; i < count; i++) {
			if (class_getMethodImplementation(k, method_getName(all[i])) == method_getImplementation(all[i])) {
				one(method_getName(all[i]), all[i]);
			}
		}
		free(all);
	}
}

static bool
starts(const char *name, const char *with)
{
	return strncmp(name, with, strlen(with)) == 0;
}

static const char *
name_of(id descriptor, NSString *key)
{
	@try {
		return [[[descriptor valueForKey:key] name] UTF8String] ?: "none";
	} @catch (NSException *) {
		return "?";
	}
}

static void
trace_families(Class k)
{
	SEL ask = @selector(supportsFamily:);
	BOOL (*was)(id, SEL, NSInteger) = (BOOL(*)(id, SEL, NSInteger))class_getMethodImplementation(k, ask);

	class_replaceMethod(k, ask, imp_implementationWithBlock(^BOOL(id me, NSInteger asked) {
		BOOL yes = was(me, ask, asked);

		fprintf(stderr, "FAMILY %ld: %s\n", (long)asked, yes ? "yes" : "no");
		return yes;
	}), "B@:q");
}

static void
trace_surfaces(Class k)
{
	typedef id (*Make)(id, SEL, id, IOSurfaceRef, NSUInteger) NS_RETURNS_RETAINED;
	SEL make = @selector(newTextureWithDescriptor:iosurface:plane:);
	Make was = (Make)class_getMethodImplementation(k, make);

	class_replaceMethod(k, make, imp_implementationWithBlock(^id(id me, MTLTextureDescriptor *d, IOSurfaceRef s, NSUInteger plane)
	                                                                 NS_RETURNS_RETAINED {
		id made = was(me, make, d, s, plane);

		fprintf(stderr, "SURFACE %08x plane %lu as format %lu: %s\n", (unsigned)IOSurfaceGetPixelFormat(s), (unsigned long)plane,
		        (unsigned long)d.pixelFormat, made != nil ? "made" : "NOT MADE");
		return made;
	}), "@@:@^{__IOSurface=}Q");
}

static void
trace_attachment(MTLRenderPipelineColorAttachmentDescriptor *a)
{
	fprintf(stderr, ", format %lu", (unsigned long)a.pixelFormat);
	if (a.blendingEnabled) {
		fprintf(stderr, ", colour %lu: %lu and %lu, alpha %lu: %lu and %lu", (unsigned long)a.rgbBlendOperation,
		        (unsigned long)a.sourceRGBBlendFactor, (unsigned long)a.destinationRGBBlendFactor, (unsigned long)a.alphaBlendOperation,
		        (unsigned long)a.sourceAlphaBlendFactor, (unsigned long)a.destinationAlphaBlendFactor);
	}
	fprintf(stderr, "\n");
}

static void
trace_pipelines(Class k)
{
	typedef void *(*Make)(id, SEL, id, void *, void *, void *, void *, void *);

	each_method(k, ^(SEL s, Method m) {
		const char *name = sel_getName(s);
		Make was = (Make)method_getImplementation(m);
		bool render = starts(name, "newRenderPipelineStateWithDescriptor");
		bool function = starts(name, "newComputePipelineStateWithFunction");

		if (!render && !starts(name, "newComputePipelineStateWith")) {
			return;
		}
		class_replaceMethod(k, s, imp_implementationWithBlock(^void *(id me, id from, void *a, void *b, void *c, void *d, void *e) {
			if (render) {
				fprintf(stderr, "PIPELINE %s = %s + %s", [[from valueForKey:@"label"] UTF8String] ?: "", name_of(from, @"vertexFunction"),
				        name_of(from, @"fragmentFunction"));
				trace_attachment(((MTLRenderPipelineDescriptor *)from).colorAttachments[0]);
			} else {
				fprintf(stderr, "PIPELINE %s\n", function ? [[from name] UTF8String] : name_of(from, @"computeFunction"));
			}
			return was(me, s, from, a, b, c, d, e);
		}), method_getTypeEncoding(m));
	});
}

/* The encoder's class is not known before there is one, so a pass that draws nothing is made for it. */
static Class
encoder_class(id<MTLDevice> device)
{
	MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:16 height:16 mipmapped:NO];
	MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor new];
	id<MTLRenderCommandEncoder> encoder;
	id<MTLCommandBuffer> buffer;

	t.usage = MTLTextureUsageRenderTarget;
	pass.colorAttachments[0].texture = [device newTextureWithDescriptor:t];
	buffer = [[device newCommandQueue] commandBuffer];
	encoder = [buffer renderCommandEncoderWithDescriptor:pass];
	[encoder endEncoding];
	[buffer commit];
	return object_getClass(encoder);
}

/* Every call is taken as the one with the most arguments, and all of them go on as they came. */
static void
trace_draws(Class k)
{
	typedef void (*Call)(id, SEL, void *, void *, void *, void *, void *, void *, void *, void *, void *);

	each_method(k, ^(SEL s, Method m) {
		const char *name = sel_getName(s);
		Call was = (Call)method_getImplementation(m);
		bool draw = starts(name, "draw"), pipeline = strcmp(name, "setRenderPipelineState:") == 0;
		bool scissor = strcmp(name, "setScissorRect:") == 0, texture = strcmp(name, "setFragmentTexture:atIndex:") == 0;

		if (!draw && !pipeline && !scissor && !texture) {
			return;
		}
		class_replaceMethod(k, s, imp_implementationWithBlock(^(id me, void *a, void *b, void *c, void *d, void *e, void *f, void *g, void *h,
		                                                        void *i) {
			if (scissor) { /* a structure of this size is given by its address */
				const MTLScissorRect *r = (const MTLScissorRect *)a;

				fprintf(stderr, "SCISSOR %lu %lu, %lu x %lu\n", r->x, r->y, r->width, r->height);
			} else if (pipeline) {
				fprintf(stderr, "WITH %s\n", [[(__bridge id<MTLRenderPipelineState>)a label] UTF8String] ?: "a pipeline without a label");
			} else if (texture) {
				id<MTLTexture> t = (__bridge id<MTLTexture>)a;

				fprintf(stderr, "TEXTURE %ld: %lu x %lu, format %lu\n", (long)b, t.width, t.height, (unsigned long)t.pixelFormat);
			} else {
				fprintf(stderr, "DRAW %s %ld %ld %ld\n", name, (long)a, (long)b, (long)c);
			}
			was(me, s, a, b, c, d, e, f, g, h, i);
		}), method_getTypeEncoding(m));
	});
}

void
compositor_trace(id<MTLDevice> device, int how)
{
	Class k = object_getClass(device);

	trace_families(k);
	trace_surfaces(k);
	trace_pipelines(k);
	if (how > 1) {
		trace_draws(encoder_class(device));
	}
}
