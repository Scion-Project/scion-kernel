/* SPDX-License-Identifier: MIT-0 */
/*
 * calls_lib_test.m: ph.dylib's calls (userland/src/phone/ios/calls_provider.m) on a Mac, between a made-up daemon and made-up classes
 * with the names and methods CallKit has on iOS 27 as far as the library uses them. What it cannot say: whether the real ones do as
 * these do. Its program is named callservicesd, as the library asks. usage: tools/phone-ios-test.sh
 */
#import "lib_test.h"

static NSMutableString *told;           /* what CallKit was told */
static NSError *refuse;
static NSUUID *incoming;

@interface CXCallUpdate : NSObject
@property (strong) id remoteHandle;
@property BOOL hasVideo, supportsHolding, supportsGrouping, supportsUngrouping, supportsDTMF;
@end
@implementation CXCallUpdate
@end
@interface CXHandle : NSObject
@property NSInteger type;
@property (copy) NSString *value;
@end
@implementation CXHandle
- (id)initWithType:(NSInteger)type value:(NSString *)value { self = [super init]; _type = type; _value = value; return self; }
@end
@interface CXProviderConfiguration : NSObject
@property BOOL supportsVideo, supportsVoicemail, supportsEmergency, supportsAudioOnly, supportsRinging, includesCallsInRecents;
@property NSUInteger maximumCallGroups, maximumCallsPerCallGroup;
@property (strong) NSSet *supportedHandleTypes;
@end
@implementation CXProviderConfiguration
- (id)initWithLocalizedName:(NSString *)name { return [super init]; }
@end

@interface CXCallAction : NSObject
@property (strong) NSUUID *callUUID;
@property BOOL isComplete, failed;
@property (strong) id handle;
@property (copy) NSString *digits;
@property (getter=isMuted) BOOL muted;
@end
@implementation CXCallAction
- (void)fulfill { CHECK(!_isComplete); _isComplete = YES; }
- (void)fail { CHECK(!_isComplete); _isComplete = _failed = YES; }
@end
@interface CXStartCallAction : CXCallAction @end
@implementation CXStartCallAction @end
@interface CXAnswerCallAction : CXCallAction @end
@implementation CXAnswerCallAction @end
@interface CXEndCallAction : CXCallAction @end
@implementation CXEndCallAction @end
@interface CXSetMutedCallAction : CXCallAction @end
@implementation CXSetMutedCallAction @end
@interface CXPlayDTMFCallAction : CXCallAction @end
@implementation CXPlayDTMFCallAction @end

@interface NSObject (Delegate)
- (void)provider:(id)p performEndCallAction:(id)action;
@end
@interface CXProvider : NSObject
@property (strong) CXProviderConfiguration *configuration;
@property (strong) id mine;
@property bool finds;                   /* finds its delegate, as the real one does not */
- (void)performAction:(id)action;
@end
@implementation CXProvider
- (id)initWithConfiguration:(id)c callSource:(id)source { self = [super init]; _configuration = c; return self; }
- (void)setDelegate:(id)d queue:(dispatch_queue_t)q { CHECK(q != nil); _mine = d; }
- (void)performAction:(id)action
{
	if (_finds) {
		[_mine provider:self performEndCallAction:action];
	}
}
- (void)reportNewIncomingCallWithUUID:(NSUUID *)u update:(CXCallUpdate *)update completion:(void (^)(NSError *))done
{
	incoming = u;
	CHECK(!update.supportsHolding && !update.hasVideo && update.supportsDTMF && ((CXHandle *)update.remoteHandle).type == 2);
	[told appendFormat:@"new %@;", [update.remoteHandle value]];
	done(refuse);
}
- (void)reportCallWithUUID:(NSUUID *)u updated:(id)update { [told appendString:@"updated;"]; }
- (void)reportCallWithUUID:(NSUUID *)u endedAtDate:(NSDate *)d reason:(NSInteger)r { [told appendFormat:@"ended %ld;", (long)r]; }
- (void)reportOutgoingCallWithUUID:(NSUUID *)u startedConnectingAtDate:(NSDate *)d { [told appendString:@"connecting;"]; }
- (void)reportOutgoingCallWithUUID:(NSUUID *)u connectedAtDate:(NSDate *)d { [told appendString:@"connected;"]; }
@end
@interface CXInProcessProvider : CXProvider @end
@implementation CXInProcessProvider @end

@interface CXInProcessCallSource : NSObject
@property (copy) NSString *identifier;
@property (strong) CXProvider *provider;
@property (strong) dispatch_queue_t queue;
@property BOOL connected;
@end
@implementation CXInProcessCallSource
- (id)initWithIdentifier:(NSString *)i bundleIdentifier:(NSString *)b { self = [super init]; _identifier = i; return self; }
@end
@interface CXCallSourceManager : NSObject
@property (strong) dispatch_queue_t queue;
@property (strong) NSMutableArray<CXInProcessCallSource *> *callSources;
@end
@implementation CXCallSourceManager
- (id)initWithDelegate:(id)d queue:(dispatch_queue_t)q { self = [super init]; _queue = q; _callSources = [NSMutableArray array]; return self; }
- (void)addCallSource:(id)s { [_callSources addObject:s]; }
- (id)callSourceWithIdentifier:(NSString *)i
{
	for (CXInProcessCallSource *s in _callSources) {
		if ([s.identifier isEqual:i]) {
			return s;
		}
	}
	return nil;
}
@end

static CXProvider *provider;

static CXCallAction *
act(Class class, NSUUID *uuid, NSString *number)
{
	CXCallAction *a = [[class alloc] init];

	a.callUUID = uuid;
	a.handle = [[CXHandle alloc] initWithType:2 value:number];
	a.digits = number;
	a.muted = YES;
	[provider performAction:a];
	turn(0.1);
	return a;
}

static bool
was(NSString *what)
{
	bool same = [told isEqual:what];

	if (!same) {
		fprintf(stderr, "told: %s, not %s\n", told.UTF8String, what.UTF8String);
	}
	[told setString:@""];
	return same;
}

int
main(void)
{
	@autoreleasepool {
		CXCallSourceManager *manager;
		CXCallAction *a, *b;
		NSUUID *u = [NSUUID UUID];

		told = [NSMutableString string];
		manager = [[CXCallSourceManager alloc] initWithDelegate:nil queue:dispatch_queue_create("m", DISPATCH_QUEUE_SERIAL)];
		turn(2.6);
		CHECK(manager.callSources.count == 0);          /* no daemon: nothing of ours */
		open_door();
		let_in(5);
		CHECK([heard() isEqual:@"H calls\n"] && manager.callSources.count == 0);
		say("S 3 6 3 3 4 -90 3 10 1 1 1 27201 -\n");
		CHECK(manager.callSources.count == 1 && manager.callSources[0].connected);
		provider = manager.callSources[0].provider;
		CHECK(!provider.configuration.supportsEmergency && provider.configuration.includesCallsInRecents);

		/* a call out: "(087) 123-4567,,1", the state first, then the answer to the dialling */
		a = act(CXStartCallAction.class, u, @"(087) 123-4567,,1");
		CHECK([heard() isEqual:@"D 0871234567\n"] && !a.isComplete);
		b = act(CXStartCallAction.class, [NSUUID UUID], @"1");
		CHECK(b.failed && [heard() isEqual:@""]);
		say("C 4 0 1 0 0871234567\nF D ok 4\n");
		CHECK(a.isComplete && !a.failed && was(@"connecting;updated;"));
		say("C 4 1 1 0 0871234567\nC 4 4 1 0 0871234567\nC 4 4 1 0 0871234567\n");
		CHECK(was(@"connected;"));
		a = act(CXPlayDTMFCallAction.class, u, @"1 #");
		CHECK(a.isComplete && [heard() isEqual:@"T 4 1\nT 4 #\n"]);
		a = act(CXSetMutedCallAction.class, u, nil);
		CHECK(a.isComplete && [heard() isEqual:@"U 1\n"]);
		a = act(CXEndCallAction.class, u, nil);
		CHECK(a.isComplete && [heard() isEqual:@"E 4\n"]);
		say("C 4 6 1 1 0871234567\n");
		CHECK(was(@""));                                /* iOS ended it itself */

		/* not dialled: an emergency number */
		a = act(CXStartCallAction.class, u, @"112");
		CHECK([heard() isEqual:@"D 112\n"]);
		say("F D emergency 0\n");
		CHECK(a.failed && was(@""));
		/* hung up before the daemon has said its number */
		a = act(CXStartCallAction.class, u, @"1");
		b = act(CXEndCallAction.class, u, nil);
		CHECK(b.isComplete && [heard() isEqual:@"D 1\n"]);
		say("F D ok 5\n");
		CHECK([heard() isEqual:@"E 5\n"]);
		say("C 5 6 1 1 1\n");
		(void)was(@"updated;");

		/* calls in: answered and ended there; not answered; not wanted by iOS; the action by both ways once */
		say("C 6 2 0 0 +353871234567\n");
		CHECK(was(@"new +353871234567;"));
		a = act(CXAnswerCallAction.class, incoming, nil);
		CHECK(a.isComplete && [heard() isEqual:@"A 6\n"]);
		say("C 6 4 0 0 +353871234567\nC 6 6 0 1 +353871234567\n");
		CHECK(was(@"ended 2;"));
		say("C 7 2 0 0 -\nC 7 6 0 1 -\n");
		CHECK(was(@"new ;ended 3;"));
		refuse = [NSError errorWithDomain:@"x" code:3 userInfo:nil];
		say("C 8 2 0 0 -\n");
		CHECK(was(@"new ;") && [heard() isEqual:@"E 8\n"]);
		refuse = nil;
		say("C 8 6 0 1 -\nC 9 2 0 0 -\n");
		CHECK(was(@"new ;"));
		provider.finds = true;
		a = act(CXEndCallAction.class, incoming, nil);
		CHECK(a.isComplete && [heard() isEqual:@"E 9\n"]);
		provider.finds = false;
		say("C 9 6 0 1 -\n");

		/* one from before: ended; and the daemon goes away in a call */
		say("C 10 4 1 0 1\nC 11 6 1 1 1\n");
		CHECK(was(@"") && [heard() isEqual:@"E 10\n"]);
		say("C 12 2 0 0 -\n");
		CHECK(was(@"new ;"));
		close(client);
		turn(0.2);
		CHECK(was(@"ended 1;"));
		a = act(CXStartCallAction.class, u, @"1");
		CHECK(a.failed);
		let_in(5);
		CHECK([heard() isEqual:@"H calls\n"]);
		say("S 3 6 3 3 4 -90 3 10 1 1 1 27201 -\nC 13 2 0 0 -\n");
		CHECK(was(@"new ;") && manager.callSources.count == 1);
		printf("calls_lib_test: %u checks, PASS\n", checks);
	}
	return 0;
}
