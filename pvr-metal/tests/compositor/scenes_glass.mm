/* SPDX-License-Identifier: MIT-0 */
/* Shapes as fields of distances ("SDF"), and Liquid Glass, which is a backdrop refracted by such a field. */
#import "compositor.h"

#define RECT(x, y, w, h) [NSValue valueWithRect:NSMakeRect(x, y, w, h)]

/* rounded rectangles that melt into each other where they are close, with an effect that says what is drawn of the field */
static CALayer *
field(CALayer *in, CGRect frame, NSArray<NSValue *> *rects, double corner, NSString *effect, NSDictionary *values)
{
	CALayer *l = [NSClassFromString(@"CASDFLayer") new];
	id e = [NSClassFromString(effect) new];

	[e setValuesForKeysWithDictionary:values];
	l.frame = frame;
	[l setValue:e forKey:@"effect"];
	if (rects.count > 1) {
		[l setValue:@24 forKey:@"smoothness"];
	}
	for (NSValue *r in rects) {
		CALayer *part = [NSClassFromString(@"CASDFElementLayer") new];

		part.frame = r.rectValue;
		part.cornerRadius = corner;
		part.cornerCurve = kCACornerCurveContinuous;
		part.backgroundColor = CGColorGetConstantColor(kCGColorWhite);
		[l addSublayer:part];
	}
	[in addSublayer:l];
	return l;
}

/* a backdrop whose filter takes the field of a layer in it by name */
static void
glass_pane(CALayer *in, CGRect frame, NSArray *rects, double corner, NSDictionary *values)
{
	NSMutableDictionary *all = [values mutableCopy];
	CALayer *l;

	all[@"inputSourceSublayerName"] = @"shape";
	l = backdrop(in, frame, @[ca_filter(@"glassBackground", all)]);
	field(l, l.bounds, rects, corner, @"CASDFOutputEffect", @{@"minimum" : @-60, @"maximum" : @60}).name = @"shape";
}

static CompositorScene glass = ^(CALayer *root) {
	wallpaper(root);
	glass_pane(root, CGRectMake(80, 120, 350, 240), @[RECT(40, 40, 270, 160)], 60, @{
		@"inputInnerRefractionAmount" : @-40,
		@"inputInnerRefractionHeight" : @30,
		@"inputRefractionOpacity" : @1,
		@"inputBlurRadius" : @4,
		@"inputFaceOpacity" : @1,
	});
};

static CompositorScene glass_full = ^(CALayer *root) {
	wallpaper(root);
	glass_pane(root, CGRectMake(60, 80, 390, 330), @[RECT(40, 40, 300, 110), RECT(90, 130, 160, 160)], 50, @{
		@"inputInnerRefractionAmount" : @-60,
		@"inputInnerRefractionHeight" : @40,
		@"inputOuterRefractionAmount" : @20,
		@"inputOuterRefractionHeight" : @16,
		@"inputRefractionOpacity" : @1,
		@"inputBlurRadius" : @8,
		@"inputFaceOpacity" : @.8,
		@"inputFaceColorMatrixSaturation" : @1.6,
		@"inputFaceColorMatrixWhite" : @.9,
		@"inputBleedAmount" : @.5,
		@"inputBleedHeight" : @20,
		@"inputBleedBlurRadius" : @16,
		@"inputBleedOpacity" : @.6,
		@"inputShadowOpacity" : @.5,
		@"inputShadowRadius" : @20,
		@"inputShadowBlurRadius" : @10,
		@"inputShadowAmount" : @1,
		@"inputShadowHeight" : @20,
		@"inputKeyFillHighlightHeight" : @6,
		@"inputKeyFillHighlightAmount" : @.8,
		@"inputKeyFillHighlightSpread" : @1,
		@"inputKeyFillHighlightAngle" : @.8,
		@"inputAberrationAmount" : @8,
		@"inputAberrationHeight" : @20,
	});
};

static CompositorScene field_fill = ^(CALayer *root) {
	wallpaper(root);
	field(root, root.bounds, @[RECT(60, 60, 300, 140), RECT(200, 170, 240, 240)], 50, @"CASDFFillEffect", @{@"color" : rgb(1, .4, 0, .8)});
};

static CompositorScene field_highlight = ^(CALayer *root) {
	wallpaper(root);
	field(root, root.bounds, @[RECT(60, 60, 380, 160)], 60, @"CASDFGlassHighlightEffect", @{
		@"color" : rgb(1, 1, 1, 1),
		@"height" : @24,
		@"angle" : @.8,
		@"spread" : @1,
		@"amount" : @1,
		@"curvature" : @1,
	});
	field(root, root.bounds, @[RECT(60, 280, 380, 160)], 60, @"CASDFKeyFillHighlightEffect", @{
		@"keyColor" : rgb(1, 1, 1, 1),
		@"fillColor" : rgb(0, 0, 0, 1),
		@"keyHeight" : @20,
		@"keyAngle" : @.8,
		@"keySpread" : @1,
		@"keyAmount" : @1,
		@"fillHeight" : @20,
		@"fillAngle" : @3.9,
		@"fillSpread" : @1,
		@"fillAmount" : @1,
		@"curvature" : @1,
	});
};

static CompositorScene field_shadow = ^(CALayer *root) {
	wallpaper(root);
	field(root, root.bounds, @[RECT(80, 60, 340, 150)], 60, @"CASDFShadowEffect",
	      @{@"color" : rgb(0, 0, 0, .8), @"radius" : @24, @"punchout" : @YES});
	field(root, root.bounds, @[RECT(80, 280, 340, 150)], 60, @"CASDFGradientEffect",
	      @{@"colors" : @[rgb(1, 0, 0, 1), rgb(0, 0, 1, 1), rgb(0, 1, 0, 0)], @"distances" : @[@-60, @-10, @20]});
};

CompositorScenes *
compositor_glass_scenes(void)
{
	return @{
		@"glass" : glass,
		@"glassfull" : glass_full,
		@"sdffill" : field_fill,
		@"sdfhighlight" : field_highlight,
		@"sdfshadow" : field_shadow,
	};
}
