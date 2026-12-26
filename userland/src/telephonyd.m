/*
 * telephonyd: the stand-in for CommCenter's two client services, so that CoreTelephony's clients find a
 * telephony server that says "no SIM, no service" instead of no server at all.
 *
 * Apple's CommCenter stays out (userland/mkjobs.py's DENY: it needs an Apple baseband on PCIe and dies on
 * AppleBasebandPCI / AppleIPAppender). Without anything behind its services every CoreTelephony client fails
 * its lookups, 190-200 of them a session, and some do worse than fail: SpringBoard's SBTelephonyManager treats
 * a failed CTServerConnection call as a broken connection ("CTServerConnection returned error: (2, 5).
 * Destroying connection"), builds a new one and asks again, about once a second for as long as the display is
 * on, and the idle timer is reset each time -- the screen never turns itself off. This program serves the two
 * services that CoreTelephony.framework (Darwin userland 16.5, 20F66) connects to:
 *
 *   com.apple.commcenter.xpc                  _CTServerConnection*: plain XPC. A request is a dictionary with
 *                                             "kRequest" = the request's name (kRegistrationGetProperty,
 *                                             kPacketCreateDormancySuspendAssertion, kWhois, kPing, ... about
 *                                             270 names) and its own keys; the answer is a dictionary, sent
 *                                             as the reply when one is expected. CoreTelephony reads an
 *                                             answer as an error only if it is not a dictionary (that is
 *                                             the (2, 5) above: kCTErrorDomainMach, KERN_FAILURE) or it
 *                                             carries "kPosixError" / "kMachError"; otherwise it takes the
 *                                             keys it wants from it, and a key that is not there is "no
 *                                             value" (no country code, no operator, not in emergency
 *                                             callback mode). So every request is answered, with an empty
 *                                             dictionary unless serve_ctserver() knows better. An
 *                                             assertion (dormancy suspend, keep-alive, ...) is a
 *                                             connection of its own that lives as long as it is held.
 *
 *   com.apple.commcenter.coretelephony.xpc    CoreTelephonyClient (CoreTelephonyClientMux): NSXPC, the protocol
 *                                             CTXPCServiceInterface (31 protocols, 384 methods in 16.5). The
 *                                             interface is made the way the client makes it (-[CoreTelephonyClientMux
 *                                             _connect_sync]: the protocol, plus the property-list classes for
 *                                             the carrier bundle and preference values), and each method is
 *                                             answered from its own signature, read from the protocol at
 *                                             run time (the extended method types): every method but one
 *                                             has a reply block, and the reply block is always called.
 *                                             The answers that set the "no SIM" state are given in full --
 *                                             getSubscriptionInfo: and getActiveContexts: with no
 *                                             subscriptions, getDescriptorsForDomain:completion: with no
 *                                             descriptors, getDualSimCapability: "not supported", ping: and
 *                                             registerForNotifications:completion: as done. With no
 *                                             subscription a client has no context to ask about, and the
 *                                             rest (each one about a SIM, a carrier, a network, a call) is
 *                                             answered as a device without cellular hardware would be:
 *                                             no value (nil, NO, 0) and an NSError, NSPOSIXErrorDomain
 *                                             ENODEV. Nothing is ever sent to the clients unasked.
 *
 * The other services in CommCenter's plist (cupolicy, carrierspace, atcs, the CellularPlan daemon, ...) are
 * asked for a handful of times a session and are left alone.
 *
 * The modem: this is meant to become the place where the phone's own modem state reaches CoreTelephony. The
 * kernel's modem drivers publish it as sysctl kern.hakios.cellular_* (drivers/modem/hakios.mpss.c on redwood;
 * the Exynos 9810's Shannon driver, drivers/modem/shannon/hakios.shannon.c, does not yet: docs/cellular.md), and
 * modem_read() below reads them. Today
 * nothing there says that a SIM is in, so have_subscription() is false and every answer is "no SIM"; that
 * function and the two subscription answers are where a real subscription goes once the kernel has one.
 *
 *   telephonyd            serve (launchd: com.hakios.telephonyd.plist)
 *   kill -USR1 <pid>      say the counts: every request and method asked so far, how often, and by whom
 */
#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <errno.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

/* ---- libxpc: the SDK carries no headers for it, the library is in libSystem (as in gnssd.m) ---------------- */

typedef void *xpc_object_t;
typedef xpc_object_t xpc_connection_t;
typedef const struct _xpc_type_s *xpc_type_t;
typedef void (^xpc_handler_t)(xpc_object_t);
typedef bool (^xpc_dictionary_applier_t)(const char *, xpc_object_t);
extern const struct _xpc_type_s _xpc_type_connection, _xpc_type_dictionary, _xpc_type_error;
#define XPC_TYPE_CONNECTION (&_xpc_type_connection)
#define XPC_TYPE_DICTIONARY (&_xpc_type_dictionary)
#define XPC_TYPE_ERROR (&_xpc_type_error)
#define XPC_CONNECTION_MACH_SERVICE_LISTENER (1 << 0)
xpc_connection_t xpc_connection_create_mach_service(const char *, dispatch_queue_t, uint64_t);
void xpc_connection_set_event_handler(xpc_connection_t, xpc_handler_t);
void xpc_connection_resume(xpc_connection_t);
void xpc_connection_send_message(xpc_connection_t, xpc_object_t);
pid_t xpc_connection_get_pid(xpc_connection_t);
xpc_type_t xpc_get_type(xpc_object_t);
void xpc_release(xpc_object_t);
xpc_object_t xpc_dictionary_create_reply(xpc_object_t);
const char *xpc_dictionary_get_string(xpc_object_t, const char *);
bool xpc_dictionary_apply(xpc_object_t, xpc_dictionary_applier_t);
xpc_object_t xpc_dictionary_get_value(xpc_object_t, const char *);
void xpc_dictionary_set_bool(xpc_object_t, const char *, bool);
bool xpc_bool_get_value(xpc_object_t);
int64_t xpc_int64_get_value(xpc_object_t);
extern const struct _xpc_type_s _xpc_type_bool, _xpc_type_int64;
#define XPC_TYPE_BOOL (&_xpc_type_bool)
#define XPC_TYPE_INT64 (&_xpc_type_int64)

/* libobjc's, as the runtime has it: a protocol method's types with the class names and the blocks' own signatures */
const char *_protocol_getMethodTypeEncoding(Protocol *, SEL, BOOL, BOOL);
/* libproc's */
int proc_name(int pid, void *buffer, uint32_t size);

static void
say(const char *fmt, ...)
{
	va_list ap;
	time_t t = time(NULL);
	char ts[16];

	strftime(ts, sizeof(ts), "%H:%M:%S", localtime(&t));
	fprintf(stderr, "telephonyd %s: ", ts);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static NSString *
process_name(pid_t pid)
{
	char name[64] = "";

	if (pid <= 0 || proc_name(pid, name, sizeof(name)) <= 0) {
		return [NSString stringWithFormat:@"pid %d", pid];
	}
	return [NSString stringWithFormat:@"%s[%d]", name, pid];
}

/* ---- what is asked: counted, the first of each said, all of them said on SIGUSR1 ----------------------- */

static NSMutableDictionary<NSString *, NSNumber *> *asked;            /* "service what" -> count */
static NSMutableDictionary<NSString *, NSMutableSet<NSString *> *> *askers;  /* "service what" -> process names */

static void
count(const char *service, NSString *what, pid_t pid)
{
	NSString *key = [NSString stringWithFormat:@"%s %@", service, what];
	NSString *who = process_name(pid);
	NSString *per = [NSString stringWithFormat:@"%@ %@", key, [who componentsSeparatedByString:@"["][0]];
	static NSMutableSet<NSString *> *seen;  /* "service what process": the first of each process logged, not only the first of all */
	bool first;

	@synchronized(asked) {
		if (seen == nil) {
			seen = [NSMutableSet set];
		}
		first = ![seen containsObject:per];
		[seen addObject:per];
		asked[key] = @(asked[key].unsignedLongValue + 1);
		if (askers[key] == nil) {
			askers[key] = [NSMutableSet set];
		}
		if (askers[key].count < 12) {
			[askers[key] addObject:[who componentsSeparatedByString:@"["][0]];
		}
	}
	if (first) {
		say("%s: %s (first from %s)", service, what.UTF8String, who.UTF8String);
	}
}

static void
say_counts(void)
{
	@synchronized(asked) {
		NSArray *keys = [asked keysSortedByValueUsingComparator:^NSComparisonResult(NSNumber *a, NSNumber *b) {
			return [b compare:a];
		}];

		say("%lu kinds of request so far:", (unsigned long)keys.count);
		for (NSString *key in keys) {
			say("  %6lu  %s  (%s)", asked[key].unsignedLongValue, key.UTF8String,
			    [askers[key].allObjects componentsJoinedByString:@" "].UTF8String);
		}
	}
}

/* ---- the modem, as the kernel publishes it ---------------------------------------------------------------- */

struct modem {
	bool published;                 /* the kernel has kern.hakios.cellular_* at all */
	int up, registered, bars, dbm, radio;
	char operator_[48];             /* "MCC MNC name" of the serving network, "" when none */
	char plmn[12];                  /* its MCC and MNC, digits ("26006"), kern.hakios.cellular_plmn (the S9's driver) */
};

static int
sysctl_int(const char *name, bool *found)
{
	int value = 0;
	size_t size = sizeof(value);

	if (sysctlbyname(name, &value, &size, NULL, 0) != 0) {
		return 0;
	}
	*found = true;
	return value;
}

static void
modem_read(struct modem *m)
{
	size_t size = sizeof(m->operator_) - 1;

	memset(m, 0, sizeof(*m));
	m->up = sysctl_int("kern.hakios.cellular_up", &m->published);
	m->registered = sysctl_int("kern.hakios.cellular_registered", &m->published);
	m->bars = sysctl_int("kern.hakios.cellular_bars", &m->published);
	m->dbm = sysctl_int("kern.hakios.cellular_dbm", &m->published);
	m->radio = sysctl_int("kern.hakios.cellular_radio", &m->published);
	if (sysctlbyname("kern.hakios.cellular_operator", m->operator_, &size, NULL, 0) != 0) {
		m->operator_[0] = '\0';
	}
	size = sizeof(m->plmn) - 1;
	if (sysctlbyname("kern.hakios.cellular_plmn", m->plmn, &size, NULL, 0) != 0) {
		m->plmn[0] = '\0';
	}
}

/*
 * Whether there is a subscription (a SIM) to tell the clients about. The kernel publishes the modem's
 * registration and signal, not a SIM's identity or state, so the answer is no for now: every client sees a
 * device with no SIM. When the kernel publishes the SIM (and telephonyd can say its slot, its ICCID-less
 * context and its home network), this is the switch, and getSubscriptionInfo: / getActiveContexts: below
 * are where the subscription is described.
 */
static bool
have_subscription(const struct modem *m)
{
	static int wanted = -1;         /* boot-arg tel_sim=0: "no SIM" as before, whatever the modem says */

	if (wanted < 0) {
		char args[1024] = "";
		size_t size = sizeof(args) - 1;

		wanted = sysctlbyname("kern.bootargs", args, &size, NULL, 0) != 0 || strstr(args, "tel_sim=0") == NULL;
	}
	/* the Shannon driver's: the CP up and on a network means a SIM it registered with (it never registers without one) */
	return wanted && m->published && m->up != 0 && m->registered != 0;
}

/* the serving network from kern.hakios.cellular_operator ("MCC MNC name"): its parts, "" when not there */
static void
operator_parts(const struct modem *m, char *mcc, char *mnc, char *name, size_t size)
{
	const char *p = m->operator_, *sp1 = strchr(p, ' '), *sp2 = sp1 != NULL ? strchr(sp1 + 1, ' ') : NULL;

	mcc[0] = mnc[0] = name[0] = '\0';
	if (sp1 == NULL) {
		strlcpy(name, p, size);         /* the S9's: the name alone, the code in kern.hakios.cellular_plmn */
		if (strlen(m->plmn) >= 5) {
			snprintf(mcc, size, "%.3s", m->plmn);
			strlcpy(mnc, m->plmn + 3, size);
		}
		return;
	}
	snprintf(mcc, size, "%.*s", (int)(sp1 - p), p);
	if (sp2 == NULL) {
		strlcpy(mnc, sp1 + 1, size);
		return;
	}
	snprintf(mnc, size, "%.*s", (int)(sp2 - sp1 - 1), sp1 + 1);
	strlcpy(name, sp2 + 1, size);
}

/* a property set through key-value coding, by its declared type: an array or a set of `object`, or the value itself */
static void
set_property(id target, const char *key, id value)
{
	objc_property_t property = class_getProperty(object_getClass(target), key);
	const char *attributes = property != NULL ? property_getAttributes(property) : NULL;

	if (attributes == NULL) {
		say("tel_sim: %s has no property %s", class_getName(object_getClass(target)), key);
		return;
	}
	if (strncmp(attributes, "T@\"NSArray\"", 11) == 0 && ![value isKindOfClass:[NSArray class]]) {
		value = @[ value ];
	} else if (strncmp(attributes, "T@\"NSSet\"", 9) == 0 && ![value isKindOfClass:[NSSet class]]) {
		value = [NSSet setWithObject:value];
	}
	@try {
		[target setValue:value forKey:@(key)];
	} @catch (NSException *e) {
		say("tel_sim: %s.%s (%s): %s", class_getName(object_getClass(target)), key, attributes, e.reason.UTF8String);
	}
}

/* an object of `cls` with its collections empty and its numbers 0 (what "nothing yet" is for a usage record) */
static id
empty_object(const char *cls)
{
	Class c = objc_getClass(cls);
	id o = c != Nil ? [c new] : nil;
	unsigned n = 0;
	objc_property_t *props = o != nil ? class_copyPropertyList(c, &n) : NULL;

	for (unsigned k = 0; k < n; k++) {
		const char *a = property_getAttributes(props[k]);
		id v = strncmp(a, "T@\"NSArray\"", 11) == 0 ? @[] : strncmp(a, "T@\"NSMutableArray\"", 18) == 0 ? [NSMutableArray array] :
		    strncmp(a, "T@\"NSDictionary\"", 16) == 0 ? @{} : strncmp(a, "T@\"NSMutableDictionary\"", 23) == 0 ?
		    [NSMutableDictionary dictionary] : strncmp(a, "T@\"NSNumber\"", 12) == 0 ? @0 : nil;

		if (v != nil && strstr(a, ",R") == NULL) {
			@try {
				[o setValue:v forKey:@(property_getName(props[k]))];
			} @catch (NSException *e) {
			}
		}
	}
	free(props);
	return o;
}

/*
 * The data used, for Settings' Mobile Data list: the bytes through pdp_ip0 (kern.hakios.cellular_bytes, from this boot),
 * added up across boots in this program's defaults. The kernel does not count by application: all of it is one entry
 * of the system services. Period 0 is the current one; the earlier ones are 0.
 */
static unsigned long asked_periods = 1;         /* dataUsageForLastPeriods:'s argument, set before it is answered */

static unsigned long long
data_used_total(void)
{
	NSUserDefaults *d = [NSUserDefaults standardUserDefaults];
	unsigned long long now = 0, last = [[d objectForKey:@"UsageLastSeen"] unsignedLongLongValue],
	    base = [[d objectForKey:@"UsageBase"] unsignedLongLongValue];
	size_t size = sizeof(now);

	if (sysctlbyname("kern.hakios.cellular_bytes", &now, &size, NULL, 0) != 0) {
		return base + last;
	}
	if (now < last) {                       /* a new boot: what the last one counted goes into the base */
		base += last;
		[d setObject:@(base) forKey:@"UsageBase"];
	}
	if (now != last) {
		[d setObject:@(now) forKey:@"UsageLastSeen"];
		[d synchronize];
	}
	return base + now;
}

static id
data_usage_record(void)
{
	unsigned long periods = asked_periods > 0 && asked_periods <= 64 ? asked_periods : 1;
	unsigned long long total = data_used_total();
	id usage = [objc_getClass("CTDeviceDataUsage") new];
	NSMutableArray *used = [NSMutableArray array];

	if (usage == nil) {
		return nil;
	}
	for (unsigned long i = 0; i < periods; i++) {
		id native = ((id (*)(id, SEL, unsigned long long, unsigned long long, unsigned long long))objc_msgSend)(
		    [objc_getClass("CTDataUsage") alloc], sel_registerName("initWithHome:roaming:wifi:"), i == 0 ? total : 0, 0, 0);
		id none = ((id (*)(id, SEL, unsigned long long, unsigned long long, unsigned long long))objc_msgSend)(
		    [objc_getClass("CTDataUsage") alloc], sel_registerName("initWithHome:roaming:wifi:"), 0, 0, 0);
		id one = ((id (*)(id, SEL, id, id))objc_msgSend)([objc_getClass("CTDataUsed") alloc],
		    sel_registerName("initWithUsage:proxied:"), native, none);

		if (one != nil) {
			[used addObject:one];
		}
	}
	id all = ((id (*)(id, SEL, id, unsigned long))objc_msgSend)([objc_getClass("CTPerAppDataUsage") alloc],
	    sel_registerName("init:withPeriods:"), @"Transmisja danych (pdp_ip0)", periods);

	@try {
		[all setValue:used forKey:@"used"];     /* (read-only: through its ivar) */
	} @catch (NSException *e) {
		say("usage: CTPerAppDataUsage.used: %s", e.reason.UTF8String);
	}
	((void (*)(id, SEL, unsigned long))objc_msgSend)(usage, sel_registerName("setPeriods:"), periods);
	((void (*)(id, SEL, id))objc_msgSend)(usage, sel_registerName("setApps:"), [NSMutableDictionary dictionary]);
	((void (*)(id, SEL, id))objc_msgSend)(usage, sel_registerName("setUninstalledApps:"), [NSMutableDictionary dictionary]);
	((void (*)(id, SEL, id))objc_msgSend)(usage, sel_registerName("setProxiedOnlyApps:"), [NSMutableDictionary dictionary]);
	((void (*)(id, SEL, id))objc_msgSend)(usage, sel_registerName("setSystemServices:"),
	    all != nil ? [NSMutableDictionary dictionaryWithObject:all forKey:@"com.hakios.datausage.pdp_ip0"] : [NSMutableDictionary dictionary]);
	/* Wi-Fi Assist's use, one per period as `used` (Settings and the description read it by period) */
	NSMutableArray *assist = [NSMutableArray array];

	for (unsigned long i = 0; i < periods; i++) {
		id none = ((id (*)(id, SEL, unsigned long long, unsigned long long, unsigned long long))objc_msgSend)(
		    [objc_getClass("CTDataUsage") alloc], sel_registerName("initWithHome:roaming:wifi:"), 0, 0, 0);

		if (none != nil) {
			[assist addObject:none];
		}
	}
	((void (*)(id, SEL, id))objc_msgSend)(usage, sel_registerName("setWifiAssist:"), assist);
	say("usage: %lu periods asked; this one %llu bytes through pdp_ip0", periods, total);
	return usage;
}

/* the classes of a data usage record, logged once: their properties and types */
static void
dump_usage_classes(void)
{
	static const char *const names[] = { "CTDeviceDataUsage", "CTDataUsage", "CTDataUsed", "CTAppDataUsage", "CTPerAppDataUsage" };

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		Class c = objc_getClass(names[i]);
		unsigned n = 0;
		objc_property_t *props = c != Nil ? class_copyPropertyList(c, &n) : NULL;
		/* one line per property: the console drops a line that is too long */
		say("usage class %s (%s): %u properties", names[i], c != Nil ? class_getImageName(c) : "NOT HERE", n);
		for (unsigned k = 0; k < n; k++) {
			say("usage   %s.%s %s", names[i], property_getName(props[k]), property_getAttributes(props[k]));
		}
		free(props);
		Method *ms = c != Nil ? class_copyMethodList(c, &n) : NULL;
		for (unsigned k = 0; k < n; k++) {
			const char *sel = sel_getName(method_getName(ms[k]));

			if (strncmp(sel, "init", 4) == 0 || strstr(sel, "add") != NULL || strstr(sel, "set") == sel) {
				say("usage   %s -%s %s", names[i], sel, method_getTypeEncoding(ms[k]));
			}
		}
		free(ms);
	}
}

/* tel_dump=1: the properties of CoreTelephony's classes that carry a subscription, a network or its data, once */
static void
dump_classes(void)
{
	static const char *const words[] = { "Subscription", "Context", "Registration", "DataStatus", "Signal", "Network",
		"Operator", "PhoneNumber", "SimLabel", "Descriptor", "SIM", "Sim", "Plan", "Bundle" };
	char args[1024] = "";
	size_t size = sizeof(args) - 1;
	unsigned count = 0;
	const char **names;

	if (sysctlbyname("kern.bootargs", args, &size, NULL, 0) != 0 || strstr(args, "tel_dump=1") == NULL) {
		return;
	}
	names = objc_copyClassNamesForImage("/System/Library/Frameworks/CoreTelephony.framework/CoreTelephony", &count);
	for (unsigned i = 0; names != NULL && i < count; i++) {
		bool wanted = false;

		for (size_t w = 0; w < sizeof(words) / sizeof(words[0]) && !wanted; w++) {
			wanted = strstr(names[i], words[w]) != NULL;
		}
		if (!wanted) {
			continue;
		}
		unsigned n = 0;
		objc_property_t *props = class_copyPropertyList(objc_getClass(names[i]), &n);
		NSMutableString *line = [NSMutableString stringWithFormat:@"tel_dump: %s:", names[i]];

		for (unsigned k = 0; k < n; k++) {
			const char *a = property_getAttributes(props[k]), *comma = strchr(a, ',');

			[line appendFormat:@" %s(%.*s)", property_getName(props[k]), comma != NULL ? (int)(comma - a - 1) : (int)strlen(a) - 1, a + 1];
		}
		free(props);
		say("%s", line.UTF8String);
	}
	free(names);
}

/* ---- com.apple.commcenter.xpc: _CTServerConnection ---------------------------------------------------- */

/*
 * The answer to one request. Empty is "no value" for every property a request can ask for (see the top of
 * this file); requests that need more than that go here.
 */
/*
 * The packet properties (kPacketGetProperty / kPacketSetProperty / kPacketSetPropertyWithReply): the property is the
 * request's own key ("kEnableCellularData": Settings' Mobile Data switch), its value a BOOL; the answer carries the same
 * key. kEnableCellularData is the kernel's switch (data_switch_*); the others are kept here while telephonyd runs.
 */
static NSMutableDictionary<NSString *, NSNumber *> *packet_properties;

/* the Mobile Data switch: the kernel's (kern.hakios.cellular_data_on, which takes the data off pdp_ip0), kept across boots in
 * this program's defaults; -1: the kernel has no such switch */
static int
data_switch_read(void)
{
	int v = 0;
	size_t size = sizeof(v);

	return sysctlbyname("kern.hakios.cellular_data_on", &v, &size, NULL, 0) == 0 ? v : -1;
}

static void
data_switch_write(bool on, bool remember)
{
	int v = on ? 1 : 0;

	if (sysctlbyname("kern.hakios.cellular_data_on", NULL, NULL, &v, sizeof(v)) != 0) {
		say("mobile data %s: the kernel's switch: %s", on ? "on" : "off", strerror(errno));
	} else {
		say("mobile data switched %s (the kernel's switch)", on ? "ON" : "OFF");
	}
	if (remember) {
		[[NSUserDefaults standardUserDefaults] setBool:on forKey:@"MobileDataOn"];
		[[NSUserDefaults standardUserDefaults] synchronize];
	}
}

/* at the start: the switch as it was left */
static void
data_switch_restore(void)
{
	NSNumber *kept = [[NSUserDefaults standardUserDefaults] objectForKey:@"MobileDataOn"];

	if (kept != nil && data_switch_read() >= 0 && (data_switch_read() != 0) != kept.boolValue) {
		data_switch_write(kept.boolValue, false);
	}
}

static void
serve_ctserver(const char *request, xpc_object_t message, xpc_object_t reply)
{
	bool get = strcmp(request, "kPacketGetProperty") == 0;
	bool set = strcmp(request, "kPacketSetProperty") == 0 || strcmp(request, "kPacketSetPropertyWithReply") == 0;

	if (!get && !set) {
		return;
	}
	if (packet_properties == nil) {
		packet_properties = [NSMutableDictionary dictionaryWithDictionary:@{ @"kEnableCellularData": @YES,
		    @"kEnableCellularDataEx": @YES }];
	}
	int kernel = data_switch_read();

	if (kernel >= 0) {
		packet_properties[@"kEnableCellularData"] = packet_properties[@"kEnableCellularDataEx"] = @(kernel != 0);
	}
	xpc_dictionary_apply(message, ^bool(const char *key, xpc_object_t value) {
		NSString *name = @(key);

		if (strcmp(key, "kRequest") == 0) {
			return true;
		}
		if (set) {
			bool on = xpc_get_type(value) == XPC_TYPE_BOOL ? xpc_bool_get_value(value) :
			    xpc_get_type(value) == XPC_TYPE_INT64 ? xpc_int64_get_value(value) != 0 : true;

			packet_properties[name] = @(on);
			say("%s %s = %s", request, key, on ? "yes" : "no");
			if (strcmp(key, "kEnableCellularData") == 0 || strcmp(key, "kEnableCellularDataEx") == 0) {
				packet_properties[@"kEnableCellularData"] = packet_properties[@"kEnableCellularDataEx"] = @(on);
				if (kernel >= 0 && (kernel != 0) != on) {
					data_switch_write(on, true);
				}
			}
		}
		if (packet_properties[name] != nil) {
			xpc_dictionary_set_bool(reply, key, packet_properties[name].boolValue);
		}
		return true;
	});
}

static void
listen_ctserver(dispatch_queue_t queue)
{
	static const char service[] = "com.apple.commcenter.xpc";
	xpc_connection_t listener = xpc_connection_create_mach_service(service, queue, XPC_CONNECTION_MACH_SERVICE_LISTENER);

	xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) {
			return;
		}
		xpc_connection_set_event_handler(peer, ^(xpc_object_t message) {
			const char *request;
			xpc_object_t reply;

			if (xpc_get_type(message) != XPC_TYPE_DICTIONARY) {
				return;                 /* XPC_ERROR_CONNECTION_INVALID: the client (or its assertion) went away */
			}
			request = xpc_dictionary_get_string(message, "kRequest");
			@autoreleasepool {
				NSMutableArray *keys = [NSMutableArray array];

				xpc_dictionary_apply(message, ^bool(const char *key, xpc_object_t value) {
					(void)value;
					if (strcmp(key, "kRequest") != 0) {
						[keys addObject:@(key)];
					}
					return true;
				});
				[keys sortUsingSelector:@selector(compare:)];
				count(service, [NSString stringWithFormat:@"%s%s%@", request ? request : "(no kRequest)",
				                keys.count ? " " : "", [keys componentsJoinedByString:@","]],
				      xpc_connection_get_pid(peer));
			}
			reply = xpc_dictionary_create_reply(message);
			if (reply == NULL) {
				return;                 /* a message that wants no answer (kWhois, kRegisterNotification, ...) */
			}
			serve_ctserver(request ? request : "", message, reply);
			xpc_connection_send_message(peer, reply);
			xpc_release(reply);
		});
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(listener);
}

/* ---- com.apple.commcenter.coretelephony.xpc: CoreTelephonyClient ------------------------------------- */

#define MAX_REPLY_ARGS 6

/* One method of CTXPCServiceInterface, from the protocol's extended types. */
@interface TelephonyMethod : NSObject {
@public
	SEL selector;
	const char *types;              /* the plain types, for the invocation */
	int reply;                      /* the reply block's index in the invocation (2 = the first argument); -1: none */
	int replyCount;                 /* the reply block's arguments */
	char replyType[MAX_REPLY_ARGS]; /* each one's type: '@' an object, 'B' a BOOL, one of "cCsSiIlLqQ" a number */
	NSString *replyClass[MAX_REPLY_ARGS];  /* an object's class, where the protocol names it */
}
@end
@implementation TelephonyMethod
@end

static NSMutableDictionary<NSString *, TelephonyMethod *> *methods;   /* selector name -> method */

/*
 * The reply block's arguments, from an extended method type such as
 *   v32@0:8@"CTXPCServiceSubscriptionContext"16@?<v@?@"NSString"@"NSError">24
 * The block's own signature is inside "@?<...>": "v@?" (it returns nothing, and is itself the first
 * argument), then its arguments: @"Class", @, or one character for a number or a BOOL.
 */
static bool
parse_reply(TelephonyMethod *m, const char *extended)
{
	const char *p = strstr(extended, "@?<"), *end;

	if (p == NULL || strstr(p + 3, "@?<") != NULL) {
		return false;                   /* no reply block, or more than one: none in 16.5 */
	}
	p += 3;
	if (strncmp(p, "v@?", 3) != 0) {
		return false;
	}
	p += 3;
	end = strchr(p, '>');
	if (end == NULL) {
		return false;
	}
	m->replyCount = 0;
	while (p < end) {
		if (m->replyCount == MAX_REPLY_ARGS) {
			return false;
		}
		if (*p == '@') {
			m->replyType[m->replyCount] = '@';
			p++;
			if (*p == '"') {
				const char *close = strchr(p + 1, '"');

				if (close == NULL || close > end) {
					return false;
				}
				m->replyClass[m->replyCount] = [[NSString alloc] initWithBytes:p + 1 length:close - p - 1
				                                                     encoding:NSUTF8StringEncoding];
				p = close + 1;
			}
		} else if (strchr("BcCsSiIlLqQ", *p) != NULL) {
			m->replyType[m->replyCount] = *p++;
		} else {
			return false;                   /* a float, a structure, a pointer: none in 16.5 */
		}
		m->replyCount++;
	}
	return true;
}

static void
learn_protocol(Protocol *protocol)
{
	unsigned count = 0;
	Protocol *__unsafe_unretained *incorporated = protocol_copyProtocolList(protocol, &count);

	for (unsigned i = 0; i < count; i++) {
		if (strcmp(protocol_getName(incorporated[i]), "NSObject") != 0) {
			learn_protocol(incorporated[i]);
		}
	}
	free(incorporated);
	for (int required = 1; required >= 0; required--) {
		struct objc_method_description *list = protocol_copyMethodDescriptionList(protocol, required, YES, &count);

		for (unsigned i = 0; i < count; i++) {
			TelephonyMethod *m = [TelephonyMethod new];
			const char *extended = _protocol_getMethodTypeEncoding(protocol, list[i].name, required, YES);
			NSMethodSignature *signature = [NSMethodSignature signatureWithObjCTypes:list[i].types];

			if (strstr(sel_getName(list[i].name), "ataUsage") != NULL || strstr(sel_getName(list[i].name), "DataRate") != NULL ||
			    strstr(sel_getName(list[i].name), "canSetCapability") != NULL) {
				say("method %s: %s", sel_getName(list[i].name), extended ? extended : list[i].types);
			}
			m->selector = list[i].name;
			m->types = list[i].types;
			m->reply = -1;
			for (NSUInteger a = 2; a < signature.numberOfArguments; a++) {
				if (strcmp([signature getArgumentTypeAtIndex:a], "@?") == 0) {
					m->reply = (int)a;
				}
			}
			if (m->reply >= 0 && (extended == NULL || !parse_reply(m, extended))) {
				say("%s: a reply this program cannot make (%s); it will not be answered", sel_getName(list[i].name),
				    extended ? extended : list[i].types);
				m->reply = -1;
			}
			methods[@(sel_getName(list[i].name))] = m;
		}
		free(list);
	}
}

/* What a method is answered with: the reply's first object that is not the error, its first number or BOOL, and whether it is an error. */
struct answer {
	__unsafe_unretained id object;
	long number;
	bool failed;
};

static bool net_manual(void);  /* (Network Selection, below: the modem set to a network by hand) */

static int dual_sim_not_supported;

/*
 * The answers that say "no SIM" in full. A method not named here is about a subscription, a carrier, a
 * network or a call, which this device has none of: no value and an error.
 */
static struct answer
subscription_answer(NSString *name, TelephonyMethod *m, const struct modem *modem)
{
	static id context, info, all;
	static dispatch_once_t once;
	static char mcc[48], mnc[48], operator_name[48];
	struct answer answer = { nil, 0, true };
	NSString *first = nil;
	char first_type = 0;

	dispatch_once(&once, ^{
		context = [objc_getClass("CTXPCServiceSubscriptionContext") new];
		set_property(context, "slotID", @1);    /* kOne */
		set_property(context, "uuid", [[NSUUID alloc] initWithUUIDString:@"5C10D000-CE11-4A7A-9000-5C1000000002"]);
		set_property(context, "labelID", @"5C10D000-CE11-4A7A-9000-5C1000000003");
		set_property(context, "label", @"Główny");
		set_property(context, "userDataPreferred", @YES);
		set_property(context, "userDefaultVoice", @YES);
		set_property(context, "isSimPresent", @YES);
		set_property(context, "isSimGood", @YES);
		info = [objc_getClass("CTXPCServiceSubscriptionInfo") new];
		set_property(info, "subscriptions", context);
		set_property(info, "subscriptionsInUse", context);
		set_property(info, "subscriptionsValid", context);
		/*
		 * CTXPCContexts' list is of CTXPCContextInfo, not of the class above: 16.5 refuses the whole reply over another
		 * class (NSCocoaErrorDomain 4101 at the client), and vmd, given nothing to keep, asks again for ever (90% of a
		 * core once the Phone application had been opened). The account is a made-up name, as the uuid is: no ICCID.
		 */
		id described = ((id (*)(id, SEL, id, id, long))objc_msgSend)([objc_getClass("CTXPCContextInfo") alloc],
		    sel_registerName("initWithUUID:andAccountID:andSlot:"), [context valueForKey:@"uuid"],
		    @"5C10D000-CE11-4A7A-9000-5C1000000003", 1L);

		set_property(described, "labelID", @"5C10D000-CE11-4A7A-9000-5C1000000003");
		set_property(described, "label", @"Główny");
		all = [objc_getClass("CTXPCContexts") new];
		set_property(all, "subscriptions", described);
		set_property(all, "dataPreferred", [context valueForKey:@"uuid"]);
		set_property(all, "voicePreferred", [context valueForKey:@"uuid"]);
		say("tel_sim: one subscription described: slot 1, the data's and the voice's");
	});
	operator_parts(modem, mcc, mnc, operator_name, sizeof(mcc));
	for (int i = 0; m != nil && i < m->replyCount; i++) {
		if (m->replyType[i] != '@' || ![m->replyClass[i] isEqualToString:@"NSError"]) {
			first = m->replyType[i] == '@' ? (m->replyClass[i] ?: @"id") : nil;
			first_type = m->replyType[i];
			break;
		}
	}
	id made = nil;      /* an answer made now, from the modem as it is */

	if ([first isEqualToString:@"CTDeviceDataUsage"]) {
		made = data_usage_record();
	} else if ([first isEqualToString:@"CTRegistrationDisplayStatus"]) {
		made = [objc_getClass("CTRegistrationDisplayStatus") new];
		set_property(made, "registrationDisplayStatus", @"kCTRegistrationStatusRegisteredHome");
		set_property(made, "isInHomeCountry", @YES);
	} else if ([first isEqualToString:@"CTSignalStrengthInfo"]) {
		made = [objc_getClass("CTSignalStrengthInfo") new];
		set_property(made, "bars", @(modem->bars));
		set_property(made, "displayBars", @(modem->bars));
		set_property(made, "maxDisplayBars", @4);
	} else if ([first isEqualToString:@"CTDataStatus"]) {
		made = [objc_getClass("CTDataStatus") new];
		set_property(made, "attached", @(modem->registered != 0));
		set_property(made, "dataSim", @YES);
	} else if ([first isEqualToString:@"CTDataStatusBasic"]) {
		made = [objc_getClass("CTDataStatusBasic") new];
		set_property(made, "attached", @(modem->registered != 0));
		set_property(made, "hasIndicator", @YES);
		set_property(made, "inHomeCountry", @YES);
		set_property(made, "cellularDataPossible", @YES);
	} else if ([first isEqualToString:@"CTNetwork"] || [first isEqualToString:@"CTNetworkSelectionInfo"]) {
		id network = [objc_getClass("CTNetwork") new];

		set_property(network, "name", @(operator_name));
		set_property(network, "plmn", @(modem->plmn));
		set_property(network, "rat", @"LTE");
		made = network;
		if ([first isEqualToString:@"CTNetworkSelectionInfo"]) {
			made = [objc_getClass("CTNetworkSelectionInfo") new];
			/* CoreTelephony's numbers: mode 1 automatic, 2 manual (anything else "disabled": the switch greyed);
			 * state 1 idle, 2 scanning, 3 scanned, 4 chosen, 5 joining, 6 joined on manual */
			int scan = 0;
			size_t size = sizeof(scan);

			(void)sysctlbyname("kern.hakios.cellular_net_scan", &scan, &size, NULL, 0);
			set_property(made, "selectionMode", net_manual() ? @2 : @1);
			set_property(made, "selectionState", scan == 1 ? @2 : net_manual() ? @6 : scan == 2 ? @3 : @1);
			set_property(made, "selection", network);
		}
	}
	if (made != nil) {
		static NSMutableArray *made_kept;       /* (the answer is unretained: kept alive here a while) */

		if (made_kept == nil) {
			made_kept = [NSMutableArray array];
		}
		@synchronized(made_kept) {
			[made_kept addObject:made];
			if (made_kept.count > 64) {
				[made_kept removeObjectAtIndex:0];
			}
		}
		return (struct answer){ made, 0, false };
	}
	if ([first isEqualToString:@"CTXPCServiceSubscriptionContext"]) {
		answer = (struct answer){ context, 0, false };
	} else if ([first isEqualToString:@"CTXPCServiceSubscriptionInfo"]) {
		answer = (struct answer){ info, 0, false };
	} else if ([first isEqualToString:@"CTXPCContexts"]) {
		answer = (struct answer){ all, 0, false };
	} else if ([first isEqualToString:@"NSString"]) {
		NSString *value = nil;

		if ([name rangeOfString:@"SIMStatus" options:NSCaseInsensitiveSearch].location != NSNotFound) {
			value = @"kCTSIMSupportSIMStatusReady";
		} else if ([name rangeOfString:@"MobileCountryCode"].location != NSNotFound && mcc[0] != 0) {
			value = @(mcc);
		} else if ([name rangeOfString:@"MobileNetworkCode"].location != NSNotFound && mnc[0] != 0) {
			value = @(mnc);
		} else if (([name rangeOfString:@"OperatorName"].location != NSNotFound ||
		    [name rangeOfString:@"ProviderName"].location != NSNotFound ||
		    [name rangeOfString:@"CarrierName"].location != NSNotFound) && operator_name[0] != 0) {
			value = @(operator_name);
		} else if ([name rangeOfString:@"CountryCode" options:NSCaseInsensitiveSearch].location != NSNotFound &&
		    strcmp(mcc, "260") == 0) {
			value = @"pl";
		}
		if (value != nil) {
			static NSMutableArray *kept;    /* (the answer is unretained: kept alive here) */

			if (kept == nil) {
				kept = [NSMutableArray array];
			}
			@synchronized(kept) {
				[kept addObject:value];
				if (kept.count > 64) {
					[kept removeObjectAtIndex:0];
				}
			}
			answer = (struct answer){ value, 0, false };
		}
	} else if (first_type == 'B') {
		/* yes/no questions about the SIM: present, ready; the eSIM ones: no */
		if ([name rangeOfString:@"eSIM" options:NSCaseInsensitiveSearch].location != NSNotFound ||
		    [name rangeOfString:@"EmbeddedSIM"].location != NSNotFound) {
			answer = (struct answer){ nil, 0, false };
		} else if ([name rangeOfString:@"SIMPresent" options:NSCaseInsensitiveSearch].location != NSNotFound ||
		    [name rangeOfString:@"SimInserted" options:NSCaseInsensitiveSearch].location != NSNotFound) {
			answer = (struct answer){ nil, 1, false };
		}
	}
	return answer;
}

static struct answer
answer_for(NSString *name, TelephonyMethod *method, const struct modem *modem)
{
	static id subscription_info, contexts, descriptors;
	static dispatch_once_t once;
	struct answer answer = { nil, 0, true };

	if (have_subscription(modem)) {
		answer = subscription_answer(name, method, modem);
		if (!answer.failed || [name isEqualToString:@"getSubscriptionInfo:"] || [name isEqualToString:@"getActiveContexts:"]) {
			return answer;
		}
	}
	dispatch_once(&once, ^{
		id info = [objc_getClass("CTXPCServiceSubscriptionInfo") new];
		id all = [objc_getClass("CTXPCContexts") new];

		((void (*)(id, SEL, id))objc_msgSend)(info, @selector(setSubscriptions:), @[]);
		((void (*)(id, SEL, id))objc_msgSend)(info, sel_registerName("setSubscriptionsInUse:"), @[]);
		((void (*)(id, SEL, id))objc_msgSend)(info, sel_registerName("setSubscriptionsValid:"), @[]);
		((void (*)(id, SEL, id))objc_msgSend)(all, @selector(setSubscriptions:), @[]);
		subscription_info = info;
		contexts = all;
		descriptors = ((id (*)(id, SEL, id))objc_msgSend)([objc_getClass("CTServiceDescriptorContainer") alloc],
		    sel_registerName("initWithDescriptors:"), @[]);
	});
	if ([name isEqualToString:@"ping:"] || [name isEqualToString:@"registerForNotifications:completion:"]) {
		answer.failed = false;
	} else if ([name isEqualToString:@"getSubscriptionInfo:"]) {
		answer = (struct answer){ subscription_info, 0, false };
	} else if ([name isEqualToString:@"getActiveContexts:"]) {
		answer = (struct answer){ contexts, 0, false };
	} else if ([name isEqualToString:@"getDescriptorsForDomain:completion:"]) {
		answer = (struct answer){ descriptors, 0, false };
	} else if ([name isEqualToString:@"getDualSimCapability:"]) {
		answer = (struct answer){ nil, dual_sim_not_supported, false };
	}
	return answer;
}

/* A block's own function: called with the block first, then its arguments (as inject_sb.c's BLOCK_CALL). */
struct block_layout {
	void *isa;
	int flags, reserved;
	void (*invoke)(void *, ...);
};

/*
 * Settings' Network Selection, from the kernel's kern.hakios.cellular_net_* (the S9's modem, 0x0804 and 0x0802): a
 * search started (fetchNetworkList:), its list told when it comes (networkListAvailable:list:), a network chosen by its
 * PLMN or the automatic choice again, and the result told (networkSelected:success:mode:).
 */
static NSMutableArray *net_kept;        /* (answers are unretained: kept alive here a while) */

static id
keep(id object)
{
	if (object == nil) {
		return nil;
	}
	@synchronized(net_kept) {
		[net_kept addObject:object];
		if (net_kept.count > 64) {
			[net_kept removeObjectAtIndex:0];
		}
	}
	return object;
}

static NSString *
net_name(NSString *plmn)
{
	NSDictionary *names = @{ @"26001": @"Plus", @"26002": @"T-Mobile", @"26003": @"Orange", @"26006": @"Play",
		@"26034": @"NetWorkS!", @"26017": @"Aero2" };

	return names[plmn] ?: plmn;
}

/* the modem's technology byte (the RIL's ConvertNetRatToIpc) as CoreTelephony's RAT selection */
static NSString *
net_rat(int ipc)
{
	if (ipc == 0x21 || ipc == 0x24) {
		return @"kCTRegistrationRATSelectionLTE";
	}
	if (ipc == 0x01 || ipc == 0x02 || ipc == 0x03) {
		return @"kCTRegistrationRATSelectionGSM";
	}
	if (ipc == 0x04 || (ipc >= 0x11 && ipc <= 0x19)) {
		return @"kCTRegistrationRATSelectionUMTS";
	}
	return @"kCTRegistrationRATSelectionUnknown";
}

static int
sysctl_read_string(const char *name, char *s, size_t size)
{
	size_t n = size - 1;

	if (sysctlbyname(name, s, &n, NULL, 0) != 0) {
		s[0] = 0;
		return -1;
	}
	s[n < size ? n : size - 1] = 0;
	return 0;
}

static bool
net_manual(void)
{
	char s[24];

	return sysctl_read_string("kern.hakios.cellular_net_select", s, sizeof(s)) == 0 && strncmp(s, "auto", 4) != 0;
}

static id
net_list_object(void)
{
	char s[512];
	id list = [objc_getClass("CTNetworkList") new];
	NSMutableArray *networks = [NSMutableArray array];

	/* one entry a network: the modem lists each once per technology (LTE, UMTS, GSM), and Settings marks every entry
	 * with the chosen PLMN; the best technology is kept (LTE, then UMTS, then GSM) */
	NSMutableDictionary<NSString *, NSNumber *> *best = [NSMutableDictionary dictionary];
	NSMutableArray<NSString *> *order = [NSMutableArray array];

	(void)sysctl_read_string("kern.hakios.cellular_net_list", s, sizeof(s));
	for (NSString *item in [@(s) componentsSeparatedByString:@" "]) {
		NSArray<NSString *> *f = [item componentsSeparatedByString:@":"];

		if (f.count != 3 || f[0].length < 5) {
			continue;
		}
		int rat = f[2].intValue;
		int rank = (rat == 0x21 || rat == 0x24) ? 3 : (rat == 0x04 || (rat >= 0x11 && rat <= 0x19)) ? 2 : 1;

		if (best[f[0]] == nil) {
			[order addObject:f[0]];
		}
		if (best[f[0]] == nil || (best[f[0]].intValue >> 8) < rank) {
			best[f[0]] = @(rank << 8 | rat);
		}
	}
	for (NSString *plmn in order) {
		id n = [objc_getClass("CTNetwork") new];

		set_property(n, "plmn", plmn);
		set_property(n, "name", net_name(plmn));
		set_property(n, "rat", net_rat(best[plmn].intValue & 0xff));
		[networks addObject:n];
	}
	set_property(list, "networks", networks);
	set_property(list, "moreComing", @NO);
	return list;
}

/* a Network Selection method answered here: true, and `answer` set */
static bool
network_answer(NSString *name, NSInvocation *invocation, struct answer *answer)
{
	if ([name isEqualToString:@"isNetworkSelectionMenuAvailable:completion:"]) {
		*answer = (struct answer){ nil, 1, false };
	} else if ([name isEqualToString:@"fetchNetworkList:completion:"]) {
		int one = 1;
		bool ok = sysctlbyname("kern.hakios.cellular_net_scan", NULL, NULL, &one, sizeof(one)) == 0;

		say("network search asked by Settings: %s", ok ? "the modem searches" : strerror(errno));
		*answer = (struct answer){ nil, 0, !ok };
	} else if ([name isEqualToString:@"copyNetworkList:completion:"]) {
		*answer = (struct answer){ keep(net_list_object()), 0, false };
	} else if ([name isEqualToString:@"selectNetwork:network:completion:"] ||
	    [name isEqualToString:@"automaticallySelectNetwork:completion:"]) {
		__unsafe_unretained id network = nil;
		NSString *plmn = @"auto";

		if ([name hasPrefix:@"selectNetwork"]) {
			[invocation getArgument:&network atIndex:3];
			plmn = [network valueForKey:@"plmn"];
		}
		const char *c = plmn.UTF8String ?: "";
		bool ok = sysctlbyname("kern.hakios.cellular_net_select", NULL, NULL, (void *)c, strlen(c) + 1) == 0;

		say("network chosen in Settings: %s: %s", c, ok ? "asked of the modem" : strerror(errno));
		*answer = (struct answer){ nil, 0, !ok };
	} else if ([name isEqualToString:@"copyNetworkSelectionMode:completion:"]) {
		*answer = (struct answer){ net_manual() ? @"kCTRegistrationNetworkSelectionModeManual" :
		    @"kCTRegistrationNetworkSelectionModeAutomatic", 0, false };
	} else if ([name isEqualToString:@"copyNetworkSelectionState:completion:"]) {
		int state = 0;
		size_t size = sizeof(state);

		(void)sysctlbyname("kern.hakios.cellular_net_scan", &state, &size, NULL, 0);
		*answer = (struct answer){ state == 1 ? @"kCTRegistrationNetworkSelectionStateScanning" :
		    state == 2 ? @"kCTRegistrationNetworkSelectionStateScanned" : @"kCTRegistrationNetworkSelectionStateIdle", 0,
		    false };
	} else {
		return false;
	}
	return true;
}

/*
 * The clients told when the modem changes (CoreTelephonyClientDelegateProxyInterface, their exported side): the SIM
 * appearing (it is described once the modem registers), the registration, the operator, the signal. Read every 2 s
 * from the kernel; a client that connected before a change asks again when it hears of it (Settings' Mobile Data).
 */
static NSHashTable<NSXPCConnection *> *clients;

static void
tell_clients(const char *what, SEL selector, id first, id second, int arguments)
{
	NSArray<NSXPCConnection *> *all;

	@synchronized(clients) {
		all = clients.allObjects;
	}
	for (NSXPCConnection *c in all) {
		id proxy = [c remoteObjectProxyWithErrorHandler:^(NSError *error) {
			(void)error;
		}];

		if (arguments == 0) {
			((void (*)(id, SEL))objc_msgSend)(proxy, selector);
		} else {
			((void (*)(id, SEL, id, id))objc_msgSend)(proxy, selector, first, second);
		}
	}
	say("told %lu clients: %s", (unsigned long)all.count, what);
}

static struct answer answer_for(NSString *name, TelephonyMethod *method, const struct modem *modem);

static void
watch_modem(void)
{
	static bool had_subscription;
	static int registered = -1, bars = -1;
	static char operator_name[48];
	struct modem modem;

	/* (from "nothing known": the first look after the start tells the clients once, harmless and a test of it) */
	modem_read(&modem);
	bool sub = have_subscription(&modem);

	id context = sub ? answer_for(@"getCurrentDataSubscriptionContext:", methods[@"getCurrentDataSubscriptionContext:"],
	    &modem).object : nil;

	if (sub != had_subscription) {
		had_subscription = sub;
		tell_clients(sub ? "the SIM is there (subscriptionInfoDidChange, activeSubscriptionsDidChange)" :
		    "the SIM is gone (subscriptionInfoDidChange, activeSubscriptionsDidChange)", sel_registerName("subscriptionInfoDidChange"),
		    nil, nil, 0);
		tell_clients("activeSubscriptionsDidChange", sel_registerName("activeSubscriptionsDidChange"), nil, nil, 0);
		if (context != nil) {
			tell_clients("simStatusDidChange:status: ready", sel_registerName("simStatusDidChange:status:"), context,
			    @"kCTSIMSupportSIMStatusReady", 2);
		}
	}
	/* the network search's list, and the choice's result, when the modem gives them */
	static int scan_state = -1, select_result = -2;
	int scan = 0;
	size_t size = sizeof(scan);
	char selected[24];

	(void)sysctlbyname("kern.hakios.cellular_net_scan", &scan, &size, NULL, 0);
	if (scan != scan_state) {
		if (scan_state == 1 && (scan == 2 || scan == 3) && context != nil) {
			tell_clients(scan == 2 ? "networkListAvailable:list: the networks found" : "networkListAvailable:list: the search failed",
			    sel_registerName("networkListAvailable:list:"), context, keep(net_list_object()), 2);
		}
		scan_state = scan;
	}
	if (sysctl_read_string("kern.hakios.cellular_net_select", selected, sizeof(selected)) == 0) {
		char *space = strchr(selected, ' ');
		int result = space != NULL ? atoi(space + 1) : -1;

		if (result != select_result) {
			if (select_result == -1 && result != -1 && context != nil) {
				NSArray *all;
				BOOL ok = result == 0x8000;
				NSString *mode = strncmp(selected, "auto", 4) == 0 ? @"kCTRegistrationNetworkSelectionModeAutomatic" :
				    @"kCTRegistrationNetworkSelectionModeManual";

				@synchronized(clients) {
					all = clients.allObjects;
				}
				for (NSXPCConnection *c in all) {
					((void (*)(id, SEL, id, BOOL, id))objc_msgSend)([c remoteObjectProxyWithErrorHandler:^(NSError *e) {
						(void)e;
					}], sel_registerName("networkSelected:success:mode:"), context, ok, mode);
				}
				say("told %lu clients: networkSelected:success:mode: %s (%#x)", (unsigned long)all.count, ok ? "yes" : "no",
				    result);
			}
			select_result = result;
		}
	}
	if (context == nil) {
		registered = modem.registered;
		bars = modem.bars;
		strlcpy(operator_name, modem.operator_, sizeof(operator_name));
		return;
	}
	if (modem.registered != registered || strcmp(modem.operator_, operator_name) != 0) {
		id status = answer_for(@"copyRegistrationDisplayStatus:completion:", methods[@"copyRegistrationDisplayStatus:completion:"],
		    &modem).object;
		id name = answer_for(@"copyOperatorName:completion:", methods[@"copyOperatorName:completion:"], &modem).object;

		registered = modem.registered;
		strlcpy(operator_name, modem.operator_, sizeof(operator_name));
		if (status != nil) {
			tell_clients("displayStatusChanged:status:", sel_registerName("displayStatusChanged:status:"), context, status, 2);
		}
		if (name != nil) {
			tell_clients("operatorNameChanged:name:", sel_registerName("operatorNameChanged:name:"), context, name, 2);
		}
	}
	if (modem.bars != bars) {
		id info = answer_for(@"getSignalStrengthInfo:completion:", methods[@"getSignalStrengthInfo:completion:"], &modem).object;

		bars = modem.bars;
		if (info != nil) {
			tell_clients("signalStrengthChanged:info:", sel_registerName("signalStrengthChanged:info:"), context, info, 2);
		}
	}
}

static void
start_watching(void)
{
	static dispatch_source_t timer;

	clients = [NSHashTable weakObjectsHashTable];
	net_kept = [NSMutableArray array];
	timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_queue_create("telephonyd.watch", NULL));
	dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), 2 * NSEC_PER_SEC, NSEC_PER_SEC / 4);
	dispatch_source_set_event_handler(timer, ^{
		@autoreleasepool {
			watch_modem();
		}
	});
	dispatch_resume(timer);
}

/*
 * CTXPCServiceInterface's exported object. It implements none of the methods itself: NSXPC decodes a message
 * against the protocol, finds no method and forwards the invocation, and forwardInvocation: answers it.
 */
@interface TelephonyService : NSObject <NSXPCListenerDelegate>
@end

@implementation TelephonyService

- (BOOL)respondsToSelector:(SEL)selector
{
	return methods[@(sel_getName(selector))] != nil || [super respondsToSelector:selector];
}

- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
	TelephonyMethod *m = methods[@(sel_getName(selector))];

	return m != nil ? [NSMethodSignature signatureWithObjCTypes:m->types] : [super methodSignatureForSelector:selector];
}

- (void)forwardInvocation:(NSInvocation *)invocation
{
	NSString *name = @(sel_getName(invocation.selector));
	TelephonyMethod *m = methods[name];
	__unsafe_unretained id block = nil;
	struct modem modem;
	struct answer answer;
	NSError *error = nil;
	long arguments[MAX_REPLY_ARGS] = { 0 };
	bool object_given = false, number_given = false;

	count("com.apple.commcenter.coretelephony.xpc", name, NSXPCConnection.currentConnection.processIdentifier);
	if (m == nil || m->reply < 0) {
		return;                         /* SIMUnlockProcedureDidComplete: told, not asked */
	}
	[invocation getArgument:&block atIndex:m->reply];
	if (block == nil) {
		return;
	}
	modem_read(&modem);
	if (have_subscription(&modem) && network_answer(name, invocation, &answer)) {
		goto answered;
	}
	if ([name hasPrefix:@"dataUsageForLastPeriods"]) {
		unsigned long long periods = 0;

		[invocation getArgument:&periods atIndex:2];
		asked_periods = (unsigned long)periods;
	}
	answer = answer_for(name, m, &modem);
answered:
	if (answer.failed) {
		error = [NSError errorWithDomain:NSPOSIXErrorDomain code:ENODEV
		                        userInfo:@{ NSLocalizedDescriptionKey: @"No cellular service on this device (telephonyd)" }];
	}
	for (int i = 0; i < m->replyCount; i++) {
		if (m->replyType[i] == '@') {
			if ([m->replyClass[i] isEqualToString:@"NSError"]) {
				arguments[i] = (long)(__bridge void *)error;
			} else if (!object_given) {
				object_given = true;
				arguments[i] = (long)(__bridge void *)answer.object;
			}
		} else if (!number_given) {
			number_given = true;
			arguments[i] = answer.number;   /* a BOOL is 0 or 1 already, and goes in a register like any other */
		}
	}
	/* every argument of every reply in 16.5 is an object, a number or a BOOL: each goes in a register of its own (x1..x6) */
	((void (*)(void *, long, long, long, long, long, long))((struct block_layout *)(__bridge void *)block)->invoke)(
	    (__bridge void *)block, arguments[0], arguments[1], arguments[2], arguments[3], arguments[4], arguments[5]);
}

- (BOOL)listener:(NSXPCListener *)listener shouldAcceptNewConnection:(NSXPCConnection *)connection
{
	static NSXPCInterface *exported, *remote;
	static dispatch_once_t once;

	(void)listener;
	dispatch_once(&once, ^{
		/* as -[CoreTelephonyClientMux _connect_sync] makes it: the protocol, and the property-list values */
		NSSet *values = [NSSet setWithObjects:NSArray.class, NSDictionary.class, NSString.class, NSNumber.class,
		                 NSData.class, nil];
		static const struct { const char *selector; NSUInteger index; BOOL reply; } classes[] = {
			{ "copyCarrierBundleValue:key:bundleType:completion:", 0, YES },
			{ "copyCarrierBundleValue:keyHierarchy:bundleType:completion:", 1, NO },
			{ "copyCarrierBundleValue:keyHierarchy:bundleType:completion:", 0, YES },
			{ "copyCarrierBundleValueWithDefault:key:bundleType:completion:", 0, YES },
			{ "copyCarrierBundleValueWithDefault:keyHierarchy:bundleType:completion:", 1, NO },
			{ "copyCarrierBundleValueWithDefault:keyHierarchy:bundleType:completion:", 0, YES },
			{ "copyCarrierBundleValueWithCountryBundleLookup:keyHierarchy:matchingInfo:completion:", 1, NO },
			{ "getWiFiCallingSettingPreferences:key:completion:", 0, YES },
			{ "setWiFiCallingSettingPreferences:key:value:completion:", 2, NO },
			{ "evaluateMobileSubscriberIdentity:identity:completion:", 1, NO },
			{ "setPrefForKey:heirarchy:value:storage:completion:", 2, NO },
			{ "getPrefForKey:heirarchy:storage:completion:", 0, YES },
			{ "getRadioPersonality:completion:", 0, YES },
		};

		exported = [NSXPCInterface interfaceWithProtocol:objc_getProtocol("CTXPCServiceInterface")];
		for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); i++) {
			SEL selector = sel_registerName(classes[i].selector);

			if (methods[@(classes[i].selector)] != nil) {
				[exported setClasses:values forSelector:selector argumentIndex:classes[i].index ofReply:classes[i].reply];
			}
		}
		remote = [NSXPCInterface interfaceWithProtocol:objc_getProtocol("CoreTelephonyClientDelegateProxyInterface")];
	});
	connection.exportedInterface = exported;
	connection.exportedObject = self;
	connection.remoteObjectInterface = remote;    /* (watch_modem: told of the modem's changes) */
	[connection resume];
	@synchronized(clients) {
		[clients addObject:connection];
	}
	return YES;
}

@end

static void
listen_coretelephony(TelephonyService *service)
{
	static NSXPCListener *listener;

	/* the SDK marks it unavailable on iOS, where Apple's daemons use it all the same (as in passcoded.m) */
	listener = ((NSXPCListener * (*)(id, SEL, NSString *))objc_msgSend)([NSXPCListener alloc],
	    @selector(initWithMachServiceName:), @"com.apple.commcenter.coretelephony.xpc");
	listener.delegate = service;
	[listener resume];
}

/* a newer copy put on the phone over the cable (hakdevd's "save telephonyd") is run instead of this one, until removed */
static void
newer_copy(char **argv)
{
	static const char path[] = "/private/var/db/hakios-dev/telephonyd";

	if (getenv("HAKIOS_DEV_COPY") == NULL && access(path, X_OK) == 0) {
		setenv("HAKIOS_DEV_COPY", "1", 1);
		say("the copy in /private/var/db/hakios-dev is run instead of this one");
		execv(path, argv);
		say("it could not be run (%s): this one serves", strerror(errno));
	}
}

int
main(int argc, char **argv)
{
	(void)argc;
	newer_copy(argv);
	@autoreleasepool {
		static TelephonyService *service;
		static dispatch_source_t usr1;
		Protocol *protocol = objc_getProtocol("CTXPCServiceInterface");
		struct modem modem;

		setvbuf(stderr, NULL, _IOLBF, 0);
		asked = [NSMutableDictionary dictionary];
		askers = [NSMutableDictionary dictionary];
		methods = [NSMutableDictionary dictionary];
		if (protocol == NULL || objc_getClass("CTXPCServiceSubscriptionInfo") == Nil) {
			say("CoreTelephony has no CTXPCServiceInterface: nothing to serve");
			return 1;
		}
		learn_protocol(protocol);
		data_switch_restore();
		start_watching();
		dump_classes();
		dump_usage_classes();
		/* kCTServerConnectionDualSimCapability* by number (CoreTelephony's, not in the SDK's stubs) */
		const char *(*capability_name)(int) = dlsym(RTLD_DEFAULT, "CTServerConnectionDualSimCapabilityAsString");
		for (int i = 0; capability_name != NULL && i < 8; i++) {
			const char *s = capability_name(i);

			if (s != NULL && strcmp(s, "kCTServerConnectionDualSimCapabilityNotSupported") == 0) {
				dual_sim_not_supported = i;
			}
		}

		service = [TelephonyService new];
		listen_ctserver(dispatch_queue_create("com.hakios.telephonyd.ctserver", DISPATCH_QUEUE_SERIAL));
		listen_coretelephony(service);

		signal(SIGUSR1, SIG_IGN);
		usr1 = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGUSR1, 0, dispatch_get_main_queue());
		dispatch_source_set_event_handler(usr1, ^{ say_counts(); });
		dispatch_resume(usr1);

		modem_read(&modem);
		say("serving com.apple.commcenter.xpc and com.apple.commcenter.coretelephony.xpc (%lu methods): no SIM; "
		    "the kernel's modem: %s", (unsigned long)methods.count,
		    !modem.published ? "not published" :
		    [NSString stringWithFormat:@"up %d, registered %d, %d bars", modem.up, modem.registered, modem.bars].UTF8String);
	}
	dispatch_main();
}
