/* SPDX-License-Identifier: MIT-0 */
/*
 * telephonyd: the answers about the one subscription there is once the kernel's modem has registered.
 * Included by telephonyd.m, once: it uses what stands above the include there.
 */
/*
 * The ISO country code ("pl") of a mobile country code ("260"), as CommCenter's kRegistrationISOForMCC gives it:
 * from the system's own country bundles (/System/Library/CountryBundles/iPhone/NAME.bundle/carrier.plist names the
 * MCCs it covers and the country in English), the name turned into its code by NSLocale. nil when not known.
 */
static NSString *
iso_for_mcc(const char *mcc)
{
	static NSMutableDictionary<NSString *, NSString *> *known;
	NSString *key = @(mcc ?: ""), *iso = nil, *name = nil;
	NSString *dir = @"/System/Library/CountryBundles/iPhone";

	if (key.length != 3) {
		return nil;
	}
	@synchronized([NSProcessInfo processInfo]) {
		if (known == nil) {
			known = [NSMutableDictionary dictionary];
		}
		if (known[key] != nil) {
			return known[key].length != 0 ? known[key] : nil;
		}
		for (NSString *bundle in [NSFileManager.defaultManager contentsOfDirectoryAtPath:dir error:NULL]) {
			NSDictionary *c = [NSDictionary dictionaryWithContentsOfFile:
			    [NSString stringWithFormat:@"%@/%@/carrier.plist", dir, bundle]];
			NSArray *ids = c[@"SupportedCountryIds"];

			if ([ids isKindOfClass:NSArray.class] && [ids containsObject:key]) {
				name = c[@"CountryName"] ?: [bundle stringByDeletingPathExtension];
				break;
			}
		}
		if (name != nil) {
			NSLocale *en = [NSLocale localeWithLocaleIdentifier:@"en_US"];
			NSString *want = [[name stringByReplacingOccurrencesOfString:@" " withString:@""] lowercaseString];

			for (NSString *code in NSLocale.ISOCountryCodes) {
				NSString *n = [[[en localizedStringForCountryCode:code] stringByReplacingOccurrencesOfString:@" "
				    withString:@""] lowercaseString];

				if ([n isEqualToString:want]) {
					iso = code.lowercaseString;
					break;
				}
			}
		}
		known[key] = iso ?: @"";
		say("country of MCC %s: %s", mcc, iso != nil ? iso.UTF8String : "not known");
	}
	return iso;
}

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
		set_property(context, "label", @"Primary");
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
		set_property(described, "label", @"Primary");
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
			/* (CoreTelephony's numbers: mode 1 automatic, state 1 idle; nothing here chooses a network by hand) */
			set_property(made, "selectionMode", @1);
			set_property(made, "selectionState", @1);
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
		} else if ([name rangeOfString:@"CountryCode" options:NSCaseInsensitiveSearch].location != NSNotFound) {
			value = iso_for_mcc(mcc);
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
