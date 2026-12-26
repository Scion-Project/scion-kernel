/* SPDX-License-Identifier: MIT-0 */
/* What the scenes are made of. The classes and filters that no header has are called by name: they are CoreAnimation's, on this Mac. */
#import "compositor.h"

#import <objc/message.h>

id
rgb(CGFloat r, CGFloat g, CGFloat b, CGFloat a)
{
	const CGFloat parts[] = {r, g, b, a};
	CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	id made = (__bridge_transfer id)CGColorCreate(space, parts);

	CGColorSpaceRelease(space);
	return made;
}

CALayer *
plain_box(CALayer *in, CGRect frame, id background)
{
	CALayer *l = [CALayer layer];

	l.frame = frame;
	l.backgroundColor = color(background);
	[in addSublayer:l];
	return l;
}

id
chessboard(int side)
{
	CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	CGContextRef c = CGBitmapContextCreate(NULL, side, side, 8, 0, space,
	                                       (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
	id made;

	for (int i = 0; i < 64; i++) {
		int x = i % 8, y = i / 8;

		CGContextSetRGBFillColor(c, x / 7., y / 7., (x + y) & 1 ? .9 : .2, 1);
		CGContextFillRect(c, CGRectMake(x * side / 8., y * side / 8., side / 8., side / 8.));
	}
	CGContextSetRGBFillColor(c, 1, 1, 1, .8);
	CGContextFillEllipseInRect(c, CGRectMake(side * .3, side * .3, side * .4, side * .4));
	made = (__bridge_transfer id)CGBitmapContextCreateImage(c);
	CGContextRelease(c);
	CGColorSpaceRelease(space);
	return made;
}

CALayer *
wallpaper(CALayer *in)
{
	CALayer *l = [CALayer layer];

	l.frame = in.bounds;
	l.contents = chessboard(256);
	[in addSublayer:l];
	return l;
}

id
ca_filter(NSString *type, NSDictionary *values)
{
	id f = ((id (*)(id, SEL, id))objc_msgSend)(NSClassFromString(@"CAFilter"), NSSelectorFromString(@"filterWithType:"), type);

	if (f == nil) {
		fprintf(stderr, "no filter %s\n", type.UTF8String);
	}
	[values enumerateKeysAndObjectsUsingBlock:^(NSString *key, id value, BOOL *stop) {
		(void)stop;
		@try {
			[f setValue:value forKey:key];
		} @catch (NSException *) {
			fprintf(stderr, "no %s in %s\n", key.UTF8String, type.UTF8String);
		}
	}];
	return f;
}

CALayer *
backdrop(CALayer *in, CGRect frame, NSArray *filters)
{
	CALayer *l = [NSClassFromString(@"CABackdropLayer") new];

	l.frame = frame;
	l.filters = filters;
	[l setValue:@"behind" forKey:@"groupName"];
	[in addSublayer:l];
	return l;
}

/* less of each colour, K of the next one instead, and a tenth on top; alpha stays */
NSValue *
color_matrix(double k)
{
	struct {
		float m[20];
	} matrix = {};

	for (int i = 0; i < 3; i++) {
		matrix.m[i * 5 + i] = (float)(1 - k / 2);
		matrix.m[i * 5 + (i + 1) % 3] = (float)k;
		matrix.m[i * 5 + 4] = .1f;
	}
	matrix.m[18] = 1;
	return [NSValue valueWithBytes:&matrix objCType:"{CAColorMatrix=ffffffffffffffffffff}"];
}
