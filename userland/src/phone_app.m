/*
 * HakiosPhone.app ("Telefon"): the Galaxy S9's dialler. A keypad, the number typed, a green button that dials it through
 * the kernel's modem driver (kern.hakios.cellular_dial; hakios.shannon_sysctl.c) and a red one that ends the call
 * (kern.hakios.cellular_hangup). The call's state is read twice a second (kern.hakios.cellular_call: 0 none, 1 dialling,
 * 2 alerting, 3 active, 4 ringing here). tel: links open it with the number typed in (tel:NUMBER, or telhakios:NUMBER).
 *
 * The ringing, the incoming call's alert and the missed call are SpringBoard's (inject_sb.c), not this application's.
 * Emergency numbers are refused by the kernel: this phone cannot carry a call's voice yet, and such a call must never
 * depend on it; the application says so. Nothing here logs a number.
 */
#import <UIKit/UIKit.h>
#include <sys/sysctl.h>
#include <errno.h>

static int
call_state(void)
{
	int v = -1;
	size_t n = sizeof(v);

	if (sysctlbyname("kern.hakios.cellular_call", &v, &n, NULL, 0) != 0) {
		return -1;
	}
	return v;
}

static NSString *
state_text(int s)
{
	switch (s) {
	case -1: return @"Modem niedostępny";
	case 0: return @"";
	case 1: return @"Łączenie…";
	case 2: return @"Dzwoni…";
	case 3: return @"Połączono (dźwięk rozmowy jeszcze nie działa)";
	case 4: return @"Połączenie przychodzące";
	default: return @"Połączenie";
	}
}

@interface PhoneController : UIViewController
@property (nonatomic, strong) UILabel *number;
@property (nonatomic, strong) UILabel *status;
@property (nonatomic, strong) UIButton *callButton;
@property (nonatomic, strong) NSMutableString *typed;
@property (nonatomic, strong) NSTimer *timer;
@property (nonatomic) int lastState;
- (void)setTypedNumber:(NSString *)n;
@end

@implementation PhoneController

- (UIButton *)key:(NSString *)title sub:(NSString *)sub tag:(NSInteger)tag
{
	UIButton *b = [UIButton buttonWithType:UIButtonTypeSystem];
	NSMutableAttributedString *t = [[NSMutableAttributedString alloc] initWithString:title attributes:@{
		NSFontAttributeName: [UIFont systemFontOfSize:34 weight:UIFontWeightRegular],
		NSForegroundColorAttributeName: [UIColor labelColor] }];

	if (sub.length > 0) {
		[t appendAttributedString:[[NSAttributedString alloc] initWithString:[@"\n" stringByAppendingString:sub] attributes:@{
			NSFontAttributeName: [UIFont systemFontOfSize:10 weight:UIFontWeightSemibold],
			NSForegroundColorAttributeName: [UIColor labelColor] }]];
	}
	b.titleLabel.numberOfLines = 2;
	b.titleLabel.textAlignment = NSTextAlignmentCenter;
	[b setAttributedTitle:t forState:UIControlStateNormal];
	b.backgroundColor = [UIColor tertiarySystemFillColor];
	b.layer.cornerRadius = 38;
	b.tag = tag;
	[b addTarget:self action:@selector(pressed:) forControlEvents:UIControlEventTouchUpInside];
	return b;
}

- (void)viewDidLoad
{
	[super viewDidLoad];
	self.view.backgroundColor = [UIColor systemBackgroundColor];
	self.typed = [NSMutableString string];
	self.lastState = -2;

	self.number = [[UILabel alloc] init];
	self.number.font = [UIFont systemFontOfSize:36 weight:UIFontWeightRegular];
	self.number.textAlignment = NSTextAlignmentCenter;
	self.number.adjustsFontSizeToFitWidth = YES;
	self.number.minimumScaleFactor = 0.4;
	[self.view addSubview:self.number];

	self.status = [[UILabel alloc] init];
	self.status.font = [UIFont systemFontOfSize:15];
	self.status.textColor = [UIColor secondaryLabelColor];
	self.status.textAlignment = NSTextAlignmentCenter;
	self.status.numberOfLines = 2;
	[self.view addSubview:self.status];

	NSArray *titles = @[ @"1", @"2", @"3", @"4", @"5", @"6", @"7", @"8", @"9", @"*", @"0", @"#" ];
	NSArray *subs = @[ @"", @"ABC", @"DEF", @"GHI", @"JKL", @"MNO", @"PQRS", @"TUV", @"WXYZ", @"", @"+", @"" ];

	for (NSInteger i = 0; i < 12; i++) {
		[self.view addSubview:[self key:titles[i] sub:subs[i] tag:100 + i]];
	}

	self.callButton = [UIButton buttonWithType:UIButtonTypeSystem];
	self.callButton.layer.cornerRadius = 38;
	self.callButton.tintColor = [UIColor whiteColor];
	[self.callButton addTarget:self action:@selector(callPressed) forControlEvents:UIControlEventTouchUpInside];
	[self.view addSubview:self.callButton];

	UIButton *del = [UIButton buttonWithType:UIButtonTypeSystem];
	[del setImage:[UIImage systemImageNamed:@"delete.left"] forState:UIControlStateNormal];
	del.tintColor = [UIColor secondaryLabelColor];
	del.tag = 50;
	[del addTarget:self action:@selector(backspace) forControlEvents:UIControlEventTouchUpInside];
	UILongPressGestureRecognizer *clear = [[UILongPressGestureRecognizer alloc] initWithTarget:self action:@selector(clearAll:)];
	[del addGestureRecognizer:clear];
	[self.view addSubview:del];

	[self refresh];
}

- (void)viewDidLayoutSubviews
{
	[super viewDidLayoutSubviews];
	CGRect b = self.view.bounds;
	UIEdgeInsets safe = self.view.safeAreaInsets;
	CGFloat key = 76, gapx = 28, gapy = 16;
	CGFloat gridw = key * 3 + gapx * 2;
	CGFloat x0 = (b.size.width - gridw) / 2;
	CGFloat bottom = b.size.height - safe.bottom - 30;
	CGFloat callY = bottom - key;
	CGFloat gridTop = callY - 24 - (key * 4 + gapy * 3);

	for (NSInteger i = 0; i < 12; i++) {
		UIView *v = [self.view viewWithTag:100 + i];
		v.frame = CGRectMake(x0 + (i % 3) * (key + gapx), gridTop + (i / 3) * (key + gapy), key, key);
	}
	self.callButton.frame = CGRectMake((b.size.width - key) / 2, callY, key, key);
	[self.view viewWithTag:50].frame = CGRectMake(x0 + 2 * (key + gapx), callY, key, key);
	CGFloat top = safe.top + 20;
	self.number.frame = CGRectMake(20, MAX(top, gridTop - 150), b.size.width - 40, 60);
	self.status.frame = CGRectMake(20, CGRectGetMaxY(self.number.frame) + 6, b.size.width - 40, 44);
}

- (void)viewWillAppear:(BOOL)animated
{
	[super viewWillAppear:animated];
	self.timer = [NSTimer scheduledTimerWithTimeInterval:0.5 target:self selector:@selector(refresh) userInfo:nil repeats:YES];
}

- (void)viewWillDisappear:(BOOL)animated
{
	[super viewWillDisappear:animated];
	[self.timer invalidate];
	self.timer = nil;
}

- (BOOL)inCall
{
	int s = call_state();

	return s > 0;
}

- (void)refresh
{
	int s = call_state();

	if (s != self.lastState) {
		self.lastState = s;
		BOOL in = s > 0;

		self.callButton.backgroundColor = in ? [UIColor systemRedColor] : [UIColor systemGreenColor];
		[self.callButton setImage:[UIImage systemImageNamed:in ? @"phone.down.fill" : @"phone.fill"] forState:UIControlStateNormal];
		self.status.text = state_text(s);
		if (in) {
			char who[48] = "";
			size_t n = sizeof(who) - 1;

			if (sysctlbyname("kern.hakios.cellular_caller", who, &n, NULL, 0) == 0 && who[0] != 0 && self.typed.length == 0) {
				self.number.text = [NSString stringWithUTF8String:who];
			}
		}
	}
	if (!(s > 0)) {
		self.number.text = self.typed;
	}
}

- (void)pressed:(UIButton *)b
{
	static NSString *const k[] = { @"1", @"2", @"3", @"4", @"5", @"6", @"7", @"8", @"9", @"*", @"0", @"#" };
	NSInteger i = b.tag - 100;

	if (i < 0 || i > 11 || self.typed.length >= 40) {
		return;
	}
	[self.typed appendString:k[i]];
	self.number.text = self.typed;
}

- (void)backspace
{
	if (self.typed.length > 0) {
		[self.typed deleteCharactersInRange:NSMakeRange(self.typed.length - 1, 1)];
	}
	self.number.text = self.typed;
}

- (void)clearAll:(UILongPressGestureRecognizer *)g
{
	if (g.state == UIGestureRecognizerStateBegan) {
		[self.typed setString:@""];
		self.number.text = self.typed;
	}
}

- (void)setTypedNumber:(NSString *)n
{
	NSMutableString *clean = [NSMutableString string];

	for (NSUInteger i = 0; i < n.length && clean.length < 40; i++) {
		unichar c = [n characterAtIndex:i];

		if ((c >= '0' && c <= '9') || c == '*' || c == '#' || (c == '+' && clean.length == 0)) {
			[clean appendFormat:@"%C", c];
		}
	}
	[self.typed setString:clean];
	self.number.text = self.typed;
}

- (void)say:(NSString *)title text:(NSString *)text
{
	UIAlertController *a = [UIAlertController alertControllerWithTitle:title message:text preferredStyle:UIAlertControllerStyleAlert];

	[a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
	[self presentViewController:a animated:YES completion:nil];
}

- (void)callPressed
{
	if ([self inCall]) {
		int one = 1;

		(void)sysctlbyname("kern.hakios.cellular_hangup", NULL, NULL, &one, sizeof(one));
		self.status.text = @"Rozłączanie…";
		return;
	}
	if (self.typed.length < 3) {
		return;
	}
	const char *n = self.typed.UTF8String;

	if (sysctlbyname("kern.hakios.cellular_dial", NULL, NULL, (void *)n, strlen(n) + 1) != 0) {
		int e = errno;

		if (e == EPERM) {
			[self say:@"Numer alarmowy" text:@"Ten telefon nie może jeszcze prowadzić rozmów alarmowych. Użyj innego telefonu."];
		} else if (e == ENXIO || e == ENOENT) {
			[self say:@"Brak modemu" text:@"Modem nie działa. Uruchom telefon ponownie."];
		} else if (e == EBUSY) {
			[self say:@"Chwila" text:@"Modem jest zajęty, spróbuj za sekundę."];
		} else {
			[self say:@"Nie wybrano" text:[NSString stringWithFormat:@"Błąd %d.", e]];
		}
		return;
	}
	self.status.text = state_text(1);
}

- (BOOL)prefersStatusBarHidden { return NO; }

@end

@interface PhoneDelegate : NSObject <UIApplicationDelegate>
@property (nonatomic, strong) UIWindow *window;
@property (nonatomic, strong) PhoneController *controller;
@end

@implementation PhoneDelegate

- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)options
{
	(void)application; (void)options;
	self.window = [[UIWindow alloc] initWithFrame:[[UIScreen mainScreen] bounds]];
	self.controller = [[PhoneController alloc] init];
	self.window.rootViewController = self.controller;
	[self.window makeKeyAndVisible];
	return YES;
}

/* tel:NUMBER (and telhakios:NUMBER): the number typed in, not dialled until the green button is pressed */
- (BOOL)application:(UIApplication *)app openURL:(NSURL *)url options:(NSDictionary *)options
{
	(void)app; (void)options;
	NSString *s = url.resourceSpecifier ?: @"";

	s = [s stringByRemovingPercentEncoding] ?: s;
	[self.controller setTypedNumber:s];
	return YES;
}

@end

int
main(int argc, char *argv[])
{
	@autoreleasepool {
		return UIApplicationMain(argc, argv, nil, NSStringFromClass([PhoneDelegate class]));
	}
}
