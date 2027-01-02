/* SPDX-License-Identifier: MIT-0 */
/*
 * shannon_sms_test.h: the SMS part of tools/modem/shannon_test.c (included there, once, after its helpers): the texts that
 * come at every length, the box and its numbers, the delivery reports, the service centre, a text to send.
 */

/* the last control message the driver put in the uplink ring: its group, number, type and bytes; how many there were */
static uint32_t
sms_sent(uint8_t *index, uint8_t *type, uint8_t *data, uint32_t *size)
{
	struct ring *r = &cp.ul[1];
	uint32_t count = 0;

	while (ipc_rd16(r->rp) != ipc_rd16(r->wp)) {
		uint16_t rp = ipc_rd16(r->rp);
		const uint8_t *f = cp.ipc + r->buffers + (uint32_t)rp * r->size;
		uint32_t n = ipc_rd32(r->size_v + 4u * rp) & 0xffff;

		CHECK(n >= 11 && n <= r->size && f[8] == SMS_GROUP);
		*index = f[9];
		*type = f[10];
		*size = n - 11;
		memcpy(data, f + 11, *size);
		ipc_wr16(r->rp, (uint16_t)((rp + 1) % r->len));
		count++;
	}
	return count;
}

static void
sms_text(uint8_t tpid, uint8_t says, const uint8_t *pdu, uint32_t n)
{
	uint8_t *m = malloc(13 + n);

	memset(m, 0, 13);
	m[4] = SMS_GROUP;
	m[5] = 0x02;
	m[6] = 3;
	m[7] = 2;
	m[11] = tpid;
	m[12] = says;
	memcpy(m + 13, pdu, n);
	fmt_received(m, 13 + n);
	free(m);
}

static void
sms_note(uint8_t index, uint8_t type, const uint8_t *data, uint32_t n)
{
	uint8_t *m = calloc(1, 7 + n);

	m[4] = SMS_GROUP;
	m[5] = index;
	m[6] = type;
	if (n != 0) {
		memcpy(m + 7, data, n);
	}
	fmt_received(m, 7 + n);
	free(m);
}

static const char *
sms_next(uint32_t after)
{
	static struct sysctl_req req;

	memset(&req, 0, sizeof(req));
	req.newptr = (user_addr_t)(uintptr_t)&after;
	req.newlen = sizeof(after);
	CHECK(sms_inbox_sysctl(NULL, NULL, 0, &req) == 0 && req.outlen > 0 && req.out[req.outlen - 1] == 0);
	return req.out;
}

static int
sms_write_body(const uint8_t *b, size_t n)
{
	struct sysctl_req req = { 0 };

	req.newptr = (user_addr_t)(uintptr_t)b;
	req.newlen = n;
	return sms_send_sysctl(NULL, NULL, 0, &req);
}

static void
test_sms(void)
{
	static const uint8_t center[12] = { 0x07, 0x91, 0x21, 0x43, 0x65, 0x87, 0x09, 0xf1 }, word[5] = { 2, 0, 0, 0x0d, 0 };
	uint8_t index = 0, type = 0, data[256], pdu[200], body[SMS_BODY + 1];
	struct sysctl_req req = { 0 };
	uint32_t size = 0, kept;
	char s[64];

	link_up(7);
	memset(&texts, 0, sizeof(texts));
	/* every message of the group at every length, random bytes, each in a buffer of its own size */
	for (uint32_t kind = 0; kind < 16 * 4; kind++) {
		for (uint32_t n = 0; n <= 200; n++) {
			for (uint32_t i = 0; i < n; i++) {
				pdu[i] = (uint8_t)rnd();
			}
			if (n != 0 && rnd() % 2 != 0) {
				pdu[0] = 2;
			}
			sms_note((uint8_t)(kind / 4), (uint8_t)(kind % 4), pdu, n);
			CHECK(texts.smsc_n <= sizeof(texts.smsc) && texts.note_n <= sizeof(texts.note));
		}
	}
	for (uint32_t i = 0; i < SMS_BOX; i++) {
		CHECK(texts.box[i].len <= SMS_PDU);
	}

	/* the ready answer goes once, then the service centre is asked for */
	link_up(7);
	memset(&texts, 0, sizeof(texts));
	sms_tick();
	CHECK(sms_sent(&index, &type, data, &size) == 0);
	sms_note(0x07, 3, NULL, 0);
	sms_note(0x07, 3, NULL, 0);
	sms_tick();
	CHECK(sms_sent(&index, &type, data, &size) == 1 && index == 0x07 && type == 3 && size == 0);
	sms_note(0x07, 3, NULL, 0);
	sms_tick();
	CHECK(sms_sent(&index, &type, data, &size) == 1 && index == 0x0a && type == 2 && size == 0);
	sms_tick();
	CHECK(sms_sent(&index, &type, data, &size) == 0);
	CHECK(sms_smsc_sysctl(NULL, NULL, 0, &req) == 0 && req.out[0] == 0);
	sms_note(0x0a, 2, center, 7);           /* shorter than its length says */
	CHECK(texts.smsc_n == 0);
	sms_note(0x0a, 2, center, sizeof(center));
	CHECK(sms_smsc_sysctl(NULL, NULL, 0, &req) == 0 && strcmp(req.out, "07912143658709f1") == 0);

	/* a text: kept, given by its number, answered once with its tpid, and not before its reader says that it has it */
	for (uint32_t i = 0; i < sizeof(pdu); i++) {
		pdu[i] = (uint8_t)(i + 1);
	}
	CHECK(sms_next(0)[0] == 0);
	sms_text(0x41, 3, pdu, 3);
	CHECK(strcmp(sms_next(0), "1 0 3:010203") == 0);
	(void)sms_next(7);                      /* a number that no text has had says nothing */
	sms_tick();
	CHECK(sms_sent(&index, &type, data, &size) == 0);
	sms_text(0x42, 3, pdu, 3);              /* the network sends it again: the same text, the newer tpid */
	CHECK(texts.came == 1 && sms_next(1)[0] == 0);
	sms_tick();
	CHECK(sms_sent(&index, &type, data, &size) == 1 && index == 0x06 && type == 1 && size == 5 &&
	    memcmp(data, (const uint8_t[5]){ 2, 0, 0, 0x42, 0 }, 5) == 0);
	sms_tick();
	CHECK(sms_sent(&index, &type, data, &size) == 0);
	sms_text(0, 9, pdu, 4);                 /* the message said 9, the frame had 4 */
	CHECK(strcmp(sms_next(1), "2 1 4:01020304") == 0);
	sms_text(0, 200, pdu, 200);             /* longer than a slot */
	CHECK(strncmp(sms_next(2), "3 1 184:", 8) == 0 && strlen(sms_next(2)) == 8 + 2 * SMS_PDU);
	/* the box holds the last eight, given oldest first */
	for (uint32_t i = 0; i < 10; i++) {
		sms_text(0, 1, pdu + i, 1);
	}
	CHECK(strncmp(sms_next(0), "6 ", 2) == 0 && strncmp(sms_next(12), "13 ", 3) == 0 && sms_next(13)[0] == 0);
	for (kept = 0; kept < 20; kept++) {
		sms_tick();
	}
	CHECK(sms_sent(&index, &type, data, &size) == SMS_BOX && index == 0x06);

	/* a text to send: one at a time, its length checked, wiped once it went, the CP's word counted */
	memset(body, 0x55, sizeof(body));
	body[0] = body[2] = 2;
	body[1] = 0;
	body[3] = 16;
	CHECK(sms_write_body(body, 4) == EINVAL && sms_write_body(body, sizeof(body)) == EINVAL && sms_write_body(body, 21) == EINVAL);
	CHECK(sms_write_body(body, 20) == 0 && sms_write_body(body, 20) == EBUSY);
	sms_tick();
	CHECK(sms_sent(&index, &type, data, &size) == 1 && index == 0x01 && type == 1 && size == 20 && memcmp(data, body, 20) == 0);
	CHECK(texts.out[4] == 0 && texts.out_n == 0);
	sms_note(0x01, 3, word, sizeof(word));
	memset(&req, 0, sizeof(req));
	snprintf(s, sizeof(s), "1 1:0200000d00");
	CHECK(sms_send_sysctl(NULL, NULL, 0, &req) == 0 && strcmp(req.out, s) == 0);
	/* a ring that takes nothing: the text is dropped, not sent later; the next message waits a second */
	body[3] = SMS_BODY - 4;
	CHECK(sms_write_body(body, SMS_BODY) == 0);
	ipc_wr16(cp.ul[1].wp, (uint16_t)((ipc_rd16(cp.ul[1].rp) + cp.ul[1].len - 1) % cp.ul[1].len));
	sms_tick();
	CHECK(texts.out_n == 0 && texts.out_sent == 1 && texts.failed_ms != 0);

	is_root = false;
	memset(&req, 0, sizeof(req));
	CHECK(sms_inbox_sysctl(NULL, NULL, 0, &req) == EPERM && sms_send_sysctl(NULL, NULL, 0, &req) == EPERM);
	is_root = true;
	link_up(7);
	memset(&texts, 0, sizeof(texts));
}
