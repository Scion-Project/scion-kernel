/* SPDX-License-Identifier: MIT-0 */
/*
 * telephonyd_calls.h: the part of telephonyd.m for the Galaxy S9's calls. The kernel's call sysctls are root's, as a call costs money
 * and any application could write them otherwise; SpringBoard and the Phone app ask here (call_ask.h), and each is known by the file
 * it was started from. No number is logged.
 */
#ifndef TELEPHONYD_CALLS_H
#define TELEPHONYD_CALLS_H

#include <mach/message.h>
#include "call_ask.h"

void xpc_connection_get_audit_token(xpc_connection_t, audit_token_t *);
void xpc_connection_cancel(xpc_connection_t);
/* libproc's, without a header in the SDK: the file of the program with this token, which cannot be another's by then */
extern int proc_pidpath_audittoken(audit_token_t *token, void *path, uint32_t size);

enum { CALLS_DIAL = 1, CALLS_SCREEN = 2 };

static int
calls_client(xpc_connection_t peer)
{
	static const struct {
		const char *path;
		int may;
	} program[] = {
		{ "/System/Library/CoreServices/SpringBoard.app/SpringBoard", CALLS_SCREEN },
		{ "/Applications/MobilePhone.app/MobilePhone", CALLS_DIAL },
		{ "/Applications/InCallService.app/InCallService", CALLS_DIAL },
	};
	audit_token_t token;
	char path[1024] = "";

	xpc_connection_get_audit_token(peer, &token);
	if (proc_pidpath_audittoken(&token, path, sizeof(path)) > 0) {
		for (size_t i = 0; i < sizeof(program) / sizeof(program[0]); i++) {
			if (strcmp(path, program[i].path) == 0) {
				return program[i].may;
			}
		}
	}
	say("calls: %s asks for the phone's calls and may not", path[0] != 0 ? path : "a program");
	return 0;
}

static int
calls_dial(const char *typed)
{
	char number[PHONE_NUMBER];
	int error;

	if (typed == NULL || !call_number_clean(typed, number)) {
		return EINVAL;
	}
	if (phone_is_emergency(number)) {
		say("calls: an emergency number, or one of three digits or fewer: NOT dialled");
		return EPERM;
	}
	error = sysctlbyname("kern.hakios.cellular_dial", NULL, NULL, number, strlen(number) + 1) == 0 ? 0 : errno;
	say("calls: a number %s (%d)", error == 0 ? "given to the modem" : "NOT dialled", error);
	return error;
}

/* one request: an errno, and for "caller" the other side's number */
static int
calls_serve(int may, xpc_object_t message, char number[PHONE_NUMBER])
{
	static const struct {
		const char *op, *sysctl;
	} write[] = {
		{ "answer", "kern.hakios.cellular_answer" }, { "hangup", "kern.hakios.cellular_hangup" },
		{ "tone", "kern.hakios.call_dtmf" }, { "mute", "kern.hakios.call_mute" },
		{ "speaker", "kern.hakios.call_speaker" }, { "volume", "kern.hakios.call_volume" },
	};
	const char *op = xpc_dictionary_get_string(message, "op");
	xpc_object_t v = xpc_dictionary_get_value(message, "value");
	int value;

	number[0] = 0;
	if (op == NULL) {
		return EINVAL;
	}
	if (strcmp(op, "dial") == 0) {
		return may & CALLS_DIAL ? calls_dial(xpc_dictionary_get_string(message, "number")) : EPERM;
	}
	if (!(may & CALLS_SCREEN)) {
		return EPERM;
	}
	if (strcmp(op, "caller") == 0) {
		size_t size = PHONE_NUMBER - 1;

		if (sysctlbyname("kern.hakios.cellular_caller", number, &size, NULL, 0) != 0) {
			number[0] = 0;
			return errno;
		}
		number[PHONE_NUMBER - 1] = 0;
		return 0;
	}
	if (v == NULL || xpc_get_type(v) != XPC_TYPE_INT64 || xpc_int64_get_value(v) < 0 || xpc_int64_get_value(v) > 255) {
		return EINVAL;
	}
	value = (int)xpc_int64_get_value(v);
	for (size_t i = 0; i < sizeof(write) / sizeof(write[0]); i++) {
		if (strcmp(op, write[i].op) == 0) {
			int error = sysctlbyname(write[i].sysctl, NULL, NULL, &value, sizeof(value)) == 0 ? 0 : errno;

			if (error != 0 || i < 2) {
				say("calls: %s: %d", op, error);
			}
			return error;
		}
	}
	return EINVAL;
}

static void
listen_calls(void)
{
	dispatch_queue_t queue = dispatch_queue_create("com.hakios.telephonyd.calls", DISPATCH_QUEUE_SERIAL);
	xpc_connection_t listener = xpc_connection_create_mach_service(CALL_SERVICE, queue, XPC_CONNECTION_MACH_SERVICE_LISTENER);

	xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
		int may;

		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) {
			return;
		}
		may = calls_client(peer);
		xpc_connection_set_event_handler(peer, ^(xpc_object_t message) {
			char number[PHONE_NUMBER];
			xpc_object_t reply;
			int error;

			if (xpc_get_type(message) != XPC_TYPE_DICTIONARY) {
				return;
			}
			error = calls_serve(may, message, number);
			reply = xpc_dictionary_create_reply(message);
			if (reply != NULL) {
				xpc_dictionary_set_int64(reply, "error", error);
				xpc_dictionary_set_string(reply, "number", number);
				xpc_connection_send_message(peer, reply);
				xpc_release(reply);
			}
		});
		xpc_connection_resume(peer);
		if (may == 0) {
			xpc_connection_cancel(peer);
		}
	});
	xpc_connection_resume(listener);
}

#endif /* TELEPHONYD_CALLS_H */
