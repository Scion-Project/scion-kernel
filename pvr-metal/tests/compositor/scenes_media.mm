/* SPDX-License-Identifier: MIT-0 */
/* Pictures that come from somebody else, colours no byte holds, and what CoreAnimation draws once and shows again. */
#import "compositor.h"

#include <math.h>

/* a decoder's picture: brightness in one plane, two colours for each two by two pixels in another. WIDE: 10 of 16 bits */
static id
video(OSType format, bool wide, int side)
{
	const int bytes = wide ? 2 : 1, row = (side * bytes + 63) & ~63, first = row * side;
	NSDictionary *what = @{
		(id)kIOSurfaceWidth : @(side),
		(id)kIOSurfaceHeight : @(side),
		(id)kIOSurfacePixelFormat : @(format),
		(id)kIOSurfaceAllocSize : @(first + row * side / 2),
		(id)kIOSurfacePlaneInfo : @[
			@{
				(id)kIOSurfacePlaneWidth : @(side),
				(id)kIOSurfacePlaneHeight : @(side),
				(id)kIOSurfacePlaneBytesPerElement : @(bytes),
				(id)kIOSurfacePlaneBytesPerRow : @(row),
				(id)kIOSurfacePlaneOffset : @0,
			},
			@{
				(id)kIOSurfacePlaneWidth : @(side / 2),
				(id)kIOSurfacePlaneHeight : @(side / 2),
				(id)kIOSurfacePlaneBytesPerElement : @(2 * bytes),
				(id)kIOSurfacePlaneBytesPerRow : @(row),
				(id)kIOSurfacePlaneOffset : @(first),
			},
		],
	};
	IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)what);
	void (^put)(int, int, int, double) = ^(int plane, int y, int part, double value) {
		char *to = (char *)IOSurfaceGetBaseAddressOfPlane(s, plane) + y * IOSurfaceGetBytesPerRowOfPlane(s, plane);

		if (wide) {
			((uint16_t *)to)[part] = (uint16_t)((int)(value * 4) << 6);
		} else {
			((uint8_t *)to)[part] = (uint8_t)value;
		}
	};

	if (s == NULL) {
		fprintf(stderr, "no surface for a video\n");
		return nil;
	}
	IOSurfaceLock(s, 0, NULL);
	for (int i = 0; i < side * side; i++) {
		int x = i % side, y = i / side;

		put(0, y, x, 16 + 219. * (((x / 16 + y / 16) & 1) != 0 ? x : side - x) / side);
		if (((x | y) & 1) == 0) {
			put(1, y / 2, x, 128 + 90 * cos(x * .03));
			put(1, y / 2, x + 1, 128 + 90 * sin(y * .04));
		}
	}
	IOSurfaceUnlock(s, 0, NULL);
	return (__bridge_transfer id)s;
}

static CompositorScene videos = ^(CALayer *root) {
	NSArray *all = @[video('420v', false, 192), video('420f', false, 128), video('x420', true, 192)];

	wallpaper(root);
	for (NSUInteger i = 0; i < all.count; i++) {
		CALayer *l = plain_box(root, CGRectMake(20 + 240. * (i & 1), 20 + 240. * (i >> 1), 230, 200 + 20. * i), nil);

		l.contents = all[i];
		l.cornerRadius = i * 15.;
		l.masksToBounds = YES;
		l.contentsGravity = i == 1 ? kCAGravityResizeAspect : kCAGravityResize;
	}
};

/* Display P3 and extended colours in backgrounds, borders, gradients and shadows */
static CompositorScene wide_colors = ^(CALayer *root) {
	const CFStringRef names[] = {kCGColorSpaceDisplayP3, kCGColorSpaceExtendedSRGB, kCGColorSpaceExtendedLinearSRGB, kCGColorSpaceITUR_2020};
	const CGFloat parts[4][4] = {{1, 0, 0, 1}, {1.1, -.2, .3, 1}, {-.05, .4, 1.3, .8}, {0, 1, .2, 1}};
	CAGradientLayer *g = [CAGradientLayer layer];
	id colors[4];

	root.backgroundColor = color(rgb(.4, .4, .4, 1));
	for (int i = 0; i < 4; i++) {
		CGColorSpaceRef space = CGColorSpaceCreateWithName(names[i]);
		CALayer *l;

		colors[i] = (__bridge_transfer id)CGColorCreate(space, parts[i]);
		CGColorSpaceRelease(space);
		l = plain_box(root, CGRectMake(20 + 122 * i, 30, 105, 180), colors[i]);
		l.cornerRadius = 10 * i;
		l.borderWidth = 7;
		l.borderColor = color(colors[(i + 3) % 4]);
		l.shadowColor = color(colors[(i + 1) & 1]);
		l.shadowOpacity = .8f;
		l.shadowRadius = 9;
	}
	g.frame = CGRectMake(20, 260, 470, 220);
	g.colors = @[colors[0], colors[1], colors[2], colors[3]];
	g.endPoint = CGPointMake(1, 1);
	[root addSublayer:g];
};

/* numbers that are the same each time come out of its seed */
static CompositorScene emitters = ^(CALayer *root) {
	NSArray *modes = @[kCAEmitterLayerUnordered, kCAEmitterLayerAdditive];

	wallpaper(root);
	for (NSUInteger i = 0; i < modes.count; i++) {
		CAEmitterLayer *e = [CAEmitterLayer layer];
		CAEmitterCell *cell = [CAEmitterCell emitterCell];

		cell.contents = chessboard(24);
		cell.birthRate = 60;
		cell.lifetime = 4;
		cell.velocity = 70;
		cell.velocityRange = 30;
		cell.emissionRange = 2 * M_PI;
		cell.spin = 2;
		cell.scale = .8;
		cell.scaleRange = .4;
		cell.alphaSpeed = -.2f;
		cell.color = color(rgb(1, .6, .3, .8));
		cell.redRange = cell.blueRange = .5f;
		e.frame = root.bounds;
		e.emitterPosition = CGPointMake(140 + 230. * i, 256);
		e.emitterCells = @[cell];
		e.renderMode = modes[i];
		e.seed = 7;
		e.beginTime = -4;
		[root addSublayer:e];
	}
};

/* drawn into a picture of its own first, at half and at twice its size, and shown from there */
static CompositorScene rasterized = ^(CALayer *root) {
	wallpaper(root);
	for (int i = 0; i < 4; i++) {
		CALayer *l = plain_box(root, CGRectMake(20 + 245 * (i & 1), 20 + 245 * (i >> 1), 220, 220), rgb(.9, .3 * i, .2, .6));

		plain_box(l, CGRectMake(30, 30, 100, 100), rgb(0, .2, 1, 1)).cornerRadius = 50;
		plain_box(l, CGRectMake(90.5, 90.25, 100, 100), rgb(1, 1, 1, .5)).borderWidth = 2;
		l.cornerRadius = 25;
		l.masksToBounds = YES;
		l.shouldRasterize = YES;
		l.rasterizationScale = (const CGFloat[]){1, .5, 2, 1}[i];
		l.opacity = i == 1 ? .7f : 1;
		if (i == 3) {
			l.affineTransform = CGAffineTransformMakeRotation(.3);
		}
	}
};

/* pictures of 565, grey, alpha only and halves: what programs still give to layers */
static CompositorScene bitmaps = ^(CALayer *root) {
	enum { SIDE = 96 };
	const struct {
		CFStringRef space;
		int bits, bytes;
		uint32_t info;
	} all[] = {
		{kCGColorSpaceSRGB, 5, 2, kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder16Little},
		{kCGColorSpaceGenericGrayGamma2_2, 8, 1, kCGImageAlphaNone},
		{NULL, 8, 1, kCGImageAlphaOnly},
		{kCGColorSpaceExtendedSRGB, 16, 8, (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapFloatComponents | kCGBitmapByteOrder16Little},
		{kCGColorSpaceDisplayP3, 8, 4, (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big},
		{kCGColorSpaceSRGB, 16, 8, (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder16Little},
	};

	wallpaper(root);
	for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		CGColorSpaceRef space = all[i].space != NULL ? CGColorSpaceCreateWithName(all[i].space) : NULL;
		CGContextRef c = CGBitmapContextCreate(NULL, SIDE, SIDE, all[i].bits, 0, space, all[i].info);
		CALayer *l = plain_box(root, CGRectMake(10 + 167 * (i % 3), 30 + 240 * (i / 3), 150, 200), nil);

		if (c == NULL) {
			fprintf(stderr, "no bitmap %zu\n", i);
			continue;
		}
		for (int k = 0; k < 36; k++) {
			CGContextSetRGBFillColor(c, k % 6 / 5., k / 36., k / 6 / 5., (k + 6) / 42.);
			CGContextFillRect(c, CGRectMake(k % 6 * 16, k / 6 * 16, 16 - k % 5, 16));
		}
		l.contents = (__bridge_transfer id)CGBitmapContextCreateImage(c);
		l.magnificationFilter = (i & 1) != 0 ? kCAFilterNearest : kCAFilterLinear;
		CGContextRelease(c);
		CGColorSpaceRelease(space);
	}
};

CompositorScenes *
compositor_media_scenes(void)
{
	return @{
		@"bitmaps" : bitmaps,
		@"emitters" : emitters,
		@"rasterized" : rasterized,
		@"videos" : videos,
		@"wide" : wide_colors,
	};
}
