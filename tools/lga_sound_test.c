// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's sound (drivers/audio/aoc) and its amplifiers' driver (drivers/audio/codec/cs35l43/hakios.lga_amp.c) on a
 * computer: the files as they stand, against the made-up phone of tools/lga_sound_model.h; run by tools/lga-sound-test.sh under
 * the sanitizers. Every scenario is a process of its own, for the driver starts once in a kernel's life.
 *
 * It shows what is sent, in which order, that everything is taken back whatever fails, that the amplifiers are never on without
 * a clock, before both are well, or louder than they may be, and that every sample went through the guard. It does not show that
 * Google's firmware takes these commands, nor how anything sounds.
 */
#include <sys/wait.h>
#include <unistd.h>
#include "lga_sound_model.h"

static unsigned checks, failed;
static const char *scenario;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("lga_sound_test: %s: FAILED (line %d): %s\n", scenario, __LINE__, what); } } while (0)

/* the phone as it is, with the core running once the driver has opened its services */
static void
phone(uint32_t step)
{
	M.is_phone = true;
	M.there = true;
	M.play_size = 15360;
	M.most_volume = -100000;
	M.select = HAKIOS_MIC_MAIN;
	chips_reset();
	M.reset_high = true;                    /* as a boot loader may leave it */
	if (step != 0) {
		arg("lga_sound", step);
	}
}
/* so many milliseconds, the first time from the start on */
static void
runs(uint32_t ms)
{
	static bool booted;

	for (unsigned i = 0; !booted && i < at_boot_n; i++) {
		at_boot[i]();
	}
	booted = true;
	passes(ms);
}
static bool quiet_now(void) { return !open_(0) && !open_(1) && !M.reset_high && !M.source && !M.tied && !M.sink; }
static unsigned
times(uint16_t id, uint8_t on)
{
	unsigned n = 0;

	for (unsigned i = 0; i < M.log_n[0] && i < 256; i++) {
		n += M.log[0][i].id == id && M.log[0][i].on == on;
	}
	return n;
}
static bool
ids(unsigned in, const uint16_t *right, unsigned n)
{
	if (n != M.log_n[in]) {
		return false;
	}
	for (unsigned i = 0; i < n; i++) {
		if (M.log[in][i].id != right[i]) {
			return false;
		}
	}
	return true;
}
#define IDS(...) ids(0, (const uint16_t[]){ __VA_ARGS__ }, sizeof((const uint16_t[]){ __VA_ARGS__ }) / 2)

#define MIC_IDS(...) ids(1, (const uint16_t[]){ __VA_ARGS__ }, sizeof((const uint16_t[]){ __VA_ARGS__ }) / 2)

static uint16_t which_id;

/* ---- the first steps ---- */
static void
no_argument(void)
{
	phone(0);
	runs(10000);
	CHECK(M.said == 0 && M.log_n[0] + M.log_n[1] == 0 && M.spi == 0 && !M.audio_made && runs_n == 0, "without lga_sound= nothing is touched or said");
}
static void
other_phone(void)
{
	phone(5);
	M.is_phone = false;
	runs(10000);
	CHECK(told("not a Pixel 10") && M.port[0].client.service == NULL && !M.audio_made, "nothing on another phone");
}
static void
no_such_step(void)
{
	phone(6);
	runs(10000);
	CHECK(told("no step 6") && M.port[0].client.service == NULL, "a step there is not");
}
static void
step_1(void)
{
	phone(1);
	arg("lga_sound_mic", 1);
	runs(10000);
	CHECK(told("audio_playback1: a ring, 15360 to the core") && told("step 1 is over\n"), "the services are said");
	CHECK(M.log_n[0] + M.log_n[1] == 0 && M.spi == 0 && M.resets == 0 && runs_n == 2, "and nothing is asked, of nobody");
}
static void
step_2(void)
{
	phone(2);
	runs(10000);
	CHECK(IDS(233) && M.spi == 0 && told("state is 0") && told("step 2 is over\n"), "one question, and that is all");
}
static void
no_core(void)
{
	phone(5);
	M.there = false;
	runs(200000);
	CHECK(told("does not offer the playback") && M.sinks == 0 && M.over_ms > 100000 && M.over_ms < 125000, "a core that never comes");
}
static void ring_first(void) { if (M.now == 3000 * MS) { M.port[1].on = true; M.port[1].client.online(M.port[1].client.ctx, true); } if (M.now == 6000 * MS) { core(true); } }
static void
one_after_the_other(void)
{
	phone(2);
	M.there = false;
	M.tick = ring_first;
	runs(5000);
	CHECK(M.over_ms == 0 && M.log_n[0] == 0, "one service is there and the other not yet: waited for");
	runs(3000);
	CHECK(IDS(233) && told("step 2 is over\n"), "both are");
}
static void
no_aoc_argument(void)
{
	phone(3);
	M.no_aoc = true;
	runs(10000);
	CHECK(told("step 3 is over: lga_aoc=5"), "without the core's driver");
}
static void
step_3(void)
{
	phone(3);
	runs(10000);
	CHECK(IDS(233, 206, 298, 270, 271, 209, 201, 201, 271, 270), "the order, and back");
	CHECK(M.spi == 0 && M.resets == 0, "the amplifiers are put in reset, and not a word to them");
	CHECK(quiet_now() && told("the core took 192000 bytes a second") && told("ran out of them 0 times") && told("in reset"), "the rate is said");
	CHECK(M.empty_before_more == 0 && M.took > 3000 * 192 && M.took < 3200 * 192, "the ring is never empty and everything is taken");
}
static void
no_reset(void)
{
	phone((uint32_t)which_id);
	M.no_bus = true;
	runs(10000);
	CHECK(IDS(233) && told("is over: lga_spi=3"), "amplifiers nobody can put in reset: the port does not run");
}
static void
reset_not_low(void)
{
	phone((uint32_t)which_id);
	M.reset_stuck = true;
	runs(10000);
	CHECK(IDS(233) && told("the amplifiers' reset does not go low"), "a reset that is asked for and does not come: the port does not run");
}
static void
reset_write_lost(void)
{
	phone((uint32_t)which_id);
	M.reset_lost = true;
	runs(10000);
	CHECK(IDS(233) && told("the amplifiers' reset does not go low"), "nor when the pad is not driven at all");
}
static void
no_reset_of_ours(void)
{
	phone(3);
	arg("lga_amp", 1);
	runs(10000);
	CHECK(IDS(233) && told("the amplifiers are its own"), "nor while lga_amp= has them");
}
static void
rate_is_measured(void)
{
	phone(3);
	M.stuck = true;
	runs(10000);
	CHECK(told("the always-on core takes no samples") && quiet_now(), "a core that takes nothing");
	CHECK(M.over_ms < 3500, "is noticed soon");
}
static void
step_4(void)
{
	phone(4);
	runs(10000);
	CHECK(M.opened == 2 && M.open_ms > 2800 && M.open_ms < 3200 && M.most_volume == -817, "both on, muted");
	CHECK(told("on, muted") && !told("with the tone") && quiet_now() && M.most_sample == 0, "and off again");
}
static void
tone(void)
{
	uint32_t first = 0, last = 0;
	int32_t step_most = 0;

	phone(4);
	arg("lga_sound_tone", 1);
	runs(10000);
	for (uint32_t i = 1; i < M.heard_frames; i++) {
		int32_t d = abs(M.heard[i] - M.heard[i - 1]);

		step_most = d > step_most ? d : step_most;
		first = first == 0 && M.heard[i] != 0 ? i : first;
		last = M.heard[i] != 0 ? i : last;
	}
	CHECK(M.most_volume == -192 && M.opened == 2, "the amplifiers at -24 dB");
	CHECK(M.most_sample == 3277, "the tone at -20 dB");
	CHECK(last - first > 47900 && last - first < 48000, "one second of it");
	CHECK(step_most <= 430, "without a step");
	CHECK(abs(M.heard[first + 100]) < 400 && abs(M.heard[last - 100]) < 400, "it comes and goes slowly");
	CHECK(M.heard[first + 1] < 0, "through the guard");
	CHECK(told("on, with the tone") && quiet_now(), "and off again");
}
static void
tone_not_at_3(void)
{
	phone(3);
	arg("lga_sound_tone", 1);
	runs(10000);
	CHECK(M.spi == 0 && M.most_sample == 0, "no tone before step 4");
}
static void
tone_only_with_1(void)
{
	phone(4);
	arg("lga_sound_tone", 2);
	runs(10000);
	CHECK(M.most_volume == -817 && M.most_sample == 0, "nor with another number");
}

/* ---- the playback's failures ---- */
static void
one_refused(void)
{
	bool optional = which_id == 298;

	phone(4);
	M.refuse = which_id;
	runs(20000);
	CHECK(told("refuses, -5"), "the refusal is said");
	CHECK(optional ? M.opened == 2 && told("on, muted") : M.opened == 0 && told("is over: the always-on core refuses"), "and heeded");
	CHECK(!open_(0) && !M.reset_high && (which_id == 201 || which_id == 271 || which_id == 270 || quiet_now()), "all is taken back");
	if (which_id == 201) {
		CHECK(times(201, 0) == 1 && times(271, 0) == 1 && times(270, 0) == 1, "also what was refused");
	}
	if (which_id == 206 || which_id == 270) {
		CHECK(times(271, 0) == 0 && times(271, 1) == 0, "what was not asked is not taken back");
	}
}
static void
one_unanswered(void)
{
	phone(4);
	M.silent = which_id;
	runs(20000);
	CHECK(told("no answer within 1000 ms") && (which_id == 298 ? M.opened == 2 : M.opened == 0), "nothing goes on without its answer");
	CHECK(quiet_now() && M.unresponsive == 0, "one command without an answer is no crash");
}
static void
short_error(void)
{
	phone(4);
	M.short_error = 270;
	runs(20000);
	CHECK(told("refuses, -16") && M.opened == 0, "four bytes are an error");
}
static void
late_answer(void)
{
	phone(4);
	M.late = 298;                           /* its answer comes while the next is waited for */
	runs(20000);
	CHECK(M.opened == 2 && told("on, muted") && quiet_now(), "an answer that comes late is nobody's");
}
static void
other_number_on_the_format(void)
{
	phone(4);
	M.odd_id = 206;
	runs(20000);
	CHECK(M.opened == 2 && told("on, muted"), "the entry point's answer may have another number");
}
static void
other_number_on_the_source(void)
{
	phone(4);
	M.odd_id = 201;
	runs(20000);
	CHECK(M.opened == 0 && quiet_now(), "the others' may not");
}
static void
small_ring(void)
{
	phone(4);
	M.play_size = 3000;
	runs(20000);
	CHECK(told("not a ring of two periods") && M.opened == 0 && IDS(233), "a ring that is too small");
}
static void
smaller_ring(void)
{
	phone(4);
	M.play_size = 5000;
	runs(20000);
	CHECK(M.opened == 2 && told("took 192000 bytes") && told("ran out of them 0 times"), "a small ring is filled as far as it goes");
}

/* ---- the amplifiers ---- */
static void
one_not_locked(void)
{
	phone(4);
	arg("lga_sound_tone", 1);
	M.no_lock[1] = true;
	runs(20000);
	CHECK(M.opened == 0 && told("right: no bit clock") && quiet_now(), "one amplifier without its clock: neither opens");
}
static void
trips(void)
{
	phone(4);
	arg("lga_sound_tone", 1);
	M.trip = 1u << 27;
	runs(20000);
	CHECK(told("found its output shorted") && M.most_volume == -817 && quiet_now(), "a protection that trips at once: no volume");
}
static void trip_at(void) { if (M.now == 4000 * MS) { *reg(1, 0x10010) |= 1u << 24; } }
static void
trips_later(void)
{
	phone(4);
	arg("lga_sound_tone", 1);
	M.tick = trip_at;
	runs(20000);
	CHECK(told("right: the amplifier warns that it is hot") && M.over_ms < 4400 && quiet_now(), "a protection that trips later");
}
static void lose_limits(void) { if (M.now == 4000 * MS) { *reg(0, 0x6c04) = 0x633; } }
static void
limits_lost(void)
{
	phone(4);
	M.tick = lose_limits;
	runs(20000);
	CHECK(told("no longer has its limits") && M.over_ms < 4400 && quiet_now(), "an amplifier that forgot its limits");
}
static void
amps_taken(void)
{
	phone(4);
	arg("lga_amp", 1);
	runs(20000);
	CHECK(told("the amplifiers are its own") && M.opened == 0, "lga_amp= has them");
	CHECK(IDS(233), "and the port does not run");
}

/* ---- iOS plays ---- */
static uint64_t from_ms, until_ms;
static uint32_t ios_at;
static int16_t loud = 20000;
static void
ios_plays(void)
{
	uint64_t ms = M.now / MS;
	int16_t f[512 * 2];

	if (M.sink_fn == NULL || ms < from_ms || ms >= until_ms || (ms * 48) / 512 == ((ms - 1) * 48) / 512) {
		return;
	}
	for (uint32_t i = 0; i < 512; i++, ios_at++) {
		f[2 * i] = (int16_t)(ios_at / 64 % 200 + 1 + loud);
		f[2 * i + 1] = 5;
	}
	(void)M.sink_fn(f, 512);
}
static void
serves(void)
{
	uint32_t zero = 0, wrong = 0;

	phone(5);
	M.tick = ios_plays;
	from_ms = 4000;
	until_ms = 8000;
	runs(3000);
	CHECK(M.audio_made && M.sinks == 1 && M.opened == 0 && IDS(233), "nothing plays until iOS does");
	runs(2000);
	CHECK(M.opened == 2 && open_(0) && open_(1), "iOS plays: the amplifiers are on");
	CHECK(M.most_volume == -192, "12 dB under their cap");
	CHECK((ios_at + 12800 - (uint32_t)(-20001 - M.heard[M.heard_frames - 1]) * 64) % 12800 < 5100, "what is heard is a tenth of a second old at most");
	runs(5500);
	CHECK(open_(0), "three seconds after the last sound they are still on");
	runs(1500);
	CHECK(quiet_now(), "and then not");
	for (uint32_t i = 9600; i < 9600 + 48000 * 3; i++) {
		int16_t s = M.heard[i];

		zero += s == 0;
		wrong += s != 0 && (s > -20001 || s < -20200);
	}
	CHECK(zero < 480 && wrong == 0, "what is heard is what iOS wrote, through the guard, without a gap");
	CHECK(M.guard_hpf && M.guard_careful, "the guard at its most careful");
	from_ms = M.now / MS + 100;
	until_ms = from_ms + 2000;
	runs(1500);
	CHECK(M.opened == 4 && open_(0), "and again");
	CHECK(M.no_sinks == 0 && M.bad == 0, "nothing failed");
}
static void
no_sound_no_amplifiers(void)
{
	phone(5);
	M.tick = ios_plays;
	loud = -100;                            /* and the samples are 1 to 200: some are over the threshold */
	until_ms = 0;
	runs(5000);
	CHECK(M.opened == 0 && IDS(233), "nothing written, nothing on");
}
static void
sleeps(void)
{
	unsigned turns;
	int16_t f[2] = { 9, 0 };

	phone(5);
	runs(4000);
	turns = runs_[1].turns;
	runs(10000);
	CHECK(runs_[1].turns - turns < 110, "ten looks a second while nothing plays, no more");
	while (runs_[1].wake - M.now < 40 * MS) {
		runs(1);
	}
	(void)M.sink_fn(f, 1);
	runs(4);
	CHECK(M.log_n[0] > 1, "and none waited for when iOS plays");
}
static bool written;
static void
sound_meanwhile(void)
{
	int16_t f[2] = { 9, 0 };

	if (!written && M.now >= 4000 * MS) {
		written = true;
		(void)M.sink_fn(f, 1);
	}
}
static void
sound_between_look_and_wait(void)
{
	phone(5);
	M.meanwhile = sound_meanwhile;
	for (unsigned ms = 0; !written && ms < 5000; ms++) {
		runs(1);
	}
	runs(4);
	CHECK(written && M.log_n[0] > 1, "a sound between the look and the wait is not slept over");
}
static void
weeks_of_silence(void)
{
	static const uint64_t days[] = { 20, 30, 50, 99 };

	phone(5);
	M.tick = ios_plays;
	from_ms = 4000;
	until_ms = 5000;
	runs(9000);
	CHECK(M.opened == 2 && quiet_now(), "played, and over");
	for (unsigned i = 0; i < 4; i++) {
		M.now = days[i] * 86400000 * MS + 5000 * MS;
		runs(500);
		CHECK(M.opened == 2, "however long ago the last sound is, the amplifiers stay off");
	}
}
static void
silence_written(void)
{
	int16_t z[960] = { 0 };

	phone(5);
	runs(3000);
	for (unsigned i = 0; i < 100; i++) {
		z[7] = 8;
		(void)M.sink_fn(z, 480);
		runs(10);
	}
	CHECK(M.opened == 0 && IDS(233), "silence written: the amplifiers stay off");
}
static void
volume_and_mute(void)
{
	int32_t most;

	phone(5);
	M.tick = ios_plays;
	until_ms = 100000;
	M.volume_set = true;
	M.below = 80;
	runs(4000);
	CHECK(open_(0) && M.most_sample > 6300 && M.most_sample < 6400, "iOS's volume, 10 dB down");
	M.muted = true;
	runs(300);
	CHECK(quiet_now() && told("muted: the amplifiers go off"), "muted: all off");
	runs(3000);
	CHECK(M.opened == 2, "and it stays so");
	M.muted = false;
	M.below = 160;
	most = M.most_sample;
	M.most_sample = 0;
	runs(1000);
	CHECK(M.opened == 4 && open_(0) && M.most_sample < 2100 && most > 6300, "and on again, as quiet as iOS says by now");
}
static void
below_argument(void)
{
	phone(5);
	M.tick = ios_plays;
	until_ms = 100000;
	arg("lga_sound_below", which_id);
	runs(3000);
	CHECK(M.most_volume == (which_id > 720 ? -816 : -96 - which_id), "never over the cap, whatever the argument says");
}
static void
refused_the_second_time(void)
{
	unsigned n;

	phone(5);
	M.tick = ios_plays;
	until_ms = 4000;
	runs(9000);
	CHECK(M.opened == 2 && quiet_now(), "played, and over");
	n = M.log_n[0];
	M.refuse = 206;
	from_ms = 9500;
	until_ms = 9530;
	runs(2000);
	CHECK(M.log_n[0] > n && M.log[0][M.log_n[0] - 1].id == 206, "then refused: nothing else is taken back again");
}
static void
backlog(void)
{
	static int16_t f[2 * 16384];

	phone(5);
	runs(3000);
	for (unsigned i = 0; i < 2 * 16384; i++) {
		f[i] = 20000;
	}
	(void)M.sink_fn(f, 16384);
	CHECK(M.sink_fn(f, 1) == 0, "a full ring takes nothing");
	runs(2000);
	uint32_t loud_n = 0;
	for (uint32_t i = 0; i < M.heard_frames; i++) {
		loud_n += M.heard[i] != 0;
	}
	CHECK(loud_n > 100 && loud_n <= 1920, "what waited is not played late");
}
static void crash_at_6(void) { ios_plays(); if (M.now == 6000 * MS) { core(false); } else if (M.now == 9000 * MS) { core(true); } }
static void
core_crashes(void)
{
	phone(5);
	M.tick = crash_at_6;
	until_ms = 100000;
	runs(5990);
	CHECK(open_(0), "it plays");
	runs(40);
	CHECK(!open_(0) && !M.reset_high && told("the always-on core is gone"), "the core is gone: the amplifiers go off at once");
	runs(2900);
	CHECK(M.opened == 2 && !M.reset_high, "and stay off");
	runs(1000);
	CHECK(M.opened == 4 && open_(0), "it is back, and so is the sound");
	CHECK(M.no_sinks == 0, "a crash does not count against the speakers");
}
static void trips_always(void) { ios_plays(); }
static void
gives_up(void)
{
	phone(5);
	M.tick = trips_always;
	M.trip = 1u << 26;
	until_ms = 100000;
	runs(10000);
	CHECK(M.opened == 3 * 1 && M.most_volume == -817, "three times, never aloud");
	CHECK(M.no_sinks == 1 && M.sink_fn == NULL && told("no more sound until the next start") && quiet_now(), "and then no more");
}
static void trip_every_2s(void) { ios_plays(); if (M.now / MS % 2000 == 0 && open_(0)) { *reg(0, 0x10010) |= 1u << 28; } }
static void
gives_up_later(void)
{
	phone(5);
	M.tick = trip_every_2s;
	until_ms = 100000;
	runs(20000);
	CHECK(M.opened == 6 && M.no_sinks == 1 && quiet_now(), "a protection that trips again and again");
}
static void all_silent_at_4(void) { ios_plays(); if (M.now == 4000 * MS) { M.all_silent = true; } }
static void
silent_core(void)
{
	phone(5);
	M.tick = all_silent_at_4;
	from_ms = 4100;
	until_ms = 100000;
	runs(20000);
	CHECK(M.unresponsive == 1 && M.opened == 0 && told("no answer within"), "a core that answers nothing any more is taken for crashed, once");
}

/* ---- the microphones ---- */
static void
mic_trial(void)
{
	phone(3);
	arg("lga_sound_mic", 1);
	runs(10000);
	CHECK(MIC_IDS(203, 203, 252, 233, 224, 359, 233, 208, 293, 209, 204, 204), "the order, and back");
	CHECK(!M.power[0] && !M.power[1] && !M.input && told("the bottom microphone: ") && told(": sound"), "heard, and off again");
	CHECK(M.heard_n > 95000 && M.heard_n < 97500 && M.recorded_n == 0 && !M.input_made, "two seconds, given to nobody");
}
static void
mic_not_wanted(void)
{
	phone(3);
	arg("lga_sound_mic", 2);
	runs(10000);
	CHECK(runs_n == 2 && M.log_n[1] == 0, "without bit 0 there are no microphones");
}
static void
one_mic_refused(void)
{
	phone(3);
	arg("lga_sound_mic", 1);
	M.refuse = which_id;
	runs(10000);
	CHECK(told("the microphones' part is over: the always-on core refuses"), "a refusal ends it");
	CHECK(!M.samples && !M.input && (which_id == 204 || (!M.power[0] && !M.power[1])), "with all of it off");
}
static void
deaf(void)
{
	phone(3);
	arg("lga_sound_mic", 1);
	M.deaf = true;
	runs(10000);
	CHECK(told("the recording gives no samples") && !M.power[0] && !M.input, "a recording that gives nothing");
}
static bool
recorded_is(unsigned channels, unsigned first, unsigned second)
{
	uint32_t at = 0;

	if (M.recorded_n < 48000 * channels) {
		return false;
	}
	while (at < 500 && mic_hears(first, at) != M.recorded[0]) {
		at++;
	}
	for (uint32_t i = 0; i < 48000; i++) {
		if (M.recorded[channels * i] != mic_hears(first, at + i) || (channels == 2 && M.recorded[2 * i + 1] != mic_hears(second, at + i))) {
			return false;
		}
	}
	return true;
}
static void
mic_serves(void)
{
	phone(5);
	arg("lga_sound_mic", which_id);
	runs(3000);
	CHECK(M.input_made && M.log_n[1] == 0, "nobody listens: the microphones have no power");
	CHECK(which_id == 1 ? M.have_mics == 0 : M.have_mics == 6 && M.have_channels == (which_id & 8 ? 2 : 1), "what iOS may pick");
	M.wanted = true;
	runs(1500);
	CHECK(M.power[0] && M.power[1] && M.begins == 1 && recorded_is(1, 0, 0), "the bottom one, as it is heard");
	if (which_id != 1) {
		M.recorded_n = 0;
		M.select = HAKIOS_MIC_TOP;
		runs(1500);
		CHECK(recorded_is(1, 1, 0), "the top one");
	}
	if (which_id & 8) {
		M.wanted = false;
		runs(200);
		M.recorded_n = 0;
		M.select = HAKIOS_MIC_MAIN | HAKIOS_MIC_TOP << 8;
		M.wanted = true;
		runs(1500);
		CHECK(recorded_is(2, 0, 1), "both, the bottom one first");
	}
	M.wanted = false;
	runs(200);
	CHECK(!M.power[0] && !M.power[1] && !M.input, "nobody listens any more: off");
}
static void
mic_refused_for_ios(void)
{
	phone(5);
	arg("lga_sound_mic", 1);
	M.wanted = true;
	M.refuse = 208;
	runs(10000);
	CHECK(M.log_n[1] == 11 && !M.power[0] && M.begins == 0, "refused: asked once, not again and again");
	M.refuse = 0;
	M.wanted = false;
	runs(200);
	M.wanted = true;
	runs(200);
	CHECK(M.begins == 1 && M.power[0], "but when iOS opens it again");
}
static void mic_crash(void) { if (M.now == 4000 * MS) { core(false); } else if (M.now == 6000 * MS) { core(true); } }
static void
mic_core_crashes(void)
{
	phone(5);
	arg("lga_sound_mic", 1);
	M.wanted = true;
	M.tick = mic_crash;
	runs(3900);
	CHECK(M.begins == 1 && M.recorded_n > 48000, "it is heard");
	runs(1500);
	CHECK(M.begins == 1 && told("the microphones: the service is not there"), "the core is gone");
	runs(2000);
	CHECK(M.begins == 2 && M.power[0], "it is back, and so is the recording");
}
static void
both_ways(void)
{
	phone(5);
	arg("lga_sound_mic", 1);
	M.wanted = true;
	M.tick = ios_plays;
	from_ms = 3000;
	until_ms = 100000;
	runs(6000);
	CHECK(open_(0) && M.power[0] && M.recorded_n > 48000 * 2 && M.empty_before_more == 0, "iOS plays and listens at once");
}

static bool
one(const char *name, void (*run)(void), uint16_t id)
{
	int status;
	pid_t child;

	fflush(stdout);
	if ((child = fork()) == 0) {
		scenario = name;
		which_id = id;
		run();
		CHECK(M.bad == 0, M.bad_what != NULL ? M.bad_what : "");
		if (failed != 0 && getenv("SOUND_LOG") != NULL) {
			fputs(said, stdout);
		}
		fflush(stdout);
		_exit(failed != 0);
	}
	waitpid(child, &status, 0);
	if (!WIFEXITED(status) || WEXITSTATUS(status) > 1) {
		printf("lga_sound_test: %s: ended badly (%x)\n", name, status);
	}
	return status == 0;
}

int
main(int argc, char **argv)
{
	static const uint16_t play_ids[] = { 206, 298, 270, 271, 209, 201 }, listen_ids[] = { 203, 252, 233, 224, 359, 208, 293 };
	static const uint16_t belows[] = { 0, 96, 200, 65535 }, mics[] = { 1, 3, 11 };
	static const struct { const char *name; void (*run)(void); } all[] = {
#define S(f) { #f, f }
		S(no_argument), S(other_phone), S(no_such_step), S(step_1), S(step_2), S(no_core), S(one_after_the_other), S(no_aoc_argument), S(step_3), S(no_reset_of_ours),
		S(rate_is_measured), S(step_4), S(tone), S(tone_not_at_3), S(tone_only_with_1), S(short_error), S(late_answer),
		S(other_number_on_the_format), S(other_number_on_the_source), S(small_ring), S(smaller_ring), S(one_not_locked), S(trips),
		S(trips_later), S(limits_lost), S(amps_taken), S(serves), S(no_sound_no_amplifiers), S(sleeps), S(sound_between_look_and_wait), S(weeks_of_silence),
		S(silence_written), S(volume_and_mute),
		S(backlog), S(refused_the_second_time), S(core_crashes), S(gives_up), S(gives_up_later), S(silent_core), S(mic_trial), S(mic_not_wanted), S(deaf),
		S(mic_refused_for_ios), S(mic_core_crashes), S(both_ways),
	};
	unsigned done = 0, wrong = 0;
#define ONE(n, f, id) do { if (argc < 2 || strcmp(argv[1], n) == 0) { done++; wrong += !one(n, f, id); if (wrong != 0 && getenv("SOUND_FIRST") != NULL) { return 1; } } } while (0)

	for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		ONE(all[i].name, all[i].run, 0);
	}
	for (unsigned i = 0; i < sizeof(play_ids) / 2; i++) {
		ONE("one_refused", one_refused, play_ids[i]);
		ONE("one_unanswered", one_unanswered, play_ids[i]);
	}
	for (unsigned i = 0; i < sizeof(listen_ids) / 2; i++) {
		ONE("one_mic_refused", one_mic_refused, listen_ids[i]);
	}
	for (uint16_t i = 3; i <= 5; i++) {
		ONE("no_reset", no_reset, i);
		ONE("reset_not_low", reset_not_low, i);
		ONE("reset_write_lost", reset_write_lost, i);
	}
	for (unsigned i = 0; i < sizeof(belows) / 2; i++) {
		ONE("below_argument", below_argument, belows[i]);
	}
	for (unsigned i = 0; i < sizeof(mics) / 2; i++) {
		ONE("mic_serves", mic_serves, mics[i]);
	}
	printf("lga_sound_test: %u scenarios, %u failed\n", done, wrong);
	return wrong != 0;
}
