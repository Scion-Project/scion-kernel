/* SPDX-License-Identifier: MIT-0 */
/*
 * telephonyd: its clients told when the modem changes.
 * Included by telephonyd.m, once: it uses what stands above the include there.
 */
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
	timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_queue_create("telephonyd.watch", NULL));
	dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), 2 * NSEC_PER_SEC, NSEC_PER_SEC / 4);
	dispatch_source_set_event_handler(timer, ^{
		@autoreleasepool {
			watch_modem();
		}
	});
	dispatch_resume(timer);
}
