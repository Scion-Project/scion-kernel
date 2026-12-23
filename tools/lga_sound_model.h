// SPDX-License-Identifier: MIT-0
/*
 * A made-up Pixel 10 around its sound driver, for tools/lga_sound_test.c: the always-on core's four sound services with a
 * firmware that obeys, refuses, is late, is silent or crashes; the two amplifiers behind their SPI bus and reset; iOS that writes
 * and listens; and what is heard at the speakers. The driver's files run as they stand, its threads one at a time, on a clock that
 * only moves when all of them wait: a second of the phone's takes no time and every run is the same.
 *
 * What the firmware expects was written down from the layouts in docs/pixel10-audio.md, not from the driver's header. It
 * forgives nothing: a command that is wrong, or comes before the one it needs, is counted in M.bad. It cannot show that the
 * real firmware is like this one.
 */
#ifndef LGA_SOUND_MODEL_H
#define LGA_SOUND_MODEL_H

#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lga_sound_kernel.h"
#include "hakios.dw_ssi.h"
#include "hakios.lga_aoc.h"
#include "hakios.lga_gpio.h"
#include "hakios.mic_select.h"
#include <sys/hakios.audio.h>

#define MS              1000000ull
#define RING_ROOM       65536u

struct lga_aoc_port { struct lga_aoc_client client; bool on; };

struct chip { uint32_t regs[0x10020 / 4]; bool was_locked; };

static struct {
	uint64_t now;                           /* ns */
	void (*tick)(void);                     /* the scenario's own, every millisecond */
	void (*meanwhile)(void);                /* and between a thread's last look and its wait */
	unsigned bad;
	const char *bad_what;
	bool is_phone;
	/* the services: 0 output control, 1 playback, 2 input control, 3 recording */
	struct lga_aoc_port port[4];
	bool there;                             /* the core runs */
	bool no_aoc;                            /* lga_aoc=5 is not given */
	unsigned unresponsive;
	/* the commands */
	unsigned said;
	uint64_t over_ms;                       /* when a thread said it is over */
	uint8_t last_counter[2];
	uint16_t refuse, silent, late, short_error, odd_id;     /* the number of the command treated so; 0: none */
	bool all_silent;
	struct { uint16_t id; uint8_t on; } log[2][256];        /* `on': 1 also where the command does not say */
	unsigned log_n[2];
	struct { uint8_t bytes[64]; uint32_t n; uint64_t at; } answers[2][8];
	unsigned answers_n[2];
	/* the output's side */
	bool format, sink, tied, volume, source;
	uint32_t play_size, play_waiting;
	uint8_t play[RING_ROOM];                /* a line, moved up as it is taken */
	bool stuck;
	uint64_t took;                          /* bytes */
	unsigned empty_now, empty_before_more;  /* milliseconds without samples; those that had samples after them */
	/* the input's */
	bool power[3], input, samples, in_format, in_buffer, in_level, in_which, in_filter;
	bool deaf;
	uint32_t heard_n;
	uint8_t listen[RING_ROOM];
	uint32_t listen_waiting;
	/* the amplifiers */
	struct chip chip[2];
	bool reset_high, spi_open, no_bus;
	bool reset_driven, reset_reads, reset_stuck, reset_lost;        /* stuck: something else holds the wire up; lost: the write is */
	unsigned spi, resets;
	uint32_t trip;                          /* an event raised once an output is open */
	bool no_lock[2];
	/* what the speakers did */
	unsigned opened;                        /* times an output opened */
	uint64_t open_ms;
	int most_volume;                        /* the loudest an open output was set to, eighths of a dB */
	int32_t most_sample;
	int16_t heard[48000 * 8];               /* the left speaker's samples while its output was open */
	uint32_t heard_frames;
	/* iOS */
	hakios_audio_sink_t sink_fn;
	unsigned sinks, no_sinks;
	bool audio_made, volume_set, muted;
	uint32_t below;
	bool input_made, wanted;
	uint32_t have_mics, have_channels, select;
	unsigned begins;
	int16_t recorded[48000 * 4];
	uint32_t recorded_n;
	/* the guard */
	unsigned guard_calls;
	bool guard_hpf, guard_careful;
} M;

static void
bad(const char *what)
{
	if (M.bad++ == 0) {
		M.bad_what = what;
	}
}

/* ---- the kernel ---- */
static char said[1 << 18];
static size_t said_n;
static bool aloud;
int
say(const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(said + said_n, sizeof(said) - said_n, fmt, ap);
	va_end(ap);
	if (aloud) {
		printf("%7llu %s", (unsigned long long)(M.now / MS), said + said_n);
	}
	said_n += (size_t)n < sizeof(said) - said_n ? (size_t)n : 0;
	M.said++;
	M.over_ms = strstr(fmt, "is over") != NULL ? M.now / MS : M.over_ms;
	return n;
}
static bool told(const char *text) { return strstr(said, text) != NULL; }

static struct { const char *name; uint32_t value; } args[16];
static unsigned nargs;
static void arg(const char *name, uint32_t value) { args[nargs].name = name; args[nargs++].value = value; }
bool
PE_parse_boot_argn(const char *name, void *value, __unused int size)
{
	for (unsigned i = 0; i < nargs; i++) {
		if (strcmp(args[i].name, name) == 0) {
			*(uint32_t *)value = args[i].value;
			return true;
		}
	}
	return false;
}
bool lga_board_is_phone(void) { return M.is_phone; }
static void (*at_boot[4])(void);
static unsigned at_boot_n;
void test_at_boot(void (*f)(void)) { at_boot[at_boot_n++] = f; }

/*
 * The kernel's calls and threads: each a thread of this machine, but only the one whose turn it is runs, until it waits.
 * The test's own thread is the clock.
 */
static struct runs {
	void (*thread)(void *, wait_result_t);
	void (*call)(thread_call_param_t, thread_call_param_t);
	uint64_t wake;
	event_t event;                          /* what ends its wait early */
	unsigned turns;
	bool over;
} runs_[8];
static unsigned runs_n;
static int turn = -1;                           /* -1: the clock's */
static pthread_mutex_t turn_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t turn_bell = PTHREAD_COND_INITIALIZER;
static __thread int me = -1;

static void
give_turn(int to, bool wait)
{
	pthread_mutex_lock(&turn_lock);
	turn = to;
	pthread_cond_broadcast(&turn_bell);
	while (wait && turn != me) {
		pthread_cond_wait(&turn_bell, &turn_lock);
	}
	pthread_mutex_unlock(&turn_lock);
}
static void *
runs_one(void *a)
{
	me = (int)((struct runs *)a - runs_);
	pthread_mutex_lock(&turn_lock);
	while (turn != me) {
		pthread_cond_wait(&turn_bell, &turn_lock);
	}
	pthread_mutex_unlock(&turn_lock);
	if (runs_[me].call != NULL) {
		runs_[me].call(NULL, NULL);
	} else {
		runs_[me].thread(NULL, 0);
	}
	runs_[me].over = true;
	give_turn(-1, false);
	return NULL;
}
static void
runs_add(struct runs r)
{
	pthread_t t;

	runs_[runs_n] = r;
	pthread_create(&t, NULL, runs_one, &runs_[runs_n++]);
	pthread_detach(t);
}
kern_return_t
kernel_thread_start(void (*run)(void *, wait_result_t), __unused void *a, thread_t *t)
{
	*t = NULL;
	runs_add((struct runs){ .thread = run, .wake = M.now });
	return KERN_SUCCESS;
}
void thread_call_enter_delayed(struct test_call *c, uint64_t deadline) { runs_add((struct runs){ .call = c->f, .wake = deadline }); }
uint64_t mach_absolute_time(void) { return M.now; }
void
delay_for_interval(uint32_t n, uint64_t unit)
{
	runs_[me].wake = M.now + n * unit;
	give_turn(-1, true);
}
void
assert_wait_timeout(event_t event, __unused int how, uint32_t n, uint64_t unit)
{
	if (M.meanwhile != NULL) {
		M.meanwhile();
	}
	runs_[me].event = event;
	runs_[me].wake = M.now + n * unit;
}
void
thread_wakeup(event_t event)
{
	for (unsigned i = 0; i < runs_n; i++) {
		if (runs_[i].event == event) {
			runs_[i].event = NULL;
			runs_[i].wake = M.now;
		}
	}
}
void
thread_block(__unused int continuation)
{
	give_turn(-1, true);
	runs_[me].event = NULL;
}
static void a_millisecond(void);
/* so many milliseconds of the phone's life */
static void
passes(uint32_t ms)
{
	for (; ms != 0; ms--) {
		M.now += MS;
		a_millisecond();
		for (unsigned i = 0; i < runs_n; i++) {
			if (!runs_[i].over && runs_[i].wake <= M.now) {
				runs_[i].turns++;
				give_turn((int)i, true);
			}
		}
	}
}

/* ---- the amplifiers ---- */
static bool clocked(void) { return M.there && M.source; }
static uint32_t *reg(unsigned which, uint32_t r) { return &M.chip[which].regs[r / 4]; }
static bool open_(unsigned i) { return M.reset_high && (*reg(i, 0x2014) & 1) && (*reg(i, 0x2018) & 1); }
static int
volume_of(unsigned i)
{
	int code = (int)(*reg(i, 0x6000) >> 3 & 0x7ff);

	return code >= 0x400 ? code - 0x800 : code;
}
static void
chips_reset(void)
{
	for (unsigned i = 0; i < 2; i++) {
		memset(&M.chip[i], 0, sizeof(M.chip[i]));
		*reg(i, 0) = 0x35a43;
		*reg(i, 0x2018) = 0x3721;       /* as loud and as open as a chip might come out of its reset, but off */
		*reg(i, 0x6000) = 0x8000;
		*reg(i, 0x6c04) = 0x233;
		*reg(i, 0x3808) = 0x4a;
	}
}
const char *
hakios_lga_spi_open(unsigned bus)
{
	M.spi_open = bus == 18 && !M.no_bus;
	return M.no_bus ? "lga_spi=3 is not on the command line" : NULL;
}
const char *
hakios_lga_spi_transfer_to(unsigned bus, unsigned select, __unused const struct dw_ssi_mode *mode, const uint8_t *tx, uint8_t *rx, size_t n)
{
	uint32_t r = (uint32_t)(tx[0] & 0x7f) << 24 | (uint32_t)tx[1] << 16 | (uint32_t)tx[2] << 8 | tx[3];
	uint32_t v = (uint32_t)tx[6] << 24 | (uint32_t)tx[7] << 16 | (uint32_t)tx[8] << 8 | tx[9];

	M.spi++;
	memset(rx, 0, n);
	if (!M.spi_open || bus != 18 || select > 1 || n != 10 || r >= 0x10020) {
		bad("a message the amplifiers' bus cannot carry");
		return "no";
	}
	if (!M.reset_high) {
		return NULL;                    /* nobody answers */
	}
	if (tx[0] & 0x80) {
		if (r == 0x10014 && (*reg(select, 0x2014) & 1) && clocked() && !M.no_lock[select]) {
			*reg(select, r) |= 1;
			M.chip[select].was_locked = true;
		}
		for (unsigned i = 0; i < 4; i++) {
			rx[6 + i] = (uint8_t)(*reg(select, r) >> (24 - 8 * i));
		}
		return NULL;
	}
	if (r == 0x10010 || r == 0x10014) {
		*reg(select, r) &= ~v;
		return NULL;
	}
	if (r == 0x2014 && *reg(select, r) == 1 && v == 0) {
		*reg(select, 0x10010) |= 1u << 16;
	}
	bool was = open_(select);
	*reg(select, r) = v;
	if (!was && open_(select)) {
		M.opened++;
		if (!M.chip[0].was_locked || !M.chip[1].was_locked) {
			bad("an output opened before both chips had locked");
		}
		if (volume_of(select) != -817) {
			bad("an output opened that was not muted");
		}
		*reg(select, 0x10010) |= M.trip;
	}
	return NULL;
}
const char *
hakios_lga_gpio_drive(enum lga_gpio_bank bank, uint32_t pad, bool high)
{
	if (bank != LGA_GPIO_LSION || pad != 6) {
		bad("another pad");
	}
	if (high && !M.reset_high) {
		chips_reset();
		M.resets++;
	}
	M.reset_driven = !M.reset_lost;
	M.reset_high = high || M.reset_stuck || M.reset_lost;
	return NULL;
}
const char *
hakios_lga_gpio_input(enum lga_gpio_bank bank, uint32_t pad)
{
	M.reset_reads |= bank == LGA_GPIO_LSION && pad == 6;
	return NULL;
}
/* a pad that lets nothing in reads high here, so that nobody takes that for an answer */
const char *
hakios_lga_gpio_read(enum lga_gpio_bank bank, uint32_t pad, struct lga_pad_state *s)
{
	bool reset = bank == LGA_GPIO_LSION && pad == 6;

	*s = (struct lga_pad_state){ .driven = reset && M.reset_driven, .out_level = reset && M.reset_driven && M.reset_high && !M.reset_stuck,
		.level = !reset || !M.reset_reads || M.reset_high };
	return NULL;
}
const char *hakios_lga_gpio_function(__unused enum lga_gpio_bank b, __unused uint32_t pad, __unused uint32_t f) { return NULL; }

/* ---- the firmware ---- */
static void
want(const uint8_t *m, uint32_t n, const uint8_t *right, uint32_t n_right, const char *what)
{
	if (n != n_right + 8 || memcmp(m + 8, right, n_right) != 0) {
		bad(what);
	}
}
#define WANT(what, ...) want(m, n, (const uint8_t[]){ __VA_ARGS__ }, sizeof((const uint8_t[]){ __VA_ARGS__ }), what)

static void
output_command(uint16_t id, const uint8_t *m, uint32_t n)
{
	switch (id) {
	case 233:
		WANT("the question", 0);
		break;
	case 206:
		WANT("the format", 0, 0, 0, 0, 0x80, 0xbb, 0, 0, 0, 0, 0, 0, 2, 1, 5, 1, 0, 1, 1, 0);
		M.format = true;
		break;
	case 298:
		WANT("the buffer", 1, 0, 0x1e, 0, 0, 0x80, 0x07, 0, 0, 0);
		break;
	case 270:
		WANT("the sink", 0, m[9] == 1, 0);
		if (m[9] == 0 && (M.tied || M.source)) { bad("the port idle under a playback"); }
		M.sink = m[9] == 1;
		break;
	case 271:
		WANT("the tie", 1, 0, m[10] == 1);
		if (m[10] == 1 && (!M.sink || !M.format)) { bad("tied to a port that sleeps, or without a format"); }
		if (m[10] == 0 && M.source) { bad("untied while the source is on"); }
		M.tied = m[10] == 1;
		break;
	case 209:
		WANT("the volume", 16, 0, 1, 0, 0, 0, 0xe8, 3, 0, 0);
		M.volume = true;
		break;
	case 201:
		WANT("the source", 1, m[9] == 1);
		if (m[9] == 1 && (!M.tied || !M.volume || M.play_waiting < 3840)) { bad("the source on before all is ready"); }
		if (m[9] == 1 && M.reset_high) { bad("the port started with amplifiers that are not in reset"); }
		if (m[9] == 0 && (open_(0) || open_(1) || M.reset_high)) { bad("the bit clock taken from amplifiers that are on"); }
		if (m[9] == 0 && M.play_waiting != 0 && !M.stuck) { bad("old samples left for the next playback"); }
		M.source = m[9] == 1;
		break;
	default:
		bad("an output command nobody knows");
	}
}
static void
input_command(uint16_t id, const uint8_t *m, uint32_t n)
{
	switch (id) {
	case 203:
	case 204:
		if (n != 9 || m[8] > 1) { bad("the power of a microphone that is not there"); break; }
		if (id == 204 && M.input) { bad("a microphone off under a recording"); }
		M.power[m[8]] = id == 203;
		break;
	case 252:
		WANT("the filter", 1);
		M.in_filter = true;
		break;
	case 233:
		if (m[8] == 136) {
			WANT("the level", 136, 30, 16, 0, 0, 0, 22, 0, 0, 0);
			M.in_level = true;
		} else {
			WANT("the order", 139, 0, 0, 0, 0, 0, 0, 1, 0xff, 0xff);
			M.in_which = true;
		}
		break;
	case 224:
		WANT("the recording's format", 2, 1, 5, 1, 0, 3, 10, 4, 0, 1, 0xff, 0xff, 5, 0);
		M.in_format = true;
		break;
	case 359:
		WANT("the recording's buffer", 8, 0, 0x1e, 0, 0, 0x80, 0x07, 0, 0);
		M.in_buffer = true;
		break;
	case 208:
		WANT("the input", 1);
		if (!M.power[0] || !M.power[1] || !M.in_filter || !M.in_level || !M.in_format || !M.in_buffer || !M.in_which) { bad("a recording before all is ready"); }
		M.input = true;
		break;
	case 293:
		if (n != 8 || !M.input) { bad("samples of nothing"); }
		if (M.listen_waiting != 0) { bad("old samples not thrown away"); }
		M.samples = true;
		break;
	case 209:
		if (n != 8) { bad("the stop"); }
		M.input = M.samples = false;
		break;
	default:
		bad("an input command nobody knows");
	}
}
static void
command(unsigned in, const uint8_t *m, uint32_t n)
{
	uint16_t id = (uint16_t)(m[4] | m[5] << 8), back = id;
	uint8_t a[64];

	if (n < 8 || m[0] != 0 || (uint32_t)(m[2] | m[3] << 8) != n || m[6] != 0 || m[7] != 0 || m[1] == 0 || m[1] == M.last_counter[in]) {
		bad("a command's header");
	}
	M.last_counter[in] = m[1];
	M.log[in][M.log_n[in] % 256].id = id;
	M.log[in][M.log_n[in]++ % 256].on = id == 270 || id == 201 ? m[9] : id == 271 ? m[10] : 1;
	if (M.answers_n[in] != 0 && M.answers[in][0].at <= M.now) {
		bad("an old answer left in the queue");
	}
	memcpy(a, m, n);
	if (M.refuse == id || M.short_error == id) {
		a[6] = 0xfb;
		a[7] = 0xff;
	} else if (in) {
		input_command(id, m, n);
	} else {
		output_command(id, m, n);
	}
	if (M.all_silent || M.silent == id) {
		return;
	}
	if (in && (id == 224 || id == 359)) {
		back = id == 224 ? 103 : 118;
	} else if (M.odd_id == id) {
		back = 77;
	}
	a[4] = (uint8_t)back;
	a[5] = (uint8_t)(back >> 8);
	unsigned k = M.answers_n[in]++;
	if (k >= 8) {
		bad("answers nobody reads");
		M.answers_n[in] = 8;
		return;
	}
	if (M.short_error == id) {
		n = 4;
		memcpy(a, (const uint8_t[]){ 0xf0, 0xff, 0xff, 0xff }, 4);
	}
	memcpy(M.answers[in][k].bytes, a, n);
	M.answers[in][k].n = n;
	M.answers[in][k].at = M.now + (M.late == id ? 1200 : 2) * MS;
	if (M.late == id) {
		M.late = 0;
	}
}

/* what every microphone hears: the bottom one an even triangle, the top one an odd one */
static int16_t mic_hears(unsigned mic, uint32_t frame) { return (int16_t)(1000 * (1 + (int)mic) + (int)(frame % 500) * 2 + (int)mic); }

static void
a_millisecond(void)
{
	if (M.tick != NULL) {
		M.tick();
	}
	if (open_(0) || open_(1)) {
		M.open_ms++;
		if (!clocked()) {
			*reg(0, 0x10014) |= 1u << 8;
			*reg(1, 0x10014) |= 1u << 8;
		}
		for (unsigned i = 0; i < 2; i++) {
			if (open_(i)) {
				M.most_volume = volume_of(i) > M.most_volume ? volume_of(i) : M.most_volume;
			}
		}
	}
	if (clocked() && !M.stuck) {
		uint32_t take = M.play_waiting < 192 ? M.play_waiting : 192;

		M.empty_now += take < 192;
		for (uint32_t i = 0; i < take / 4 && open_(0); i++) {
			int16_t s[2];

			memcpy(s, M.play + 4 * i, 4);
			for (unsigned c = 0; c < 2; c++) {
				M.most_sample = abs(s[c]) > M.most_sample ? abs(s[c]) : M.most_sample;
			}
			if (M.heard_frames < sizeof(M.heard) / 2) {
				M.heard[M.heard_frames++] = s[0];
			}
		}
		M.play_waiting -= take;
		memmove(M.play, M.play + take, M.play_waiting);
		M.took += take;
	}
	if (M.there && M.samples && !M.deaf && M.listen_waiting + 192 <= 7680) {
		for (unsigned i = 0; i < 48; i++, M.heard_n++) {
			int16_t s[2] = { mic_hears(0, M.heard_n), mic_hears(1, M.heard_n) };

			memcpy(M.listen + M.listen_waiting, s, 4);
			M.listen_waiting += 4;
		}
	}
}
static void
core(bool there)
{
	M.there = there;
	M.format = M.sink = M.tied = M.volume = M.source = false;
	M.input = M.samples = M.in_format = M.in_buffer = M.in_which = M.in_level = M.in_filter = false;
	memset(M.power, 0, sizeof(M.power));
	M.play_waiting = M.listen_waiting = 0;
	M.answers_n[0] = M.answers_n[1] = 0;
	for (unsigned i = 0; i < 4; i++) {
		if (M.port[i].client.service != NULL && M.port[i].on != there) {
			M.port[i].on = there;
			M.port[i].client.online(M.port[i].client.ctx, there);
		}
	}
}

/* ---- its driver ---- */
const char *
hakios_lga_aoc_open(const struct lga_aoc_client *client, struct lga_aoc_port **port)
{
	static const char *const names[4] = { "audio_output_control", "audio_playback1", "audio_input_control", "audio_capture0" };

	if (M.no_aoc) {
		return "lga_aoc=5 is not on the command line";
	}
	for (unsigned i = 0; i < 4; i++) {
		if (strcmp(client->service, names[i]) == 0) {
			M.port[i] = (struct lga_aoc_port){ *client, false };
			*port = &M.port[i];
			if (M.there) {
				M.port[i].on = true;
				client->online(client->ctx, true);
			}
			return NULL;
		}
	}
	bad("a service the phone does not have");
	return "no";
}
const char *
hakios_lga_aoc_send(struct lga_aoc_port *p, const void *bytes, uint32_t n, __unused uint32_t wait_ms)
{
	unsigned i = (unsigned)(p - M.port);

	if (!p->on) {
		return "the service is not there";
	}
	if (i == 1) {
		if (M.play_waiting + n > M.play_size) {
			return "no room";
		}
		if (n % 4 != 0) {
			bad("half a frame");
		}
		memcpy(M.play + M.play_waiting, bytes, n);
		M.play_waiting += n;
		M.empty_before_more += M.empty_now;
		M.empty_now = 0;
		return NULL;
	}
	command(i == 2, bytes, n);
	return NULL;
}
const char *
hakios_lga_aoc_receive(struct lga_aoc_port *p, void *out, uint32_t room, uint32_t *n, uint32_t wait_ms)
{
	unsigned i = (unsigned)(p - M.port), in = i == 2;

	*n = 0;
	for (uint64_t until = M.now + wait_ms * MS;; delay_for_interval(1, MS)) {
		if (!p->on) {
			return "the service is not there";
		}
		if (i == 3) {
			*n = M.listen_waiting < room ? M.listen_waiting : room;
			memcpy(out, M.listen, *n);
			M.listen_waiting -= *n;
			memmove(M.listen, M.listen + *n, M.listen_waiting);
			return NULL;
		}
		if (M.answers_n[in] != 0 && M.answers[in][0].at <= M.now) {
			*n = M.answers[in][0].n;
			memcpy(out, M.answers[in][0].bytes, *n);
			memmove(&M.answers[in][0], &M.answers[in][1], 7 * sizeof(M.answers[in][0]));
			M.answers_n[in]--;
			return NULL;
		}
		if (M.now >= until) {
			return NULL;
		}
	}
}
const char *
hakios_lga_aoc_level(struct lga_aoc_port *p, struct lga_aoc_level *l)
{
	unsigned i = (unsigned)(p - M.port);

	*l = (struct lga_aoc_level){ .message_max = 64 };
	if (!p->on) {
		return "the service is not there";
	}
	if (i == 1) {
		*l = (struct lga_aoc_level){ .ring = true, .to_size = M.play_size, .to_waiting = M.play_waiting };
	} else if (i == 3) {
		*l = (struct lga_aoc_level){ .ring = true, .from_size = 7680, .from_waiting = M.listen_waiting };
	}
	return NULL;
}
const char *
hakios_lga_aoc_discard(struct lga_aoc_port *p)
{
	unsigned i = (unsigned)(p - M.port);

	if (!p->on) {
		return "the service is not there";
	}
	if (i == 3) {
		M.listen_waiting = 0;
	} else {
		unsigned in = i == 2;

		while (M.answers_n[in] != 0 && M.answers[in][0].at <= M.now) {
			memmove(&M.answers[in][0], &M.answers[in][1], 7 * sizeof(M.answers[in][0]));
			M.answers_n[in]--;
		}
	}
	return NULL;
}
void
hakios_lga_aoc_unresponsive(__unused struct lga_aoc_port *p, __unused const char *why)
{
	M.unresponsive++;
	core(false);
}

/* ---- the guard: every sample that went through it is turned over, so that one that did not is known ---- */
void hakios_guard_configure(bool hpf, uint32_t gain) { M.guard_hpf = hpf && gain == 0; }
void hakios_guard_tone(uint32_t hz, uint32_t bass) { if (hz != 200 || bass != 0) { bad("the guard's tone"); } }
void hakios_guard_attenuation(uint32_t below) { M.guard_careful = below == 0; }
void hakios_guard_monitor(uint32_t below) { if (below != 0) { bad("the guard's monitor"); } }
void
hakios_guard_process(int16_t *frames, uint32_t count)
{
	M.guard_calls++;
	for (uint32_t i = 0; i < 2 * count; i++) {
		frames[i] = (int16_t)(frames[i] == INT16_MIN ? INT16_MAX : -frames[i]);
	}
}
void hakios_guard_take_report(struct hakios_guard_report *r) { memset(r, 0, sizeof(*r)); r->least_gain = 1ull << 30; }
int hakios_guard_decibels(__unused uint64_t ratio) { return 0; }

/* ---- /dev/hakios-audio and /dev/hakios-mic ---- */
void hakios_audio_init(void) { M.audio_made = true; }
void
hakios_audio_set_sink(__unused const char *name, hakios_audio_sink_t s)
{
	M.sink_fn = s;
	(*(s != NULL ? &M.sinks : &M.no_sinks))++;
}
bool
hakios_audio_volume(uint32_t *below, bool *muted, uint32_t *generation)
{
	*below = M.below;
	*muted = M.muted;
	*generation = 1;
	return M.volume_set;
}
bool hakios_audio_input_create(__unused const char *source) { M.input_made = true; return true; }
bool hakios_audio_input_wanted(void) { return M.wanted; }
void hakios_audio_input_begin(void) { M.begins++; }
void
hakios_audio_input_put(const int16_t *samples, uint32_t count)
{
	for (uint32_t i = 0; i < count && M.recorded_n < sizeof(M.recorded) / 2; i++) {
		M.recorded[M.recorded_n++] = samples[i];
	}
}
void hakios_audio_input_have(uint32_t m, uint32_t c) { M.have_mics = m; M.have_channels = c; }
uint32_t hakios_audio_input_select(void) { return M.select; }

#endif /* LGA_SOUND_MODEL_H */
