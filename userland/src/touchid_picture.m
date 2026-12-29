/*
 * touchid_picture.m: the picture of the "Fingerprints" page's setup, Core Animation shapes in millimetres of the phone's back around the
 * reader. Part of libhakios.touchid.dylib (touchid_settings.m). From jacobjjcc's s9-ios-fingerprint, ported by baxino (NOTICE). ARC.
 */
#include "touchid_picture.h"
#include "touchid_ridges.h"

#define SCANNER   43.5          /* mm from the phone's middle up to the reader */
#define PRINT     5.6           /* mm: half the print's width */
#define BINS      44            /* pieces the ridges fill in */

static double clamp01(double x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static double mix(double a, double b, double k) { return a + (b - a) * k; }
static double ease(double t, double a, double b) { double k = clamp01((t - a) / (b - a)); return k * k * k * (k * (6 * k - 15) + 10); }
static double ease_out(double t, double a, double b) { return 1 - pow(1 - clamp01((t - a) / (b - a)), 3); }

UIColor *
tid_two(uint32_t light, uint32_t dark)
{
	return [UIColor colorWithDynamicProvider:^UIColor *(UITraitCollection *traits) {
		uint32_t c = traits.userInterfaceStyle == UIUserInterfaceStyleDark ? dark : light;
		return [UIColor colorWithRed:(c >> 16 & 255) / 255.0 green:(c >> 8 & 255) / 255.0 blue:(c & 255) / 255.0 alpha:1];
	}];
}
#define INK     tid_two(0x1c1e24, 0xeceef4)
#define LINE    tid_two(0x969ca8, 0x707684)
#define FACE    tid_two(0xf6f6f9, 0x1c1c1f)
#define GLASS   tid_two(0xdddfe6, 0x19191c)
#define SKIN    tid_two(0xffffff, 0x3a3a3f)
#define NAIL    tid_two(0xf0f1f5, 0x54545b)
#define RIDGE   tid_two(0xd0d1d6, 0x44454a)
#define RED     tid_two(0xff3750, 0xff3e56)


@implementation TIDPicture {
	CALayer *_world, *_phone, *_whorl;
	double _drawn;                                  /* the scale the phone and the finger are drawn for */
	CAShapeLayer *_hint, *_ring, *_finger, *_nail, *_print;
	NSMutableArray<CAShapeLayer *> *_shapes;        /* of the phone, and their lines' widths */
	NSMutableArray<NSNumber *> *_widths;
	NSMutableArray<CAShapeLayer *> *_bins;
	NSMutableArray *_paint;                         /* a layer, its fill, its line */
}

- (CAShapeLayer *)shape:(CGPathRef)path fill:(UIColor *)fill line:(UIColor *)line in:(CALayer *)parent
{
	CAShapeLayer *l = [CAShapeLayer layer];

	l.path = path;
	l.lineCap = kCALineCapRound;
	l.lineJoin = kCALineJoinRound;
	l.contentsScale = UIScreen.mainScreen.scale;
	[parent addSublayer:l];
	[_paint addObject:@[ l, fill ?: [UIColor clearColor], line ?: [UIColor clearColor] ]];
	return l;
}

/* x right and y up, in mm from the phone's middle, as seen on its back */
- (CAShapeLayer *)box:(double)x y:(double)y w:(double)w h:(double)h r:(double)r width:(double)width fill:(UIColor *)fill line:(UIColor *)line
{
	UIBezierPath *p = [UIBezierPath bezierPathWithRoundedRect:CGRectMake(x - w / 2, SCANNER - y - h / 2, w, h) cornerRadius:r];
	CAShapeLayer *l = [self shape:p.CGPath fill:fill line:line in:_phone];

	[_shapes addObject:l];
	[_widths addObject:@(width)];
	return l;
}

- (instancetype)initWithFrame:(CGRect)frame
{
	if (!(self = [super initWithFrame:frame]))
		return nil;
	self.userInteractionEnabled = NO;
	self.clipsToBounds = YES;
	_shapes = [NSMutableArray array];
	_widths = [NSMutableArray array];
	_paint = [NSMutableArray array];
	_world = [CALayer layer];
	[self.layer addSublayer:_world];
	_phone = [CALayer layer];
	[_world addSublayer:_phone];
	[self box:0 y:0 w:68.7 h:147.7 r:10.5 width:2.5 fill:FACE line:INK];
	[self box:0 y:50.2 w:14.6 h:26.4 r:4 width:1.6 fill:GROUND line:LINE];
	[self box:0 y:56 w:9.6 h:9.6 r:4.8 width:1.6 fill:FACE line:LINE];
	[self box:0 y:56 w:4 h:4 r:2 width:1.6 fill:GROUND line:LINE];
	[self box:12.6 y:55 w:4.6 h:10.5 r:2.3 width:1.6 fill:GROUND line:LINE];
	[self box:0 y:SCANNER w:11.8 h:6.6 r:2 width:1.6 fill:GLASS line:LINE];
	_hint = [self shape:[UIBezierPath bezierPathWithRoundedRect:CGRectMake(-5.9, -3.3, 11.8, 6.6) cornerRadius:2].CGPath fill:nil line:RED in:_world];
	_hint.lineWidth = 2.2 / 5;
	_ring = [self shape:NULL fill:nil line:RED in:_world];

	/* the ridges, one path for all in grey, and the same cut in pieces, in the order they are saved */
	UIBezierPath *all = [UIBezierPath bezierPath];
	NSMutableArray<UIBezierPath *> *cut = [NSMutableArray array];
	for (int i = 0; i < BINS; i++)
		[cut addObject:[UIBezierPath bezierPath]];
	int at = 0;
	for (size_t n = 0; n < sizeof(ridge_lengths) / sizeof(ridge_lengths[0]); n++) {
		int last = -1;
		for (int i = 0; i < ridge_lengths[n]; i++, at++) {
			CGPoint p = CGPointMake(ridge_points[at][0] / 1000.0 * PRINT, -ridge_points[at][1] / 1000.0 * PRINT);
			if (i == 0) {
				[all moveToPoint:p];
				continue;
			}
			[all addLineToPoint:p];
			int bin = MIN(BINS - 1, (ridge_points[at][2] + ridge_points[at - 1][2]) * BINS / 2000);
			if (bin != last)
				[cut[(NSUInteger)bin] moveToPoint:CGPointMake(ridge_points[at - 1][0] / 1000.0 * PRINT, -ridge_points[at - 1][1] / 1000.0 * PRINT)];
			[cut[(NSUInteger)bin] addLineToPoint:p];
			last = bin;
		}
	}
	/* the print's layers in one of their own, which can beat without the film's scale being touched */
	_whorl = [CALayer layer];
	[_world addSublayer:_whorl];
	_print = [self shape:all.CGPath fill:nil line:nil in:_whorl];
	_print.lineWidth = PRINT * 0.05;
	_bins = [NSMutableArray array];
	for (UIBezierPath *p in cut) {
		CAShapeLayer *l = [self shape:p.CGPath fill:nil line:RED in:_whorl];
		l.lineWidth = PRINT * 0.0525;
		l.opacity = 0;
		[_bins addObject:l];
	}

	/* the finger, its tip 9.5 mm above the reader's middle when it lies on it */
	double w = 8.3, top = -9.5;
	UIBezierPath *f = [UIBezierPath bezierPath];
	[f moveToPoint:CGPointMake(-w, 150)];
	[f addLineToPoint:CGPointMake(-w, top + w * 1.12)];
	[f addCurveToPoint:CGPointMake(w, top + w * 1.12) controlPoint1:CGPointMake(-w, top - w * .37) controlPoint2:CGPointMake(w, top - w * .37)];
	[f addLineToPoint:CGPointMake(w, 150)];
	_finger = [self shape:f.CGPath fill:SKIN line:INK in:_world];
	_nail = [self shape:[UIBezierPath bezierPathWithRoundedRect:CGRectMake(-w * .58, top + w * .34, w * 1.16, w * 1.36) cornerRadius:w * .56].CGPath
	    fill:NAIL line:LINE in:_finger];
	[self paint];
	return self;
}

- (void)setHeld:(BOOL)held
{
	if (held == _held)
		return;
	_held = held;
	CASpringAnimation *a = [CASpringAnimation animationWithKeyPath:@"transform.scale"];
	a.fromValue = [_whorl.presentationLayer ?: _whorl valueForKeyPath:@"transform.scale"];
	a.toValue = @(held ? .94 : 1);
	a.stiffness = 260;
	a.damping = held ? 26 : 14;
	a.duration = a.settlingDuration;
	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	[_whorl setValue:a.toValue forKeyPath:@"transform.scale"];
	[CATransaction commit];
	[_whorl addAnimation:a forKey:@"held"];
}

- (void)cheer
{
	CAKeyframeAnimation *a = [CAKeyframeAnimation animationWithKeyPath:@"transform.scale"];

	_held = NO;
	a.values = @[ @1, @1.09, @.98, @1 ];
	a.keyTimes = @[ @0, @.35, @.7, @1 ];
	a.timingFunctions = @[ [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut],
	    [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut],
	    [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut] ];
	a.duration = .6;
	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	_whorl.transform = CATransform3DIdentity;
	[CATransaction commit];
	[_whorl addAnimation:a forKey:@"held"];
}

- (void)paint
{
	[self.traitCollection performAsCurrentTraitCollection:^{
		for (NSArray *p in self->_paint) {
			((CAShapeLayer *)p[0]).fillColor = ((UIColor *)p[1]).CGColor;
			((CAShapeLayer *)p[0]).strokeColor = ((UIColor *)p[2]).CGColor;
		}
	}];
}

- (void)traitCollectionDidChange:(UITraitCollection *)before
{
	[super traitCollectionDidChange:before];
	[self paint];
	[self show];
}

- (void)layoutSubviews
{
	[super layoutSubviews];
	[self show];
}

- (void)show
{
	double t = _time, k = MIN(self.bounds.size.width / 360, self.bounds.size.height / 740);
	double push = ease(t, .7, 1.6), zoom = ease(t, 3.7, 4.9), down = ease(t, 2.45, 2.65) - ease(t, 3.2, 3.4);
	double s = 3.1 * pow(2, push) * pow(3, zoom), y = mix(mix(430 - SCANNER * 3.1, 480, push), 405, zoom);
	double size = 6.2 * k * UIScreen.mainScreen.scale;
	double away = 62 * (1 - ease_out(t, 1.6, 2.4)) + 66 * ease(t, 3.3, 4), ring = (t - 2.6) / .8;

	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	_world.position = CGPointMake(self.bounds.size.width / 2, (self.bounds.size.height - 740 * k) / 2 + y * k);
	_world.transform = CATransform3DMakeScale(s * k, s * k, 1);
	_phone.opacity = (float)(1 - ease(t, 3.7, 4.45));
	_phone.hidden = t >= 4.45;
	/*
	 * Drawn once, as large as it is while the finger lies on it, and that picture scaled: to draw every line again for every frame is
	 * what made the film stutter. The ring moves inside the phone's picture, so it is drawn apart.
	 */
	if (_drawn != size) {
		_drawn = size;
		for (NSUInteger i = 0; i < _shapes.count; i++)
			_shapes[i].lineWidth = _widths[i].doubleValue / 5;
		_finger.lineWidth = 2.5 / 5;
		_nail.lineWidth = 1.6 / 5;
		_phone.rasterizationScale = _finger.rasterizationScale = size;
		_phone.shouldRasterize = _finger.shouldRasterize = YES;
	}
	_hint.opacity = (float)(clamp01((t - 1.1) / .3) * clamp01((2.65 - t) / .2));
	_ring.hidden = ring <= 0 || ring >= 1;
	if (!_ring.hidden) {
		double g = 4 + 22 * (1 - (1 - ring) * (1 - ring)), w = 11.8 + g, h = 6.6 + g;
		_ring.path = [UIBezierPath bezierPathWithRoundedRect:CGRectMake(-w / 2, -h / 2, w, h) cornerRadius:2 + g / 2].CGPath;
		_ring.lineWidth = 2.4 / s;
		_ring.opacity = (float)pow(1 - ring, 1.4);
	}
	_finger.hidden = t <= 1.6 || t >= 4;
	_finger.transform = CATransform3DScale(CATransform3DMakeTranslation(0, away, 0), 1.07 - .07 * down, 1.07 - .07 * down, 1);
	_print.hidden = t < 2.9;
	/* red where the finger left it, grey once it is the picture to fill */
	[self.traitCollection performAsCurrentTraitCollection:^{
		CGFloat a[4], b[4];
		[RED getRed:&a[0] green:&a[1] blue:&a[2] alpha:&a[3]];
		[RIDGE getRed:&b[0] green:&b[1] blue:&b[2] alpha:&b[3]];
		self->_print.strokeColor = [UIColor colorWithRed:mix(a[0], b[0], zoom) green:mix(a[1], b[1], zoom) blue:mix(a[2], b[2], zoom) alpha:1].CGColor;
	}];
	for (int i = 0; i < BINS; i++) {
		double v = t < INTRO ? 0 : clamp01((_progress - (i + .5) / BINS * .97) / .025);
		CAShapeLayer *l = _bins[(NSUInteger)i];
		l.hidden = v <= 0;
		l.opacity = (float)v;
	}
	[CATransaction commit];
}
@end
