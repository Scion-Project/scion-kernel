/* SPDX-License-Identifier: MIT-0 */
/*
 * pvr-compositor apple|ours SCENE PICTURE: a scene of layers through CoreAnimation's own renderer, with this Mac's GPU or with the
 * Pixel 10's Metal: the front end, the driver and the compiler as they are on the phone, over a simulated GPU. PICTURE has
 * COMPOSITOR_SIDE rows of as many pixels, blue first. Without anything: the names of the scenes. In the environment:
 *   COMPOSITOR_FAMILY=N   the Mac's GPU is of Apple's family N at most (see compositor_pose)
 *   COMPOSITOR_CACHE=DIR  where our shaders are kept, for the next run
 *   COMPOSITOR_TRACE=1    what is asked of the device and which pipelines are made; 2: the draws too
 *   COMPOSITOR_FRAMES=N   so many frames (4). In the first ones CoreAnimation makes do with other pipelines while its own are made
 */
#import "compositor.h"
#import "NativeBridgeMetalFrontend.h"

#include <unistd.h>

static void
missing(const char *what, const char *selector)
{
	fprintf(stderr, "MISSING %s %s\n", what, selector);
}

static long
number(const char *name, long otherwise)
{
	const char *text = getenv(name);

	return text != NULL ? atol(text) : otherwise;
}

static id<MTLDevice>
open_device(bool ours)
{
	id<MTLDevice> device = ours ? (id<MTLDevice>)native_bridge_metal_open("", getenv("COMPOSITOR_CACHE"), 1, missing)
	                            : MTLCreateSystemDefaultDevice();

	if (device != nil && !ours && number("COMPOSITOR_FAMILY", 0) != 0) {
		compositor_pose(device, number("COMPOSITOR_FAMILY", 0));
	}
	if (device != nil && number("COMPOSITOR_TRACE", 0) != 0) {
		compositor_trace(device, (int)number("COMPOSITOR_TRACE", 0));
	}
	return device;
}

static void
frames(CARenderer *renderer, CALayer *root, id<MTLCommandQueue> queue, long count, bool ours)
{
	for (long i = 0; i < count; i++) {
		@autoreleasepool {
			id<MTLCommandBuffer> last;

			[CATransaction begin];
			[root setNeedsDisplay];
			[CATransaction commit];
			[CATransaction flush];
			[renderer beginFrameAtTime:1 + i * .001 timeStamp:NULL];
			[renderer addUpdateRect:renderer.bounds];
			[renderer render];
			[renderer endFrame];
			last = [queue commandBuffer];
			[last commit];
			[last waitUntilCompleted];
		}
		if (i + 1 < count) { /* for the pipelines that are made on the side */
			usleep(ours ? 1500000 : 100000);
		}
	}
}

static NSData *
draw(id<MTLDevice> device, CompositorScene scene, bool ours)
{
	MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:COMPOSITOR_SIDE
	                                                                            height:COMPOSITOR_SIDE mipmapped:NO];
	NSMutableData *picture = [NSMutableData dataWithLength:COMPOSITOR_SIDE * COMPOSITOR_SIDE * 4];
	id<MTLCommandQueue> queue = [device newCommandQueue];
	CALayer *root = [CALayer layer];
	CARenderer *renderer;
	id<MTLTexture> target;

	t.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	t.storageMode = MTLStorageModeShared;
	target = [device newTextureWithDescriptor:t];
	renderer = [CARenderer rendererWithMTLTexture:target options:@{kCARendererMetalCommandQueue : queue}];
	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	root.anchorPoint = CGPointZero;
	root.bounds = CGRectMake(0, 0, COMPOSITOR_SIDE, COMPOSITOR_SIDE);
	root.backgroundColor = color(rgb(0, 0, 0, 1));
	scene(root);
	renderer.layer = root;
	renderer.bounds = root.bounds;
	[CATransaction commit];
	frames(renderer, root, queue, number("COMPOSITOR_FRAMES", 4), ours);
	[target getBytes:picture.mutableBytes bytesPerRow:COMPOSITOR_SIDE * 4 fromRegion:MTLRegionMake2D(0, 0, COMPOSITOR_SIDE, COMPOSITOR_SIDE)
	     mipmapLevel:0];
	return picture;
}

int
main(int argc, char **argv)
{
	@autoreleasepool {
		NSMutableDictionary<NSString *, CompositorScene> *all = [compositor_plain_scenes() mutableCopy];
		bool ours = argc == 4 && strcmp(argv[1], "ours") == 0, written;
		char status[2048] = "";
		id<MTLDevice> device;

		[all addEntriesFromDictionary:compositor_filter_scenes()];
		[all addEntriesFromDictionary:compositor_glass_scenes()];
		if (argc == 1) {
			puts([[all.allKeys sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@"\n"].UTF8String);
			return 0;
		}
		if (argc != 4 || all[@(argv[2])] == nil || (!ours && strcmp(argv[1], "apple") != 0)) {
			fprintf(stderr, "usage: pvr-compositor apple|ours SCENE PICTURE\n");
			return 2;
		}
		device = open_device(ours);
		if (device == nil) {
			fprintf(stderr, "no device\n");
			return 1;
		}
		written = [draw(device, all[@(argv[2])], ours) writeToFile:@(argv[3]) atomically:NO];
		if (ours) {
			native_bridge_metal_status(status, sizeof(status));
			fprintf(stderr, "STATUS %s\n", status);
		}
		fflush(stderr);
		_exit(written ? 0 : 1); /* the driver's threads need not end */
	}
}
