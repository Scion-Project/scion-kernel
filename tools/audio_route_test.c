/*
 * The headphone route on a computer (tools/audio-route-test.sh):
 *   the CS47L93's jack (drivers/audio/codec/hakios.cs47l93_jack.h): the value phones have logged reads as nothing
 *   plugged in, a change is taken after three equal reads and not before, bounces are ignored, the volume's cap holds;
 *   HakiosAudio.driver's decisions (userland/src/hakios_audio_route.h): which device shows a jack in which scope, and
 *   whose samples the kernel is given, over a made-up session of plugging in, playing and pulling out.
 */
#include <stdio.h>
#include <stdlib.h>
#include "hakios.cs47l93_jack.h"
#include "hakios_audio_route.h"

static int failures;

#define CHECK(cond, ...) do { \
	if (!(cond)) { \
	        failures++; \
	        printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	        printf(__VA_ARGS__); \
	        printf("\n"); \
	} \
} while (0)

/* IRQ1_RAW_STATUS_7 as logged on phones with nothing plugged in ("cs47l93: 3: the jack: IRQ1_RAW_STATUS_7 021a") */
#define LOGGED_EMPTY    0x021a
/* the same with MICD_CLAMP_RISE clear: what a plugged-in jack reads (made up: no phone has logged one yet) */
#define PLUGGED         (LOGGED_EMPTY & ~CS47L93_CLAMP_RISE)

static void
jack_reads(void)
{
	struct cs47l93_jack j;
	unsigned changes = 0;

	CHECK(!cs47l93_jack_in(LOGGED_EMPTY), "021a is nothing plugged in");
	CHECK(cs47l93_jack_in(PLUGGED), "021a less MICD_CLAMP_RISE is something plugged in");
	CHECK(cs47l93_jack_in(0x0000) && !cs47l93_jack_in(0xffff), "only bit 4 counts");
	CHECK(cs47l93_jack_in(0xffef) && !cs47l93_jack_in(0x0010), "only bit 4 counts, the others any way");

	/* empty at the start, then plugged in: taken at the third read, not before */
	cs47l93_jack_start(&j, false);
	for (int i = 0; i < 10; i++) {
		CHECK(!cs47l93_jack_read(&j, LOGGED_EMPTY), "no change while empty (read %d)", i);
	}
	CHECK(!cs47l93_jack_read(&j, PLUGGED) && !j.state, "one read plugged in: not yet");
	CHECK(!cs47l93_jack_read(&j, PLUGGED) && !j.state, "two reads plugged in: not yet");
	CHECK(cs47l93_jack_read(&j, PLUGGED) && j.state, "three reads plugged in: taken");
	CHECK(!cs47l93_jack_read(&j, PLUGGED) && j.state, "and only once");

	/* a jack that bounces while it goes out: two out, one in, two out, then three out */
	{
		const uint16_t bounce[] = { LOGGED_EMPTY, LOGGED_EMPTY, PLUGGED, LOGGED_EMPTY, LOGGED_EMPTY, PLUGGED,
			                    LOGGED_EMPTY, LOGGED_EMPTY, LOGGED_EMPTY };
		int taken_at = -1;

		for (unsigned i = 0; i < sizeof(bounce) / sizeof(bounce[0]); i++) {
			if (cs47l93_jack_read(&j, bounce[i])) {
				changes++;
				taken_at = (int)i;
			}
		}
		CHECK(changes == 1 && taken_at == 8 && !j.state, "bounces ignored, out taken at the third equal read "
		    "(changes %u, at %d)", changes, taken_at);
	}

	/* started plugged in (step 3 saw it): nothing until it changes */
	cs47l93_jack_start(&j, true);
	CHECK(!cs47l93_jack_read(&j, PLUGGED) && !cs47l93_jack_read(&j, PLUGGED) && !cs47l93_jack_read(&j, PLUGGED),
	    "started plugged in, reads plugged in: no change");

	/* every pattern of eight reads from empty: a change only to what the last three reads said, and the state at the
	 * end what the last three said whenever they agree */
	for (unsigned p = 0; p < 256; p++) {
		cs47l93_jack_start(&j, false);
		for (unsigned i = 0; i < 8; i++) {
			bool c = cs47l93_jack_read(&j, (p >> i) & 1 ? PLUGGED : LOGGED_EMPTY);
			unsigned last3 = i >= 2 ? (p >> (i - 2)) & 7 : 8;

			CHECK(!c || (j.state ? last3 == 7 : last3 == 0), "pattern %02x: a change at read %u to %s without three "
			    "such reads", p, i, j.state ? "plugged in" : "empty");
		}
		if ((p & 0xe0) == 0xe0 || (p & 0xe0) == 0) {
			CHECK(j.state == ((p & 0xe0) == 0xe0), "pattern %02x: the last three reads agree, the state does not", p);
		}
	}
}

static void
volume(void)
{
	CHECK(cs47l93_hp_vol_ok(CS47L93_HP_VOL_DEFAULT), "the default is allowed");
	CHECK(cs47l93_hp_vol_ok(CS47L93_HP_VOL_MAX), "the cap itself is allowed");
	CHECK(!cs47l93_hp_vol_ok(CS47L93_HP_VOL_MAX + 1), "above the cap is refused");
	CHECK(!cs47l93_hp_vol_ok(CS47L93_HP_VOL_0DB), "0 dB is refused");
	CHECK(!cs47l93_hp_vol_ok(0xffffffffu), "a huge value is refused");
	CHECK(cs47l93_hp_vol_ok(0), "the quietest is allowed");
	CHECK(cs47l93_hp_vol_tenths_db(CS47L93_HP_VOL_DEFAULT) == -120, "the default is -12 dB (%d)",
	    cs47l93_hp_vol_tenths_db(CS47L93_HP_VOL_DEFAULT));
	CHECK(cs47l93_hp_vol_tenths_db(CS47L93_HP_VOL_MAX) == -60, "the cap is -6 dB (%d)",
	    cs47l93_hp_vol_tenths_db(CS47L93_HP_VOL_MAX));
	CHECK(CS47L93_HP_VOL_DEFAULT <= CS47L93_HP_VOL_MAX, "the default is under the cap");
}

static void
jack_property(void)
{
	const uint32_t scopes[] = { ROUTE_SCOPE_GLOBAL, ROUTE_SCOPE_INPUT, ROUTE_SCOPE_OUTPUT };

	for (unsigned i = 0; i < 3; i++) {
		CHECK(!route_has_jack(ROUTE_DEVICE_SPEAKER, true, scopes[i]), "the speaker never has a jack");
		CHECK(!route_has_jack(ROUTE_DEVICE_OTHER, true, scopes[i]), "Hawking and the actuator never have a jack");
		CHECK(!route_has_jack(ROUTE_DEVICE_CODEC, false, scopes[i]), "no jack where the kernel knows none");
	}
	CHECK(route_has_jack(ROUTE_DEVICE_CODEC, true, ROUTE_SCOPE_OUTPUT), "the codec's output has the jack");
	CHECK(route_has_jack(ROUTE_DEVICE_CODEC, true, ROUTE_SCOPE_GLOBAL), "the codec's global scope has the jack");
	CHECK(!route_has_jack(ROUTE_DEVICE_CODEC, true, ROUTE_SCOPE_INPUT), "never the input: no wired microphone port");
	CHECK(route_codec_has_output(true) && !route_codec_has_output(false), "the codec's output only with a jack");
	CHECK(route_changed(1, 2) && !route_changed(7, 7) && route_changed(0xffffffffu, 0), "a new generation is a change");
}

/*
 * A session, 10 ms I/O cycles: what each output wrote, what the kernel said, and where the frames went. The kernel's
 * answer moves first (the codec's driver), the plug-in's watch sees it up to 500 ms later, iOS moves its playing to
 * the other port some time after that.
 */
struct cycle {
	bool headphones;                /* what the kernel answers now */
	bool watch_headphones;          /* what the plug-in's watch last saw */
	bool speaker_writes, codec_writes;
};

static void
session(void)
{
	struct cycle c[400];
	uint64_t ns = 1000000000ull, codec_last = 0;
	unsigned speaker_to_kernel_while_hp = 0, codec_to_kernel_without_hp = 0, gap = 0, longest_gap = 0, both_given = 0;

	for (unsigned i = 0; i < 400; i++) {
		/* 0-99 speaker; plugged in at 100 (the kernel's answer); watch sees it at 140; iOS to the headphones at 160,
		 * the speaker's output still writing until 170; pulled out at 300; watch at 345; iOS to the speaker at 360 */
		c[i].headphones = i >= 100 && i < 300;
		c[i].watch_headphones = i >= 140 && i < 345;
		c[i].codec_writes = i >= 160 && i < 360;
		c[i].speaker_writes = i < 170 || i >= 360;
	}
	for (unsigned i = 0; i < 400; i++, ns += 10000000ull) {
		bool given = false, speaker_given = false, codec_given = false;

		if (c[i].codec_writes) {
			codec_last = ns;
			codec_given = route_take_codec(c[i].headphones);
			codec_to_kernel_without_hp += codec_given && !c[i].headphones;
		}
		if (c[i].speaker_writes) {
			speaker_given = route_take_speaker(c[i].watch_headphones, route_codec_output_recent(ns, codec_last));
			speaker_to_kernel_while_hp += speaker_given && c[i].codec_writes && c[i].watch_headphones;
		}
		given = speaker_given || codec_given;
		both_given += speaker_given && codec_given;
		gap = given ? 0 : gap + 1;
		longest_gap = gap > longest_gap ? gap : longest_gap;
	}
	CHECK(codec_to_kernel_without_hp == 0, "the headphones' samples never go to the kernel while the speakers have "
	    "the sound (%u cycles)", codec_to_kernel_without_hp);
	CHECK(speaker_to_kernel_while_hp == 0, "the speaker's samples are not mixed in while iOS plays to the headphones "
	    "(%u cycles)", speaker_to_kernel_while_hp);
	CHECK(both_given == 0, "never both outputs' samples in one cycle (%u)", both_given);
	/* the one gap: pulled out (300) to iOS playing to the speaker again (360): what it plays to the headphones' port then
	 * is dropped, not played out of the speakers */
	CHECK(longest_gap == 60, "the only silence is between pulling out and iOS moving to the speaker (%u cycles)",
	    longest_gap);

	/* the codec's output written once, long ago: the speaker's output plays */
	CHECK(route_take_speaker(true, route_codec_output_recent(5000000000ull, 1000000000ull)), "an old codec write "
	    "does not silence the speaker");
	CHECK(!route_codec_output_recent(1000, 0), "never written: not recent");
	CHECK(!route_codec_output_recent(1000, 2000), "a clock going backwards is not recent");
	CHECK(route_take_speaker(false, true), "the speakers have the sound: the speaker's output plays");
	CHECK(route_take_speaker(true, false), "the headphones, no headphones port: the speaker's output plays (as today)");
}

int
main(void)
{
	jack_reads();
	volume();
	jack_property();
	session();
	if (failures != 0) {
		printf("%d failure(s)\n", failures);
		return 1;
	}
	printf("the headphone route: the jack, the cap, the jack property and whose samples the kernel gets, all as meant\n");
	return 0;
}
