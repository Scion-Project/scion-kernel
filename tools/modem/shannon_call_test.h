/* SPDX-License-Identifier: MIT-0 */
/*
 * shannon_call_test.h: the calls' part of tools/modem/shannon_test.c (included there, once, after shannon_sms_test.h): the
 * call list at every length, a call made, answered and ended, what is refused, and that nothing goes without audio.
 */
static bool audio_ready;
static int audio_on, audio_calls;

bool hakios_abox_call_ready(void) { return audio_ready; }
void hakios_abox_call(int on) { audio_on = on; audio_calls++; }
static int call_level = -1, call_key, call_muted, call_loud;
void hakios_abox_call_volume(int percent) { call_level = percent; }
void hakios_abox_call_tone(int key) { call_key = key; }
int hakios_abox_call_mute(bool on) { call_muted = on; return 0; }
int hakios_abox_call_speaker(bool on) { call_loud = on; return 0; }

/* the messages the driver put in the uplink ring since the last look: "group index type:bytes" of each, the list's GET left out */
static const char *
call_sent(void)
{
	static char s[1024];
	struct ring *r = &cp.ul[1];
	size_t at = 0;

	s[0] = 0;
	while (ipc_rd16(r->rp) != ipc_rd16(r->wp)) {
		uint16_t rp = ipc_rd16(r->rp);
		const uint8_t *f = cp.ipc + r->buffers + (uint32_t)rp * r->size;
		uint32_t n = ipc_rd32(r->size_v + 4u * rp) & 0xffff;

		CHECK(n >= 11 && n <= r->size);
		if (!(f[8] == 0x02 && f[9] == 0x06)) {
			at += (size_t)snprintf(s + at, sizeof(s) - at, "%02x%02x%02x:", f[8], f[9], f[10]);
			for (uint32_t i = 11; i < n && i < 11 + 8; i++) {
				at += (size_t)snprintf(s + at, sizeof(s) - at, "%02x", f[i]);
			}
			at += (size_t)snprintf(s + at, sizeof(s) - at, " ");
		}
		ipc_wr16(r->rp, (uint16_t)((rp + 1) % r->len));
	}
	return s;
}

static const char *
call_ticked(void)
{
	call_tick();
	return call_sent();
}

static void
call_message(uint8_t group, uint8_t index, uint8_t type, const uint8_t *data, uint32_t n)
{
	uint8_t *m = calloc(1, 7 + n);

	m[4] = group;
	m[5] = index;
	m[6] = type;
	if (n != 0) {
		memcpy(m + 7, data, n);
	}
	fmt_received(m, 7 + n);
	free(m);
}

static void
call_listed(uint8_t direction, uint8_t state, const char *number)
{
	uint8_t m[64] = { 1, 0, 1, 0, direction, state, 0, 0, (uint8_t)strlen(number) };

	memcpy(m + 9, number, strlen(number));
	call_message(0x02, 0x06, 2, m, 9 + (uint32_t)strlen(number));
}

static int
call_write(int (*handler)SYSCTL_HANDLER_ARGS, int which, const void *p, size_t n)
{
	struct sysctl_req req = { 0 };

	req.newptr = (user_addr_t)(uintptr_t)p;
	req.newlen = n;
	return handler(NULL, NULL, which, &req);
}

static int
call_dialled(const char *number)
{
	return call_write(call_dial_sysctl, 0, number, strlen(number));
}

static int
call_do(int which, int v)
{
	return call_write(call_do_sysctl, which, &v, sizeof(v));
}

static int
call_sound(int which, int v)
{
	return call_write(call_sound_sysctl, which, &v, sizeof(v));
}

static int
call_state(void)
{
	struct sysctl_req req = { 0 };
	int v;

	CHECK(call_state_sysctl(NULL, NULL, 0, &req) == 0);
	memcpy(&v, req.out, sizeof(v));
	return v;
}

static const char *
call_who(void)
{
	static struct sysctl_req req;

	memset(&req, 0, sizeof(req));
	CHECK(call_number_sysctl(NULL, NULL, 0, &req) == 0);
	return req.out;
}

/* the ring to the CP full, or as it was */
static void
call_ring_full(bool full)
{
	static uint16_t rp;
	struct ring *r = &cp.ul[1];

	if (full) {
		rp = ipc_rd16(r->rp);
		ipc_wr16(r->rp, (uint16_t)((ipc_rd16(r->wp) + 1) % r->len));
	} else {
		ipc_wr16(r->rp, rp);
	}
}

/* the maintainers' remarks on the calls: a second call that ends, an answer the ring does not take, keys typed fast */
static void
test_call_order(void)
{
	static const uint8_t over1[4] = { 0, 1, 0, 4 }, over2[4] = { 0, 2, 0, 4 }, up2[4] = { 0, 2, 0, 3 };

	link_up(7);
	memset(&calls, 0, sizeof(calls));
	audio_ready = true;
	audio_on = audio_calls = 0;

	/* somebody rings during a call and gives up: the call, its number and its audio stay, and the list is asked for */
	call_listed(1, 1, "000100200");
	CHECK(call_state() == CALL_ACTIVE && audio_on == 1 && audio_calls == 1);
	calls.list_want = false;
	call_message(0x02, 0x05, 3, over2, 4);
	CHECK(call_state() == CALL_ACTIVE && strcmp(call_who(), "000100200") == 0 && audio_calls == 1 && calls.list_want);

	/* keys: in their order, whatever comes within one pass */
	CHECK(call_do(2, '1') == 0 && call_ticked()[0] != 0);
	CHECK(call_do(2, 0) == 0 && call_do(2, '2') == 0 && call_do(2, 0) == 0 && call_do(2, '#') == 0 && call_do(2, 0) == 0);
	CHECK(strcmp(call_ticked(), "020803:0200 020803:0132 020803:0200 020803:0123 020803:0200 ") == 0);
	/* too many: refused, but never an end, so that no tone goes on */
	CHECK(call_do(2, '1') == 0 && call_do(2, 0) == 0 && call_do(2, '2') == 0 && call_do(2, 0) == 0 && call_do(2, '3') == 0 &&
	    call_do(2, 0) == 0 && call_do(2, '4') == 0 && call_do(2, '5') == EAGAIN && call_do(2, 0) == 0 && call_do(2, 0) == 0 &&
	    call_do(2, '6') == EAGAIN);
	/* the ring full: they wait, and go later once */
	call_ring_full(true);
	call_tick();
	call_ring_full(false);
	CHECK(strcmp(call_ticked(), "020803:0131 020803:0200 020803:0132 020803:0200 020803:0133 020803:0200 020803:0134 020803:0200 ") == 0);
	CHECK(call_ticked()[0] == 0);

	/* this call ends: at once, and what was typed goes nowhere, nor into the next call */
	CHECK(call_do(2, '9') == 0);
	call_message(0x02, 0x05, 3, over1, 4);
	CHECK(call_state() == CALL_NONE && audio_on == 0 && call_ticked()[0] == 0);
	call_listed(1, 1, "000100200");
	CHECK(call_ticked()[0] == 0);
	call_message(0x02, 0x05, 3, over1, 4);

	/* another call's "connected" does not make the ringing one active */
	call_listed(2, 5, "000100200");
	call_message(0x02, 0x05, 3, up2, 4);
	CHECK(call_state() == CALL_RINGING);

	/* answered while the ring is full: again the next time, and once */
	CHECK(call_do(1, 1) == 0 && call_ticked()[0] == 0 && audio_on == 1);
	calls.answer_ms -= CALL_ROUTE_MS;
	call_ring_full(true);
	call_tick();
	call_ring_full(false);
	CHECK(calls.answer == 1 && strcmp(call_ticked(), "020401: ") == 0 && call_ticked()[0] == 0);

	/* answered, then refused before it went: only refused */
	call_message(0x02, 0x05, 3, over1, 4);
	call_listed(2, 5, "000100200");
	CHECK(call_do(1, 1) == 0 && call_ticked()[0] == 0);
	calls.answer_ms -= CALL_ROUTE_MS;
	CHECK(call_do(0, 1) == 0 && strcmp(call_ticked(), "020301: ") == 0 && call_ticked()[0] == 0);
	audio_ready = false;
	link_up(7);
	memset(&calls, 0, sizeof(calls));
}

static void
test_calls(void)
{
	static const char *const refused[] = { "112", "911", "999", "000", "08", "+112", "1 1 2", "(112)", "116000", "+116000", "997" };
	static const char *const wrong[] = { "", "+", "*31#112", "#31#000100200", "12a45", "600+100", "11111111111111111111111111111111111111111" };
	static const uint8_t none[1] = { 0 }, over[4] = { 0, 1, 0, 4 }, up[4] = { 0, 1, 0, 3 };
	uint8_t data[200];

	link_up(7);
	memset(&calls, 0, sizeof(calls));
	/* both groups at every length, random bytes, each in a buffer of its own size */
	for (uint32_t round = 0; round < 40; round++) {
		for (uint32_t n = 0; n <= 80; n++) {
			for (uint32_t i = 0; i < n; i++) {
				data[i] = (uint8_t)rnd();
			}
			call_message(0x02, round % 2 != 0 ? 0x06 : (uint8_t)(rnd() % 32), round % 2 != 0 ? 2 : (uint8_t)(rnd() % 4), data, n);
			call_message(0x09, (uint8_t)(rnd() % 16), (uint8_t)(rnd() % 4), data, n);
			CHECK(calls.state <= CALL_OTHER && memchr(calls.number, 0, sizeof(calls.number)) != NULL && calls.gen % 2 == 0);
		}
	}

	/* without audio: no call made, none answered, though one that rings is seen; the clock is not answered */
	link_up(7);
	memset(&calls, 0, sizeof(calls));
	audio_calls = 0;
	CHECK(call_dialled("000100200") == ENXIO && call_ticked()[0] == 0);
	call_listed(2, 5, "+48000100200");
	CHECK(call_state() == CALL_RINGING && strcmp(call_who(), "+48000100200") == 0 && call_do(1, 1) == ENXIO);
	call_message(0x09, 0x09, 3, none, 1);
	CHECK(call_ticked()[0] == 0 && audio_calls == 0);
	call_message(0x02, 0x06, 2, none, 1);
	CHECK(call_state() == CALL_NONE && call_who()[0] == 0);

	/* what is never dialled */
	audio_ready = true;
	for (uint32_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
		CHECK(call_dialled(refused[i]) == EPERM);
	}
	for (uint32_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
		CHECK(call_dialled(wrong[i]) == EINVAL);
	}
	is_root = false;
	CHECK(call_dialled("000100200") == EPERM && call_do(0, 1) == EPERM && call_do(1, 1) == EPERM && call_do(2, '1') == EPERM);
	CHECK(call_sound(0, 50) == EPERM && call_sound(1, 1) == EPERM && call_sound(2, 1) == EPERM && call_level == -1);
	CHECK(call_write(call_number_sysctl, 0, NULL, 0) == EPERM);
	is_root = true;
	CHECK(call_ticked()[0] == 0 && call_state() == CALL_NONE);

	/* a call made: dialling at once, an empty list right after changes nothing, then alerting, active, a key, over */
	CHECK(call_dialled("+48 000-100-200") == 0 && call_state() == CALL_DIALLING && call_dialled("000100200") == EBUSY);
	CHECK(strcmp(call_ticked(), "020101:0001000c112b3438 ") == 0 && audio_on == 1 && audio_calls == 1);
	CHECK(strcmp(call_who(), "+48000100200") == 0 && calls.to[0] == 0);
	call_message(0x02, 0x06, 2, none, 1);
	CHECK(call_state() == CALL_DIALLING);
	call_listed(1, 4, "+48000100200");
	CHECK(call_state() == CALL_ALERTING && call_do(2, '5') == EINVAL);
	call_message(0x02, 0x05, 3, up, 4);
	CHECK(call_state() == CALL_ACTIVE && call_do(2, 'x') == EINVAL && call_do(2, '5') == 0 && call_key == '5' && call_do(2, 0) == 0 && call_key == 0);
	CHECK(call_sound(0, 101) == EINVAL && call_sound(0, -1) == EINVAL && call_sound(0, 40) == 0 && call_level == 40);
	CHECK(call_sound(1, 2) == EINVAL && call_sound(1, 1) == 0 && call_muted == 1 && call_sound(2, 1) == 0 && call_loud == 1);
	CHECK(strcmp(call_ticked(), "020803:0135 020803:0200 ") == 0);
	call_message(0x09, 0x09, 3, none, 1);
	CHECK(strcmp(call_ticked(), "090901:01 ") == 0);
	CHECK(call_do(0, 1) == 0 && strcmp(call_ticked(), "020301: ") == 0 && call_state() == CALL_ACTIVE);
	call_message(0x02, 0x05, 3, over, 4);
	CHECK(call_state() == CALL_NONE && call_who()[0] == 0 && audio_on == 0 && audio_calls == 2);

	/* ended before it went: it does not go */
	CHECK(call_dialled("000100200") == 0 && call_do(0, 1) == 0 && call_ticked()[0] == 0 && call_state() == CALL_NONE);

	/* one from outside that nobody answers, or that ends while the route is made: the ringing has no route, nothing is sent */
	audio_calls = 0;
	call_listed(2, 5, "000100200");
	CHECK(call_state() == CALL_RINGING && call_ticked()[0] == 0 && audio_calls == 0);
	call_message(0x02, 0x05, 3, over, 4);
	CHECK(call_state() == CALL_NONE && audio_calls == 0);
	call_listed(2, 5, "000100200");
	CHECK(call_do(1, 1) == 0 && call_ticked()[0] == 0 && audio_on == 1);
	call_message(0x02, 0x05, 3, over, 4);
	calls.answer_ms -= CALL_ROUTE_MS;
	CHECK(audio_on == 0 && call_ticked()[0] == 0 && calls.answer == 0);

	/* one from outside, answered once, with the voice's route made first; its caller not a number: none is shown */
	call_listed(2, 5, "abc");
	CHECK(call_state() == CALL_RINGING && call_who()[0] == 0 && call_do(1, 1) == 0);
	CHECK(audio_on == 0 && call_ticked()[0] == 0 && audio_on == 1 && call_ticked()[0] == 0);
	calls.answer_ms -= CALL_ROUTE_MS;
	CHECK(strcmp(call_ticked(), "020401: ") == 0 && call_ticked()[0] == 0);
	call_listed(2, 1, "000100200");
	CHECK(call_state() == CALL_ACTIVE && call_do(1, 1) == EINVAL);

	/* the modem crashed in the call (cp_watch() ends without another tick): the call is over, its audio and what was asked for too */
	CHECK(audio_on == 1 && call_do(2, '7') == 0 && call_do(0, 1) == 0);
	call_gone();
	CHECK(audio_on == 0 && call_state() == CALL_NONE && call_who()[0] == 0 && call_ticked()[0] == 0);
	CHECK(call_dialled("000100200") == 0);
	call_gone();
	CHECK(call_state() == CALL_NONE && call_ticked()[0] == 0);
	call_listed(2, 1, "000100200");
	CHECK(audio_on == 1);
	cp.link = false;
	call_tick();
	CHECK(call_state() == CALL_NONE && audio_on == 0 && call_dialled("000100200") == ENXIO);
	test_call_order();
	audio_ready = false;
	link_up(7);
	memset(&calls, 0, sizeof(calls));
}
