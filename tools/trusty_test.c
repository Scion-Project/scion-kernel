// SPDX-License-Identifier: MIT-0
/*
 * This kernel's link to Trusty (drivers/soc/trusty/hakios.trusty_*.h) against a model of Trusty (tools/trusty_model.h):
 * each layer on its own, then the link from nothing to channels, with a Trusty that is slow, refuses, crashes, lies
 * about its queues or stops taking messages. Every number of the protocols is restated, not taken from the headers.
 * Run by tools/trusty-test.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include "hakios.trusty_link.h"
#include "trusty_model.h"

static unsigned checks, failed;
#define NEED(p) do { if (!(p)) { printf("FAILED %s:%d: no %s, cannot go on\n", __FILE__, __LINE__, #p); exit(1); } } while (0)
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static struct trusty_link L;

static void
fresh(void)
{
	for (unsigned i = 0; i < M.n_allocs; i++) {
		free(M.allocs[i]);
	}
	memset(&M, 0, sizeof(M));
	M.ffa_version = 0x10001;
	M.qnum[0] = M.qnum[1] = 32;
	M.qalign = 4096;
	M.msg_max = 4096;
	M.config_len = 72;
	M.api = 5;
	M.build = "trusty model 1\n";
	M.page = 16384;
	memset(&L, 0, sizeof(L));
	L.cpu.smc = model_smc;
	L.cpu.sleep_ms = model_sleep;
	L.mem.pages = model_pages;
	L.mem.pa = model_pa;
	L.mem.now_ms = model_now;
	L.mem.page = M.page;
}

static bool
up(void)
{
	char build[64];

	return trusty_link_identify(&L, build, sizeof(build)) && trusty_link_up(&L);
}

static void
test_calls(void)
{
	static const uint32_t also[] = { 0xc300000c };
	uint64_t r[8] = { 0xc300000c, 1 };
	char build[8];

	fresh();
	CHECK(!trusty_smc(&L.cpu, r) && M.smcs == 0 && L.cpu.stopped != NULL);
	r[0] = 0xbc00000a;
	CHECK(!trusty_smc(&L.cpu, r) && M.smcs == 0);           /* a stop is final */
	CHECK(!trusty_stop(&L.cpu, "second") && strcmp(L.cpu.stopped, "second") != 0);
	fresh();
	r[0] = 0x32000019;                                      /* a kick is a NOP's argument only */
	CHECK(!trusty_smc(&L.cpu, r) && M.smcs == 0);
	fresh();
	L.cpu.also = also;
	L.cpu.n_also = 1;
	r[0] = 0xc300000c;
	CHECK(trusty_smc(&L.cpu, r) && M.smcs == 1 && L.cpu.smcs == 1);
	r[0] = 0xc300000d;
	CHECK(!trusty_smc(&L.cpu, r) && M.smcs == 1);

	/* a standard call through every way Trusty hands the CPU back */
	fresh();
	M.script[0] = -3; M.script[1] = -12; M.script[2] = -13; M.script[3] = -5; M.script[4] = -3;
	M.n_script = 5;
	CHECK(trusty_std(&L.cpu, 0x3c000003, 0, 0, 0) == -15 && M.violations == 0 && M.smcs == 6 && M.sleeps == 2);
	fresh();
	M.script[0] = -5;
	M.n_script = 1;
	CHECK(trusty_std(&L.cpu, 0x32000017, NOTIFY_DEV, 0, 0) == 0 && M.violations == 0 && M.smcs == 2);
	fresh();
	M.script[0] = -11;
	M.n_script = 1;
	CHECK(trusty_std(&L.cpu, 0x3c000003, 0, 0, 0) == -11 && L.cpu.stopped != NULL && M.smcs == 1);
	fresh();
	M.forever = true;
	CHECK(trusty_std(&L.cpu, 0x3c000003, 0, 0, 0) == -11 && L.cpu.stopped != NULL && M.smcs == 200001);
	fresh();
	M.nop_intr = 3;
	CHECK(trusty_nop(&L.cpu, 0, 0, 0) == -15 && M.smcs == 4 && L.cpu.nops == 1 && M.violations == 0);
	fresh();
	M.nop_intr = 20000;
	CHECK(trusty_nop(&L.cpu, 0, 0, 0) == -14 && M.smcs == 10000);

	fresh();
	M.build = "ab\x01" "c\n";
	CHECK(trusty_build(&L.cpu, build, sizeof(build)) && !strcmp(build, "ab?c"));
	M.build = "0123456789";
	CHECK(trusty_build(&L.cpu, build, sizeof(build)) && !strcmp(build, "0123456"));
	M.build = "";
	CHECK(!trusty_build(&L.cpu, build, sizeof(build)) && L.cpu.stopped != NULL && build[0] == 0);
}

static void
test_identify(void)
{
	char build[64];

	fresh();
	CHECK(trusty_link_identify(&L, build, sizeof(build)) && !strcmp(build, "trusty model 1") && L.api == 5 &&
	    L.ffa.version == 0x10001 && L.ffa.id == 9 && M.violations == 0 && M.n_sh == 0 && !M.mapped);
	fresh(); M.ffa_version = 0x10000;
	CHECK(trusty_link_identify(&L, build, sizeof(build)) && L.ffa.version == 0x10000);
	fresh(); M.ffa_version = 0x10002;
	CHECK(trusty_link_identify(&L, build, sizeof(build)) && L.ffa.version == 0x10001);
	fresh(); M.ffa_version = 0x20000;
	CHECK(!trusty_link_identify(&L, build, sizeof(build)) && L.cpu.stopped);
	fresh(); M.ffa_version = 0xffffffff;
	CHECK(!trusty_link_identify(&L, build, sizeof(build)) && L.cpu.stopped);
	fresh(); M.api = 4;
	CHECK(!trusty_link_identify(&L, build, sizeof(build)) && L.cpu.stopped);
	fresh(); M.no_share = true;
	CHECK(!trusty_link_identify(&L, build, sizeof(build)) && L.cpu.stopped);
	fresh(); M.no_id = true;
	CHECK(!trusty_link_identify(&L, build, sizeof(build)) && L.cpu.stopped);
}

static void
test_describe(void)
{
	static uint8_t m[4096];
	uint64_t pa[300];
	struct trusty_ffa f = { 0x10000, 0x1234 };
	uint32_t n;

	pa[0] = 0x80004000; pa[1] = 0x80005000; pa[2] = 0x80006000; pa[3] = 0x90000000; pa[4] = 0x80007000; pa[5] = 0x80008000;
	n = trusty_ffa_describe(m, &f, pa, 6, 1);
	CHECK(n == 64 + 3 * 16 && g16(m) == 0x1234 && m[2] == 0x2f && m[3] == 0 && g32(m + 28) == 1 && g32(m + 24) == 0);
	CHECK(g16(m + 32) == 0x8000 && m[34] == 1 && g32(m + 36) == 48 && g32(m + 48) == 6 && g32(m + 52) == 3);
	CHECK(g64(m + 64) == 0x80004000 && g32(m + 72) == 3 && g64(m + 80) == 0x90000000 && g32(m + 88) == 1);
	CHECK(g64(m + 96) == 0x80007000 && g32(m + 104) == 2 && g32(m + 108) == 0);
	f.version = 0x10001;
	memset(m, 0xff, sizeof(m));
	n = trusty_ffa_describe(m, &f, pa, 3, 2);
	CHECK(n == 96 && g16(m) == 0x1234 && g16(m + 2) == 0x2f && g32(m + 24) == 16 && g32(m + 28) == 1 && g32(m + 32) == 48);
	CHECK(g16(m + 48) == 0x8000 && m[50] == 2 && g32(m + 52) == 64 && g32(m + 64) == 3 && g32(m + 68) == 1);
	CHECK(g64(m + 80) == 0x80004000 && g32(m + 88) == 3 && g32(m + 4) == 0 && g64(m + 8) == 0 && m[100] == 0);
	CHECK(trusty_ffa_describe(m, &f, pa, 0, 2) == 0);
	for (unsigned i = 0; i < 300; i++) {
		pa[i] = 0x80000000ULL + i * 0x2000;             /* no two are neighbours */
	}
	CHECK(trusty_ffa_describe(m, &f, pa, 251, 2) == 80 + 251 * 16);
	CHECK(trusty_ffa_describe(m, &f, pa, 252, 2) == 0);
	pa[1] = pa[0] - 4096;                                   /* a neighbour below is not a run */
	CHECK(trusty_ffa_describe(m, &f, pa, 2, 2) == 80 + 2 * 16);
}

static void
test_up(void)
{
	for (unsigned v = 0; v < 4; v++) {
		fresh();
		M.ffa_version = (v & 1) ? 0x10000 : 0x10001;
		M.page = L.mem.page = (v & 2) ? 4096 : 16384;
		M.script[0] = -3; M.script[1] = -13;
		M.n_script = 2;
		CHECK(up() && L.up && L.online && !L.cpu.stopped && M.violations == 0 && M.started && L.msg_max == 4096);
		CHECK(M.n_sh == 1 + 2 + 8 + 2 && L.vdev_notify == NOTIFY_DEV && L.vq[0].notify == NOTIFY_RX && L.vq[1].notify == NOTIFY_TX);
		CHECK(trusty_link_up(&L) && M.n_sh == 13);      /* once */
	}
	fresh(); M.premapped = true;
	CHECK(up() && M.unmaps == 1 && M.violations == 0);
	fresh(); M.map_refused = true;
	CHECK(!up() && L.cpu.stopped && M.unmaps == 0 && M.n_sh == 0);
	fresh(); M.no_ipc = true;
	CHECK(!up() && L.cpu.stopped && !M.started);
	fresh(); M.msg_max = 256;
	CHECK(!up() && L.cpu.stopped && !M.started);
	fresh(); M.msg_max = 32768;
	CHECK(!up() && L.cpu.stopped && !M.started);
	fresh(); M.config_len = 0; M.table_max = 8192;     /* a table without the device's settings */
	CHECK(up() && L.msg_max == 4096);
	fresh(); M.qnum[1] = 24;
	CHECK(!up() && L.cpu.stopped && !M.started);
	fresh(); M.qnum[0] = 4;
	CHECK(!up() && L.cpu.stopped && !M.started);
	fresh(); M.qnum[0] = 512;
	CHECK(!up() && L.cpu.stopped && !M.started);
	fresh(); M.qalign = 3000;
	CHECK(!up() && L.cpu.stopped && !M.started);
	fresh(); M.qnum[1] = 2; M.qalign = 64;
	CHECK(up() && M.violations == 0);
	fresh(); M.qalign = 4;                                  /* where the rounding is seen */
	CHECK(up() && M.violations == 0);
	fresh(); M.share_refused = true;
	CHECK(!up() && L.cpu.stopped && M.violations == 0 && M.n_sh == 0);
	fresh(); M.descr_ret = -2;
	CHECK(!up() && L.cpu.stopped);
	fresh(); M.descr_ret = 20000;
	CHECK(!up() && L.cpu.stopped);
	fresh(); M.start_ret = -2;
	CHECK(!up() && L.cpu.stopped && !L.up && M.now < 100);
	fresh(); M.never_online = true;
	CHECK(!up() && L.cpu.stopped && !L.up && M.now >= 3000 && M.now < 3010 && M.violations == 0);
	fresh(); L.mem.page = 6000;
	CHECK(!up() && L.cpu.stopped && M.n_allocs == 0);
	for (int n = 1; n <= 15; n++) {
		fresh(); M.fail_alloc = n;
		CHECK(!up() && L.cpu.stopped && !L.up && M.violations == 0);
	}
	fresh(); M.fail_alloc = 16;
	CHECK(up());
	for (int n = 1; n <= 54; n++) {
		fresh(); M.zero_pa = n;
		CHECK(!up() && L.cpu.stopped && !M.started && M.violations == 0);
	}
	fresh(); M.zero_pa = 55;
	CHECK(up());
}

static void
test_channels(void)
{
	struct trusty_chan *a, *b, *s;
	uint8_t msg[1100], got[1100];
	char long_name[300];
	uint32_t len = 0;
	uint64_t t;

	fresh();
	CHECK(trusty_link_open(&L, "com.model.echo") == NULL && M.smcs == 0);  /* not up */
	CHECK(up());
	memset(long_name, 'a', sizeof(long_name) - 1);
	long_name[sizeof(long_name) - 1] = 0;
	CHECK(trusty_link_open(&L, long_name) == NULL && trusty_link_open(&L, "") == NULL && L.chans == 0);
	long_name[256] = 0;                                     /* no room for its end */
	CHECK(trusty_link_open(&L, long_name) == NULL && L.chans == 0 && M.violations == 0);
	a = trusty_link_open(&L, "com.model.echo");
	NEED(a);
	CHECK(a->open && a->local == 1024 && a->remote == REMOTE0 && a->max_msg == 1000 && M.violations == 0);
	t = M.now;
	CHECK(trusty_link_open(&L, "com.model.refuses") == NULL && L.chan[1].answered && !L.chan[1].open && M.now - t < 50);
	CHECK(trusty_link_open(&L, "com.model.silent") == NULL && M.now - t >= 5000 && M.now - t < 5060 && !L.cpu.stopped);
	b = trusty_link_open(&L, "com.model.echo");
	NEED(b);
	CHECK(b->local == 1027 && b->remote == REMOTE0 + 1 && M.violations == 0);
	CHECK(trusty_link_open(&L, "com.model.echo") == NULL && L.chans == 4);

	/* each channel its own answers, and more round trips than a queue is long */
	for (unsigned i = 0; i < 100; i++) {
		struct trusty_chan *ch = (i & 1) ? a : b;

		msg[0] = (uint8_t)i; msg[1] = 7; msg[2] = (uint8_t)(i >> 3);
		CHECK(trusty_link_send(&L, ch, msg, 3) && trusty_link_recv(&L, ch, got, sizeof(got), &len, 100));
		CHECK(len == 3 && got[0] == (uint8_t)(i + 1) && got[1] == 8 && got[2] == (uint8_t)((i >> 3) + 1));
	}
	CHECK(M.violations == 0 && L.dropped == 0 && L.kick_errors == 0 && !a->full && !b->full && L.vq[1].avail_idx > 100);
	msg[0] = 1;
	CHECK(trusty_link_send(&L, a, msg, 1) && trusty_link_send(&L, b, msg, 2));
	CHECK(trusty_link_recv(&L, b, got, sizeof(got), &len, 100) && len == 2 && trusty_link_recv(&L, a, got, sizeof(got), &len, 100) && len == 1);
	/* the longest message there and back, and one too long */
	memset(msg, 0x10, sizeof(msg));
	CHECK(trusty_link_send(&L, a, msg, 1000) && trusty_link_recv(&L, a, got, sizeof(got), &len, 100) && len == 1000 && got[999] == 0x11);
	CHECK(!trusty_link_send(&L, a, msg, 1001) && !L.cpu.stopped);
	/* nothing to receive: the time asked for and no more */
	t = M.now;
	CHECK(!trusty_link_recv(&L, a, got, sizeof(got), &len, 40) && M.now - t >= 40 && M.now - t < 46 && !L.cpu.stopped);
	/* a message that does not fit the caller is kept */
	CHECK(trusty_link_send(&L, a, msg, 8) && !trusty_link_recv(&L, a, got, 4, &len, 20) && a->full);
	CHECK(trusty_link_recv(&L, a, got, 8, &len, 20) && len == 8 && !a->full);
	/* a second answer nobody took is lost, and counted */
	msg[0] = 0xee;
	CHECK(trusty_link_send(&L, a, msg, 2) && trusty_link_recv(&L, a, got, sizeof(got), &len, 20) && a->lost == 1 && got[0] == 0xef);
	CHECK(!trusty_link_recv(&L, a, got, sizeof(got), &len, 10));
	/* what does not belong to a channel is dropped */
	model_say(REMOTE0 + 1, 1024, msg, 4);                   /* another service's address */
	model_say(REMOTE0, 1025, msg, 4);                       /* a channel that was refused */
	model_say(REMOTE0, 2000, msg, 4);
	CHECK(!trusty_link_recv(&L, a, got, sizeof(got), &len, 10) && L.dropped == 3);
	model_say(REMOTE0, 1024, msg, 4);
	M.out[M.n_out - 1].rawlen = 30;                         /* its lengths disagree */
	CHECK(!trusty_link_recv(&L, a, got, sizeof(got), &len, 10) && L.dropped == 4 && !L.cpu.stopped);
	{
		uint32_t late[5] = { 1024, 0, 500, 16, 1 };

		model_ctrl(4, late, 5);                         /* an answer to a channel already answered */
		CHECK(!trusty_link_recv(&L, a, got, sizeof(got), &len, 10) && a->remote == REMOTE0 && L.dropped == 5);
	}
	/* the short service: its limit is kept to */
	fresh();
	CHECK(up());
	s = trusty_link_open(&L, "com.model.short");
	NEED(s);
	CHECK(s->max_msg == 64);
	CHECK(trusty_link_send(&L, s, msg, 64) && !trusty_link_send(&L, s, msg, 65));
	/* closed by Trusty */
	{
		uint32_t who[1] = { 1024 };

		CHECK(trusty_link_recv(&L, s, got, sizeof(got), &len, 10));
		model_ctrl(5, who, 1);
		CHECK(!trusty_link_recv(&L, s, got, sizeof(got), &len, 10) && !s->open && !trusty_link_send(&L, s, msg, 1));
		CHECK(!trusty_link_recv(&L, s, got, sizeof(got), &len, 10) && M.violations == 0);
		model_ctrl(2, NULL, 0);
		(void)trusty_nop(&L.cpu, 0, 0, 0);
		trusty_link_poll(&L);
		CHECK(!L.online);
	}
	/* a buffer this side never gave */
	fresh();
	CHECK(up());
	a = trusty_link_open(&L, "com.model.echo");
	NEED(a);
	model_say(REMOTE0, 1024, msg, 4);
	M.out[0].bad_id = true;
	CHECK(!trusty_link_recv(&L, a, got, sizeof(got), &len, 10) && L.cpu.stopped && !trusty_link_send(&L, a, msg, 1));
	/* a Trusty that stops taking messages */
	fresh();
	CHECK(up());
	a = trusty_link_open(&L, "com.model.echo");
	NEED(a);
	M.tx_deaf = true;
	CHECK(trusty_link_send(&L, a, msg, 1) && trusty_link_send(&L, a, msg, 1) && !L.cpu.stopped);
	CHECK(!trusty_link_send(&L, a, msg, 1) && L.cpu.stopped && M.violations == 0);
	/* one that is slow is waited for */
	fresh();
	CHECK(up());
	a = trusty_link_open(&L, "com.model.echo");
	NEED(a);
	M.tx_deaf = true;
	msg[0] = 1;
	CHECK(trusty_link_send(&L, a, msg, 1));
	msg[0] = 5;
	CHECK(trusty_link_send(&L, a, msg, 1));
	M.tx_deaf = false;
	msg[0] = 9;
	CHECK(trusty_link_send(&L, a, msg, 1) && !L.cpu.stopped && M.violations == 0);
	CHECK(trusty_link_recv(&L, a, got, sizeof(got), &len, 10) && got[0] == 2 && a->lost == 1);
	/* a device of short messages: the header counts */
	fresh(); M.msg_max = 512;
	CHECK(up());
	a = trusty_link_open(&L, "com.model.echo");
	NEED(a);
	CHECK(trusty_link_send(&L, a, msg, 496) && trusty_link_recv(&L, a, got, sizeof(got), &len, 10) && len == 496);
	CHECK(!trusty_link_send(&L, a, msg, 497) && !L.cpu.stopped && M.violations == 0);
}

int
main(void)
{
	test_calls();
	test_identify();
	test_describe();
	test_up();
	test_channels();
	fresh();
	printf("trusty-test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
