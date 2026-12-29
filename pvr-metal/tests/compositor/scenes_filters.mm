/* SPDX-License-Identifier: MIT-0 */
/* CoreAnimation's own filters and blends, as the system's interface uses them. */
#import "compositor.h"

#include <math.h>

/* a wallpaper in many cells, each with a filter of its own on it; NSNull: none */
static void
cells(CALayer *root, NSArray *filters)
{
	int across = (int)ceil(sqrt(filters.count));
	double side = (double)COMPOSITOR_SIDE / across;

	for (int i = 0; i < (int)filters.count; i++) {
		CALayer *cell = plain_box(root, CGRectMake(i % across * side, i / across * side, side - 4, side - 4), nil);

		wallpaper(cell);
		if (filters[i] != NSNull.null) {
			cell.filters = @[filters[i]];
		}
	}
}

static CompositorScene blur = ^(CALayer *root) {
	CALayer *l = plain_box(root, root.bounds, nil);

	wallpaper(l);
	l.filters = @[ca_filter(@"gaussianBlur", @{@"inputRadius" : @12})];
};

static CompositorScene behind = ^(CALayer *root) {
	CGRect frame = CGRectMake(60, 60, 380, 170);
	CALayer *l;

	wallpaper(root);
	l = backdrop(root, frame, @[ca_filter(@"gaussianBlur", @{@"inputRadius" : @20, @"inputNormalizeEdges" : @YES}),
	                            ca_filter(@"colorSaturate", @{@"inputAmount" : @1.8})]);
	l.cornerRadius = 40;
	l.masksToBounds = YES;
	plain_box(root, frame, rgb(1, 1, 1, .3)).cornerRadius = 40;
	backdrop(root, CGRectMake(100, 280, 300, 180), @[ca_filter(@"variableBlur", @{@"inputRadius" : @15, @"inputMaskImage" : chessboard(64)})]);
};

static CompositorScene variable_blur = ^(CALayer *root) {
	wallpaper(root);
	backdrop(root, CGRectMake(0, 256, 512, 256),
	         @[ca_filter(@"variableBlur", @{@"inputRadius" : @20, @"inputMaskImage" : chessboard(256), @"inputNormalizeEdges" : @YES})]);
};

/* filters on a picture itself, without a layer under it */
static CompositorScene color_filters = ^(CALayer *root) {
	NSArray *all = @[
		ca_filter(@"colorSaturate", @{@"inputAmount" : @2}),
		ca_filter(@"colorInvert", @{}),
		ca_filter(@"colorMonochrome", @{@"inputColor" : rgb(1, .5, 0, 1), @"inputAmount" : @1}),
		ca_filter(@"colorHueRotate", @{@"inputAngle" : @1.5}),
		ca_filter(@"colorBrightness", @{@"inputAmount" : @.2}),
		ca_filter(@"colorContrast", @{@"inputAmount" : @1.6}),
		ca_filter(@"luminanceToAlpha", @{}),
		ca_filter(@"alphaThreshold", @{}),
	];

	for (NSUInteger i = 0; i < all.count; i++) {
		CALayer *l = plain_box(root, CGRectMake(10 + i % 4 * 125., 40 + i / 4 * 220., 115, 200), nil);

		l.contents = chessboard(64);
		l.filters = @[all[i]];
	}
};

static CompositorScene more_filters = ^(CALayer *root) {
	NSDictionary *vibrant = @{@"inputColor0" : rgb(.2, .2, .2, 1), @"inputColor1" : rgb(.7, .7, .7, 1)};
	NSArray *up = @[@0, @.2, @.6, @1.0];

	cells(root, @[
		NSNull.null,
		ca_filter(@"alphaThreshold", @{@"inputAmount" : @.5, @"inputColor" : rgb(1, 0, 0, 1)}),
		ca_filter(@"multiplyColor", @{@"inputColor" : rgb(1, .5, .2, 1)}),
		ca_filter(@"colorAdd", @{@"inputColor" : rgb(.3, 0, .2, 0)}),
		ca_filter(@"colorSubtract", @{@"inputColor" : rgb(.3, .1, .2, 0)}),
		ca_filter(@"colorMatrix", @{@"inputColorMatrix" : color_matrix(.5)}),
		ca_filter(@"colorHueRotate", @{@"inputAngle" : @1.2}),
		ca_filter(@"colorBrightness", @{@"inputAmount" : @.2}),
		ca_filter(@"colorContrast", @{@"inputAmount" : @1.7}),
		ca_filter(@"compressLuminance", @{@"inputAmount" : @.5}),
		ca_filter(@"luminanceToAlpha", @{}),
		ca_filter(@"bias", @{@"inputAmount" : @.7}),
		ca_filter(@"luminanceCurveMap", @{@"inputValues" : @[@.1, @.7, @.3, @.9], @"inputAmount" : @1}),
		ca_filter(@"curves", @{@"inputRedValues" : up, @"inputGreenValues" : @[@1, @.6, @.3, @0], @"inputBlueValues" : up,
		                       @"inputAlphaValues" : @[@0, @.33, @.66, @1]}),
		ca_filter(@"averageColor", @{}),
		ca_filter(@"lanczosResize", @{@"inputScale" : @.5, @"inputAspectRatio" : @1}),
		ca_filter(@"vibrantDark", vibrant),
		ca_filter(@"vibrantLight", vibrant),
		ca_filter(@"vibrantColorMatrix", @{@"inputColorMatrix" : color_matrix(.4)}),
		ca_filter(@"chromaticAberration", @{@"inputRedOffset" : [NSValue valueWithPoint:NSMakePoint(4, 0)],
		                                    @"inputBlueOffset" : [NSValue valueWithPoint:NSMakePoint(-4, 2)]}),
		ca_filter(@"displacementMap", @{@"inputMaskImage" : chessboard(64), @"inputAmount" : @12}),
		ca_filter(@"meteor", @{@"inputAmount" : @.5, @"inputScale" : @1}),
		ca_filter(@"srl", @{@"inputAmount" : @.5}),
		ca_filter(@"edrGain", @{@"inputAmount" : @.5, @"inputScale" : @1}),
		ca_filter(@"sdrNormalize", @{@"inputClamp" : @YES}),
	]);
};

/* over the picture itself */
static CompositorScene blends = ^(CALayer *root) {
	NSArray *all = @[@"multiplyBlendMode", @"screenBlendMode", @"overlayBlendMode", @"darkenBlendMode", @"colorDodgeBlendMode",
	                 @"softLightBlendMode", @"differenceBlendMode", @"hueBlendMode", @"plusD", @"plusL", @"vibrantDark", @"vibrantLight"];

	wallpaper(root);
	for (NSUInteger i = 0; i < all.count; i++) {
		CALayer *l = plain_box(root, CGRectMake(20 + i % 4 * 120., 30 + i / 4 * 160., 110, 140), rgb(.7, .4, .2, .8));

		l.compositingFilter = ca_filter(all[i], @{});
	}
};

/* each in a layer of its own that is faded, so that not only the picture's colour but its alpha too is somebody's input */
static CompositorScene layer_blends = ^(CALayer *root) {
	NSArray *all = @[@"normalBlendMode", @"darkenBlendMode", @"multiplyBlendMode", @"colorBurnBlendMode", @"linearBurnBlendMode",
	                 @"darkerColorBlendMode", @"lightenBlendMode", @"screenBlendMode", @"colorDodgeBlendMode", @"linearDodgeBlendMode",
	                 @"lighterColorBlendMode", @"overlayBlendMode", @"softLightBlendMode", @"hardLightBlendMode", @"vividLightBlendMode",
	                 @"linearLightBlendMode", @"pinLightBlendMode", @"hardMixBlendMode", @"differenceBlendMode", @"exclusionBlendMode",
	                 @"subtractBlendMode", @"divideBlendMode", @"plusL", @"plusD", @"destOut", @"destIn", @"xor", @"maximum", @"minimum",
	                 @"sourceIn", @"sourceAtop", @"destAtop", @"destOver", @"sourceOut", @"copy", @"clear"];

	for (NSUInteger i = 0; i < all.count; i++) {
		CALayer *group = plain_box(root, CGRectMake(4 + i % 6 * 84., 4 + i / 6 * 84., 80, 80), nil), *l;

		group.opacity = .95f;
		group.allowsGroupOpacity = YES;
		group.masksToBounds = YES;
		wallpaper(group);
		l = plain_box(group, CGRectMake(8, 8, 60, 60), nil);
		l.contents = chessboard(64);
		l.opacity = .8f;
		l.compositingFilter = ca_filter(all[i], @{});
	}
};

CompositorScenes *
compositor_filter_scenes(void)
{
	return @{
		@"backdrop" : behind,
		@"blends" : blends,
		@"blur" : blur,
		@"colorfilters" : color_filters,
		@"filters" : more_filters,
		@"layerblends" : layer_blends,
		@"variableblur" : variable_blur,
	};
}
