/* SPDX-License-Identifier: MIT-0 */
/* phone_ask.c: see phone_ask.h */
#include <CoreFoundation/CoreFoundation.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "phone_ask.h"

/*
 * CoreFoundation's user notifications: they are in iOS's CoreFoundation, and SpringBoard shows them, but the SDK's header marks them as
 * the Mac's alone, for applications. So they get names of our own here for the same symbols.
 */
typedef struct __CFUserNotification *window_t;
extern window_t window_make(CFAllocatorRef, CFTimeInterval, CFOptionFlags, SInt32 *, CFDictionaryRef) __asm("_CFUserNotificationCreate");
extern SInt32 window_answer(window_t, CFTimeInterval, CFOptionFlags *) __asm("_CFUserNotificationReceiveResponse");
extern CFStringRef window_value(window_t, CFStringRef, CFIndex) __asm("_CFUserNotificationGetResponseValue");
extern const CFStringRef key_title __asm("_kCFUserNotificationAlertHeaderKey");
extern const CFStringRef key_text __asm("_kCFUserNotificationAlertMessageKey");
extern const CFStringRef key_button __asm("_kCFUserNotificationDefaultButtonTitleKey");
extern const CFStringRef key_button2 __asm("_kCFUserNotificationAlternateButtonTitleKey");
extern const CFStringRef key_fields __asm("_kCFUserNotificationTextFieldTitlesKey");
extern const CFStringRef key_values __asm("_kCFUserNotificationTextFieldValuesKey");
#define PLAIN_LEVEL             1ul
#define FIRST_FIELD_SECRET      (1ul << 16)
#define WHICH_BUTTON            3ul             /* 0: the default one */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t some = PTHREAD_COND_INITIALIZER;
static int bell = -1;
static uint32_t wanted;                         /* a bit for each notice */
static int tries;
static char pin[16];

/* false: there is nobody yet who could show it */
static bool
show(const char *title, const char *text, bool ask)
{
	CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFStringRef t = CFStringCreateWithCString(NULL, title, kCFStringEncodingUTF8);
	CFStringRef m = CFStringCreateWithCString(NULL, text, kCFStringEncodingUTF8);
	window_t n;
	CFOptionFlags answer = 0;
	SInt32 error = 0;
	bool shown;

	CFDictionarySetValue(d, key_title, t);
	CFDictionarySetValue(d, key_text, m);
	CFDictionarySetValue(d, key_button, CFSTR("OK"));
	if (ask) {
		CFDictionarySetValue(d, key_button2, CFSTR("Later"));
		CFDictionarySetValue(d, key_fields, CFSTR("PIN"));
	}
	n = window_make(NULL, 0, PLAIN_LEVEL | (ask ? FIRST_FIELD_SECRET : 0), &error, d);
	shown = n != NULL && error == 0;
	if (shown && window_answer(n, 0, &answer) == 0 && ask && (answer & WHICH_BUTTON) == 0) {
		CFStringRef typed = window_value(n, key_values, 0);
		char digits[16] = "";

		if (typed != NULL && CFStringGetCString(typed, digits, sizeof(digits), kCFStringEncodingUTF8) && digits[0] != 0) {
			pthread_mutex_lock(&lock);
			memcpy(pin, digits, sizeof(pin));
			pthread_mutex_unlock(&lock);
			(void)write(bell, "p", 1);
		}
		memset_s(digits, sizeof(digits), 0, sizeof(digits));
	}
	if (n != NULL) {
		CFRelease(n);
	}
	CFRelease(m);
	CFRelease(t);
	CFRelease(d);
	return shown;
}

static void *
windows(void *arg)
{
	bool said = false;

	(void)arg;
	for (;;) {
		char text[200], left[40] = "";
		uint32_t what = 0;
		bool shown;

		pthread_mutex_lock(&lock);
		while (wanted == 0) {
			pthread_cond_wait(&some, &lock);
		}
		/* what is about somebody's safety first */
		for (what = PHONE_SAY_NO_EMERGENCY; (wanted & 1u << what) == 0; what = (what + 1) % PHONE_SAYS) {
		}
		wanted &= ~(1u << what);
		if (tries >= 0) {
			snprintf(left, sizeof(left), " Tries left: %d.", tries);
		}
		pthread_mutex_unlock(&lock);
		switch (what) {
		case PHONE_SAY_NO_EMERGENCY:
			shown = show("No emergency calls", "Emergency calls and emergency texts do not work on this phone yet. Use another phone.\n\n"
			    "Numbers of up to three digits are never called.", false);
			break;
		case PHONE_SAY_PIN:
		case PHONE_SAY_PIN_WRONG:
			snprintf(text, sizeof(text), "%sThe SIM card is locked.%s", what == PHONE_SAY_PIN_WRONG ? "That PIN was wrong. " : "", left);
			shown = show("Enter SIM PIN", text, true);
			break;
		case PHONE_SAY_PUK:
			shown = show("SIM card blocked", "The PIN was wrong too often. The card needs its PUK, which this phone cannot take: unlock it in another phone.", false);
			break;
		case PHONE_SAY_TEXTS_WAIT:
			shown = show("Text messages are waiting", "Messages has not taken a text that came. It is kept on this phone, but you cannot read it yet.", false);
			break;
		default:
			shown = show("Mobile network off", "A call could not be ended, so the radio was switched off. Restart the phone to use it again.", false);
			break;
		}
		if (!shown) {
			if (!said) {
				phone_ask_log("a window for the user cannot be shown yet: tried again until it can");
			}
			said = true;
			pthread_mutex_lock(&lock);
			wanted |= 1u << what;
			pthread_mutex_unlock(&lock);
			sleep(5);
		}
	}
	return NULL;
}

bool
phone_ask_start(int fd)
{
	pthread_t t;

	bell = fd;
	return pthread_create(&t, NULL, windows, NULL) == 0;
}

void
phone_ask(enum phone_notice what, int left)
{
	pthread_mutex_lock(&lock);
	if (what == PHONE_SAY_PIN || what == PHONE_SAY_PIN_WRONG) {
		wanted &= ~(1u << PHONE_SAY_PIN | 1u << PHONE_SAY_PIN_WRONG);
		tries = left;
	}
	wanted |= 1u << what;
	pthread_cond_signal(&some);
	pthread_mutex_unlock(&lock);
}

bool
phone_ask_pin(char out[16])
{
	bool there;

	pthread_mutex_lock(&lock);
	there = pin[0] != 0;
	memcpy(out, pin, sizeof(pin));
	memset_s(pin, sizeof(pin), 0, sizeof(pin));
	pthread_mutex_unlock(&lock);
	return there;
}
