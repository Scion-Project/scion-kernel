/* SPDX-License-Identifier: MIT-0 */
/*
 * texts_lib_test.m: ph.dylib's texts (userland/src/phone/ios/texts.m) on a Mac, between a made-up daemon and made-up classes with the
 * names and methods imagent's have on iOS 27 as far as the library uses them. What it cannot say: whether the real ones do as these
 * do. Its program is named imagent, as the library asks. usage: tools/phone-ios-test.sh
 */
#import "lib_test.h"
#include <fcntl.h>

static NSMutableString *told;
static bool slow;                       /* the session is not done with a text yet */
static void (^waiting)(void);

@interface CTPhoneNumber : NSObject
@property (copy) NSString *digits;
@end
@implementation CTPhoneNumber
+ (id)phoneNumberWithDigits:(NSString *)d countryCode:(NSString *)c { CTPhoneNumber *n = [[self alloc] init]; CHECK(c.length == 2); n.digits = d; return n; }
@end
@interface CTMessage : NSObject
@property (strong) CTPhoneNumber *sender;
@property (strong) NSDate *date;
@property (copy) NSString *text;
@property unsigned messageId;
@end
@implementation CTMessage
- (id)initWithDate:(NSDate *)d { self = [super init]; _date = d; return self; }
- (void)addText:(NSString *)t { _text = t; }
@end
@interface Item : NSObject
@property (copy) NSString *plainBody, *guid;
@property unsigned errorCode;
@end
@implementation Item
@end

@interface SMSServiceSession : NSObject
- (void)sendMessage:(id)m toChat:(id)c style:(unsigned char)s;
@end
@implementation SMSServiceSession
- (id)_convertCTMessageToDictionary:(CTMessage *)m requiresUpload:(bool *)u
{
	return m.text.length != 0 ? @{ @"t": [NSString stringWithFormat:@"%@ %@ %.0f", m.sender.digits, m.text, m.date.timeIntervalSince1970] } : nil;
}
- (void)_processReceivedDictionary:(NSDictionary *)d storageContext:(id)c receivedViaRelay:(BOOL)r withCompletionBlock:(void (^)(void))done
{
	[told appendFormat:@"%@;", d[@"t"]];
	if (slow) {
		waiting = done;
	} else {
		done();
	}
}
- (void)didSendMessage:(Item *)m forChat:(id)c style:(unsigned char)s { [told appendFormat:@"%@ sent %u;", m.guid, m.errorCode]; }
- (BOOL)didReceiveMessageDeliveryReceiptForMessageID:(id)g date:(NSDate *)d { [told appendFormat:@"%@ arrived;", g]; return YES; }
- (void)sendMessage:(id)m toChat:(id)c style:(unsigned char)s { [told appendString:@"Apple's;"]; }
@end
static SMSServiceSession *session;
@interface IMDAccountController : NSObject @end
@implementation IMDAccountController
+ (id)sharedAccountController { static id one; return one = one ?: [[self alloc] init]; }
- (id)anySessionForServiceName:(NSString *)n { return [n isEqual:@"SMS"] ? session : nil; }
@end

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

static Item *
send_one(NSString *guid, NSString *text, id chat, unsigned char style)
{
	Item *i = [[Item alloc] init];

	i.guid = guid;
	i.plainBody = text;
	i.errorCode = 9;
	[session sendMessage:i toChat:chat style:style];
	return i;
}

int
main(void)
{
	@autoreleasepool {
		NSString *line;
		unsigned tag;

		told = [NSMutableString string];
		session = [[SMSServiceSession alloc] init];
		unlink(PHONE_BLASTDOOR);
		turn(0.3);
		(void)send_one(@"a", @"x", @"+3531", '-');
		CHECK(was(@"Apple's;"));                        /* no daemon ever: not ours */
		open_door();
		let_in(5);
		CHECK([heard() isEqual:@"H texts\n"]);
		say("S 3 6 3 3 4 -90 3 10 1 1 1 27201 -\n");

		/* a text while Messages cannot take one: kept, not said to be taken */
		say("M 5 1790000000 2b33353331 48c3a9\n");
		CHECK(was(@"") && [heard() isEqual:@""]);
		close(open(PHONE_BLASTDOOR, O_CREAT | O_WRONLY, 0600));
		slow = true;
		say("M 5 1790000000 2b33353331 48c3a9\n");
		CHECK(was(@"+3531 Hé 1790000000;") && [heard() isEqual:@""]);  /* only when the session is done with it */
		waiting();
		CHECK([heard() isEqual:@"K 5\n"]);
		slow = false;
		say("M 5 1790000000 2b33353331 48c3a9\n");
		CHECK(was(@"") && [heard() isEqual:@"K 5\n"]);  /* the K was lost: not shown twice */
		say("M 6 1790000000 414243 -\n");
		CHECK(was(@"") && [heard() isEqual:@""]);       /* nothing could be made of it */

		/* texts out */
		(void)send_one(@"b", @"Hé", @"SMS;-;+353 (87) 1", '-');
		line = heard();
		CHECK(sscanf(line.UTF8String, "X %u ", &tag) == 1 && [line hasSuffix:@" +353871 48c3a9\n"] && was(@""));
		say([NSString stringWithFormat:@"R %u ok 0\n", tag].UTF8String);
		CHECK(was(@"b sent 0;"));
		say([NSString stringWithFormat:@"V %u ok\n", tag].UTF8String);
		CHECK(was(@"b arrived;"));
		say([NSString stringWithFormat:@"V %u ok\nR %u ok 0\n", tag, tag].UTF8String);
		CHECK(was(@""));
		(void)send_one(@"c", @"x", @"1", '-');
		say([NSString stringWithFormat:@"R %u unknown 0\n", tag + 1].UTF8String);
		CHECK(was(@"c sent 4;"));
		(void)heard();
		/* what cannot go says so at once */
		(void)send_one(@"d", @"x", @"1", '+');
		(void)send_one(@"e", @"x\uFFFC", @"1", '-');
		(void)send_one(@"f", @"x", @"a@b.c", '-');
		CHECK([heard() isEqual:@""] && was(@"d sent 4;e sent 4;f sent 4;"));
		/* the daemon goes away with one in its hands */
		(void)send_one(@"g", @"x", @"1", '-');
		(void)heard();
		close(client);
		turn(0.2);
		CHECK(was(@"g sent 4;"));
		(void)send_one(@"h", @"x", @"1", '-');
		turn(0.1);
		CHECK(was(@"h sent 4;"));
		printf("texts_lib_test: %u checks, PASS\n", checks);
	}
	return 0;
}
