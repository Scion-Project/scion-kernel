/* SPDX-License-Identifier: MIT-0 */
/*
 * call_client.h: the part of inject_sb.c that asks telephonyd for the phone's calls (call_ask.h). Included by inject_sb.c alone, after say().
 */
#ifndef CALL_CLIENT_H
#define CALL_CLIENT_H

#include "call_ask.h"

/* libxpc's: the SDK has no headers for it (as in telephonyd.m) */
extern const struct _xpc_type_s _xpc_type_dictionary;
void *xpc_connection_create_mach_service(const char *, dispatch_queue_t, uint64_t);
void xpc_connection_set_event_handler(void *, void (^)(void *));
void xpc_connection_resume(void *);
void xpc_connection_send_message(void *, void *);
void xpc_connection_send_message_with_reply(void *, void *, dispatch_queue_t, void (^)(void *));
const struct _xpc_type_s *xpc_get_type(void *);
void xpc_release(void *);
void *xpc_dictionary_create(const char *const *, void *const *, size_t);
void xpc_dictionary_set_string(void *, const char *, const char *);
void xpc_dictionary_set_int64(void *, const char *, int64_t);
int64_t xpc_dictionary_get_int64(void *, const char *);
const char *xpc_dictionary_get_string(void *, const char *);

typedef void (^call_answer_t)(int error, const char *number);

/* asked in order and never waited for; `then`, if any, on the main queue. number NULL: `value` is sent */
static void
call_ask(const char *op, const char *number, int64_t value, call_answer_t then)
{
	static void *connection;
	static dispatch_once_t once;
	void *message = xpc_dictionary_create(NULL, NULL, 0);

	dispatch_once(&once, ^{
		connection = xpc_connection_create_mach_service(CALL_SERVICE, dispatch_get_main_queue(), 0);
		xpc_connection_set_event_handler(connection, ^(__unused void *event) {});     /* (launchd starts it again for the next one) */
		xpc_connection_resume(connection);
	});
	xpc_dictionary_set_string(message, "op", op);
	if (number != NULL) {
		xpc_dictionary_set_string(message, "number", number);
	} else {
		xpc_dictionary_set_int64(message, "value", value);
	}
	if (then == NULL) {
		xpc_connection_send_message(connection, message);
	} else {
		xpc_connection_send_message_with_reply(connection, message, dispatch_get_main_queue(), ^(void *reply) {
			bool answered = xpc_get_type(reply) == &_xpc_type_dictionary;

			then(answered ? (int)xpc_dictionary_get_int64(reply, "error") : ECONNRESET,
			    answered ? xpc_dictionary_get_string(reply, "number") : NULL);
		});
	}
	xpc_release(message);
}

/* the words of the call's screen: Polish on a phone in Polish, else English */
static CFStringRef
call_word(CFStringRef english, CFStringRef polish)
{
	static int is_polish = -1;

	if (is_polish < 0) {
		CFArrayRef languages = CFLocaleCopyPreferredLanguages();

		is_polish = languages != NULL && CFArrayGetCount(languages) > 0 &&
		    CFStringHasPrefix(CFArrayGetValueAtIndex(languages, 0), CFSTR("pl"));
		if (languages != NULL) {
			CFRelease(languages);
		}
	}
	return is_polish ? polish : english;
}

#define NO_EMERGENCY_TITLE call_word(CFSTR("No emergency calls"), CFSTR("Brak połączeń alarmowych"))
#define NO_EMERGENCY_TEXT call_word(CFSTR("Emergency calls do not work on this phone yet. Use another phone."), \
	CFSTR("Połączenia alarmowe jeszcze nie działają na tym telefonie. Użyj innego telefonu."))

#endif /* CALL_CLIENT_H */
