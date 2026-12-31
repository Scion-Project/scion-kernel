/* SPDX-License-Identifier: MIT-0 */
/*
 * contact_dial.h: a call from a contact's card in the Phone app. Included by phone_dial.h, whose dial() it uses.
 * iOS asks callservicesd whether this phone can call at all; there is none here, so the card's "call" button was grey and
 * a number had no tel: address (TUCallProviderManager's telephonyProvider is nil). In this program the answer is yes, the
 * address is made here, and a tel: address that would be opened is dialled instead. The number is never logged.
 */
#ifndef CONTACT_DIAL_H
#define CONTACT_DIAL_H

static void (*ls_open)(id, SEL, id, id, void *);
static void (*contacts_open)(id, SEL, id, id, void *);

static BOOL
contact_can_call(__unused id self, __unused SEL cmd)
{
	return YES;
}

static id
contact_url(id handle)
{
	SEL value = sel_registerName("stringValue");
	id string = handle != nil && class_getInstanceMethod(object_getClass(handle), value) != NULL ?
	    ((id (*)(id, SEL))objc_msgSend)(handle, value) : nil;
	const char *s = string != nil ? ((const char *(*)(id, SEL))objc_msgSend)(string, sel_registerName("UTF8String")) : NULL;
	char url[64] = "tel:";
	size_t n = 4;
	CFStringRef text;
	id made;

	for (; s != NULL && *s != 0; s++) {
		if ((*s >= '0' && *s <= '9') || *s == '*' || (*s == '+' && n == 4)) {
			if (n == sizeof(url) - 1) {
				return nil;
			}
			url[n++] = *s;
		} else if (*s == '#' || *s == ',' || *s == ';') {
			return nil;             /* a code or an extension: not a number to call here */
		}
	}
	if (n == 4) {
		return nil;
	}
	text = CFStringCreateWithCString(NULL, url, kCFStringEncodingASCII);
	made = ((id (*)(id, SEL, id))objc_msgSend)((id)objc_getClass("NSURL"), sel_registerName("URLWithString:"), (id)text);
	CFRelease(text);
	return made;
}

static id
contact_url_two(__unused id self, __unused SEL cmd, id handle, __unused id contact)
{
	return contact_url(handle);
}

static id
contact_url_three(__unused id self, __unused SEL cmd, id handle, __unused id contact, __unused id channel)
{
	return contact_url(handle);
}

/* a tel: address: its number dialled, true; any other: false */
static bool
contact_dialled(id url)
{
	CFStringRef text = url != nil && CFGetTypeID((CFTypeRef)url) == CFURLGetTypeID() ? CFURLGetString((CFURLRef)url) : NULL;
	char s[256], number[64];
	const char *p = s;
	size_t n = 0;

	if (text == NULL || !CFStringGetCString(text, s, sizeof(s), kCFStringEncodingUTF8) || strncasecmp(s, "tel:", 4) != 0) {
		return false;
	}
	for (p += 4; *p != 0 && *p != '?' && n < sizeof(number) - 1; p++) {
		if (strncasecmp(p, "%2B", 3) == 0) {
			number[n++] = '+';
			p += 2;
		} else if (*p != '/') {
			number[n++] = *p;
		}
	}
	number[n] = 0;
	say("hakios: phone: a call from a contact or a link\n");
	dial(number);
	return true;
}

/* the card's "call" button: LaunchServices' own opener, whose completion takes a dictionary (nil: it failed) and an error */
static void
contact_open(id self, SEL cmd, id url, id configuration, void *completion)
{
	CFDictionaryRef done;

	if (!contact_dialled(url)) {
		ls_open(self, cmd, url, configuration, completion);
	} else if (completion != NULL) {
		done = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		BLOCK_CALL(completion, void (*)(void *, id, id), (id)done, nil);
		CFRelease(done);
	}
}

/* a touch on the number itself: the contacts' own opener, whose completion takes a yes or no and an error */
static void
contact_open_number(id self, SEL cmd, id url, id options, void *completion)
{
	if (!contact_dialled(url)) {
		contacts_open(self, cmd, url, options, completion);
	} else if (completion != NULL) {
		BLOCK_CALL(completion, void (*)(void *, BOOL, id), YES, nil);
	}
}

static IMP
contact_take(const char *class_name, bool of_class, const char *selector, IMP replacement)
{
	Class cls = objc_getClass(class_name);
	SEL sel = sel_registerName(selector);
	Method method = cls == Nil ? NULL : of_class ? class_getClassMethod(cls, sel) : class_getInstanceMethod(cls, sel);

	if (method == NULL) {
		say("hakios: phone: %c[%s %s]: not found, left alone\n", of_class ? '+' : '-', class_name, selector);
		return NULL;
	}
	return method_setImplementation(method, replacement);
}

static void
contact_dial_hook(void)
{
	/* the openers first: without them the button must stay grey */
	if (objc_getClass("CNLSApplicationWorkspace") == Nil) {
		(void)dlopen("/System/Library/PrivateFrameworks/ContactsUICore.framework/ContactsUICore", RTLD_LAZY);
	}
	ls_open = (void (*)(id, SEL, id, id, void *))contact_take("LSApplicationWorkspace", false,
	    "openURL:configuration:completionHandler:", (IMP)contact_open);
	contacts_open = (void (*)(id, SEL, id, id, void *))contact_take("CNLSApplicationWorkspace", false,
	    "openSensitiveURLInBackground:withOptions:completionHandler:", (IMP)contact_open_number);
	if (ls_open == NULL || contacts_open == NULL ||
	    contact_take("NSURL", true, "_cnui_telephonyURLWithHandle:contact:", (IMP)contact_url_two) == NULL ||
	    contact_take("NSURL", true, "_cnui_telephonyURLWithHandle:contact:channelIdentifier:", (IMP)contact_url_three) == NULL) {
		return;
	}
	(void)contact_take("CNCapabilities", false, "areTelephonyCallsSupported", (IMP)contact_can_call);
	(void)contact_take("CNCapabilitiesManager", false, "hasCellularTelephonyCapability", (IMP)contact_can_call);
	say("hakios: phone: a contact's number goes to the S9's modem\n");
}

#endif /* CONTACT_DIAL_H */
