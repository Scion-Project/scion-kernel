/* SPDX-License-Identifier: MIT-0 */
/*
 * phone_lib.h: ph.dylib, the library the kernel puts into three of iOS's programs (the boot line's sweetinject=):
 *   callservicesd    calls_provider.m   a source of calls, as CommCenter is one on an iPhone
 *   InCallService    calls_screen.m     the receiver and the loudspeaker on the call's screen
 *   imagent          texts.m            texts into Messages, and out of it
 * It talks to scion-phoned and to nothing else. Without that daemon it changes nothing: every method it takes the place of goes on to
 * Apple's own. Its lines on the console begin with "SCIONPHONE" and have no number and no text in them.
 */
#ifndef SCION_PHONE_LIB_H
#define SCION_PHONE_LIB_H

#import <Foundation/Foundation.h>
#include <objc/message.h>
#include <objc/runtime.h>

void ph_say(const char *format, ...) __attribute__((format(printf, 1, 2)));

/* `with` in the place of a method the class has or inherits; what was there comes back in *was. False: no such method */
bool ph_replace(const char *class_name, const char *method, IMP with, IMP *was);
/* a method without arguments that gives an object; nil if there is none such */
id ph_get(id object, const char *method);
bool ph_flag(id object, const char *method);

/* The line to the daemon, kept up: when it breaks it is made again. Everything on one queue */
@interface PhoneLink : NSObject
@property (readonly) bool up;
@property (readonly) bool everUp;               /* the daemon was there once: this phone has a modem that we talk to */
- (instancetype)initAs:(const char *)what queue:(dispatch_queue_t)queue line:(void (^)(char *line))line lost:(void (^)(void))lost;
- (bool)say:(NSString *)line;
@end

NSString *ph_hex(NSString *text);
NSString *ph_unhex(const char *hex);

void ph_calls_start(void);
void ph_screen_start(void);
void ph_texts_start(void);

#endif /* SCION_PHONE_LIB_H */
