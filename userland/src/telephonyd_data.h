/* SPDX-License-Identifier: MIT-0 */
/*
 * telephonyd: the network's name and codes, and the data used, from kern.hakios.cellular_*, as CoreTelephony's objects.
 * Included by telephonyd.m, once: it uses what stands above the include there.
 */
/*
 * The serving network from kern.hakios.cellular_operator: "MCC MNC name", or the name alone ("Play", "T-Mobile PL") with the
 * code in kern.hakios.cellular_plmn. Its parts, "" when not there.
 */
static void
operator_parts(const struct modem *m, char *mcc, char *mnc, char *name, size_t size)
{
	static const char digits[] = "0123456789";
	const char *p = m->operator_;
	size_t a = strspn(p, digits), b = a == 3 && p[a] == ' ' ? strspn(p + a + 1, digits) : 0;
	const char *rest = p + a + 1 + b;

	mcc[0] = mnc[0] = name[0] = '\0';
	if ((b == 2 || b == 3) && (*rest == ' ' || *rest == '\0')) {
		snprintf(mcc, size, "%.3s", p);
		snprintf(mnc, size, "%.*s", (int)b, p + a + 1);
		strlcpy(name, *rest == ' ' ? rest + 1 : "", size);
		return;
	}
	strlcpy(name, p, size);
	if (strlen(m->plmn) >= 5) {
		snprintf(mcc, size, "%.3s", m->plmn);
		strlcpy(mnc, m->plmn + 3, size);
	}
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

/*
 * The data used, for Settings' Mobile Data list: the bytes through pdp_ip0 (kern.hakios.cellular_bytes, from this boot),
 * added up across boots in this program's defaults. The kernel does not count by application: all of it is one entry
 * of the system services. Period 0 is the current one; the earlier ones are 0.
 */
/* What was counted before this boot, and this boot's count when last looked at */
struct used {
	unsigned long long base, last;
	char boot[48];                  /* the boot `last` is of (kern.bootsessionuuid) */
};

/* The kernel's count is now `now`, in the boot `boot`: the total. A new boot is known by its name, not by a count that went down. */
static unsigned long long
used_add(struct used *u, unsigned long long now, const char *boot)
{
	if (strcmp(u->boot, boot) != 0 || now < u->last) {
		u->base += u->last;
		strlcpy(u->boot, boot, sizeof(u->boot));
	}
	u->last = now;
	return u->base + now;
}

/* (from the clients' connections, and from the watcher so that a restart loses a minute's use at most) */
static unsigned long long
data_used_total(void)
{
	NSUserDefaults *d = [NSUserDefaults standardUserDefaults];
	unsigned long long now = 0, total;
	char boot[48] = "";
	size_t size = sizeof(now), boot_size = sizeof(boot) - 1;
	struct used u = { 0 }, before;

	@synchronized(d) {
		u.base = [[d objectForKey:@"UsageBase"] unsignedLongLongValue];
		u.last = [[d objectForKey:@"UsageLastSeen"] unsignedLongLongValue];
		strlcpy(u.boot, [d stringForKey:@"UsageBoot"].UTF8String ?: "", sizeof(u.boot));
		if (sysctlbyname("kern.hakios.cellular_bytes", &now, &size, NULL, 0) != 0 ||
		    sysctlbyname("kern.bootsessionuuid", boot, &boot_size, NULL, 0) != 0) {
			return u.base + u.last;
		}
		before = u;
		total = used_add(&u, now, boot);
		if (u.base != before.base || u.last != before.last || strcmp(u.boot, before.boot) != 0) {
			[d setObject:@(u.base) forKey:@"UsageBase"];
			[d setObject:@(u.last) forKey:@"UsageLastSeen"];
			[d setObject:@(u.boot) forKey:@"UsageBoot"];
			[d synchronize];
		}
	}
	return total;
}

static id
data_usage_record(unsigned long periods)
{
	periods = periods > 0 && periods <= 64 ? periods : 1;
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
