/*
 * SPDX-License-Identifier: MIT
 * looksmgr, by danstronics: Liquid Glass, Reduce Transparency and Reduce Motion on one page. With a kernel that reads the screen's size
 * from /private/var/db/hakios-screen as it starts (his has kern.hakios.screen_w to say so; ours does not), also two sizes, one tap
 * and a restart; without one that part is not shown.
 * As a tool:  looksmgr get | set W H | set motion|solid 0/1 | set tint 0..1 | restart
 */
#import <UIKit/UIKit.h>
#include <dlfcn.h>
#include <notify.h>
#include <fcntl.h>
#include <sys/sysctl.h>
#define SIZE_FILE "/private/var/db/hakios-screen"
static void *ax(const char *n)
{
	static void *h;
	if (!h) h = dlopen("/usr/lib/libAccessibility.dylib", RTLD_NOW);
	return h ? dlsym(h, n) : NULL;
}
static BOOL axget(const char *n) { unsigned char (*f)(void) = ax(n); return f && f(); }
static void axset(const char *n, BOOL v) { void (*f)(unsigned char) = ax(n); if (f) f(v); }
static BOOL motion(void) { return axget("_AXSReduceMotionEnabled"); }
static BOOL solid(void) { return axget("_AXSEnhanceBackgroundContrastEnabled"); }
static double tint(void)
{
	id v = CFBridgingRelease(CFPreferencesCopyAppValue(CFSTR("UIViewGlassTintAmount"), CFSTR("com.apple.UIKit")));
	return [v respondsToSelector:@selector(doubleValue)] ? [v doubleValue] : 0;
}
static void set_motion(BOOL v) { axset("_AXSSetReduceMotionEnabled", v); }
static void set_solid(BOOL v) { axset("_AXSSetEnhanceBackgroundContrastEnabled", v); }
static void set_tint(double v)
{
	CFStringRef d = CFSTR("com.apple.UIKit");
	CFPreferencesSetAppValue(CFSTR("UIViewGlassTintAmount"), (__bridge CFTypeRef)@(v), d);
	CFPreferencesSetAppValue(CFSTR("UIViewGlassLegibilitySetting"), (__bridge CFTypeRef)@(v > 0.01 ? 1 : 0), d);
	CFPreferencesAppSynchronize(d);
	notify_post("UIViewGlassLegibilityUpdateNotification");
	notify_post("UIViewGlassTintAmountUpdateNotification");
}
/* the size the kernel took from SIZE_FILE; none: this kernel does not read it */
static CGSize running(void)
{
	uint32_t w = 0, h = 0;
	size_t n = sizeof(w), m = sizeof(h);
	if (sysctlbyname("kern.hakios.screen_w", &w, &n, NULL, 0) != 0 || sysctlbyname("kern.hakios.screen_h", &h, &m, NULL, 0) != 0) return CGSizeZero;
	return CGSizeMake(w, h);
}
static BOOL sizes(void) { return running().width > 0; }
static CGSize chosen(void)
{
	char t[32] = "";
	int w = 0, h = 0, f = open(SIZE_FILE, O_RDONLY);
	if (f >= 0) { (void)read(f, t, sizeof(t) - 1); close(f); }
	return sscanf(t, "%d %d", &w, &h) == 2 ? CGSizeMake(w, h) : running();
}
static BOOL choose(int w, int h)
{
	char t[32];
	int n = snprintf(t, sizeof(t), "%d %d\n", w, h), f = sizes() ? open(SIZE_FILE, O_WRONLY | O_TRUNC) : -1;
	if (f < 0) return NO;
	BOOL ok = write(f, t, n) == n && fsync(f) == 0;
	close(f);
	return ok;
}
@interface NSObject (FBS)
+ (id)sharedService;
- (id)initWithReason:(NSString *)r;
- (void)setRebootType:(long long)t;
- (void)shutdownWithOptions:(id)o;
- (void)reboot;
@end
static NSString *restart(void)
{
	dlopen("/System/Library/PrivateFrameworks/FrontBoardServices.framework/FrontBoardServices", RTLD_NOW);
	id s = [NSClassFromString(@"FBSSystemService") sharedService];
	Class O = NSClassFromString(@"FBSShutdownOptions");
	if (O && [s respondsToSelector:@selector(shutdownWithOptions:)]) {
		id o = [[O alloc] initWithReason:@"looksmgr"];
		[o setRebootType:1];
		[s shutdownWithOptions:o];
		return @"asked with options";
	}
	if ([s respondsToSelector:@selector(reboot)]) { [s reboot]; return @"asked"; }
	return @"no way to restart found";
}

static const struct { __unsafe_unretained NSString *name, *text; int w, h; } S[2] = {
	{ @"Low", @"828 × 1702: the earlier size, less work for the phone", 828, 1702 },
	{ @"High", @"1170 × 2406: sharper, like iPhone 14", 1170, 2406 },
};

@interface Main : UITableViewController
@end
@implementation Main
- (void)viewDidLoad
{
	[super viewDidLoad];
	self.title = @"looksmgr";
	self.navigationController.navigationBar.prefersLargeTitles = YES;
	[NSNotificationCenter.defaultCenter addObserver:self selector:@selector(again) name:UIApplicationWillEnterForegroundNotification object:nil];
}
- (void)again { [self.tableView reloadData]; }
- (BOOL)pending { return sizes() && (int)chosen().width != (int)running().width; }
- (NSInteger)numberOfSectionsInTableView:(UITableView *)t { return !sizes() ? 1 : self.pending ? 3 : 2; }
/* 0 the sizes, 1 the effects, 2 the restart */
- (NSInteger)part:(NSInteger)s { return sizes() ? s : 1; }
- (NSInteger)tableView:(UITableView *)t numberOfRowsInSection:(NSInteger)s { s = [self part:s]; return s == 0 ? 2 : s == 1 ? 3 : 1; }
- (NSString *)tableView:(UITableView *)t titleForHeaderInSection:(NSInteger)s { s = [self part:s]; return s == 0 ? @"Resolution" : s == 1 ? @"Effects" : nil; }
- (NSString *)tableView:(UITableView *)t titleForFooterInSection:(NSInteger)s
{
	s = [self part:s];
	if (s == 1) return @"Effects change right away, no restart needed. Reduce Transparency removes the live blurs, which saves the most graphics work.";
	return s ? nil : [NSString stringWithFormat:@"Now running at %d × %d.%@", (int)running().width, (int)running().height,
	    self.pending ? @" The new resolution starts after a restart." : @""];
}
- (UITableViewCell *)tableView:(UITableView *)t cellForRowAtIndexPath:(NSIndexPath *)i
{
	UITableViewCell *c = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
	const NSInteger part = [self part:i.section];
	if (part == 1) {
		c.selectionStyle = UITableViewCellSelectionStyleNone;
		c.textLabel.text = @[@"Liquid Glass", @"Reduce Transparency", @"Reduce Motion"][i.row];
		if (i.row == 0) {
			UISegmentedControl *g = [[UISegmentedControl alloc] initWithItems:@[@"Clear", @"Half", @"Tinted"]];
			g.selectedSegmentIndex = tint() < 0.25 ? 0 : tint() < 0.75 ? 1 : 2;
			[g addTarget:self action:@selector(glass:) forControlEvents:UIControlEventValueChanged];
			c.accessoryView = g;
		} else {
			UISwitch *w = [UISwitch new];
			w.tag = i.row;
			w.on = i.row == 1 ? solid() : motion();
			[w addTarget:self action:@selector(flip:) forControlEvents:UIControlEventValueChanged];
			c.accessoryView = w;
		}
		return c;
	}
	if (part == 2) {
		c.textLabel.text = @"Restart Now";
		c.textLabel.textColor = UIColor.systemRedColor;
		return c;
	}
	c.textLabel.text = S[i.row].name;
	c.detailTextLabel.text = S[i.row].text;
	c.detailTextLabel.textColor = UIColor.secondaryLabelColor;
	c.detailTextLabel.numberOfLines = 0;
	c.accessoryType = (int)chosen().width == S[i.row].w ? UITableViewCellAccessoryCheckmark : UITableViewCellAccessoryNone;
	return c;
}
- (void)flip:(UISwitch *)w { if (w.tag == 1) set_solid(w.on); else set_motion(w.on); }
- (void)glass:(UISegmentedControl *)g { set_tint(g.selectedSegmentIndex / 2.0); }
- (void)say:(NSString *)m
{
	UIAlertController *a = [UIAlertController alertControllerWithTitle:@"looksmgr" message:m preferredStyle:UIAlertControllerStyleAlert];
	[a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
	[self presentViewController:a animated:YES completion:nil];
}
- (void)ask
{
	UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Restart now?" message:@"The phone takes about a minute to come back." preferredStyle:UIAlertControllerStyleAlert];
	[a addAction:[UIAlertAction actionWithTitle:@"Later" style:UIAlertActionStyleCancel handler:nil]];
	[a addAction:[UIAlertAction actionWithTitle:@"Restart" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) { restart(); }]];
	[self presentViewController:a animated:YES completion:nil];
}
- (void)tableView:(UITableView *)t didSelectRowAtIndexPath:(NSIndexPath *)i
{
	[t deselectRowAtIndexPath:i animated:YES];
	const NSInteger part = [self part:i.section];
	if (part == 1) return;
	BOOL ok = part == 2 || choose(S[i.row].w, S[i.row].h);
	[t reloadData];
	if (!ok) [self say:@"The resolution could not be saved."];
	else if (self.pending) [self ask];
}
@end
@interface Scene : UIResponder <UIWindowSceneDelegate>
@property (nonatomic, strong) UIWindow *window;
@end
@implementation Scene
- (void)scene:(UIScene *)s willConnectToSession:(UISceneSession *)e options:(UISceneConnectionOptions *)o
{
	self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)s];
	self.window.rootViewController = [[UINavigationController alloc] initWithRootViewController:[[Main alloc] initWithStyle:UITableViewStyleInsetGrouped]];
	[self.window makeKeyAndVisible];
}
@end
@interface App : UIResponder <UIApplicationDelegate>
@end
@implementation App
- (UISceneConfiguration *)application:(UIApplication *)a configurationForConnectingSceneSession:(UISceneSession *)s options:(UISceneConnectionOptions *)o
{
	UISceneConfiguration *c = [[UISceneConfiguration alloc] initWithName:nil sessionRole:s.role];
	c.delegateClass = Scene.class;
	return c;
}
@end
int main(int argc, char **argv)
{
	@autoreleasepool {
		NSString *v = argc > 1 ? @(argv[1]) : @"", *k = argc > 2 ? @(argv[2]) : @"";
		if ([v isEqual:@"get"] || [v isEqual:@"set"]) {
			if ([v isEqual:@"set"] && argc == 4 && k.intValue > 0) printf("saved %d\n", choose(k.intValue, atoi(argv[3])));
			if ([v isEqual:@"set"] && argc == 4) {
				double n = atof(argv[3]);
				if ([k isEqual:@"motion"]) set_motion(n != 0);
				if ([k isEqual:@"solid"]) set_solid(n != 0);
				if ([k isEqual:@"tint"]) set_tint(n);
			}
			CGSize r = running(), c = chosen();
			printf("size %gx%g (chosen %gx%g) motion %d solid %d tint %g\n", r.width, r.height, c.width, c.height, motion(), solid(), tint());
			return 0;
		}
		if ([v isEqual:@"restart"]) { puts(restart().UTF8String); sleep(5); return 0; }
		return UIApplicationMain(argc, argv, nil, NSStringFromClass(App.class));
	}
}
