/*
 * libhakios.mescal.dylib: inside appstored / itunesstored / AppStore, this makes the App Store's SAP
 * (Mescal) signature -- the one thing that stands between the storefront token and a 200.
 *
 * Why. The storefront-token request (sf-api-token-service/apiToken) is refused 401 because it carries
 * no X-Apple-ActionSignature: on this phone -[AMSMescalSession signData:bag:error:] cannot produce one
 * (its CoreFP returns -42184, an obfuscated check it will not pass without a real FairPlay
 * provisioning, and fairplayd is dead besides). The signature is NOT rooted in the Secure Enclave,
 * though -- it is Apple's software, and ipatool's engine makes an Apple-accepted one by running the
 * macOS CoreFP under emulation (Unicorn, x86 translated to arm64). That engine runs ON THE PHONE now as
 * `sapd` (tools/sapd, cross-built for ios/arm64 on Linux; started by rc.jobs), reached at
 * 127.0.0.1:8099. sapd itself does the small SAP setup handshake with Apple (fpinit/mzstatic) over the
 * phone's own Wi-Fi; nothing runs on a host computer any more.
 *
 * What this does. It replaces -[AMSMescalSession signData:bag:error:] with one that POSTs the bytes to
 * sapd and returns sapd's signature. AMS then does the rest unchanged -- ams_addMescalHeaderWithType:
 * puts the signature in X-Apple-ActionSignature and sends the request -- so the store signs and talks
 * to Apple exactly as a real device would, with the one step it cannot do here delegated to the local
 * sapd. The host and port are a boot constant (localhost).
 */
#import <Foundation/Foundation.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <arpa/inet.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define SAPD_HOST "127.0.0.1"
#define SAPD_PORT 8099
#define SAPD_URL "http://127.0.0.1:8099/sign"   /* sapd runs on the phone itself (tools/sapd, rc.jobs); no host */

static bool ours;

static void
say(const char *format, ...)
{
	char line[320];
	va_list ap;
	int n, fd;

	va_start(ap, format);
	n = vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 1) {
		n = (int)sizeof(line) - 1;
	}
	fd = open("/dev/console", O_WRONLY);
	if (fd >= 0) {
		write(fd, line, (size_t)n);
		close(fd);
	}
	write(2, line, (size_t)n);
}

/*
 * POST the bytes to sapd over a plain BSD loopback TCP socket (127.0.0.1:8099).
 * Avoids [NSURLSession sharedSession] so sapd calls never hit App Transport Security,
 * nsurlsessiond XPC, or re-enter libscion_store's NSURLSession hooks.
 */
static bool
sapd_send_all(int fd, const uint8_t *buf, size_t len)
{
	size_t off = 0;

	while (off < len) {
		ssize_t n = send(fd, buf + off, len - off, 0);
		if (n > 0) {
			off += (size_t)n;
			continue;
		}
		if (n < 0 && errno == EINTR) {
			continue;
		}
		return false;
	}
	return true;
}

static NSData *
sapd_sign(NSData *data)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		return nil;
	}
	int one = 1;
	(void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
	struct timeval tv = { .tv_sec = 25, .tv_usec = 0 };
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	(void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_port = htons(SAPD_PORT);
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
		say("hakios: mescal: sapd: connect to 127.0.0.1:%d failed (errno %d): nothing listens, or it is not up yet\n",
		    SAPD_PORT, errno);
		close(fd);
		return nil;
	}

	char hdr[256];
	int hlen = snprintf(hdr, sizeof(hdr),
	    "POST /sign HTTP/1.1\r\n"
	    "Host: %s:%d\r\n"
	    "Content-Type: application/octet-stream\r\n"
	    "Content-Length: %lu\r\n"
	    "Connection: close\r\n"
	    "\r\n",
	    SAPD_HOST, SAPD_PORT, (unsigned long)data.length);
	if (hlen <= 0 || hlen >= (int)sizeof(hdr) ||
	    !sapd_send_all(fd, (const uint8_t *)hdr, (size_t)hlen) ||
	    (data.length > 0 && !sapd_send_all(fd, (const uint8_t *)data.bytes, data.length))) {
		close(fd);
		return nil;
	}

	NSMutableData *raw = [NSMutableData data];
	uint8_t buf[4096];
	for (;;) {
		ssize_t n = recv(fd, buf, sizeof(buf), 0);
		if (n > 0) {
			if (raw.length + (size_t)n > 262144u) {
				break;
			}
			[raw appendBytes:buf length:(size_t)n];
			continue;
		}
		if (n < 0 && errno == EINTR) {
			continue;
		}
		break;
	}
	close(fd);

	const char *bytes = (const char *)raw.bytes;
	size_t len = raw.length;
	const char *sep = NULL;
	for (size_t i = 0; i + 4 <= len; i++) {
		if (bytes[i] == '\r' && bytes[i + 1] == '\n' &&
		    bytes[i + 2] == '\r' && bytes[i + 3] == '\n') {
			sep = bytes + i;
			break;
		}
	}
	if (sep == NULL) {
		say("hakios: mescal: sapd: connected, but %lu bytes of answer and no header's end (errno %d; the wait is 25 s)\n",
		    (unsigned long)len, errno);
		return nil;
	}
	/* Require HTTP/1.x 200 status line */
	const char *sp = memchr(bytes, ' ', (size_t)(sep - bytes));
	if (sp == NULL || atoi(sp + 1) != 200) {
		const char *body = sep + 4;
		int blen = (int)(len - (size_t)(body - bytes));

		say("hakios: mescal: sapd: answered HTTP %d: %.*s\n", sp != NULL ? atoi(sp + 1) : 0,
		    blen > 160 ? 160 : blen, body);
		return nil;
	}
	size_t body_off = (size_t)((sep + 4) - bytes);
	size_t body_len = len - body_off;
	if (body_len == 0) {
		return nil;
	}
	return [NSData dataWithBytes:bytes + body_off length:body_len];
}

static id (*old_signData)(id, SEL, id, id, NSError **);

static id
new_signData(id self, SEL _cmd, id data, id bag, NSError **error)
{
	NSData *signature = [data isKindOfClass:[NSData class]] ? sapd_sign(data) : nil;

	if (signature.length > 0) {
		say("hakios: mescal: signData %lu bytes -> sapd signature %lu bytes (X-Apple-ActionSignature)\n",
		    (unsigned long)[data length], (unsigned long)signature.length);
		if (error != NULL) {
			*error = nil;
		}
		return signature;
	}
	say("hakios: mescal: signData %lu bytes -> sapd gave nothing, falling back to the device\n",
	    (unsigned long)[data length]);
	return old_signData(self, _cmd, data, bag, error);
}

/*
 * Higher up, and the one that actually matters on iOS 27: +[AMSMescal signaturePromiseFromData:type:bag:]
 * returns a promise of the X-Apple-ActionSignature. The device's own path to it goes through the FairPlay
 * SAP session (getHardwareInfo, then SAPInit, which fails -42605 on this phone), so signData is never
 * reached. Here we skip the whole FairPlay session: take the data this would sign, get the local sapd (phone CoreFP)
 * to sign it, and hand back a finished AMSPromise holding the signature. Same bytes a working device's
 * signData would have produced, so AMS adds the header and amp-api is authorised.
 */
/*
 * "type" is an NSInteger and must be declared as one. This file is ARC, so a parameter declared `id`
 * is retained on entry: declared `id`, the integer 1 went to objc_retain and the App Store died the
 * moment it asked for a signature -- signal 11, far 1, esr 92000005 (a read of address 1), with lr
 * in this library at the third of four retains. It had just drawn Today (18.11).
 */
static id (*old_sig_from_data)(id, SEL, id, NSInteger, id);

static id
new_sig_from_data(id self, SEL _cmd, id data, NSInteger type, id bag)
{
	NSData *signature = [data isKindOfClass:[NSData class]] ? sapd_sign(data) : nil;
	Class promiseCls = objc_getClass("AMSPromise");

	if (signature.length > 0 && promiseCls != Nil) {
		id promise = ((id (*)(id, SEL, id))objc_msgSend)((id)promiseCls,
		    sel_registerName("promiseWithResult:"), signature);

		say("hakios: mescal: signaturePromiseFromData %lu bytes -> sapd %lu bytes, finished promise (no FairPlay)\n",
		    (unsigned long)[data length], (unsigned long)signature.length);
		if (promise != nil) {
			return promise;
		}
	}
	say("hakios: mescal: signaturePromiseFromData %lu bytes -> sapd gave nothing (or no AMSPromise), falling back\n",
	    (unsigned long)[data length]);
	return old_sig_from_data(self, _cmd, data, type, bag);
}

/*
 * The synchronous form, +[AMSMescal signatureFromData:type:bag:error:], is the one Weather signs with
 * (WeatherDaemon's WDSJWTMescalSigner, in weatherd and com.apple.weatherkit.authservice). The same sapd
 * signature goes back; Apple's own runs only when sapd gives nothing. "type" is an NSInteger, as above.
 */
static id (*old_sig_sync)(id, SEL, id, NSInteger, id, NSError **);

static id
new_sig_sync(id self, SEL _cmd, id data, NSInteger type, id bag, NSError **error)
{
	NSData *signature = [data isKindOfClass:[NSData class]] ? sapd_sign(data) : nil;

	if (signature.length > 0) {
		say("hakios: mescal: signatureFromData (type %ld) %lu bytes -> sapd %lu bytes (\"%s\")\n", (long)type,
		    (unsigned long)[data length], (unsigned long)signature.length, getprogname());
		if (error != NULL) {
			*error = nil;
		}
		return signature;
	}
	say("hakios: mescal: signatureFromData (type %ld) %lu bytes -> sapd gave nothing, falling back (\"%s\")\n", (long)type,
	    (unsigned long)[data length], getprogname());
	return old_sig_sync(self, _cmd, data, type, bag, error);
}

static char kBareSignerKey;

static bool
is_bare_signer(id obj)
{
	return obj != nil && objc_getAssociatedObject(obj, &kBareSignerKey) != nil;
}

/*
 * The real signing primitive on iOS 27: -[AMSMescalFairPlay signData:error:]. It is this method that runs
 * the FairPlay crypto -- getHardwareInfo (our C hook), then SAPInit (fails -42605 on this phone), then the
 * signature -- so replacing it outright is what finally bypasses the whole FairPlay SAP session. We hand the
 * bytes to the local sapd and return its signature; the FairPlay path is never taken.
 */
static id (*old_fp_signData)(id, SEL, id, NSError **);

static id
new_fp_signData(id self, SEL _cmd, id data, NSError **error)
{
	NSData *signature = [data isKindOfClass:[NSData class]] ? sapd_sign(data) : nil;

	if (signature.length > 0) {
		say("hakios: mescal: AMSMescalFairPlay signData %lu bytes -> sapd %lu bytes, no FairPlay (X-Apple-ActionSignature)\n",
		    (unsigned long)[data length], (unsigned long)signature.length);
		if (error != NULL) {
			*error = nil;
		}
		return signature;
	}
	if (is_bare_signer(self)) {
		say("hakios: mescal: AMSMescalFairPlay signData %lu bytes -> sapd gave nothing (bare signer, skipping FairPlay)\n",
		    (unsigned long)[data length]);
		if (error != NULL) {
			*error = [NSError errorWithDomain:@"AMSErrorDomain" code:12 userInfo:@{
				NSLocalizedDescriptionKey: @"sapd Mescal signer unavailable",
			}];
		}
		return nil;
	}
	say("hakios: mescal: AMSMescalFairPlay signData %lu bytes -> sapd gave nothing, falling back to FairPlay\n",
	    (unsigned long)[data length]);
	return old_fp_signData(self, _cmd, data, error);
}

/*
 * The session that holds the FairPlay signer, -[AMSMescalFairPlay initWithMescalType:logKey:error:], runs
 * getHardwareInfo then the obfuscated SAP init (_cp2g1b9ro), which returns -42605 on this phone, so the init
 * returns nil and the signer is never created -- signData is never called. We let the init yield a usable
 * object anyway (a fresh bare instance when the real one fails) and say it isComplete, so AMS goes on to call
 * signData, which we send to sapd. The FairPlay SAP crypto is never needed on the device.
 * Its type is a number too (a long long in the cache), so it is declared as one, like "type" above.
 *
 * CRITICAL ARC ABI: initWithMescalType:logKey:error: is in the ObjC init method family (consumes self,
 * returns +1 retained). Because this hook is a C function compiled under -fobjc-arc, both the hook and
 * old_fp_initType MUST carry ns_consumed/ns_returns_retained. Without ns_returns_retained, Clang emits
 * objc_autoreleaseReturnValue on the bare AMSMescalFairPlay while the caller expects +1 ownership without
 * retaining it; draining the autorelease pool frees the object (UAF) and later [fairPlay exchangeData:error:]
 * hits a reused allocation (e.g. -[__NSDictionaryI exchangeData:error:]: unrecognized selector).
 */
typedef __attribute__((ns_returns_retained)) id (*fp_init_imp_t)(
    __attribute__((ns_consumed)) id, SEL, intptr_t, id, NSError **);
static fp_init_imp_t old_fp_initType;

static __attribute__((ns_returns_retained)) id
new_fp_initType(__attribute__((ns_consumed)) id self, SEL _cmd, intptr_t type, id logKey, NSError **error)
{
	NSError *e = nil;
	id result = old_fp_initType(self, _cmd, type, logKey, &e);

	if (result != nil) {
		if (error != NULL) {
			*error = e;
		}
		return result;
	}
	/* the real init failed (SAPInit -42605) and released self; hand back a fresh +1 retained bare signer for sapd */
	if (error != NULL) {
		*error = nil;
	}
	say("hakios: mescal: AMSMescalFairPlay initWithMescalType failed (SAPInit); a bare signer stands in for sapd\n");
	id bare = class_createInstance(objc_getClass("AMSMescalFairPlay"), 0);
	if (bare != nil) {
		objc_setAssociatedObject(bare, &kBareSignerKey, @YES, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
	}
	return bare;
}

static char (*old_fp_isComplete)(id, SEL);

static char
new_fp_isComplete(id self, SEL _cmd)
{
	(void)self, (void)_cmd;
	return 1;       /* the bare signer is "ready"; the real readiness came from FairPlay we do not have */
}

/*
 * The session-level signer, -[AMSMescalSession signData:bag:] (the real selector; there is no :error:).
 * This is what AMSMescal reaches to turn the request bytes into the X-Apple-ActionSignature; send those
 * bytes to sapd, whose emulated CoreFP did the whole SAP setup, and return its signature.
 */
static id (*old_session_signData)(id, SEL, id, id);

static id
new_session_signData(id self, SEL _cmd, id data, id bag)
{
	NSData *signature = [data isKindOfClass:[NSData class]] ? sapd_sign(data) : nil;
	Class promiseCls = objc_getClass("AMSPromise");

	if (signature.length > 0 && promiseCls != Nil) {
		/* signData:bag: is async: it returns a Promise<Data>, and the caller sends it -thenWithBlock:.
		 * Hand back a finished AMSPromise holding sapd's signature, not the raw bytes (that crashed with
		 * -[OS_dispatch_data thenWithBlock:] unrecognized selector). */
		id promise = ((id (*)(id, SEL, id))objc_msgSend)((id)promiseCls,
		    sel_registerName("promiseWithResult:"), signature);

		say("hakios: mescal: -[AMSMescalSession signData:bag:] %lu bytes -> sapd %lu bytes, finished promise\n",
		    (unsigned long)[data length], (unsigned long)signature.length);
		if (promise != nil) {
			return promise;
		}
	}
	say("hakios: mescal: -[AMSMescalSession signData:bag:] %lu bytes -> sapd gave nothing, falling back\n",
	    (unsigned long)[data length]);
	return old_session_signData(self, _cmd, data, bag);
}

/* the SAP handshake steps on AMSMescalFairPlay, logged so the flow before signData is visible */
static id (*old_fp_exchange)(id, SEL, id, NSError **);
static id
new_fp_exchange(id self, SEL _cmd, id data, NSError **error)
{
	if (is_bare_signer(self)) {
		say("hakios: mescal: AMSMescalFairPlay exchangeData (%lu bytes) on bare signer -> no-op (sapd owns SAP)\n",
		    (unsigned long)[data length]);
		if (error != NULL) {
			*error = nil;
		}
		return [NSData data];
	}
	say("hakios: mescal: AMSMescalFairPlay exchangeData called (%lu bytes) -- SAP handshake step\n",
	    (unsigned long)[data length]);
	return old_fp_exchange(self, _cmd, data, error);
}

static id (*old_fp_prime)(id, SEL, id, NSError **);
static id
new_fp_prime(id self, SEL _cmd, id data, NSError **error)
{
	NSData *signature = [data isKindOfClass:[NSData class]] ? sapd_sign(data) : nil;

	if (signature.length > 0) {
		if (error != NULL) {
			*error = nil;
		}
		return signature;
	}
	if (is_bare_signer(self)) {
		if (error != NULL) {
			*error = [NSError errorWithDomain:@"AMSErrorDomain" code:12 userInfo:@{
				NSLocalizedDescriptionKey: @"sapd Mescal signer unavailable",
			}];
		}
		return nil;
	}
	return old_fp_prime(self, _cmd, data, error);
}

static BOOL (*old_fp_verifySig)(id, SEL, id, id, NSError **);
static BOOL
new_fp_verifySig(id self, SEL _cmd, id signature, id data, NSError **error)
{
	if (is_bare_signer(self)) {
		if (error != NULL) {
			*error = nil;
		}
		return YES;
	}
	return old_fp_verifySig(self, _cmd, signature, data, error);
}

static BOOL (*old_fp_verifyPrime)(id, SEL, id, NSError **);
static BOOL
new_fp_verifyPrime(id self, SEL _cmd, id signature, NSError **error)
{
	if (is_bare_signer(self)) {
		if (error != NULL) {
			*error = nil;
		}
		return YES;
	}
	return old_fp_verifyPrime(self, _cmd, signature, error);
}

/*
 * PRIVATE ACCESS TOKENS, refused at once. Before it uses the storefront token, AppleMediaServices asks for
 * a media token backed by a Private Access Token: -[AMSMediaTokenService _fetchPatBasedToken:...] makes an
 * NSPPrivateAccessTokenFetcher with the challenge it keeps (in /var, which survives a reboot now) and calls
 * -fetchTokenWithQueue:completionHandler:, which goes to networkserviceproxy. A token needs Apple's
 * attestation of the device, which this phone cannot give, and the daemon never answers at all -- it sits in
 * its run loop -- so AMS waits out its 30-second promise ("Error fetching Private Access Token: Promise Timed
 * Out") and only then fetches the storefront token, which comes in 0.2 s. Every launch of the App Store spent
 * those 30 s on "Loading...". Measured in the App Store: the fetch called at 0.6 ms, the fallback at 30405 ms.
 *
 * Where Private Access Tokens are not available, the fetcher fails, and AMS falls back at once. So the
 * fetcher fails here, on the queue it was given, with the completion's own shape: (NSData *token, NSError *).
 * A completion of any other shape is passed through untouched.
 */
static void (*old_pat_fetch)(id, SEL, dispatch_queue_t, id);
static bool pat_hooked;

static const char *
block_signature(id block)
{
	struct {
		void *isa;
		int flags, reserved;
		void *invoke;
		struct {
			unsigned long reserved, size;
			void *rest[3];
		} *descriptor;
	} *b = (__bridge void *)block;

	if (block == nil || (b->flags & (1 << 30)) == 0) {
		return NULL;
	}
	return (const char *)b->descriptor->rest[(b->flags & (1 << 25)) != 0 ? 2 : 0];
}

static void
new_pat_fetch(id self, SEL cmd, dispatch_queue_t queue, id handler)
{
	const char *signature = block_signature(handler);
	static int told;

	if (signature == NULL || strcmp(signature, "v24@?0@\"NSData\"8@\"NSError\"16") != 0) {
		old_pat_fetch(self, cmd, queue, handler);
		return;
	}
	if (told < 3) {
		told++;
		say("hakios: mescal: a Private Access Token is asked for: refused at once (none can be had here)\n");
	}
	void (^done)(NSData *, NSError *) = handler;
	NSError *error = [NSError errorWithDomain:@"NSPErrorDomain" code:1 userInfo:@{
		NSLocalizedDescriptionKey: @"Private Access Tokens are not available on this device" }];
	dispatch_async(queue != nil ? queue : dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
		done(nil, error);
	});
}

static void
hook_pat_fetcher(void)
{
	Class fetcher = objc_getClass("NSPPrivateAccessTokenFetcher");
	Method method = fetcher != Nil ? class_getInstanceMethod(fetcher,
	    sel_registerName("fetchTokenWithQueue:completionHandler:")) : NULL;

	if (pat_hooked || method == NULL) {
		return;
	}
	pat_hooked = true;
	old_pat_fetch = (void (*)(id, SEL, dispatch_queue_t, id))method_getImplementation(method);
	method_setImplementation(method, (IMP)new_pat_fetch);
	say("hakios: mescal: -[NSPPrivateAccessTokenFetcher fetchTokenWithQueue:completionHandler:] refuses at once\n");
}

/*
 * NetworkServiceProxy is soft-linked by AMS, so it usually arrives after this library. Its image is told by
 * its own name, read from its header: this runs under dyld's loader lock, and nothing that could want
 * another lock (no class lookup, no os_log) happens before the one image that matters is here.
 */
static bool mescal_hooked;

static void
install_mescal_hooks(void)
{
	Class cls;
	Method method;

	if (__atomic_load_n(&mescal_hooked, __ATOMIC_ACQUIRE)) {
		return;
	}
	if (objc_getClass("AMSMescalSession") == Nil && objc_getClass("AMSMescal") == Nil &&
	    objc_getClass("AMSMescalFairPlay") == Nil) {
		return;
	}
	if (__atomic_exchange_n(&mescal_hooked, true, __ATOMIC_ACQ_REL)) {
		return;
	}
	ours = true;
	cls = objc_getClass("AMSMescalSession");
	method = cls != NULL ? class_getInstanceMethod(cls, sel_registerName("signData:bag:error:")) : NULL;
	if (method != NULL) {
		old_signData = (id (*)(id, SEL, id, id, NSError **))method_getImplementation(method);
		method_setImplementation(method, (IMP)new_signData);
		say("hakios: mescal: -[AMSMescalSession signData:bag:error:] now delegates to sapd at " SAPD_URL "\n");
	} else {
		say("hakios: mescal: AMSMescalSession -signData:bag:error: not found (will rely on the promise hook)\n");
	}
	/* the one that matters on iOS 27: the whole-signature class method, hooked to answer sapd's bytes */
	{
		Class mescal = objc_getClass("AMSMescal");
		Method cm = mescal != Nil ? class_getClassMethod(mescal,
		    sel_registerName("signaturePromiseFromData:type:bag:")) : NULL;

		if (cm != NULL) {
			old_sig_from_data = (id (*)(id, SEL, id, NSInteger, id))method_getImplementation(cm);
			method_setImplementation(cm, (IMP)new_sig_from_data);
			say("hakios: mescal: +[AMSMescal signaturePromiseFromData:type:bag:] now returns sapd's "
			    "signature (bypasses the FairPlay SAP session)\n");
		} else {
			say("hakios: mescal: +[AMSMescal signaturePromiseFromData:type:bag:] not found\n");
		}
	}
	/* the synchronous form, which Weather signs with */
	{
		Class mescal = objc_getClass("AMSMescal");
		Method cm = mescal != Nil ? class_getClassMethod(mescal, sel_registerName("signatureFromData:type:bag:error:")) : NULL;

		if (cm != NULL) {
			old_sig_sync = (id (*)(id, SEL, id, NSInteger, id, NSError **))method_getImplementation(cm);
			method_setImplementation(cm, (IMP)new_sig_sync);
			say("hakios: mescal: +[AMSMescal signatureFromData:type:bag:error:] now returns sapd's signature\n");
		} else {
			say("hakios: mescal: +[AMSMescal signatureFromData:type:bag:error:] not found\n");
		}
	}
	/* the primitive that actually runs the FairPlay crypto -- replacing it is what makes amp-api authorise */
	{
		Class fp = objc_getClass("AMSMescalFairPlay");
		Method fpm = fp != Nil ? class_getInstanceMethod(fp, sel_registerName("signData:error:")) : NULL;

		if (fpm != NULL) {
			old_fp_signData = (id (*)(id, SEL, id, NSError **))method_getImplementation(fpm);
			method_setImplementation(fpm, (IMP)new_fp_signData);
			say("hakios: mescal: -[AMSMescalFairPlay signData:error:] now delegates to sapd (bypasses FairPlay crypto)\n");
		} else {
			say("hakios: mescal: -[AMSMescalFairPlay signData:error:] not found\n");
		}
		/* let the signer be created and look ready despite the FairPlay SAP init failing */
		if (fp != Nil) {
			Method im = class_getInstanceMethod(fp, sel_registerName("initWithMescalType:logKey:error:"));
			Method cm2 = class_getInstanceMethod(fp, sel_registerName("isComplete"));

			if (im != NULL) {
				old_fp_initType = (fp_init_imp_t)method_getImplementation(im);
				method_setImplementation(im, (IMP)new_fp_initType);
				say("hakios: mescal: -[AMSMescalFairPlay initWithMescalType:logKey:error:] survives SAPInit failure\n");
			}
			if (cm2 != NULL) {
				old_fp_isComplete = (char (*)(id, SEL))method_getImplementation(cm2);
				method_setImplementation(cm2, (IMP)new_fp_isComplete);
				say("hakios: mescal: -[AMSMescalFairPlay isComplete] now answers YES\n");
			}
			{
				Method em = class_getInstanceMethod(fp, sel_registerName("exchangeData:error:"));
				Method pm = class_getInstanceMethod(fp, sel_registerName("primingSignatureForData:error:"));
				Method vm = class_getInstanceMethod(fp, sel_registerName("verifySignature:forData:error:"));
				Method vpm = class_getInstanceMethod(fp, sel_registerName("verifyPrimeSignature:error:"));

				if (em != NULL) {
					old_fp_exchange = (id (*)(id, SEL, id, NSError **))method_getImplementation(em);
					method_setImplementation(em, (IMP)new_fp_exchange);
				}
				if (pm != NULL) {
					old_fp_prime = (id (*)(id, SEL, id, NSError **))method_getImplementation(pm);
					method_setImplementation(pm, (IMP)new_fp_prime);
				}
				if (vm != NULL) {
					old_fp_verifySig = (BOOL (*)(id, SEL, id, id, NSError **))method_getImplementation(vm);
					method_setImplementation(vm, (IMP)new_fp_verifySig);
				}
				if (vpm != NULL) {
					old_fp_verifyPrime = (BOOL (*)(id, SEL, id, NSError **))method_getImplementation(vpm);
					method_setImplementation(vpm, (IMP)new_fp_verifyPrime);
				}
			}
		}
	}
	/* the session-level sign is the one AMSMescal reaches; route it to sapd */
	{
		Class ss = objc_getClass("AMSMescalSession");
		Method sm = ss != Nil ? class_getInstanceMethod(ss, sel_registerName("signData:bag:")) : NULL;

		if (sm != NULL) {
			old_session_signData = (id (*)(id, SEL, id, id))method_getImplementation(sm);
			method_setImplementation(sm, (IMP)new_session_signData);
			say("hakios: mescal: -[AMSMescalSession signData:bag:] now delegates to sapd\n");
		} else {
			say("hakios: mescal: -[AMSMescalSession signData:bag:] not found\n");
		}
	}
}

static void
pat_image_added(const struct mach_header *header, __unused intptr_t slide)
{
	const struct load_command *command;
	const char *name = NULL, *base;

	if ((pat_hooked && __atomic_load_n(&mescal_hooked, __ATOMIC_ACQUIRE)) ||
	    header == NULL || header->magic != MH_MAGIC_64) {
		return;
	}
	command = (const struct load_command *)((const struct mach_header_64 *)(const void *)header + 1);
	for (uint32_t i = 0; i < header->ncmds; i++) {
		if (command->cmd == LC_ID_DYLIB) {
			name = (const char *)command + ((const struct dylib_command *)(const void *)command)->dylib.name.offset;
			break;
		}
		command = (const struct load_command *)(const void *)((const char *)command + command->cmdsize);
	}
	base = name != NULL ? strrchr(name, '/') : NULL;
	if (base != NULL && strcmp(base + 1, "AppleMediaServices") == 0) {
		install_mescal_hooks();
	}
	if (base != NULL && strcmp(base + 1, "NetworkServiceProxy") == 0) {
		hook_pat_fetcher();
	}
}

__attribute__((constructor))
static void
hakios_mescal_init(void)
{
	const char *name = getprogname();

	install_mescal_hooks();
	say("hakios: mescal: ours is in, loaded by \"%s\"%s\n", name != NULL ? name : "(null)",
	    ours ? "" : " (waiting for AppleMediaServices / NetworkServiceProxy)");
	_dyld_register_func_for_add_image(pat_image_added);    /* also called for every image already there */
}
