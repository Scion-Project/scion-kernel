/* SPDX-License-Identifier: MIT-0 */
/*
 * calls_provider.m: iOS's calls from scion-phoned, inside callservicesd. On an iPhone CommCenter is a provider of calls to CallKit, by
 * the name "com.apple.coretelephony"; there is no CommCenter here, so a source of that name is made in callservicesd itself and put
 * into its list. iOS then rings, dials and keeps the list of recent calls as it does for any provider.
 *
 * That this way in works on iOS 27, which classes and methods it takes, and that CallKit gives an in-process provider's actions to
 * nobody (performAction: below) was found by ios-hyper's components/calls/inject_calls.m (APSL-2.0, NOTICE); this file is written anew.
 *
 * NO EMERGENCY CALLS: the source says that it has none, and the daemon refuses the numbers and tells the user. docs/pixel10-cellular.md.
 */
#import "phone_lib.h"

#define PHONE_NUMBER_HANDLE     2
enum { ENDED_FAILED = 1, ENDED_THERE = 2, ENDED_UNANSWERED = 3 };                                       /* CXCallEndedReason */
enum { DIALING, ALERTING, INCOMING, WAITING, ACTIVE, HELD, ENDED };                                     /* phone.h's */

@interface NSObject (PhoneCallKit)
- (id)initWithIdentifier:(NSString *)identifier bundleIdentifier:(NSString *)bundle;
- (id)initWithLocalizedName:(NSString *)name;
- (id)initWithConfiguration:(id)configuration callSource:(id)source;
- (id)initWithType:(NSInteger)type value:(NSString *)value;
- (id)callSourceWithIdentifier:(NSString *)identifier;
- (void)addCallSource:(id)source;
- (id)provider;
- (void)setProvider:(id)provider;
- (void)setConnected:(BOOL)yes;
- (void)setDelegate:(id)delegate queue:(dispatch_queue_t)queue;
- (void)setSupportsVideo:(BOOL)yes;
- (void)setSupportsVoicemail:(BOOL)yes;
- (void)setSupportsEmergency:(BOOL)yes;
- (void)setSupportsAudioOnly:(BOOL)yes;
- (void)setSupportsRinging:(BOOL)yes;
- (void)setIncludesCallsInRecents:(BOOL)yes;
- (void)setMaximumCallGroups:(NSUInteger)n;
- (void)setMaximumCallsPerCallGroup:(NSUInteger)n;
- (void)setSupportedHandleTypes:(NSSet *)types;
- (void)setRemoteHandle:(id)handle;
- (void)setHasVideo:(BOOL)yes;
- (void)setSupportsHolding:(BOOL)yes;
- (void)setSupportsGrouping:(BOOL)yes;
- (void)setSupportsUngrouping:(BOOL)yes;
- (void)setSupportsDTMF:(BOOL)yes;
- (void)reportNewIncomingCallWithUUID:(NSUUID *)uuid update:(id)update completion:(void (^)(NSError *))done;
- (void)reportCallWithUUID:(NSUUID *)uuid updated:(id)update;
- (void)reportCallWithUUID:(NSUUID *)uuid endedAtDate:(NSDate *)date reason:(NSInteger)reason;
- (void)reportOutgoingCallWithUUID:(NSUUID *)uuid startedConnectingAtDate:(NSDate *)date;
- (void)reportOutgoingCallWithUUID:(NSUUID *)uuid connectedAtDate:(NSDate *)date;
- (NSUUID *)callUUID;
- (id)handle;
- (NSString *)value;
- (NSString *)digits;
- (BOOL)isMuted;
- (void)fulfill;
- (void)fail;
@end

@interface PhoneCall : NSObject
@property unsigned number;                      /* the daemon's; 0: not said yet */
@property (strong) NSUUID *uuid;
@property (strong) id start;                    /* iOS's wish to dial, until the daemon has said what became of it */
@property bool outgoing, connecting, active, endedHere;
@end
@implementation PhoneCall
@end

@interface PhoneCalls : NSObject
@end

static PhoneCalls *calls;
static id manager, provider;
static dispatch_queue_t manager_queue;

static void add_source(void);

@implementation PhoneCalls {
	dispatch_queue_t _queue;
	PhoneLink *_link;
	NSMutableArray<PhoneCall *> *_list;
	NSHashTable *_seen;                     /* actions that were dealt with: CallKit's own way and ours can both bring one */
}

- (dispatch_queue_t)queue
{
	return _queue;
}

- (instancetype)init
{
	if ((self = [super init]) != nil) {
		_queue = dispatch_queue_create("org.scion.phone.calls", DISPATCH_QUEUE_SERIAL);
		_list = [NSMutableArray array];
		_seen = [NSHashTable weakObjectsHashTable];
	}
	return self;
}

- (void)begin
{
	__weak PhoneCalls *me = self;

	_link = [[PhoneLink alloc] initAs:"calls" queue:_queue line:^(char *line) { [me line:line]; } lost:^{ [me lost]; }];
}

- (PhoneCall *)numbered:(unsigned)number
{
	for (PhoneCall *c in _list) {
		if (c.number == number) {
			return c;
		}
	}
	return nil;
}

- (PhoneCall *)of:(id)action
{
	for (PhoneCall *c in _list) {
		if ([c.uuid isEqual:[action callUUID]]) {
			return c;
		}
	}
	return nil;
}

- (id)about:(const char *)number
{
	id update = [[objc_getClass("CXCallUpdate") alloc] init];

	if (number != NULL) {
		[update setRemoteHandle:[[objc_getClass("CXHandle") alloc] initWithType:PHONE_NUMBER_HANDLE
		    value:strcmp(number, "-") != 0 ? @(number) : @""]];
	}
	[update setHasVideo:NO];
	[update setSupportsHolding:NO];
	[update setSupportsGrouping:NO];
	[update setSupportsUngrouping:NO];
	[update setSupportsDTMF:YES];
	return update;
}

/* ---- what the daemon says ---- */

- (void)line:(char *)line
{
	unsigned id_, state, outgoing, end;
	char number[64], what, result[16];

	if (provider == nil) {
		/* the first word of the daemon's: only now, so that a phone without one has no source of calls that leads nowhere */
		dispatch_sync(manager_queue, ^{
			@try {
				add_source();
			} @catch (NSException *e) {
				ph_say("no calls: %s", e.name.UTF8String);
			}
		});
	}
	if (provider == nil) {
		return;
	}
	if (sscanf(line, "C %u %u %u %u %63s", &id_, &state, &outgoing, &end, number) == 5 && state <= ENDED) {
		[self call:id_ state:state outgoing:outgoing end:end number:number];
	} else if (sscanf(line, "F D %15s %u", result, &id_) == 2) {
		[self dialled:strcmp(result, "ok") == 0 ? id_ : 0 result:result];
	} else if (sscanf(line, "F %c %15s", &what, result) == 2) {
		ph_say("the modem did not do it (%c): %s", what, result);
	}
}

/* the one that iOS wants dialled and that has no number of the daemon's yet: there is one at most, the daemon dials no second */
- (PhoneCall *)starting
{
	for (PhoneCall *c in _list) {
		if (c.number == 0) {
			return c;
		}
	}
	return nil;
}

- (void)dialled:(unsigned)number result:(const char *)result
{
	PhoneCall *c = [self starting] ?: [self numbered:number];

	if (c == nil || c.start == nil) {
		return;
	}
	if (number == 0) {
		ph_say("not dialled: %s", result);
		[c.start fail];
		[_list removeObject:c];
		return;
	}
	c.number = number;
	[c.start fulfill];
	c.start = nil;
	[provider reportCallWithUUID:c.uuid updated:[self about:NULL]];
	if (c.endedHere) {                      /* hung up in the meantime */
		[_link say:[NSString stringWithFormat:@"E %u", number]];
	}
}

- (void)call:(unsigned)number state:(unsigned)state outgoing:(bool)outgoing end:(unsigned)end number:(const char *)who
{
	PhoneCall *c = [self numbered:number];
	NSDate *now = [NSDate date];

	if (c == nil && outgoing && (c = [self starting]) != nil) {
		c.number = number;                      /* (its state comes before the answer to the dialling) */
	}
	if (c == nil && state == ENDED) {
		return;
	}
	if (c == nil && state != INCOMING && state != WAITING) {
		/* it began before this program did (it crashed, or was started again): nobody can see it, so it must not go on */
		ph_say("a call nobody here knows: ended");
		[_link say:[NSString stringWithFormat:@"E %u", number]];
		return;
	}
	if (c == nil) {
		c = [[PhoneCall alloc] init];
		c.number = number;
		c.uuid = [NSUUID UUID];
		[_list addObject:c];
		ph_say("a call comes in");
		[provider reportNewIncomingCallWithUUID:c.uuid update:[self about:who] completion:^(NSError *error) {
			if (error == nil) {
				return;
			}
			/* iOS does not want it: silenced by a Focus, a blocked number */
			ph_say("iOS does not take the call (%ld)", (long)error.code);
			dispatch_async(self->_queue, ^{
				c.endedHere = true;
				[self->_link say:[NSString stringWithFormat:@"E %u", number]];
			});
		}];
	}
	if (c.outgoing && !c.connecting && state <= ALERTING) {
		c.connecting = true;
		[provider reportOutgoingCallWithUUID:c.uuid startedConnectingAtDate:now];
	}
	if (state == ACTIVE && !c.active) {
		c.active = true;
		if (c.outgoing) {
			[provider reportOutgoingCallWithUUID:c.uuid connectedAtDate:now];
		}
	}
	if (state == ENDED) {
		ph_say("a call ended (%u)", end);
		[self over:c failed:end != 1];
	}
}

- (void)over:(PhoneCall *)c failed:(bool)failed
{
	if (c.start != nil) {
		[c.start fail];
	} else if (!c.endedHere) {
		[provider reportCallWithUUID:c.uuid endedAtDate:[NSDate date]
		    reason:failed ? ENDED_FAILED : !c.active && !c.outgoing ? ENDED_UNANSWERED : ENDED_THERE];
	}
	[_list removeObject:c];
}

- (void)lost
{
	for (PhoneCall *c in [_list copy]) {
		[self over:c failed:true];
	}
}

/* ---- what iOS wants (CXProviderDelegate) ---- */

- (bool)first:(id)action
{
	if (action == nil || [_seen containsObject:action]) {
		return false;
	}
	[_seen addObject:action];
	return true;
}

- (void)providerDidReset:(id)p
{
	ph_say("iOS starts its calls anew: every call ended");
	for (PhoneCall *c in [_list copy]) {
		if (c.number != 0) {
			[_link say:[NSString stringWithFormat:@"E %u", c.number]];
		}
	}
	[_list removeAllObjects];
}

- (void)provider:(id)p performStartCallAction:(id)action
{
	NSString *value = [[action handle] value];
	NSMutableString *number = [NSMutableString string];
	PhoneCall *c;

	if (![self first:action]) {
		return;
	}
	for (NSUInteger i = 0; i < value.length; i++) {
		unichar u = [value characterAtIndex:i];

		if (u == ',' || u == ';') {
			break;                          /* (what is to be keyed after the call is up) */
		}
		if ((u >= '0' && u <= '9') || u == '*' || u == '#' || (u == '+' && number.length == 0)) {
			[number appendFormat:@"%C", u];
		}
	}
	if ([self starting] != nil || ![_link say:[@"D " stringByAppendingString:number.length != 0 ? number : @"-"]]) {
		ph_say("not dialled: %s", _link.up ? "one is being dialled" : "scion-phoned is not there");
		[action fail];
		return;
	}
	c = [[PhoneCall alloc] init];
	c.uuid = [action callUUID];
	c.outgoing = true;
	c.start = action;
	[_list addObject:c];
}

/* an order for a call the daemon has */
- (void)action:(id)action say:(NSString *)format, ...
{
	va_list ap;
	NSString *line;

	va_start(ap, format);
	line = [[NSString alloc] initWithFormat:format arguments:ap];
	va_end(ap);
	if ([_link say:line]) {
		[action fulfill];
	} else {
		[action fail];
	}
}

- (void)provider:(id)p performAnswerCallAction:(id)action
{
	if ([self first:action]) {
		[self action:action say:@"A %u", [self of:action].number];      /* (0: the daemon has none such, and says so) */
	}
}

- (void)provider:(id)p performEndCallAction:(id)action
{
	PhoneCall *c = [self of:action];

	if (![self first:action]) {
		return;
	}
	c.endedHere = true;
	if (c.number != 0) {
		[_link say:[NSString stringWithFormat:@"E %u", c.number]];
	}
	[action fulfill];                               /* always: the screen goes away, and the daemon sees to it that the call does */
}

- (void)provider:(id)p performSetMutedCallAction:(id)action
{
	if ([self first:action]) {
		[self action:action say:@"U %d", [action isMuted] ? 1 : 0];
	}
}

- (void)provider:(id)p performPlayDTMFCallAction:(id)action
{
	NSString *digits = [action digits];
	unsigned number = [self of:action].number;

	if (![self first:action]) {
		return;
	}
	for (NSUInteger i = 0; i < digits.length; i++) {
		unichar u = [digits characterAtIndex:i];

		if ((u >= '0' && u <= '9') || u == '*' || u == '#') {
			[_link say:[NSString stringWithFormat:@"T %u %C", number, u]];
		}
	}
	[action fulfill];
}

- (void)provider:(id)p performSetHeldCallAction:(id)action
{
	if ([self first:action]) {
		[action fail];
	}
}

@end

/* ---- into callservicesd ---- */

static IMP was_perform, was_init;

/*
 * CallKit finds no delegate on a provider that is in the process itself, and the action is performed by nobody. So ours are given
 * to the delegate here, which leaves out what it has seen already.
 */
static void
perform(id self, SEL _cmd, id action)
{
	static const struct {
		const char *class, *method;
	} way[] = {
		{ "CXStartCallAction", "provider:performStartCallAction:" }, { "CXAnswerCallAction", "provider:performAnswerCallAction:" },
		{ "CXEndCallAction", "provider:performEndCallAction:" }, { "CXSetMutedCallAction", "provider:performSetMutedCallAction:" },
		{ "CXPlayDTMFCallAction", "provider:performPlayDTMFCallAction:" }, { "CXSetHeldCallAction", "provider:performSetHeldCallAction:" },
	};

	((void (*)(id, SEL, id))was_perform)(self, _cmd, action);
	for (size_t i = 0; self == provider && i < sizeof(way) / sizeof(way[0]); i++) {
		if (strcmp(object_getClassName(action), way[i].class) == 0) {
			dispatch_async(calls.queue, ^{
				if (!ph_flag(action, "isComplete")) {
					((void (*)(id, SEL, id, id))objc_msgSend)(calls, sel_registerName(way[i].method), self, action);
				}
			});
		}
	}
}

static void
add_source(void)
{
	static bool tried;
	Class source_class = objc_getClass("CXInProcessCallSource"), provider_class = objc_getClass("CXInProcessProvider");
	Class configuration_class = objc_getClass("CXProviderConfiguration");
	id configuration, source;

	if (tried) {
		return;
	}
	tried = true;
	if (source_class == Nil || provider_class == Nil || configuration_class == Nil) {
		ph_say("this CallKit has no in-process provider: no calls");
		return;
	}
	if ([manager callSourceWithIdentifier:@"com.apple.coretelephony"] != nil) {
		ph_say("there is a source of the phone's calls already (CommCenter's): ours is not needed");
		return;
	}
	configuration = [[configuration_class alloc] initWithLocalizedName:@"Phone"];
	[configuration setSupportsVideo:NO];
	[configuration setSupportsVoicemail:NO];
	[configuration setSupportsEmergency:NO];
	[configuration setSupportsAudioOnly:YES];
	[configuration setSupportsRinging:YES];
	[configuration setIncludesCallsInRecents:YES];
	[configuration setMaximumCallGroups:2];
	[configuration setMaximumCallsPerCallGroup:1];
	[configuration setSupportedHandleTypes:[NSSet setWithObject:@(PHONE_NUMBER_HANDLE)]];
	source = [[source_class alloc] initWithIdentifier:@"com.apple.coretelephony" bundleIdentifier:@"com.apple.CommCenter"];
	if ([source valueForKey:@"queue"] == nil && [manager valueForKey:@"queue"] != nil) {
		[source setValue:[manager valueForKey:@"queue"] forKey:@"queue"];
	}
	[manager addCallSource:source];
	provider = [[provider_class alloc] initWithConfiguration:configuration callSource:source];
	if ([source provider] == nil) {
		[source setProvider:provider];
	}
	[provider setDelegate:calls queue:calls.queue];
	[source setConnected:YES];                      /* (as one of another process is once that has come) */
	ph_say("the phone's calls are %s", [manager callSourceWithIdentifier:@"com.apple.coretelephony"] == source ? "in iOS's list" : "NOT TAKEN");
}

/* the list of sources, caught as callservicesd makes it. Ours goes in when its own are in */
static id
manager_made(id self, SEL _cmd, id delegate, dispatch_queue_t queue)
{
	id made = ((id (*)(id, SEL, id, dispatch_queue_t))was_init)(self, _cmd, delegate, queue);

	if (made != nil && manager == nil) {
		manager = made;
		manager_queue = queue ?: dispatch_get_main_queue();
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * (int64_t)NSEC_PER_SEC), calls.queue, ^{ [calls begin]; });
	}
	return made;
}

void
ph_calls_start(void)
{
	calls = [[PhoneCalls alloc] init];
	if (!ph_replace("CXProvider", "performAction:", (IMP)perform, &was_perform) ||
	    !ph_replace("CXCallSourceManager", "initWithDelegate:queue:", (IMP)manager_made, &was_init)) {
		ph_say("this iOS is another one: no calls");
	}
}
