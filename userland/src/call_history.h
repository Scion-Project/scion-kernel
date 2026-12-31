/* SPDX-License-Identifier: MIT-0 */
/*
 * call_history.h: the part of inject_sb.c that puts a call into the Phone app's list. Included by call_screen.h alone.
 */
#ifndef CALL_HISTORY_H
#define CALL_HISTORY_H

/*
 * The Phone app's list of calls: iOS's callservicesd writes every call there, we have none, so each call is put in
 * through CallHistory.framework's own CHManager -addToCallHistory: (on call_queue: a store that hangs blocks no screen).
 * status: 1 connected incoming, 2 connected outgoing, 8 missed (CHCallStatus).
 */
static id
ch_msg0(id o, const char *s)
{
	return ((id (*)(id, SEL))objc_msgSend)(o, sel_registerName(s));
}

static id
ch_msg1(id o, const char *s, id a)
{
	return ((id (*)(id, SEL, id))objc_msgSend)(o, sel_registerName(s), a);
}

static bool
ch_has(id o, const char *s)
{
	return o != nil && class_respondsToSelector(object_getClass(o), sel_registerName(s));
}

static void
call_history_add(const char *number, unsigned status, double start, double duration)
{
	static dispatch_queue_t call_queue;
	static dispatch_once_t once;
	struct { char s[48]; } copy;     /* (a block may hold a struct, not an array) */

	strlcpy(copy.s, number, sizeof(copy.s));
	dispatch_once(&once, ^{
		call_queue = dispatch_queue_create("hakios.calls", DISPATCH_QUEUE_SERIAL);
	});
	dispatch_async(call_queue, ^{
		static id manager;
		Class call_cls, handle_cls;

		if (dlopen("/System/Library/PrivateFrameworks/CallHistory.framework/CallHistory", RTLD_NOW) == NULL) {
			say("hakios: calls: history: no CallHistory.framework\n");
			return;
		}
		call_cls = objc_getClass("CHRecentCall");
		handle_cls = objc_getClass("CHHandle");
		if (manager == nil && objc_getClass("CHManager") != Nil) {
			manager = ch_msg0((id)ch_msg0((id)objc_getClass("CHManager"), "alloc"), "init");
		}
		if (call_cls == Nil || !ch_has(manager, "addToCallHistory:")) {
			say("hakios: calls: history: CHRecentCall %s, CHManager -addToCallHistory: %s\n", call_cls ? "yes" : "NO",
			    ch_has(manager, "addToCallHistory:") ? "yes" : "NO");
			return;
		}
		id call = ch_msg0((id)ch_msg0((id)call_cls, "alloc"), "init");
		id value = ((id (*)(id, SEL, const char *))objc_msgSend)((id)objc_getClass("NSString"),
		    sel_registerName("stringWithUTF8String:"), copy.s);
		id date = ((id (*)(id, SEL, double))objc_msgSend)((id)objc_getClass("NSDate"),
		    sel_registerName("dateWithTimeIntervalSinceReferenceDate:"), start);

		ch_msg1((id)call, "setCallerId:", value);
		if (handle_cls != Nil && ch_has(call, "setRemoteParticipantHandles:")) {
			id handle = ((id (*)(id, SEL, long, id, id))objc_msgSend)(ch_msg0((id)handle_cls, "alloc"),
			    sel_registerName("initWithType:value:normalizedValue:"), 2 /* phone number */, value, value);

			ch_msg1((id)call, "setRemoteParticipantHandles:", ch_msg1((id)objc_getClass("NSSet"), "setWithObject:", handle));
			ch_msg0((id)handle, "release");
		}
		if (ch_has(call, "setHandleType:")) {
			((void (*)(id, SEL, long))objc_msgSend)(call, sel_registerName("setHandleType:"), 2);
		}
		ch_msg1((id)call, "setDate:", date);
		((void (*)(id, SEL, double))objc_msgSend)(call, sel_registerName("setDuration:"), duration);
		((void (*)(id, SEL, unsigned))objc_msgSend)(call, sel_registerName("setCallStatus:"), status);
		((void (*)(id, SEL, unsigned))objc_msgSend)(call, sel_registerName("setCallType:"), 1 /* telephony */);
		if (ch_has(call, "setMediaType:")) {
			((void (*)(id, SEL, long))objc_msgSend)(call, sel_registerName("setMediaType:"), 1 /* audio */);
		}
		if (ch_has(call, "setServiceProvider:")) {
			ch_msg1((id)call, "setServiceProvider:", (id)CFSTR("com.apple.Telephony"));
		}
		if (ch_has(call, "setUniqueId:")) {
			ch_msg1((id)call, "setUniqueId:", ch_msg0((id)ch_msg0((id)objc_getClass("NSUUID"), "UUID"), "UUIDString"));
		}
		if (ch_has(call, "setRead:")) {
			((void (*)(id, SEL, BOOL))objc_msgSend)(call, sel_registerName("setRead:"), status == 8 ? NO : YES);
		}
		if (status == 8 && ch_has(call, "setUnreadCount:")) {
			((void (*)(id, SEL, unsigned long))objc_msgSend)(call, sel_registerName("setUnreadCount:"), 1);
		}
		ch_msg1((id)manager, "addToCallHistory:", call);
		ch_msg0((id)call, "release");
		say("hakios: calls: history: a call added (status %u, %.0f s)\n", status, duration);
	});
}

#endif /* CALL_HISTORY_H */
