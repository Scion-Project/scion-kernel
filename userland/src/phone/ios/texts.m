/* SPDX-License-Identifier: MIT-0 */
/*
 * texts.m: Messages' texts from and to scion-phoned, inside imagent. A text that came is given to imagent's own session for SMS in the
 * form CommCenter would give it, and is forgotten by the daemon only after that session is done with it; one the user sends to one
 * number goes to the daemon, and the session is told what became of it. Groups, pictures (MMS) and addresses that are no numbers
 * cannot go: "Not Delivered" at once, rather than a bar that never ends.
 *
 * The way in (the session's methods, the error code that shows "Not Delivered") was found by ios-hyper's components/sms/inject_sms.m
 * (APSL-2.0, NOTICE); this file is written anew. The air's format of a text is the daemon's (sms_pdu.h).
 *
 * WHAT IS NOT DONE. imagent has a text read by MessagesBlastDoorService, which this root has switched off (tools/ios27/fullroot/steps.d/
 * 50-xpc-disable.sh). While it is off no text is taken from the daemon, which keeps them: handed over they would be lost.
 */
#import "phone_lib.h"
#include <unistd.h>

#ifndef BLASTDOOR                               /* (a test on a Mac has its own) */
#define BLASTDOOR "/System/Library/PrivateFrameworks/MessagesBlastDoorSupport.framework/XPCServices/MessagesBlastDoorService.xpc"
#endif
#define ONE_NUMBER      '-'                     /* the style of a chat with one other */
#define NOT_DELIVERED   4u

@interface NSObject (PhoneTexts)
+ (id)sharedAccountController;
- (id)anySessionForServiceName:(NSString *)name;
- (id)phoneNumberWithDigits:(NSString *)digits countryCode:(NSString *)country;
- (id)initWithDate:(NSDate *)date;
- (void)setSender:(id)sender;
- (void)addText:(NSString *)text;
- (void)setMessageId:(unsigned)n;
- (id)_convertCTMessageToDictionary:(id)message requiresUpload:(bool *)upload;
- (void)_processReceivedDictionary:(id)d storageContext:(id)context receivedViaRelay:(BOOL)relay withCompletionBlock:(void (^)(void))done;
- (void)didSendMessage:(id)message forChat:(id)chat style:(unsigned char)style;
- (void)setErrorCode:(unsigned)code;
- (BOOL)didReceiveMessageDeliveryReceiptForMessageID:(id)guid date:(NSDate *)date;
@end

/* one that the user sent */
@interface PhoneText : NSObject
@property (strong) id session, message, chat;
@property unsigned char style;
@property bool went;
@end
@implementation PhoneText
@end

static PhoneLink *phone;                        /* everything here is on the main queue, as imagent's session is */
static NSMutableDictionary<NSNumber *, PhoneText *> *sent;
static NSMutableIndexSet *handed;               /* the daemon's numbers of texts that were given to the session already */

/* ---- a text that came ---- */

static void
hand_over(unsigned number, double when, NSString *sender, NSString *text)
{
	Class accounts = objc_getClass("IMDAccountController"), message_class = objc_getClass("CTMessage"), number_class = objc_getClass("CTPhoneNumber");
	id session = [[accounts sharedAccountController] anySessionForServiceName:@"SMS"], message, from;
	NSString *country = NSLocale.currentLocale.countryCode.lowercaseString ?: @"us";
	NSDictionary *d;
	bool upload = false;

	if ([handed containsIndex:number]) {
		[phone say:[NSString stringWithFormat:@"K %u", number]];
		return;
	}
	if (message_class == Nil || number_class == Nil || ![session respondsToSelector:@selector(_convertCTMessageToDictionary:requiresUpload:)] ||
	    ![session respondsToSelector:@selector(_processReceivedDictionary:storageContext:receivedViaRelay:withCompletionBlock:)]) {
		ph_say("a text cannot be given to Messages (the session for SMS is %s): kept", session != nil ? "another one" : "not there");
		return;
	}
	from = [number_class phoneNumberWithDigits:sender countryCode:country];
	message = [[message_class alloc] initWithDate:[NSDate dateWithTimeIntervalSince1970:when]];
	[message setSender:from];
	[message addText:text];
	[message setMessageId:number];
	if ((d = [session _convertCTMessageToDictionary:message requiresUpload:&upload]) == nil) {
		ph_say("Messages makes nothing of a text: kept");
		return;
	}
	[session _processReceivedDictionary:d storageContext:nil receivedViaRelay:NO withCompletionBlock:^{
		dispatch_async(dispatch_get_main_queue(), ^{
			ph_say("text %u is with Messages", number);
			[handed addIndex:number];
			[phone say:[NSString stringWithFormat:@"K %u", number]];
		});
	}];
}

/* ---- a text that goes ---- */

static void
tell(PhoneText *t, bool went)
{
	@try {
		if ([t.message respondsToSelector:@selector(setErrorCode:)]) {
			[t.message setErrorCode:went ? 0 : NOT_DELIVERED];
		}
		[t.session didSendMessage:t.message forChat:t.chat style:t.style];
	} @catch (NSException *e) {
		ph_say("the session could not be told of a text: %s", e.name.UTF8String);
	}
}

/* "+353871234567" out of "SMS;-;+353871234567" and the like; nil: not one number */
static NSString *
number_of(id chat)
{
	NSString *name = [chat isKindOfClass:NSString.class] ? chat : (ph_get(chat, "chatIdentifier") ?: ph_get(chat, "identifier"));
	NSMutableString *number = [NSMutableString string];

	if (![name isKindOfClass:NSString.class]) {
		return nil;
	}
	name = [name componentsSeparatedByString:@";"].lastObject;
	for (NSUInteger i = 0; i < name.length; i++) {
		unichar u = [name characterAtIndex:i];

		if ((u >= '0' && u <= '9') || (u == '+' && number.length == 0)) {
			[number appendFormat:@"%C", u];
		} else if (u != ' ' && u != '-' && u != '(' && u != ')' && u != 0xa0) {
			return nil;                     /* a name, a mail address */
		}
	}
	return number.length != 0 ? number : nil;
}

/* false: not ours, Apple's own way is to have it */
static bool
send_text(id session, id message, id chat, unsigned char style)
{
	static uint32_t tag;
	id body = ph_get(message, "body");
	NSString *text = ph_get(message, "plainBody") ?: ([body isKindOfClass:NSAttributedString.class] ? [body string] : nil);
	NSString *number = style == ONE_NUMBER ? number_of(chat) : nil;
	PhoneText *t = [[PhoneText alloc] init];
	bool picture = [text rangeOfString:@"\uFFFC"].location != NSNotFound;

	if (!phone.everUp || text.length == 0) {
		return false;
	}
	t.session = session;
	t.message = message;
	t.chat = chat;
	t.style = style;
	tag = tag == 0 ? arc4random() : tag + 1;
	if (number == nil || picture || ![phone say:[NSString stringWithFormat:@"X %u %@ %@", tag, number, ph_hex(text)]]) {
		ph_say("a text cannot go: %s", picture ? "a picture" : number == nil ? "not to one number" : "scion-phoned is not there");
		dispatch_async(dispatch_get_main_queue(), ^{ tell(t, false); });
		return true;
	}
	sent[@(tag)] = t;
	return true;
}

static void
line(char *text)
{
	char *p[5] = { NULL }, *rest = text;
	unsigned n = 0;
	NSNumber *tag;
	PhoneText *t;

	while (n < 5 && rest != NULL) {
		p[n++] = strsep(&rest, " ");
	}
	if (strcmp(p[0], "M") == 0 && n == 5) {
		static bool said;

		if (access(BLASTDOOR, F_OK) != 0) {
			if (!said) {
				ph_say("a text waits: MessagesBlastDoorService is switched off on this root, so Messages cannot take it");
			}
			said = true;
			return;
		}
		@try {
			hand_over((unsigned)strtoul(p[1], NULL, 10), strtod(p[2], NULL), ph_unhex(p[3]), ph_unhex(p[4]));
		} @catch (NSException *e) {
			ph_say("a text is kept: %s", e.name.UTF8String);
		}
		return;
	}
	if ((strcmp(p[0], "R") != 0 && strcmp(p[0], "V") != 0) || n < 3) {
		return;
	}
	tag = @((uint32_t)strtoul(p[1], NULL, 10));
	if ((t = sent[tag]) == nil) {
		return;
	}
	if (p[0][0] == 'R') {
		/* "unknown" too is shown as not delivered: the user can see it and ask, or send it again. Nothing here does that by itself */
		t.went = strcmp(p[2], "ok") == 0;
		ph_say("a text %s", t.went ? "is with the network" : p[2][0] == 'u' ? "went, or did not: no answer" : "was refused");
		tell(t, t.went);
		if (!t.went) {
			[sent removeObjectForKey:tag];
		}
		return;
	}
	if (strcmp(p[2], "ok") == 0 && [t.session respondsToSelector:@selector(didReceiveMessageDeliveryReceiptForMessageID:date:)]) {
		(void)[t.session didReceiveMessageDeliveryReceiptForMessageID:ph_get(t.message, "guid") date:[NSDate date]];
	}
	[sent removeObjectForKey:tag];
}

/* the daemon went away: what became of the texts it had is not known any more */
static void
lost(void)
{
	for (NSNumber *tag in sent.allKeys) {
		if (!sent[tag].went) {
			tell(sent[tag], false);
		}
	}
	[sent removeAllObjects];
}

/* ---- into imagent: every way a text may come to the session ---- */

static IMP was_send, was_send_account, was_send_id, was_send_id_account, was_send_item;

static void
my_send(id self, SEL _cmd, id message, id chat, unsigned char style)
{
	if (!send_text(self, message, chat, style)) {
		((void (*)(id, SEL, id, id, unsigned char))was_send)(self, _cmd, message, chat, style);
	}
}

static void
my_send_account(id self, SEL _cmd, id message, id chat, unsigned char style, id account)
{
	if (!send_text(self, message, chat, style)) {
		((void (*)(id, SEL, id, id, unsigned char, id))was_send_account)(self, _cmd, message, chat, style, account);
	}
}

static void
my_send_id(id self, SEL _cmd, id message, id chat, id identifier, unsigned char style)
{
	if (!send_text(self, message, identifier ?: chat, style)) {
		((void (*)(id, SEL, id, id, id, unsigned char))was_send_id)(self, _cmd, message, chat, identifier, style);
	}
}

static void
my_send_id_account(id self, SEL _cmd, id message, id chat, id identifier, unsigned char style, id account)
{
	if (!send_text(self, message, identifier ?: chat, style)) {
		((void (*)(id, SEL, id, id, id, unsigned char, id))was_send_id_account)(self, _cmd, message, chat, identifier, style, account);
	}
}

static void
my_send_item(id self, SEL _cmd, id item, id for_chat, id chat, unsigned char style)
{
	if (!send_text(self, item, number_of(for_chat) != nil ? for_chat : chat, style)) {
		((void (*)(id, SEL, id, id, id, unsigned char))was_send_item)(self, _cmd, item, for_chat, chat, style);
	}
}

/* the session's class comes with a plug-in that imagent loads some time after its start */
static void
wait_for_session(unsigned tries)
{
	static const char *const class = "SMSServiceSession";

	if (objc_getClass(class) != Nil) {
		(void)ph_replace(class, "sendMessage:toChat:style:", (IMP)my_send, &was_send);
		(void)ph_replace(class, "sendMessage:toChat:style:account:", (IMP)my_send_account, &was_send_account);
		(void)ph_replace(class, "sendMessage:toChatID:identifier:style:", (IMP)my_send_id, &was_send_id);
		(void)ph_replace(class, "sendMessage:toChatID:identifier:style:account:", (IMP)my_send_id_account, &was_send_id_account);
		(void)ph_replace(class, "sendMessageFromIMMessageItem:forChat:chat:style:", (IMP)my_send_item, &was_send_item);
		phone = [[PhoneLink alloc] initAs:"texts" queue:dispatch_get_main_queue() line:^(char *text) { line(text); } lost:^{ lost(); }];
	} else if (tries == 0) {
		ph_say("imagent has no session for SMS: no texts");
	} else {
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{ wait_for_session(tries - 1); });
	}
}

void
ph_texts_start(void)
{
	sent = [NSMutableDictionary dictionary];
	handed = [NSMutableIndexSet indexSet];
	dispatch_async(dispatch_get_main_queue(), ^{ wait_for_session(90); });
}
