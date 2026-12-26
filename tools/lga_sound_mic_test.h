// SPDX-License-Identifier: MIT-0
/*
 * The microphones' scenarios of tools/lga_sound_test.c, which includes this file once, after its own helpers: they use its
 * CHECK, its made-up phone and its clock.
 */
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
