/* SPDX-License-Identifier: MIT-0 */
/*
 * phone_dial.h: the part of inject_sb.c in the Phone app (and InCallService): a number typed or picked goes to the Galaxy S9's modem.
 * Included by inject_sb.c alone, after call_client.h.
 */
#ifndef PHONE_DIAL_H
#define PHONE_DIAL_H

/*
 * The Phone app's green button. With no callservicesd here, TelephonyUtilities' -[TUCallCenter dialWithRequest:...] has
 * nobody to give the call to; in MobilePhone (and InCallService) each of its dial methods is replaced: the request's
 * number (its handle's value, or its destination) goes to telephonyd and from there to the S9's modem. SpringBoard shows
 * the call and ends it (call_screen.h). The number is never logged.
 */
static void
dial_refused(CFStringRef title, CFStringRef text)
{
	id app = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("UIApplication"), sel_registerName("sharedApplication"));
	id window = app != nil ? ((id (*)(id, SEL))objc_msgSend)(app, sel_registerName("keyWindow")) : nil;
	id top = window != nil ? ((id (*)(id, SEL))objc_msgSend)(window, sel_registerName("rootViewController")) : nil, next, alert, ok;

	while (top != nil && (next = ((id (*)(id, SEL))objc_msgSend)(top, sel_registerName("presentedViewController"))) != nil) {
		top = next;
	}
	if (top == nil) {
		return;
	}
	alert = ((id (*)(id, SEL, id, id, long))objc_msgSend)((id)objc_getClass("UIAlertController"),
	    sel_registerName("alertControllerWithTitle:message:preferredStyle:"), (id)title, (id)text, 1 /* an alert */);
	ok = ((id (*)(id, SEL, id, long, id))objc_msgSend)((id)objc_getClass("UIAlertAction"),
	    sel_registerName("actionWithTitle:style:handler:"), (id)CFSTR("OK"), 0, nil);
	((void (*)(id, SEL, id))objc_msgSend)(alert, sel_registerName("addAction:"), ok);
	((void (*)(id, SEL, id, BOOL, id))objc_msgSend)(top, sel_registerName("presentViewController:animated:completion:"), alert, YES, nil);
}

/* a number given to telephonyd; refused: said on the screen, at once */
static void
dial(const char *number)
{
	call_ask("dial", number, 0, ^(int error, __unused const char *unused) {
		say("hakios: phone: a call: %s (%d)\n", error == 0 ? "dialling" : error == EPERM ? "an emergency number, refused" : "NOT dialled", error);
		if (error == EPERM) {
			dial_refused(NO_EMERGENCY_TITLE, NO_EMERGENCY_TEXT);
		} else if (error == EINVAL) {
			dial_refused(call_word(CFSTR("Not called"), CFSTR("Nie wybrano")), call_word(CFSTR("This is not a number that can be called here."),
			    CFSTR("Pod taki numer nie można stąd zadzwonić.")));
		} else if (error == EBUSY) {
			dial_refused(call_word(CFSTR("Not called"), CFSTR("Nie wybrano")), call_word(CFSTR("There is a call already."), CFSTR("Trwa już inne połączenie.")));
		} else if (error != 0) {
			dial_refused(call_word(CFSTR("Not called"), CFSTR("Nie wybrano")), call_word(CFSTR("The modem cannot make calls now."),
			    CFSTR("Modem nie może teraz dzwonić.")));
		}
	});
}

static bool
dial_from_request(id request)
{
	id number = nil;
	SEL handle_sel = sel_registerName("handle"), value_sel = sel_registerName("value");
	SEL dest_sel = sel_registerName("destinationID");

	if (request == nil) {
		return false;
	}
	if (class_getInstanceMethod(object_getClass(request), handle_sel) != NULL) {
		id handle = ((id (*)(id, SEL))objc_msgSend)(request, handle_sel);

		if (handle != nil && class_getInstanceMethod(object_getClass(handle), value_sel) != NULL) {
			number = ((id (*)(id, SEL))objc_msgSend)(handle, value_sel);
		}
	}
	if (number == nil && class_getInstanceMethod(object_getClass(request), dest_sel) != NULL) {
		number = ((id (*)(id, SEL))objc_msgSend)(request, dest_sel);
	}
	if (number == nil) {
		say("hakios: phone: a dial request without a number\n");
		return false;
	}
	const char *s = ((const char *(*)(id, SEL))objc_msgSend)(number, sel_registerName("UTF8String"));

	if (s == NULL) {
		return false;
	}
	dial(s);
	return true;
}

static id
dial_one(id self, SEL selector, id request)
{
	(void)self; (void)selector;
	(void)dial_from_request(request);
	return nil;
}

static id
dial_two(id self, SEL selector, id request, void *completion)
{
	(void)self; (void)selector;
	(void)dial_from_request(request);

	if (completion != NULL) {
		/* the completion's argument is the call made (or an error): nil, the call being SpringBoard's */
		BLOCK_CALL(completion, void (*)(void *, id), nil);
	}
	return nil;
}

/*
 * The keypad's green button itself (MobilePhone's DialerController -callButtonPressed: / -_callButtonPressed:): with no
 * call provider, iOS never gets as far as TUCallCenter (pressed, nothing happens, seen 25.12). The number typed is read
 * from the dialer's LCD (dialerView -> lcdView -> text) and dialled here; with nothing typed, iOS's own (the last number).
 */
static IMP original_call_pressed[2];

static id
obj_get(id o, const char *sel)
{
	SEL s = sel_registerName(sel);

	if (o == nil || class_getInstanceMethod(object_getClass(o), s) == NULL) {
		return nil;
	}
	return ((id (*)(id, SEL))objc_msgSend)(o, s);
}

static bool
dial_typed(id self)
{
	id text = obj_get(obj_get(obj_get(self, "dialerView"), "lcdView"), "text");

	if (text == nil) {
		text = obj_get(obj_get(self, "lcdView"), "text");
	}
	if (text == nil || ((unsigned long (*)(id, SEL))objc_msgSend)(text, sel_registerName("length")) == 0) {
		return false;
	}
	static CFAbsoluteTime last;
	CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();

	if (now - last < 2.0) {
		return true;            /* (one press through both selectors: dialled once) */
	}
	last = now;
	const char *s = ((const char *(*)(id, SEL))objc_msgSend)(text, sel_registerName("UTF8String"));

	if (s != NULL) {
		dial(s);
	}
	return true;
}

static void
call_pressed_0(id self, SEL selector, id sender)
{
	if (!dial_typed(self) && original_call_pressed[0] != NULL) {
		((void (*)(id, SEL, id))original_call_pressed[0])(self, selector, sender);
	}
}

static void
call_pressed_1(id self, SEL selector, id sender)
{
	if (!dial_typed(self) && original_call_pressed[1] != NULL) {
		((void (*)(id, SEL, id))original_call_pressed[1])(self, selector, sender);
	}
}

static IMP original_update_call_button[2];

static void
call_button_enable(id self)
{
	id button = obj_get(obj_get(self, "dialerView"), "callButton");

	if (button == nil) {
		button = obj_get(self, "callButton");
	}
	if (button != nil && class_getInstanceMethod(object_getClass(button), sel_registerName("setEnabled:")) != NULL) {
		((void (*)(id, SEL, BOOL))objc_msgSend)(button, sel_registerName("setEnabled:"), YES);
	}
}

static void
update_call_button_0(id self, SEL selector, BOOL a)
{
	((void (*)(id, SEL, BOOL))original_update_call_button[0])(self, selector, a);
	call_button_enable(self);
}

static void
update_call_button_1(id self, SEL selector, BOOL a, BOOL b)
{
	((void (*)(id, SEL, BOOL, BOOL))original_update_call_button[1])(self, selector, a, b);
	call_button_enable(self);
}

static void
phone_button_hook(const char *name)
{
	static const char *const sels[2] = { "callButtonPressed:", "_callButtonPressed:" };
	Class cls = objc_getClass("DialerController");
	Method m;

	if (cls == Nil) {
		cls = objc_getClass("PHHandsetDialerViewController");
	}
	if (cls == Nil) {
		say("hakios: %s: no DialerController: the green button stays iOS's\n", name);
		return;
	}
	if ((m = class_getInstanceMethod(cls, sel_registerName("_updateCallButtonEnabledState:"))) != NULL) {
		original_update_call_button[0] = method_setImplementation(m, (IMP)update_call_button_0);
	}
	if ((m = class_getInstanceMethod(cls, sel_registerName("_updateCallButtonEnabledState:updateNameNow:"))) != NULL) {
		original_update_call_button[1] = method_setImplementation(m, (IMP)update_call_button_1);
	}
	say("hakios: %s: the green button kept enabled: %s\n", name, original_update_call_button[0] || original_update_call_button[1] ?
	    "yes" : "no such method");
	for (unsigned i = 0; i < 2; i++) {
		m = class_getInstanceMethod(cls, sel_registerName(sels[i]));
		if (m != NULL) {
			original_call_pressed[i] = method_setImplementation(m, i == 0 ? (IMP)call_pressed_0 : (IMP)call_pressed_1);
			say("hakios: %s: -[%s %s] goes to the S9's modem\n", name, class_getName(cls), sels[i]);
		}
	}
}

#include "contact_dial.h"

static void
phone_dial_hook(const char *name)
{
	static const char *const one[] = { "dialWithRequest:", NULL };
	static const char *const two[] = { "dialWithRequest:completion:", "_dialWithRequest:completion:",
		"launchAppForDialRequest:completion:", NULL };
	Class cls = objc_getClass("TUCallCenter");
	unsigned done = 0;

	if ((strcmp(name, "MobilePhone") != 0 && strcmp(name, "InCallService") != 0) || sysctl_int("kern.hakios.cellular_call") < 0) {
		return;                 /* (no such modem: everything stays iOS's) */
	}
	if (strcmp(name, "MobilePhone") == 0) {
		phone_button_hook(name);
		contact_dial_hook();
	}
	if (cls == Nil) {
		say("hakios: %s: no TUCallCenter: the keypad's calls stay iOS's\n", name);
		return;
	}
	for (unsigned i = 0; one[i] != NULL; i++) {
		Method m = class_getInstanceMethod(cls, sel_registerName(one[i]));

		if (m != NULL) {
			method_setImplementation(m, (IMP)dial_one);
			done++;
		}
	}
	for (unsigned i = 0; two[i] != NULL; i++) {
		Method m = class_getInstanceMethod(cls, sel_registerName(two[i]));

		if (m != NULL) {
			method_setImplementation(m, (IMP)dial_two);
			done++;
		}
	}
	say("hakios: %s: %u of TUCallCenter's dial methods go to the S9's modem\n", name, done);
}

#endif /* PHONE_DIAL_H */
