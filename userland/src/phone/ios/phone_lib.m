/* SPDX-License-Identifier: MIT-0 */
/* phone_lib.m: see phone_lib.h */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#import "phone_lib.h"
#include "phone_ios.h"

#define LONGEST (1024u * 1024u)

void
ph_say(const char *format, ...)
{
	static _Atomic unsigned said;
	char line[400];
	va_list ap;
	int fd;

	if (said++ > 2000) {
		return;
	}
	va_start(ap, format);
	vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	if ((fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK)) >= 0) {
		dprintf(fd, "SCIONPHONE %s[%d]: %s\n", getprogname(), getpid(), line);
		close(fd);
	}
}

bool
ph_replace(const char *class_name, const char *method, IMP with, IMP *was)
{
	Class class = objc_getClass(class_name);
	SEL sel = sel_registerName(method);
	Method m = class != Nil ? class_getInstanceMethod(class, sel) : NULL;

	if (m == NULL) {
		ph_say("there is no -[%s %s]", class_name, method);
		return false;
	}
	*was = method_getImplementation(m);
	if (!class_addMethod(class, sel, with, method_getTypeEncoding(m))) {   /* (only inherited: the class above stays as it is) */
		method_setImplementation(m, with);
	}
	return true;
}

id
ph_get(id object, const char *method)
{
	SEL sel = sel_registerName(method);

	return [object respondsToSelector:sel] ? ((id (*)(id, SEL))objc_msgSend)(object, sel) : nil;
}

bool
ph_flag(id object, const char *method)
{
	SEL sel = sel_registerName(method);

	return [object respondsToSelector:sel] && ((BOOL (*)(id, SEL))objc_msgSend)(object, sel);
}

NSString *
ph_hex(NSString *text)
{
	NSData *d = [text dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:YES];
	const uint8_t *p = d.bytes;
	NSMutableString *out = [NSMutableString stringWithCapacity:2 * d.length + 1];

	for (NSUInteger i = 0; i < d.length; i++) {
		[out appendFormat:@"%02x", p[i]];
	}
	return d.length != 0 ? out : @"-";
}

NSString *
ph_unhex(const char *hex)
{
	NSMutableData *d = [NSMutableData data];

	for (; hex[0] != 0 && hex[1] != 0; hex += 2) {
		uint8_t byte = (uint8_t)(digittoint(hex[0]) << 4 | digittoint(hex[1]));

		[d appendBytes:&byte length:1];
	}
	return [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] ?: @"";
}

@implementation PhoneLink {
	NSString *_what;
	dispatch_queue_t _queue;
	void (^_line)(char *);
	void (^_lost)(void);
	int _fd;
	unsigned _tries;
	dispatch_source_t _in;
	NSMutableData *_have, *_wait;
}

- (instancetype)initAs:(const char *)what queue:(dispatch_queue_t)queue line:(void (^)(char *))line lost:(void (^)(void))lost
{
	if ((self = [super init]) != nil) {
		_what = @(what);
		_queue = queue;
		_line = line;
		_lost = lost;
		_fd = -1;
		_have = [NSMutableData data];
		_wait = [NSMutableData data];
		dispatch_async(queue, ^{ [self connect]; });
	}
	return self;
}

/* once a second at first, then rarer: most of the time a missing daemon means that it is switched off */
- (void)later
{
	int64_t s = _tries < 30 ? 1 : 60;

	_tries++;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, s * (int64_t)NSEC_PER_SEC), _queue, ^{ [self connect]; });
}

- (void)connect
{
	struct sockaddr_un at = { .sun_family = AF_UNIX, .sun_path = PHONE_SOCKET };
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);

	if (fd < 0 || connect(fd, (struct sockaddr *)&at, sizeof(at)) != 0) {
		if (_tries == 0) {
			ph_say("scion-phoned does not answer (%s): tried again", strerror(errno));
		}
		if (fd >= 0) {
			close(fd);
		}
		[self later];
		return;
	}
	(void)fcntl(fd, F_SETFL, O_NONBLOCK);
	(void)fcntl(fd, F_SETFD, FD_CLOEXEC);
	(void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &(int){ 1 }, sizeof(int));
	_fd = fd;
	_have.length = _wait.length = 0;
	_in = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, (uintptr_t)fd, 0, _queue);
	dispatch_source_set_event_handler(_in, ^{ [self hear]; });
	dispatch_source_set_cancel_handler(_in, ^{ close(fd); });
	dispatch_resume(_in);
	[self say:[@"H " stringByAppendingString:_what]];
}

- (void)drop
{
	bool was = _up;

	if (_fd < 0) {
		return;
	}
	dispatch_source_cancel(_in);
	_in = nil;
	_fd = -1;
	_up = false;
	if (was) {
		ph_say("scion-phoned is gone");
		_lost();
	}
	[self later];
}

- (void)hear
{
	char buffer[8192], *end;
	ssize_t n = recv(_fd, buffer, sizeof(buffer), 0);

	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR) || _have.length > LONGEST) {
		[self drop];
		return;
	}
	if (n < 0) {
		return;
	}
	[_have appendBytes:buffer length:(NSUInteger)n];
	memset_s(buffer, sizeof(buffer), 0, sizeof(buffer));
	while (_fd >= 0 && (end = memchr(_have.mutableBytes, '\n', _have.length)) != NULL) {
		NSUInteger used = (NSUInteger)(end - (char *)_have.mutableBytes) + 1;
		NSMutableData *line = [NSMutableData dataWithBytes:_have.bytes length:used];

		[_have replaceBytesInRange:NSMakeRange(0, used) withBytes:NULL length:0];
		((char *)line.mutableBytes)[used - 1] = 0;
		if (!_up) {
			ph_say("scion-phoned answers");
			_up = _everUp = true;
			_tries = 0;
		}
		@autoreleasepool {
			_line(line.mutableBytes);
		}
	}
}

- (bool)say:(NSString *)line
{
	NSData *d = [[line stringByAppendingString:@"\n"] dataUsingEncoding:NSUTF8StringEncoding];

	if (_fd < 0 || _wait.length + d.length > LONGEST) {
		return false;
	}
	[_wait appendData:d];
	[self push];
	return _fd >= 0;
}

- (void)push
{
	ssize_t n = _fd >= 0 && _wait.length != 0 ? send(_fd, _wait.bytes, _wait.length, 0) : 0;

	if (n < 0 && errno != EAGAIN && errno != EINTR) {
		dispatch_async(_queue, ^{ [self drop]; });
		return;
	}
	if (n > 0) {
		[_wait replaceBytesInRange:NSMakeRange(0, (NSUInteger)n) withBytes:NULL length:0];
	}
	if (_fd >= 0 && _wait.length != 0) {
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 50 * (int64_t)NSEC_PER_MSEC), _queue, ^{ [self push]; });
	}
}

@end

__attribute__((constructor)) static void
start(void)
{
	const char *me = getprogname();

	if (strcmp(me, "callservicesd") == 0) {
		ph_calls_start();
	} else if (strcmp(me, "InCallService") == 0) {
		ph_screen_start();
	} else if (strcmp(me, "imagent") == 0) {
		ph_texts_start();
	}
}
