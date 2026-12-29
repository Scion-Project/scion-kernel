/* SPDX-License-Identifier: MIT-0 */
/*
 * telephonyd: the network's name and codes, and the data used, from kern.hakios.cellular_*, as CoreTelephony's objects.
 * Included by telephonyd.m, once: it uses what stands above the include there.
 */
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
	    sel_registerName("init:withPeriods:"), @"Mobile data", periods);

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
