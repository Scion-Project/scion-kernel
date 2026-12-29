/*
 * libhakios.touchid.dylib: "Touch ID" in Settings, for the Galaxy S9's fingerprint reader. libhakios.tweaks.dylib (src/inject_tweaks.c)
 * opens it in Preferences.
 *
 *   the row     below the passcode's in Settings' first list (hooked: -[PSUIPrefsListController specifiers])
 *   the page    TIDListController: the saved finger, "Add a Fingerprint..."
 *   the setup   TIDEnrolController: the phone's back, a finger touching the reader, then the ridges that fill as the finger is saved
 *
 * WHERE THE PROGRESS COMES FROM. The kernel (drivers/soc/exynos/hakios.exynos_tee.c) saves the finger; this file writes
 * kern.hakios.fptest and reads kern.hakios.finger_status ten times a second (hakios.fptest.h). With a kernel that has no such
 * name, the page says that it can't be used and does nothing else.
 *
 * UNLOCKING is the lock screen's work, in SpringBoard. It says that it can by setting the state of the notification
 * com.hakios.touchid.canunlock to 1; then the page has the switch "iPhone Unlock": the preference "unlock" of com.hakios.touchid,
 * absent = on. com.hakios.touchid.changed is posted when the switch, or the saved finger, changes. Without that state the page says
 * that a fingerprint can't unlock the phone yet.
 *
 * Boot-argument touchid_demo=1: a reader made up in this file, for looking at the page where there is none. It says DEMO while it is on.
 * touchid_demo=2: the same, and as if the lock screen could unlock.
 *
 * The picture is touchid_picture.m's. ARC.
 */
#import <UIKit/UIKit.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <errno.h>
#include <fcntl.h>
#include <notify.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <dlfcn.h>
#include "../../drivers/soc/exynos/hakios.fptest.h"
#include "scion_bootline.h"
#include "touchid_picture.h"

@interface PSSpecifier : NSObject
+ (instancetype)preferenceSpecifierNamed:(NSString *)name target:(id)target set:(SEL)set get:(SEL)get detail:(Class)detail cell:(long long)cell
    edit:(Class)edit;
+ (instancetype)groupSpecifierWithName:(NSString *)name;
- (void)setProperty:(id)value forKey:(NSString *)key;
@property (nonatomic, copy) NSString *identifier;
@property (nonatomic) SEL buttonAction;
@end
@interface PSListController : UIViewController {
	NSMutableArray *_specifiers;
}
- (NSArray *)specifiers;
- (void)reloadSpecifiers;
- (void)removeSpecifier:(PSSpecifier *)specifier;
- (void)insertSpecifier:(PSSpecifier *)specifier afterSpecifierID:(NSString *)identifier;
@end
enum { CELL_LINK = 1, CELL_STATIC = 4, CELL_SWITCH = 6, CELL_BUTTON = 13 };

static void
say(const char *text)
{
	int fd = open("/dev/console", O_WRONLY | O_NOCTTY);

	if (fd >= 0) {
		(void)write(fd, text, strlen(text));
		close(fd);
	}
}

/* -------------------------------------------------------------------------- the reader */

static BOOL
tid_demo(void)
{
	static int demo = -1;

	if (demo < 0)
		demo = scion_boot_arg_is("touchid_demo", "1") || scion_boot_arg_is("touchid_demo", "2");
	return demo;
}

/* The made-up reader: three seconds of setting up, a touch every 1.4 s, the fourth not good enough, 100 % at the thirteenth. */
static NSDate *demo_began;
static BOOL demo_saved, demo_ended;

static void
demo_status(struct hakios_finger_status *s)
{
	double t = demo_began ? -demo_began.timeIntervalSinceNow - 3 : -1;
	int touch = t > 1.2 ? (int)((t - 1.2) / 1.4) + 1 : 0;

	s->version = FINGER_VERSION;
	s->size = sizeof(*s);
	if (demo_began && !demo_ended) {
		BOOL on = touch && fmod(t - 1.2, 1.4) < 0.6;

		s->job = FPTEST_SAVE;
		s->state = FPTEST_RUNNING;
		s->phase = t <= 0 ? FINGER_P_OFF : on ? FINGER_P_HOLD : FINGER_P_TOUCH;
		s->ms_left = t > 0 ? 100000 : 0;
		s->judged = (uint32_t)touch;
		s->last_touch = touch == 0 ? FINGER_T_NONE : touch == 4 ? FINGER_T_POOR : FINGER_T_GOOD;
		s->percent = (uint32_t)MIN(100, (touch >= 4 ? touch - 1 : touch) * 100 / 12);
		if (s->percent == 100)
			demo_saved = demo_ended = YES;
	}
	if (demo_ended) {
		s->job = FPTEST_SAVE;
		s->state = FPTEST_ENDED;
		s->phase = FINGER_P_NONE;
		s->percent = demo_saved ? 100 : 0;
		s->result = demo_saved ? FINGER_R_SAVED : FINGER_R_STOPPED;
	}
	s->saved = demo_saved;
}

/* NO: this kernel cannot save a finger for Settings */
static BOOL
tid_status(struct hakios_finger_status *s)
{
	size_t size = sizeof(*s);

	memset(s, 0, sizeof(*s));
	if (tid_demo()) {
		demo_status(s);
		return YES;
	}
	return sysctlbyname("kern.hakios.finger_status", s, &size, NULL, 0) == 0 && size == sizeof(*s) && s->version == FINGER_VERSION &&
	    s->size == sizeof(*s);
}

/* 0 or errno */
static int
tid_ask(int what)
{
	if (tid_demo()) {
		if (what == FPTEST_SAVE && demo_saved)
			return EEXIST;
		if (what == FPTEST_SAVE) {
			demo_began = [NSDate date];
			demo_ended = NO;
		} else if (what == FPTEST_FORGET) {
			demo_saved = NO;
		} else {
			demo_ended = YES;
		}
		return 0;
	}
	return sysctlbyname("kern.hakios.fptest", NULL, NULL, &what, sizeof(what)) == 0 ? 0 : errno;
}

/* ---------------------------------------------------------------------- the lock screen */

#define TID_PREFS       CFSTR("com.hakios.touchid")

/* the lock screen can unlock with the saved finger */
static BOOL
tid_can_unlock(void)
{
	uint64_t state = 0;
	int token;

	if (scion_boot_arg_is("touchid_demo", "2"))
		return YES;
	if (notify_register_check("com.hakios.touchid.canunlock", &token) != NOTIFY_STATUS_OK)
		return NO;
	if (notify_get_state(token, &state) != NOTIFY_STATUS_OK)
		state = 0;
	notify_cancel(token);
	return state == 1;
}

/* a passcode is set: the reader unlocks nothing without one, as on an iPhone */
static BOOL
tid_passcode(void)
{
	static int (*state)(CFDictionaryRef options);

	if (!state) {
		void *keybag = dlopen("/System/Library/PrivateFrameworks/MobileKeyBag.framework/MobileKeyBag", RTLD_NOW);
		state = keybag ? (int (*)(CFDictionaryRef))dlsym(keybag, "MKBGetDeviceLockState") : NULL;
	}
	return !state || state(NULL) != 3;              /* 3: kMobileKeyBagDisabled */
}

static BOOL
tid_unlock_on(void)
{
	Boolean there = false, on = CFPreferencesGetAppBooleanValue(CFSTR("unlock"), TID_PREFS, &there);

	return !there || on;
}

static void
tid_changed(void)
{
	notify_post("com.hakios.touchid.changed");
}

/* --------------------------------------------------------------------------- the setup */

typedef enum { TID_PREPARE, TID_SAVE, TID_DONE, TID_FAILED } tid_phase_t;

@interface TIDEnrolController : UIViewController
@end

@implementation TIDEnrolController {
	TIDPicture *_picture;
	UILabel *_head, *_text, *_part;         /* _part: how much is saved */
	UIButton *_cancel, *_button;
	UIActivityIndicatorView *_spin;
	CADisplayLink *_link;
	NSTimer *_timer;
	NSString *_shown;                       /* the words on the screen */
	tid_phase_t _phase;
	BOOL _left;                             /* cancelled */
	double _goal, _red;                     /* saved so far, and how much of it is drawn */
	uint32_t _runs, _judged, _step, _again;  /* _again: begun anew by itself, as something was on the scanner */
	CFTimeInterval _last;
}

- (UIButton *)button:(NSString *)title action:(SEL)action
{
	UIButton *b = [UIButton buttonWithType:UIButtonTypeSystem];

	[b setTitle:title forState:UIControlStateNormal];
	b.titleLabel.font = [UIFont systemFontOfSize:17];
	b.translatesAutoresizingMaskIntoConstraints = NO;
	[b addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
	[self.view addSubview:b];
	return b;
}

- (UILabel *)label:(UIFont *)font color:(UIColor *)color
{
	UILabel *l = [[UILabel alloc] init];

	l.font = font;
	l.textColor = color;
	l.textAlignment = NSTextAlignmentCenter;
	l.numberOfLines = 0;
	l.adjustsFontSizeToFitWidth = YES;
	l.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:l];
	return l;
}

- (void)viewDidLoad
{
	[super viewDidLoad];
	self.view.backgroundColor = GROUND;
	_picture = [[TIDPicture alloc] initWithFrame:self.view.bounds];
	_picture.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
	[self.view addSubview:_picture];
	_head = [self label:[UIFont systemFontOfSize:29 weight:UIFontWeightBold] color:[UIColor labelColor]];
	_text = [self label:[UIFont systemFontOfSize:17] color:[UIColor secondaryLabelColor]];
	_part = [self label:[UIFont monospacedDigitSystemFontOfSize:22 weight:UIFontWeightSemibold] color:[UIColor secondaryLabelColor]];
	_part.alpha = 0;
	_cancel = [self button:@"Cancel" action:@selector(cancel)];
	_button = [self button:@"Continue" action:@selector(pressButton)];
	_button.titleLabel.font = [UIFont systemFontOfSize:17 weight:UIFontWeightSemibold];
	[_button setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
	_button.backgroundColor = [UIColor systemBlueColor];
	_button.layer.cornerRadius = 14;
	_button.hidden = YES;
	_spin = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
	_spin.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:_spin];
	UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
	[NSLayoutConstraint activateConstraints:@[
		[_cancel.topAnchor constraintEqualToAnchor:safe.topAnchor constant:4],
		[_cancel.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:16],
		[_cancel.heightAnchor constraintEqualToConstant:44],
		[_head.topAnchor constraintEqualToAnchor:_cancel.bottomAnchor constant:4],
		[_head.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:20],
		[_head.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-20],
		[_text.topAnchor constraintEqualToAnchor:_head.bottomAnchor constant:6],
		[_text.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:36],
		[_text.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-36],
		[_part.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
		[_part.bottomAnchor constraintEqualToAnchor:_button.topAnchor constant:-22],
		[_spin.centerYAnchor constraintEqualToAnchor:_cancel.centerYAnchor],
		[_spin.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-20],
		[_button.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:24],
		[_button.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-24],
		[_button.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:-16],
		[_button.heightAnchor constraintEqualToConstant:50],
	]];
	[NSNotificationCenter.defaultCenter addObserver:self selector:@selector(cancel) name:UIApplicationDidEnterBackgroundNotification object:nil];
}

- (void)viewDidAppear:(BOOL)animated
{
	[super viewDidAppear:animated];
	if (!_timer) {
		_again = 0;
		[self begin];
	}
}

- (void)viewDidDisappear:(BOOL)animated
{
	[super viewDidDisappear:animated];
	[self stopClocks];
}

- (void)stopClocks
{
	[_link invalidate];
	[_timer invalidate];
	_link = nil;
	_timer = nil;
	UIApplication.sharedApplication.idleTimerDisabled = NO;
}

- (void)begin
{
	struct hakios_finger_status s;

	[self stopClocks];
	_phase = TID_PREPARE;
	_goal = _red = 0;
	_judged = _step = 0;
	_picture.time = 0.65;
	_picture.progress = 0;
	_picture.held = NO;
	_part.alpha = 0;
	[_picture show];
	_button.hidden = YES;
	_cancel.hidden = NO;
	[_spin startAnimating];
	[self head:_again ? @"Lift Your Finger" : @"Getting Ready" text:_again ? @"Something was on the scanner. Keep it clear for a moment." :
	    @"Keep your finger off the scanner for a moment."];
	int error = tid_ask(FPTEST_SAVE);
	if (error || !tid_status(&s)) {
		[self fail:error == EPIPE ? @"The scanner stopped answering. Restart the phone, then try again." :
		    error == EBUSY ? @"The scanner is busy with another test. Wait for it to end, then try again." :
		    error == EEXIST ? @"A fingerprint is saved already. Delete it first." :
		    [NSString stringWithFormat:@"The scanner could not be started (%d).", error]];
		return;
	}
	_runs = s.runs;
	UIApplication.sharedApplication.idleTimerDisabled = YES;
	_last = 0;
	_link = [CADisplayLink displayLinkWithTarget:self selector:@selector(frame:)];
	[_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
	__weak TIDEnrolController *weakSelf = self;
	_timer = [NSTimer scheduledTimerWithTimeInterval:0.1 repeats:YES block:^(NSTimer *timer) { (void)timer; [weakSelf poll]; }];
}

- (void)beginAgain
{
	if (!_left)
		[self begin];
}

- (void)head:(NSString *)head text:(NSString *)text
{
	NSString *both = [head stringByAppendingString:text];

	if ([both isEqualToString:_shown])
		return;
	_shown = both;
	for (UILabel *l in @[ _head, _text ])
		[UIView transitionWithView:l duration:.3 options:UIViewAnimationOptionTransitionCrossDissolve animations:^{
			l.text = l == self->_head && tid_demo() ? [head stringByAppendingString:@" (DEMO)"] : l == self->_head ? head : text;
		} completion:nil];
}

/* the button at the bottom: Continue, or Try Again */
- (void)offer:(NSString *)title
{
	[_spin stopAnimating];
	[_button setTitle:title forState:UIControlStateNormal];
	_button.alpha = 0;
	_button.hidden = NO;
	[UIView animateWithDuration:.3 animations:^{ self->_button.alpha = 1; }];
}

- (void)fail:(NSString *)why
{
	[self stopClocks];
	_phase = TID_FAILED;
	_picture.held = NO;
	[self head:@"Fingerprint Not Saved" text:why];
	[self offer:@"Try Again"];
	[[[UINotificationFeedbackGenerator alloc] init] notificationOccurred:UINotificationFeedbackTypeError];
}

- (void)poll
{
	struct hakios_finger_status s;

	if (_phase == TID_DONE || _phase == TID_FAILED)
		return;
	if (!tid_status(&s) || s.runs != _runs) {
		[self fail:@"The scanner can't be read any more."];
		return;
	}
	if (s.phase >= FINGER_P_TOUCH && _phase == TID_PREPARE) {
		_phase = TID_SAVE;
		[_spin stopAnimating];
	}
	if (s.phase == FINGER_P_HOLD && _step != FINGER_P_HOLD) {
		[[[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleLight] impactOccurred];
	}
	_picture.held = _phase == TID_SAVE && s.phase == FINGER_P_HOLD && _picture.time >= INTRO;
	_step = s.phase;
	_judged = s.judged;
	/* the last bit waits until the finger is really kept */
	_goal = MIN(.97, MIN(s.percent, 100u) / 100.0);
	if (s.state == FPTEST_ENDED) {
		if (s.result == FINGER_R_SAVED) {
			tid_changed();
			_goal = 1;
			_phase = TID_DONE;
			_picture.held = NO;
			[_timer invalidate];
			[_spin stopAnimating];
			return;                         /* (the words come when the last ridge is red: frame:) */
		}
		if (s.result == FINGER_R_NOT_QUIET && _again < 3) {
			/* nothing to press: it only has to be let go of. A moment first, for the last try to be over */
			_again++;
			[self stopClocks];
			[self head:@"Lift Your Finger" text:@"Something was on the scanner. Keep it clear for a moment."];
			__weak TIDEnrolController *weakSelf = self;
			dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{ [weakSelf beginAgain]; });
			return;
		}
		[self fail:s.result == FINGER_R_BROKEN ? @"The scanner stopped answering. Restart the phone, then try again." :
		    s.result == FINGER_R_NOT_QUIET ? @"Something was touching the scanner while it got ready. Keep it clear, then try again." :
		    s.result == FINGER_R_TIME_OUT && s.judged ? [NSString stringWithFormat:@"Time ran out at %u%%. Touch the scanner a little differently each time.", s.percent] :
		    s.result == FINGER_R_TIME_OUT ? @"The scanner didn't feel a finger. It's on the back, just under the camera." :
		    s.result == FINGER_R_STOPPED ? @"It was stopped before the finger was saved." :
		    @"Something went wrong in the scanner. The Fingerprint app's log says what."];
		return;
	}
	if (_phase == TID_SAVE) {
		if (_picture.time < 3.6 && !s.judged)
			[self head:@"Place Your Finger" text:@"Touch the scanner on the back, just under the camera."];
		else if (s.last_touch == FINGER_T_POOR)
			[self head:@"Try Again" text:@"Rest your finger on the scanner a little longer, then lift it."];
		else if (s.percent >= 60)
			[self head:@"Adjust Your Grip" text:@"Keep going to capture the edges of your fingerprint."];
		else
			[self head:@"Place Your Finger" text:@"Lift and rest your finger on the scanner repeatedly."];
	}
}

- (void)frame:(CADisplayLink *)link
{
	double dt = _last ? MIN(.05, link.timestamp - _last) : 0;

	_last = link.timestamp;
	if (_phase == TID_PREPARE)
		return;
	/* a finger that is there already does not wait for the film */
	if (_picture.time < INTRO)
		_picture.time = MIN(INTRO, _picture.time + dt * (_judged ? 2.5 : 1));
	else if (fabs(_goal - _red) > .0005)
		_red += (_goal - _red) * MIN(1, dt * 6);
	else if (_phase != TID_DONE && _red == _goal)
		return;
	else
		_red = _goal;
	_picture.progress = _red;
	[_picture show];
	if (_picture.time >= INTRO) {
		NSString *part = [NSString stringWithFormat:@"%d%%", (int)(_red * 100 + .5)];
		if (![part isEqualToString:_part.text])
			_part.text = part;
		if (_part.alpha == 0)
			[UIView animateWithDuration:.3 animations:^{ self->_part.alpha = 1; }];
	}
	if (_phase == TID_DONE && _red == 1) {
		[self stopClocks];
		[_picture cheer];
		_cancel.hidden = YES;
		[self head:@"Complete" text:tid_can_unlock() && tid_unlock_on() && tid_passcode() ? @"Your fingerprint is saved. Enter your passcode once at the lock screen, then your finger opens it." :
				    tid_can_unlock() && tid_unlock_on() ? @"Your fingerprint is saved. Lock the screen and your finger opens it." :
				    tid_can_unlock() ? @"Your fingerprint is saved. Turn on iPhone Unlock to unlock the phone with it." :
				    @"Your fingerprint is saved. It can't unlock the phone yet."];
		[self offer:@"Continue"];
		[[[UINotificationFeedbackGenerator alloc] init] notificationOccurred:UINotificationFeedbackTypeSuccess];
	}
}

- (void)pressButton
{
	if (_phase == TID_FAILED) {
		_again = 0;
		[self begin];
	} else
		[self dismissViewControllerAnimated:YES completion:nil];
}

- (void)cancel
{
	_left = YES;
	if (_phase == TID_PREPARE || _phase == TID_SAVE)
		(void)tid_ask(FPTEST_STOP);
	[self stopClocks];
	[self dismissViewControllerAnimated:YES completion:nil];
}

- (BOOL)prefersHomeIndicatorAutoHidden { return NO; }
- (UIInterfaceOrientationMask)supportedInterfaceOrientations { return UIInterfaceOrientationMaskPortrait; }
@end

/* ---------------------------------------------------------------------------- the page */

@interface TIDListController : PSListController
@end

@implementation TIDListController

- (NSArray *)specifiers
{
	if (!_specifiers) {
		struct hakios_finger_status s;
		BOOL can = tid_status(&s);
		NSMutableArray *a = [NSMutableArray array];
		PSSpecifier *group = [PSSpecifier groupSpecifierWithName:@"Fingerprints"];

		if (can && tid_can_unlock()) {
			PSSpecifier *u = [PSSpecifier preferenceSpecifierNamed:@"iPhone Unlock" target:self set:@selector(setUnlock:specifier:)
			    get:@selector(unlock:) detail:Nil cell:CELL_SWITCH edit:Nil];
			u.identifier = @"TID_UNLOCK";
			PSSpecifier *use = [PSSpecifier groupSpecifierWithName:@"Use Fingerprint For:"];
			/* (the lock screen's rule: a new finger counts once the passcode was entered, src/inject_sb.c) */
			[use setProperty:tid_passcode() ? @"After you add a finger, and after a restart, the lock screen asks for your passcode once." :
			    @"With no passcode your fingerprint opens the screen by itself; set a passcode and it opens it after you enter the passcode once." forKey:@"footerText"];
			[a addObject:use];
			[a addObject:u];
		} else {
			[group setProperty:!can ? @"This version of the S9's software can't save a fingerprint from Settings yet." :
			    @"A fingerprint can't unlock the phone yet. That part is still being built." forKey:@"footerText"];
		}
		[a addObject:group];
		if (can && s.saved) {
			PSSpecifier *f = [PSSpecifier preferenceSpecifierNamed:@"Finger 1" target:self set:NULL get:NULL detail:Nil cell:CELL_STATIC edit:Nil];
			f.identifier = @"TID_FINGER";
			[a addObject:f];
			PSSpecifier *d = [PSSpecifier preferenceSpecifierNamed:@"Delete Fingerprint" target:self set:NULL get:NULL detail:Nil cell:CELL_BUTTON edit:Nil];
			d.identifier = @"TID_DELETE";
			d.buttonAction = @selector(forget);
			[a addObject:[PSSpecifier groupSpecifierWithName:nil]];
			[a addObject:d];
		} else {
			PSSpecifier *n = [PSSpecifier preferenceSpecifierNamed:@"Add a Fingerprint…" target:self set:NULL get:NULL detail:Nil cell:CELL_BUTTON edit:Nil];
			n.identifier = @"TID_ADD";
			n.buttonAction = @selector(add);
			[n setProperty:@(can) forKey:@"enabled"];
			[a addObject:n];
		}
		_specifiers = a;
	}
	return _specifiers;
}

- (void)viewDidLoad
{
	[super viewDidLoad];
	self.title = tid_demo() ? @"Fingerprints (DEMO)" : @"Fingerprints";
}

/* -[PSListController reloadSpecifiers] keeps the _specifiers it was given once, and ours are built the first time they are asked for:
   so they have to be thrown away, or the page shows what was saved when it was opened, not what is saved now. */
- (void)tid_reload
{
	_specifiers = nil;
	[self reloadSpecifiers];
}

- (void)viewWillAppear:(BOOL)animated
{
	[self tid_reload];
	[super viewWillAppear:animated];
}

- (id)unlock:(PSSpecifier *)specifier
{
	(void)specifier;
	return @(tid_unlock_on());
}

- (void)setUnlock:(id)value specifier:(PSSpecifier *)specifier
{
	(void)specifier;
	CFPreferencesSetAppValue(CFSTR("unlock"), [value boolValue] ? kCFBooleanTrue : kCFBooleanFalse, TID_PREFS);
	CFPreferencesAppSynchronize(TID_PREFS);
	tid_changed();
}

- (void)add
{
	TIDEnrolController *c = [[TIDEnrolController alloc] init];

	c.modalPresentationStyle = UIModalPresentationFullScreen;
	[self presentViewController:c animated:YES completion:nil];
}

- (void)forget
{
	UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Delete this fingerprint?" message:nil preferredStyle:UIAlertControllerStyleActionSheet];

	[a addAction:[UIAlertAction actionWithTitle:@"Delete Fingerprint" style:UIAlertActionStyleDestructive handler:^(UIAlertAction *action) {
		(void)action;
		int error = tid_ask(FPTEST_FORGET);
		if (!error) {
			tid_changed();
		} else {
			UIAlertController *b = [UIAlertController alertControllerWithTitle:@"It wasn't deleted"
			    message:error == EBUSY ? @"The scanner is busy. Try again when its test is over." : @"The scanner didn't answer." preferredStyle:UIAlertControllerStyleAlert];
			[b addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
			[self presentViewController:b animated:YES completion:nil];
		}
		[self tid_reload];
	}]];
	[a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
	[self presentViewController:a animated:YES completion:nil];
}
@end

/* ----------------------------------------------------------------------------- the row */

/* white ridges on red, 29 points, as Settings' other icons */
static UIImage *
row_icon(void)
{
	UIGraphicsImageRenderer *r = [[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(29, 29)];

	return [r imageWithActions:^(UIGraphicsImageRendererContext *context) {
		CGContextRef c = context.CGContext;
		[[UIColor colorWithRed:1 green:.216 blue:.314 alpha:1] setFill];
		[[UIBezierPath bezierPathWithRoundedRect:CGRectMake(0, 0, 29, 29) cornerRadius:6.5] fill];
		CGContextTranslateCTM(c, 14.5, 14.5);
		[[UIColor whiteColor] setStroke];
		CGContextSetLineCap(c, kCGLineCapRound);
		CGContextSetLineWidth(c, 1.35);
		for (int i = 1; i <= 4; i++) {
			static const CGFloat legs[] = { 5.8, 5.4, 4.4, 2.9 };
			CGFloat q = 2.05 * i;
			CGContextMoveToPoint(c, -q, legs[i - 1] - .8);
			CGContextAddLineToPoint(c, -q, -.8);
			CGContextAddArc(c, 0, -.8, q, M_PI, 0, 0);
			CGContextAddLineToPoint(c, q, legs[i - 1] - .8);
			CGContextStrokePath(c);
		}
	}];
}

static IMP root_specifiers;

/*
 * Settings puts some rows in later (Emergency SOS, Exposure Notifications), each right below the passcode's, and then ours
 * is no longer there: put back, with the list's own calls and not while the list is being asked for.
 */
static BOOL row_moving;

static void
move_row_later(PSListController *self, PSSpecifier *row, NSString *below)
{
	static BOOL asked;
	static int moves;

	if (asked || moves >= 8 || !NSThread.isMainThread)
		return;
	asked = YES;
	moves++;
	dispatch_async(dispatch_get_main_queue(), ^{
		row_moving = YES;
		[self removeSpecifier:row];
		[self insertSpecifier:row afterSpecifierID:below];
		row_moving = NO;
		asked = NO;
	});
}

static NSArray *
root_with_row(PSListController *self, SEL cmd)
{
	NSArray *a = ((NSArray *(*)(id, SEL))root_specifiers)(self, cmd);
	NSUInteger at = NSNotFound, i = 0;
	NSString *below = nil;

	if (row_moving || ![a isKindOfClass:[NSMutableArray class]])
		return a;
	for (PSSpecifier *s in a) {
		NSString *name = s.identifier;
		if ([name isEqualToString:@"HAKIOS_TOUCHID"]) {
			if (below && at != i)
				move_row_later(self, s, below);
			return a;
		}
		if ([name containsString:@"PASSCODE"] && at == NSNotFound) {
			at = i + 1;
			below = name;
		}
		i++;
	}
	if (at == NSNotFound) {                         /* no passcode row: below General's group, or not at all */
		i = 0;
		for (PSSpecifier *s in a) {
			i++;
			if ([s.identifier isEqualToString:@"DISPLAY"])
				at = i;
		}
	}
	if (at == NSNotFound)
		return a;
	PSSpecifier *row = [PSSpecifier preferenceSpecifierNamed:@"Fingerprints" target:self set:NULL get:NULL detail:[TIDListController class] cell:CELL_LINK edit:Nil];
	row.identifier = @"HAKIOS_TOUCHID";
	[row setProperty:row_icon() forKey:@"iconImage"];
#ifdef TOUCHID_TEST_PLACE                               /* for trying move_row_later() */
	at += 2;
#endif
	[(NSMutableArray *)a insertObject:row atIndex:at];
	return a;
}

__attribute__((constructor))
static void
touchid_init(void)
{
	Class root;
	Method method;

	if (scion_boot_arg_is("touchid", "0"))
		return;
	dlopen("/System/Library/PrivateFrameworks/PreferencesUI.framework/PreferencesUI", RTLD_NOW);
	root = objc_getClass("PSUIPrefsListController");
	method = root ? class_getInstanceMethod(root, @selector(specifiers)) : NULL;
	if (!method) {
		say("hakios: touchid: no -[PSUIPrefsListController specifiers]: no Touch ID row in Settings\n");
		return;
	}
	root_specifiers = method_getImplementation(method);
	/* (a method of its superclass must not be changed for every list) */
	if (!class_addMethod(root, @selector(specifiers), (IMP)root_with_row, method_getTypeEncoding(method)))
		method_setImplementation(method, (IMP)root_with_row);
	say("hakios: touchid: the Touch ID row is in Settings\n");
}
