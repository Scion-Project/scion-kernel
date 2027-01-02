/* SPDX-License-Identifier: MIT-0 */
/*
 * telephonyd: the texts of Messages, sent and received.
 * Included by telephonyd.m, once: it uses what stands above the include there.
 */
/*
 * Darwin userland 16.5 (20F66), from CoreTelephony and SMS.imservice (imagent):
 *  sending: -[SMSServiceSession send...] -> -[CTMessageCenter sendSMS:withMoreToFollow:trackingID:]: on
 *    com.apple.commcenter.xpc {kRequest kSmsSendMessage, kSmsMessageID, kSmsMessageType, kSmsMessageBody,
 *    kSmsMoreMessages, kSmsSubInstance, kSmsType}, the reply {kSmsMessageResult (bool), kSmsMessageID}. The body is
 *    +[CTMMSEncoder encodeSms:]'s: a WSP integer (0), then four C strings: the recipient, the text (UTF-8), the
 *    service centre, "". How it went is told on the other service, to the clients' exported side:
 *    postSMSMessageSent:success:messageID:err1:err2: (context, BOOL, q, q, q).
 *  receiving: smsMessageReceived:msgID: (context, the number) to the clients; SMSServiceSession then asks
 *    kSmsRetrieveMessage {kSmsMessageID} -> {kSmsMessageBody, kSmsMessageType 1 (2: MMS), kSmsSubInstance,
 *    kSmsReplyEnabled}, the body as +[CTMMSEncoder decodeSmsFromData:data:] reads it: a WSP integer (seconds since
 *    1970), C strings: the sender, the text, the service centre, a UUID, and a WSP integer (replace: 0); then
 *    kSmsAcknowledgeMessage {kSmsMessageID} once it has kept it.
 * The modem's side is the kernel's (drivers/modem/shannon, the S9's): kern.hakios.cellular_sms_send takes the whole
 * body of 04 01 EXEC {format 2 = 3GPP, more, domain 2, length, SMSC, TPDU}, one at a time, and says "sent noted:hex";
 * kern.hakios.cellular_sms_inbox gives the texts that came; asking for the next one says that those before it are had, and the
 * kernel then answers the network for them.
 * Neither a number nor a word of a text is logged here: lengths and counts only.
 */

#define SMS_SEQ_FILE    "/private/var/db/com.hakios.telephonyd.sms-seq"  /* "boot seq": the last text taken from the kernel */

static dispatch_queue_t sms_queue;                               /* everything below is its */
static bool sms_on;                                              /* the kernel's modem driver takes and gives texts */
static NSMutableArray<NSDictionary *> *sms_jobs;                 /* to send: @{ id, number, text } */
static NSMutableDictionary<NSNumber *, NSData *> *sms_incoming;  /* came: id -> the body, until acknowledged */
static NSMutableDictionary<NSString *, NSMutableDictionary *> *sms_partial;  /* "from/together" -> the parts so far */
static uint32_t sms_next_id = 1, sms_seq;
static char sms_boot[48];               /* kern.bootsessionuuid */
static NSString *sms_given_smsc;        /* the service centre the last sender gave (usually none) */

static struct {
	bool busy, write;
	uint32_t id, part, parts, noted;
	uint8_t together;
	time_t deadline;
	char number[24];
	char text[SMS_PARTS * SMS_TEXT];
} sms_out;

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
sms_status(uint32_t *sent, uint32_t *noted, char *note, size_t size)
{
	char s[64];
	size_t n = sizeof(s) - 1;
	const char *colon;

	if (sysctlbyname("kern.hakios.cellular_sms_send", s, &n, NULL, 0) != 0) {
		return false;
	}
	s[n < sizeof(s) ? n : sizeof(s) - 1] = 0;
	if (sscanf(s, "%u %u", sent, noted) != 2) {
		return false;
	}
	colon = strchr(s, ':');
	strlcpy(note, colon != NULL ? colon + 1 : "", size);
	return true;
}

/* a WSP integer (OMA WAP-230 8.4.2.3): short (one byte, 0x80 | value) below 128, else long (its length, big-endian) */
static void
wsp_integer(NSMutableData *d, uint32_t v)
{
	uint8_t b[5];

	if (v < 0x80) {
		b[0] = (uint8_t)(0x80 | v);
		[d appendBytes:b length:1];
		return;
	}
	b[0] = 4;
	b[1] = (uint8_t)(v >> 24);
	b[2] = (uint8_t)(v >> 16);
	b[3] = (uint8_t)(v >> 8);
	b[4] = (uint8_t)v;
	[d appendBytes:b length:5];
}

static void
c_string(NSMutableData *d, const char *s)
{
	[d appendBytes:s length:strlen(s) + 1];
}

/* the service centre as the modem wants it: its length, the type, the digits (BCD); 0 when none is known */
static size_t
sms_smsc(const char *given, uint8_t out[12])
{
	char hex[32] = "";
	size_t n = 0;

	if (given != NULL && given[0] != 0) {
		bool plus = given[0] == '+';
		const char *d = given + plus;
		size_t k = strlen(d);

		if (k >= 1 && k <= 20 && strspn(d, "0123456789") == k) {
			memset(out, 0, 12);
			out[0] = (uint8_t)(1 + (k + 1) / 2);
			out[1] = plus ? 0x91 : 0x81;
			for (size_t i = 0; i < k; i++) {
				out[2 + i / 2] |= (uint8_t)((d[i] - '0') << (i % 2 != 0 ? 4 : 0));
			}
			if (k % 2 != 0) {
				out[2 + k / 2] |= 0xf0;
			}
			return (size_t)out[0] + 1;
		}
	}
	/* the SIM's, as the kernel asked the modem for it (GET 04 0a) */
	if (sysctl_read_string("kern.hakios.cellular_smsc", hex, sizeof(hex)) != 0) {
		return 0;
	}
	for (const char *p = hex; n < 12 && p[0] != 0 && p[1] != 0; p += 2) {
		unsigned v;

		if (sscanf(p, "%2x", &v) != 1) {
			break;
		}
		out[n++] = (uint8_t)v;
	}
	return n >= 2 && out[0] == n - 1 ? n : 0;
}

static id
sms_context(void)
{
	struct modem modem;

	modem_read(&modem);
	return have_subscription(&modem) ? answer_for(@"getCurrentDataSubscriptionContext:",
	    methods[@"getCurrentDataSubscriptionContext:"], &modem).object : nil;
}

static NSArray<NSXPCConnection *> *
all_clients(void)
{
	@synchronized(clients) {
		return clients.allObjects;
	}
}

static void
sms_sent(bool ok, const char *why)
{
	id context = sms_context();
	NSArray<NSXPCConnection *> *all = all_clients();

	for (NSXPCConnection *c in all) {
		((void (*)(id, SEL, id, BOOL, long long, long long, long long))objc_msgSend)([c remoteObjectProxyWithErrorHandler:
		    ^(NSError *e) {
			(void)e;
		}], sel_registerName("postSMSMessageSent:success:messageID:err1:err2:"), context, ok, (long long)sms_out.id,
		    ok ? 0 : 1, 0);
	}
	say("SMS OUT: text %u %s (%s), told %lu clients", sms_out.id, ok ? "sent" : "NOT sent", why,
	    (unsigned long)all.count);
	sms_out.busy = false;
	memset(sms_out.text, 0, sizeof(sms_out.text));
	memset(sms_out.number, 0, sizeof(sms_out.number));
}

static void
sms_send_tick(void)
{
	uint32_t sent = 0, noted = 0;
	char note[48];

	if (!sms_out.busy) {
		NSDictionary *job = sms_jobs.firstObject;
		static uint8_t together;

		if (job == nil) {
			return;
		}
		[sms_jobs removeObjectAtIndex:0];
		sms_given_smsc = job[@"smsc"];          /* (nil: the SIM's) */
		sms_out.busy = true;
		sms_out.write = true;
		sms_out.id = [job[@"id"] unsignedIntValue];
		strlcpy(sms_out.number, [job[@"number"] UTF8String], sizeof(sms_out.number));
		strlcpy(sms_out.text, [job[@"text"] UTF8String], sizeof(sms_out.text));
		sms_out.part = 1;
		sms_out.parts = sms_parts(sms_out.text);
		sms_out.together = ++together;
		if (sms_out.parts == 0) {
			sms_sent(false, "the text cannot be made into parts");
			return;
		}
	}
	if (!sms_status(&sent, &noted, note, sizeof(note))) {
		sms_sent(false, "the kernel has no kern.hakios.cellular_sms_send");
		return;
	}
	if (sms_out.write) {
		uint8_t smsc[12], tpdu[SMS_TPDU], body[4 + 12 + SMS_TPDU];
		size_t ns = sms_smsc(sms_given_smsc.UTF8String, smsc);
		uint32_t nt = sms_write(sms_out.number, sms_out.text, sms_out.part, sms_out.together, false, tpdu);

		if (ns == 0) {
			sms_sent(false, "no service centre known (kern.hakios.cellular_smsc is empty)");
			return;
		}
		if (nt == 0) {
			sms_sent(false, "the number or the text cannot be sent");
			return;
		}
		body[0] = 0x02;                                         /* 3GPP */
		body[1] = sms_out.part < sms_out.parts ? 1 : 0;         /* more to follow */
		body[2] = 0x02;                                         /* ConvertDomainToIPC(0) */
		body[3] = (uint8_t)(ns + nt);
		memcpy(body + 4, smsc, ns);
		memcpy(body + 4 + ns, tpdu, nt);
		if (sysctlbyname("kern.hakios.cellular_sms_send", NULL, NULL, body, 4 + ns + nt) != 0) {
			if (errno != EBUSY) {
				sms_sent(false, strerror(errno));
			}
			memset(body, 0, sizeof(body));
			return;                                         /* EBUSY: the one before is not out yet; again soon */
		}
		memset(body, 0, sizeof(body));
		memset(tpdu, 0, sizeof(tpdu));
		sms_out.write = false;
		sms_out.noted = noted;
		sms_out.deadline = time(NULL) + 45;
		say("SMS OUT: text %u part %u of %u (%u bytes) handed to the kernel", sms_out.id, sms_out.part, sms_out.parts,
		    (unsigned)(4 + ns + nt));
		return;
	}
	if (noted != sms_out.noted) {
		/* the CP's 04 01 notification, {format, u16 cause, message reference, ...} as the delivery report's
		 * {format, u16 cause, tpid, 0}: cause 0 is "sent" (26 December 2026: 02 0000 0d 00 and 02 0000 10 00, both arrived).
		 * (A word on a text given up after 45 s that comes after the next one was handed over is taken as the
		 * next one's: rare, and the count is all the kernel keeps.) */
		unsigned cause = 0;

		say("SMS OUT: text %u part %u: the modem's word %s", sms_out.id, sms_out.part, note);
		if (strlen(note) >= 6 && sscanf(note + 2, "%4x", &cause) == 1 && cause != 0) {
			char why[48];

			snprintf(why, sizeof(why), "the modem refused it (cause %#x)", cause);
			sms_sent(false, why);
			return;
		}
		if (sms_out.part >= sms_out.parts) {
			sms_sent(true, "the modem told");
		} else {
			sms_out.part++;
			sms_out.write = true;
		}
		return;
	}
	if (time(NULL) > sms_out.deadline) {
		sms_sent(false, "no word from the modem in 45 s");
	}
}

static void
sms_seq_save(void)
{
	FILE *f = fopen(SMS_SEQ_FILE, "w");

	if (f != NULL) {
		fprintf(f, "%s %u\n", sms_boot, sms_seq);
		fclose(f);
	}
}

static void
sms_deliver(const char *from, NSString *text, int64_t when)
{
	uint32_t which = __atomic_fetch_add(&sms_next_id, 1, __ATOMIC_RELAXED);
	NSMutableData *body = [NSMutableData data];
	id context = sms_context();
	NSArray<NSXPCConnection *> *all = all_clients();

	wsp_integer(body, (uint32_t)(when > 0 ? when : time(NULL)));
	c_string(body, from);
	c_string(body, text.UTF8String);
	c_string(body, "");
	c_string(body, NSUUID.UUID.UUIDString.UTF8String);
	wsp_integer(body, 0);
	sms_incoming[@(which)] = body;
	for (NSXPCConnection *c in all) {
		((void (*)(id, SEL, id, long))objc_msgSend)([c remoteObjectProxyWithErrorHandler:^(NSError *e) {
			(void)e;
		}], sel_registerName("smsMessageReceived:msgID:"), context, (long)which);
	}
	say("SMS IN: text %u (%lu bytes) told to %lu clients", which, (unsigned long)text.length, (unsigned long)all.count);
}

static void
sms_take(const uint8_t *pdu, uint32_t n)
{
	struct sms_in *in = calloc(1, sizeof(*in));

	if (in == NULL) {
		return;
	}
	sms_read(pdu, n, in);
	if (in->kind != SMS_A_TEXT) {
		say("SMS IN: not a text to show (kind %d): left", in->kind);
	} else if (in->parts <= 1 || in->part < 1 || in->part > in->parts) {
		/* whole, or a part whose number makes no sense: given as it is */
		sms_deliver(in->from, @(in->text) ?: @"", in->time);
	} else {
		NSString *key = [NSString stringWithFormat:@"%s/%u/%u", in->from, in->together, in->parts];
		NSMutableDictionary *p = sms_partial[key];

		if (p == nil) {
			p = [NSMutableDictionary dictionaryWithDictionary:@{ @"first": @(time(NULL)), @"time": @(in->time) }];
			sms_partial[key] = p;
		}
		p[@(in->part)] = @(in->text) ?: @"";
		say("SMS IN: part %u of %u", in->part, in->parts);
		if (p.count == (NSUInteger)in->parts + 2) {
			NSMutableString *all = [NSMutableString string];

			for (uint32_t i = 1; i <= in->parts; i++) {
				[all appendString:p[@(i)] ?: @""];
			}
			sms_deliver(in->from, all, [p[@"time"] longLongValue]);
			[sms_partial removeObjectForKey:key];
		}
	}
	memset(in, 0, sizeof(*in));
	free(in);
}

/* parts that never got their others: given as they are after 10 minutes (looked at every inbox tick) */
static void
sms_partial_flush(void)
{
	for (NSString *key in sms_partial.allKeys) {
		NSMutableDictionary *p = sms_partial[key];

		if (time(NULL) - [p[@"first"] longValue] > 600) {
			NSArray *parts = [[p.allKeys filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:
			    @"SELF != 'first' AND SELF != 'time'"]] sortedArrayUsingSelector:@selector(compare:)];
			NSMutableString *all = [NSMutableString string];

			for (id k in parts) {
				[all appendString:p[k]];
			}
			sms_deliver([[key componentsSeparatedByString:@"/"][0] UTF8String], all, [p[@"time"] longLongValue]);
			[sms_partial removeObjectForKey:key];
		}
	}
}

static void
sms_inbox_tick(void)
{
	sms_partial_flush();
	for (int i = 0; i < 8; i++) {
		char s[2 * 184 + 40];
		size_t n = sizeof(s) - 1;
		uint32_t after = sms_seq, seq = 0, cut = 0, len = 0, k = 0;
		uint8_t pdu[184];
		const char *colon;

		if (sysctlbyname("kern.hakios.cellular_sms_inbox", s, &n, &after, sizeof(after)) != 0) {
			return;
		}
		s[n < sizeof(s) ? n : sizeof(s) - 1] = 0;
		if (s[0] == 0 || sscanf(s, "%u %u %u", &seq, &cut, &len) != 3 || (colon = strchr(s, ':')) == NULL) {
			return;
		}
		for (const char *p = colon + 1; k < sizeof(pdu) && p[0] != 0 && p[1] != 0; p += 2) {
			unsigned v;

			if (sscanf(p, "%2x", &v) != 1) {
				break;
			}
			pdu[k++] = (uint8_t)v;
		}
		memset(s, 0, sizeof(s));
		sms_seq = seq;
		sms_seq_save();
		if (cut != 0) {
			say("SMS IN: kernel text %u came cut (%u bytes): read as it is", seq, len);
		}
		sms_take(pdu, k);
		memset(pdu, 0, sizeof(pdu));
	}
}

static void
sms_start(void)
{
	static dispatch_source_t timer;
	uint32_t sent, noted;
	char note[48];
	FILE *f;

	sms_jobs = [NSMutableArray array];
	sms_incoming = [NSMutableDictionary dictionary];
	sms_partial = [NSMutableDictionary dictionary];
	sms_queue = dispatch_queue_create("com.hakios.telephonyd.sms", DISPATCH_QUEUE_SERIAL);
	sms_on = sms_status(&sent, &noted, note, sizeof(note));
	if (!sms_on) {
		return;                         /* (redwood's driver does not) */
	}
	/* this boot's own name (kern.boottime moves when the clock is set from the network, so it is not used) */
	if (sysctl_read_string("kern.bootsessionuuid", sms_boot, sizeof(sms_boot)) != 0 || sms_boot[0] == 0) {
		strlcpy(sms_boot, "unknown", sizeof(sms_boot));
	}
	/* the texts already given since this boot are not given again when telephonyd is started again */
	f = fopen(SMS_SEQ_FILE, "r");
	if (f != NULL) {
		char b[48] = "";
		unsigned q = 0;

		if (fscanf(f, "%47s %u", b, &q) == 2 && strcmp(b, sms_boot) == 0 && strcmp(b, "unknown") != 0) {
			sms_seq = q;
		}
		fclose(f);
	}
	sms_next_id = (uint32_t)(time(NULL) & 0xfffff) * 16 + 1;   /* not the ids of a run before */
	timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, sms_queue);
	dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC), NSEC_PER_SEC / 2, NSEC_PER_SEC / 8);
	dispatch_source_set_event_handler(timer, ^{
		static unsigned ticks;

		@autoreleasepool {
			sms_send_tick();
			if (ticks++ % 4 == 0) {
				sms_inbox_tick();
			}
		}
	});
	dispatch_resume(timer);
	say("SMS: on (texts taken from the kernel after its %u)", sms_seq);
}

static int64_t
xpc_number(xpc_object_t message, const char *key, int64_t otherwise)
{
	xpc_object_t v = xpc_dictionary_get_value(message, key);

	if (v != NULL && xpc_get_type(v) == XPC_TYPE_INT64) {
		return xpc_int64_get_value(v);
	}
	if (v != NULL && xpc_get_type(v) == XPC_TYPE_UINT64) {
		return (int64_t)xpc_uint64_get_value(v);
	}
	if (v != NULL && xpc_get_type(v) == XPC_TYPE_BOOL) {
		return xpc_bool_get_value(v);
	}
	return otherwise;
}

/* the recipient as sms_write takes it: '+' and digits ("00" abroad is '+'); "" when it is not a number */
static void
sms_number(const char *s, char out[24])
{
	size_t k = 0;

	out[0] = 0;
	for (; *s != 0 && k < 23; s++) {
		if (*s == '+' && k == 0) {
			out[k++] = '+';
		} else if (*s >= '0' && *s <= '9') {
			out[k++] = *s;
		}
	}
	out[k] = 0;
	if (out[0] == '0' && out[1] == '0') {
		memmove(out + 1, out + 2, k - 1);
		out[0] = '+';
	}
}

static void
serve_sms(const char *request, xpc_object_t message, xpc_object_t reply)
{
	if (strcmp(request, "kSmsSendMessage") == 0) {
		size_t n = 0;
		const uint8_t *b = xpc_dictionary_get_data(message, "kSmsMessageBody", &n);
		int64_t type = xpc_number(message, "kSmsMessageType", -1);
		uint32_t id = (uint32_t)xpc_number(message, "kSmsMessageID", 0);
		const char *s[4] = { "", "", "", "" };
		char number[24];
		size_t at = 0;
		bool ok = false;

		if (b != NULL && n > 1 && b[n - 1] == 0) {
			at = (b[0] & 0x80) != 0 ? 1 : b[0] <= 30 ? 1 + (size_t)b[0] : n;
			for (int i = 0; i < 4 && at < n; i++) {
				s[i] = (const char *)b + at;
				at += strlen(s[i]) + 1;
			}
		}
		sms_number(s[0], number);
		ok = sms_on && number[0] != 0 && s[1][0] != 0 && sms_parts(s[1]) != 0;
		if (id == 0) {
			id = __atomic_fetch_add(&sms_next_id, 1, __ATOMIC_RELAXED);
		}
		say("SMS OUT: text %u asked (type %lld, %zu bytes, %u parts): %s", id, type, n, ok ? sms_parts(s[1]) : 0,
		    ok ? "queued" : "refused: no modem for it, no number or no text");
		if (ok) {
			NSMutableDictionary *job = [@{ @"id": @(id), @"number": @(number), @"text": @(s[1]) ?: @"" } mutableCopy];

			if (s[2][0] != 0) {
				job[@"smsc"] = @(s[2]);         /* the sender's own choice of service centre, for this text only */
			}
			dispatch_async(sms_queue, ^{
				[sms_jobs addObject:job];
			});
		}
		memset(number, 0, sizeof(number));
		xpc_dictionary_set_bool(reply, "kSmsMessageResult", ok);
		xpc_dictionary_set_int64(reply, "kSmsMessageID", id);
	} else if (strcmp(request, "kSmsRetrieveMessage") == 0) {
		NSNumber *id = @((uint32_t)xpc_number(message, "kSmsMessageID", 0));
		__block NSData *body;

		dispatch_sync(sms_queue, ^{
			body = sms_incoming[id];
		});
		say("SMS IN: text %u asked for: %s", id.unsignedIntValue, body != nil ? "given" : "not known");
		if (body != nil) {
			xpc_dictionary_set_data(reply, "kSmsMessageBody", body.bytes, body.length);
			xpc_dictionary_set_int64(reply, "kSmsMessageType", 1);
			xpc_dictionary_set_int64(reply, "kSmsSubInstance", 1);     /* kOne, as the subscription's context */
			xpc_dictionary_set_bool(reply, "kSmsReplyEnabled", true);
			/* the country, for the numbers (CTMessage's countryCode; Messages' handling wants one) */
			struct modem modem;
			char mcc[4] = "";

			modem_read(&modem);
			strlcpy(mcc, modem.plmn, sizeof(mcc));
			NSString *iso = iso_for_mcc(mcc);

			if (iso != nil) {
				xpc_dictionary_set_string(reply, "kSmsMobileCountryCode", iso.UTF8String);
			}
		}
	} else if (strcmp(request, "kSmsAcknowledgeMessage") == 0) {
		NSNumber *id = @((uint32_t)xpc_number(message, "kSmsMessageID", 0));
		__block bool had;

		dispatch_sync(sms_queue, ^{
			had = sms_incoming[id] != nil;
			[sms_incoming removeObjectForKey:id];
		});
		say("SMS IN: text %u acknowledged (%s)", id.unsignedIntValue, had ? "dropped here" : "not known");
		xpc_dictionary_set_bool(reply, "kSmsMessageWasAcknowledged", had);
		xpc_dictionary_set_bool(reply, "kSmsSuccess", had);
	} else if (strcmp(request, "kSmsGetRecievedMessageIds") == 0 || strcmp(request, "kSmsGetIncomingMessageCount") == 0) {
		__block NSArray<NSNumber *> *ids;
		xpc_object_t sms = xpc_array_create(NULL, 0), mms = xpc_array_create(NULL, 0);

		dispatch_sync(sms_queue, ^{
			ids = [sms_incoming.allKeys sortedArrayUsingSelector:@selector(compare:)];
		});
		for (NSNumber *i in ids) {
			xpc_array_set_int64(sms, XPC_ARRAY_APPEND, i.longLongValue);
		}
		xpc_dictionary_set_value(reply, "kSmsRecievedSmsMessageIds", sms);
		xpc_dictionary_set_value(reply, "kSmsRecievedMmsMessageIds", mms);
		xpc_dictionary_set_int64(reply, "kSmsIncomingMessageCount", (int64_t)ids.count);
		xpc_release(sms);
		xpc_release(mms);
	} else if (strcmp(request, "kSmsIsMmsConfigured") == 0) {
		xpc_dictionary_set_bool(reply, "kSmsMmsIsConfigured", false);
	} else if (strcmp(request, "kSmsIsPhoneNumberRegistrationSupported") == 0) {
		xpc_dictionary_set_bool(reply, "kSmsPhoneNumberRegistrationIsSupported", false);
	}
}
