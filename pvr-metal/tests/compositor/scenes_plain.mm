/* SPDX-License-Identifier: MIT-0 */
/* What any program can ask of a layer. */
#import "compositor.h"

#include <math.h>

static CompositorScene colors = ^(CALayer *root) {
	CALayer *l;

	plain_box(root, CGRectMake(20, 20, 200, 200), rgb(1, 0, 0, 1));
	l = plain_box(root, CGRectMake(120, 120, 250, 250), rgb(0, .5, 1, .6));
	l.cornerRadius = 40;
	l.borderWidth = 8;
	l.borderColor = color(rgb(1, 1, 0, 1));
	l = plain_box(root, CGRectMake(300, 30, 150, 150), rgb(.2, .8, .3, 1));
	l.opacity = .5;
	l.cornerRadius = 75;
};

static CompositorScene continuous = ^(CALayer *root) {
	CALayer *l, *inside;

	wallpaper(root);
	l = plain_box(root, CGRectMake(60, 60, 300, 200), rgb(1, 1, 1, .7));
	l.cornerRadius = 60;
	l.cornerCurve = kCACornerCurveContinuous;
	l.masksToBounds = YES;
	inside = plain_box(l, CGRectMake(-20, -20, 200, 150), rgb(.8, .1, .4, 1));
	inside.cornerRadius = 30;
	l = plain_box(root, CGRectMake(200, 300, 200, 150), rgb(0, 0, 0, .5));
	l.cornerRadius = 50;
	l.maskedCorners = kCALayerMinXMinYCorner | kCALayerMaxXMaxYCorner;
	l.borderWidth = 3;
	l.borderColor = color(rgb(1, 1, 1, 1));
};

static CompositorScene gradients = ^(CALayer *root) {
	NSArray *types = @[kCAGradientLayerAxial, kCAGradientLayerRadial, kCAGradientLayerConic];

	for (NSUInteger i = 0; i < types.count; i++) {
		CAGradientLayer *g = [CAGradientLayer layer];

		g.type = types[i];
		g.frame = CGRectMake(10 + i * 165., 40, 155, 400);
		g.colors = @[rgb(1, 0, 0, 1), rgb(0, 1, 0, .5), rgb(0, 0, 1, 1), rgb(1, 1, 1, 1)];
		g.locations = @[@0, @.3, @.7, @1];
		g.startPoint = i == 0 ? CGPointZero : CGPointMake(.5, .5);
		g.endPoint = CGPointMake(1, 1);
		[root addSublayer:g];
	}
};

static CompositorScene shadows = ^(CALayer *root) {
	CGPathRef path = CGPathCreateWithRoundedRect(CGRectMake(-10, -10, 180, 180), 50, 50, NULL);
	CALayer *l;

	root.backgroundColor = color(rgb(.9, .9, .95, 1));
	l = plain_box(root, CGRectMake(60, 60, 150, 150), rgb(1, 1, 1, 1));
	l.cornerRadius = 30;
	l.shadowOpacity = .7f;
	l.shadowRadius = 20;
	l.shadowOffset = CGSizeMake(10, -10);
	l = plain_box(root, CGRectMake(280, 250, 160, 160), rgb(.2, .4, .9, 1));
	l.shadowOpacity = 1;
	l.shadowRadius = 8;
	l.shadowColor = color(rgb(1, 0, 0, 1));
	l.shadowPath = path;
	CGPathRelease(path);
};

/* larger than it is, smaller than it is, and stretched in the middle only */
static CompositorScene images = ^(CALayer *root) {
	CALayer *l;

	wallpaper(root);
	l = plain_box(root, CGRectMake(20, 20, 200, 200), nil);
	l.contents = chessboard(64);
	l.magnificationFilter = kCAFilterNearest;
	l = plain_box(root, CGRectMake(250, 20, 100, 100), nil);
	l.contents = chessboard(400);
	l.minificationFilter = kCAFilterTrilinear;
	l = plain_box(root, CGRectMake(60, 260, 380, 200), nil);
	l.contents = chessboard(64);
	l.contentsCenter = CGRectMake(.4, .4, .2, .2);
	l.cornerRadius = 20;
	l.masksToBounds = YES;
};

static CompositorScene text = ^(CALayer *root) {
	NSArray *lines = @[@"Settings", @"Metal on a phone", @"The quick brown fox"];

	root.backgroundColor = color(rgb(1, 1, 1, 1));
	for (NSUInteger i = 0; i < lines.count; i++) {
		CATextLayer *t = [CATextLayer layer];

		t.string = lines[i];
		t.fontSize = 20 + i * 14.;
		t.foregroundColor = color(rgb(i * .4, .1, .3, 1));
		t.frame = CGRectMake(20, 400 - i * 120., 480, 80);
		t.contentsScale = 2;
		[root addSublayer:t];
	}
};

/* a mask, and layers that are faded as one */
static CompositorScene mask = ^(CALayer *root) {
	CAGradientLayer *m = [CAGradientLayer layer];
	CALayer *l;

	wallpaper(root);
	l = plain_box(root, CGRectMake(50, 50, 400, 400), rgb(1, .5, 0, 1));
	plain_box(l, CGRectMake(50, 50, 200, 300), rgb(0, 0, 1, 1));
	m.frame = l.bounds;
	m.colors = @[rgb(0, 0, 0, 0), rgb(0, 0, 0, 1)];
	l.mask = m;
	l = plain_box(root, CGRectMake(100, 10, 300, 60), rgb(0, 0, 0, 1));
	plain_box(l, CGRectMake(20, 10, 100, 40), rgb(1, 1, 1, 1));
	l.opacity = .5;
	l.allowsGroupOpacity = YES;
};

static CompositorScene nested = ^(CALayer *root) {
	CALayer *in = root;

	wallpaper(root);
	for (int i = 0; i < 6; i++) {
		CGRect frame = i == 0 ? CGRectMake(20, 20, 470, 470) : CGRectMake(24, 20, in.bounds.size.width - 60, in.bounds.size.height - 44);

		in = plain_box(in, frame, rgb(i & 1 ? 1 : .1, .2 * i, i & 2 ? .9 : .2, .7));
		in.cornerRadius = 40 - i * 5;
		in.masksToBounds = YES;
		in.opacity = .85f;
		in.allowsGroupOpacity = YES;
		in.borderWidth = 3;
		in.borderColor = color(rgb(1, 1, 1, .6));
		in.transform = CATransform3DMakeRotation(.06 * i, 0, 0, 1);
	}
};

static CompositorScene turned = ^(CALayer *root) {
	CATransform3D far = CATransform3DIdentity;
	CALayer *l;

	wallpaper(root);
	l = plain_box(root, CGRectMake(100, 100, 300, 300), rgb(1, 1, 1, 1));
	l.contents = chessboard(128);
	l.edgeAntialiasingMask = 15;
	far.m34 = -1 / 600.;
	l.transform = CATransform3DRotate(CATransform3DRotate(far, .9, 0, 1, 0), .4, 0, 0, 1);
};

/* five that go through each other, so CoreAnimation sorts and cuts them */
static CompositorScene tilted = ^(CALayer *root) {
	CATransformLayer *space = [CATransformLayer layer];
	CATransform3D far = CATransform3DIdentity;

	root.backgroundColor = color(rgb(.15, .2, .3, 1));
	space.frame = root.bounds;
	[root addSublayer:space];
	far.m34 = -1 / 500.;
	for (int i = 0; i < 5; i++) {
		CALayer *l = plain_box(space, CGRectMake(96, 96, 320, 320), rgb(1, 1, 1, 1));

		l.contents = chessboard(128);
		l.cornerRadius = 30;
		l.masksToBounds = YES;
		l.edgeAntialiasingMask = 15;
		l.allowsEdgeAntialiasing = YES;
		l.transform = CATransform3DTranslate(CATransform3DRotate(far, .5 + .25 * i, .3, 1, 0), 0, 0, 60 * i - 120);
	}
};

static CompositorScene shapes = ^(CALayer *root) {
	CAShapeLayer *s = [CAShapeLayer layer];
	CGMutablePathRef star = CGPathCreateMutable();

	root.backgroundColor = color(rgb(.1, .1, .2, 1));
	for (int i = 0; i < 5; i++) {
		double x = 256 + 200 * sin(i * 4 * M_PI / 5), y = 256 + 200 * cos(i * 4 * M_PI / 5);

		if (i == 0) {
			CGPathMoveToPoint(star, NULL, x, y);
		} else {
			CGPathAddLineToPoint(star, NULL, x, y);
		}
	}
	CGPathCloseSubpath(star);
	s.path = star;
	s.fillColor = color(rgb(1, .8, 0, .7));
	s.fillRule = kCAFillRuleEvenOdd;
	s.strokeColor = color(rgb(1, 1, 1, 1));
	s.lineWidth = 9;
	s.lineJoin = kCALineJoinRound;
	[root addSublayer:s];
	CGPathRelease(star);
};

static CompositorScene replicas = ^(CALayer *root) {
	CAReplicatorLayer *r = [CAReplicatorLayer layer];

	r.frame = root.bounds;
	r.instanceCount = 12;
	r.instanceTransform = CATransform3DMakeRotation(M_PI / 6, 0, 0, 1);
	r.instanceColor = color(rgb(1, 1, 1, 1));
	r.instanceAlphaOffset = -.07f;
	r.instanceBlueOffset = -.08f;
	[root addSublayer:r];
	plain_box(r, CGRectMake(240, 30, 40, 120), rgb(1, 1, 1, 1)).cornerRadius = 20;
};

/* memory that is shared with somebody else, as the picture of another program's window or a video's is: 200 x 200 pixels */
static id
surface(OSType format, int bytes, CFStringRef space, void (^pixel)(void *at, double x, double y))
{
	enum { SIDE = 200 };
	NSDictionary *what = @{
		(id)kIOSurfaceWidth : @(SIDE),
		(id)kIOSurfaceHeight : @(SIDE),
		(id)kIOSurfaceBytesPerElement : @(bytes),
		(id)kIOSurfaceBytesPerRow : @((SIDE * bytes + 63) & ~63),
		(id)kIOSurfacePixelFormat : @(format),
	};
	IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)what);
	CGColorSpaceRef c = CGColorSpaceCreateWithName(space);
	CFPropertyListRef named = CGColorSpaceCopyPropertyList(c);

	IOSurfaceLock(s, 0, NULL);
	for (int i = 0; i < SIDE * SIDE; i++) {
		int x = i % SIDE, y = i / SIDE;

		pixel((char *)IOSurfaceGetBaseAddress(s) + y * IOSurfaceGetBytesPerRow(s) + x * bytes, x / (SIDE - 1.), y / (SIDE - 1.));
	}
	IOSurfaceUnlock(s, 0, NULL);
	IOSurfaceSetValue(s, CFSTR("IOSurfaceColorSpace"), named);
	CFRelease(named);
	CGColorSpaceRelease(c);
	return (__bridge_transfer id)s;
}

/* sRGB and Display P3 with 8 bits, Display P3 with 10, and halves that go below nothing and above white */
static CompositorScene surfaces = ^(CALayer *root) {
	NSArray *all = @[
		surface('BGRA', 4, kCGColorSpaceSRGB, ^(void *at, double x, double y) {
			*(uint32_t *)at = 0xff000000 | 90 << 16 | (uint32_t)(255 * y) << 8 | (uint32_t)(255 * x);
		}),
		surface('BGRA', 4, kCGColorSpaceDisplayP3, ^(void *at, double x, double y) {
			*(uint32_t *)at = 0xff000000 | (uint32_t)(255 * x) << 16 | (uint32_t)(255 * y) << 8 | 20;
		}),
		surface('l10r', 4, kCGColorSpaceDisplayP3, ^(void *at, double x, double y) {
			*(uint32_t *)at = 3u << 30 | (uint32_t)(1023 * x) << 20 | (uint32_t)(1023 * y) << 10 | 200;
		}),
		surface('RGhA', 8, kCGColorSpaceExtendedLinearDisplayP3, ^(void *at, double x, double y) {
			const __fp16 parts[] = {(__fp16)(1.2 * x), (__fp16)(y - .1), (__fp16).3, 1};

			memcpy(at, parts, sizeof(parts));
		}),
	];

	wallpaper(root);
	for (NSUInteger i = 0; i < all.count; i++) {
		CALayer *l = plain_box(root, CGRectMake(30 + 240. * (i & 1), 30 + 240. * (i >> 1), 200 + i * 3., 200), nil);

		l.contents = all[i];
		l.cornerRadius = i * 12.;
		l.masksToBounds = YES;
		l.opacity = 1 - .1f * i;
	}
};

CompositorScenes *
compositor_plain_scenes(void)
{
	return @{
		@"colors" : colors,
		@"continuous" : continuous,
		@"gradients" : gradients,
		@"images" : images,
		@"mask" : mask,
		@"nested" : nested,
		@"replicas" : replicas,
		@"shadows" : shadows,
		@"shapes" : shapes,
		@"surfaces" : surfaces,
		@"text" : text,
		@"tilted" : tilted,
		@"turned" : turned,
	};
}
