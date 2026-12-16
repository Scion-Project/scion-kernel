/*
 * Which microphones iOS has and which a capture takes (drivers/audio/hakios.mic_select.h, and its copy for the audio
 * server's plug-in), on a computer (tools/mic-select-test.sh): what the kernel takes as a selection and what it refuses,
 * the selection the plug-in makes of iOS's pick, the data sources iOS is shown, and that a kernel which says nothing
 * is one microphone on one channel. The script also builds this against deliberately broken copies of the header, each
 * of which must fail.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.cs47l93_mic.h"
#include "hakios.mic_select.h"

static int failures;

#define CHECK(cond, ...) do { \
	if (!(cond)) { \
	        failures++; \
	        printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	        printf(__VA_ARGS__); \
	        printf("\n"); \
	} \
} while (0)

#define MAIN    HAKIOS_MIC_MAIN
#define TOP     HAKIOS_MIC_TOP
#define HEADSET HAKIOS_MIC_HEADSET
#define NONE    HAKIOS_MIC_NONE
#define BIT(m)  HAKIOS_MIC_BIT(m)

/* a wired headset's microphone: it comes and goes with the plug, and the kernel and the plug-in follow */
static void
test_headset(void)
{
	struct hakios_mic_have h = { .mics = BIT(MAIN) | BIT(TOP), .channels = 1, .select = MAIN, .generation = 7 };
	const struct hakios_mic_have with = { .mics = BIT(MAIN) | BIT(TOP) | BIT(HEADSET), .channels = 1 };
	const struct hakios_mic_have without = { .mics = BIT(MAIN) | BIT(TOP), .channels = 1 };
	const struct hakios_mic_have one = { .mics = BIT(MAIN), .channels = 1 };

	/* no driver that tells a headset from headphones (every phone until cs47l93_hp=3): no jack on the input */
	CHECK(!hakios_mic_input_jack(&h) && !hakios_mic_input_jack(&one), "the input has a jack nobody watches");
	/* the driver's first word (none in): the input has a jack from now on, nothing else changes */
	CHECK(hakios_mic_have_headset(&h, false), "the driver's first word is not news");
	CHECK(hakios_mic_input_jack(&h) && h.mics == (BIT(MAIN) | BIT(TOP)) && h.generation == 7 && h.select == MAIN,
	    "the driver's first word changed more than the jack (mics %#x, generation %u, select %#x)", h.mics, h.generation, h.select);
	CHECK(!hakios_mic_have_headset(&h, false), "the same word again is news");
	/* a headset in */
	CHECK(hakios_mic_have_headset(&h, true) && hakios_mic_has(&h, HEADSET) && h.generation == 8 && h.select == MAIN,
	    "a headset plugged in: mics %#x, generation %u, select %#x", h.mics, h.generation, h.select);
	CHECK(!hakios_mic_have_headset(&h, true) && h.generation == 8, "the same headset again is news");
	CHECK(hakios_mic_select_ok(hakios_mic_select(HEADSET, NONE), &h), "the headset's microphone is refused while it is in");
	/* pulled while a capture takes it: the capture is the bottom microphone's again, and the headset's is refused */
	h.select = hakios_mic_select(HEADSET, NONE);
	CHECK(hakios_mic_have_headset(&h, false) && !hakios_mic_has(&h, HEADSET) && h.generation == 9 &&
	    h.select == hakios_mic_select_default(), "a headset pulled: mics %#x, generation %u, select %#x", h.mics, h.generation,
	    h.select);
	CHECK(!hakios_mic_select_ok(hakios_mic_select(HEADSET, NONE), &h), "the headset's microphone is taken after it has gone");
	CHECK(hakios_mic_input_jack(&h), "the input's jack went with the headset");
	/* pulled while a capture takes another microphone: that one stays */
	(void)hakios_mic_have_headset(&h, true);
	h.select = hakios_mic_select(TOP, NONE);
	CHECK(hakios_mic_have_headset(&h, false) && h.select == hakios_mic_select(TOP, NONE), "a headset pulled took the capture "
	    "off the top microphone (%#x)", h.select);
	/* with two channels both are the headset's (it has one microphone) */
	{
		const struct hakios_mic_have two = { .mics = BIT(MAIN) | BIT(HEADSET), .channels = 2 };

		CHECK(hakios_mic_select_for(HEADSET, &two) == hakios_mic_select(HEADSET, HEADSET) &&
		    hakios_mic_select_ok(hakios_mic_select(HEADSET, HEADSET), &two), "two channels of the headset's microphone are wrong");
	}

	/* iOS's pick in the plug-in: a headset that has just come is taken; one that has gone gives way to the bottom one */
	CHECK(hakios_mic_source_after(HAKIOS_MIC_SOURCE_MAIN, without.mics, &with) == HAKIOS_MIC_SOURCE_HEADSET &&
	    hakios_mic_source_after(HAKIOS_MIC_SOURCE_TOP, without.mics, &with) == HAKIOS_MIC_SOURCE_HEADSET,
	    "a headset just plugged in is not the microphone taken");
	CHECK(hakios_mic_source_after(HAKIOS_MIC_SOURCE_HEADSET, with.mics, &without) == HAKIOS_MIC_SOURCE_MAIN,
	    "a headset pulled leaves its microphone picked");
	CHECK(hakios_mic_source_after(HAKIOS_MIC_SOURCE_TOP, with.mics, &without) == HAKIOS_MIC_SOURCE_TOP &&
	    hakios_mic_source_after(HAKIOS_MIC_SOURCE_MAIN, with.mics, &without) == HAKIOS_MIC_SOURCE_MAIN,
	    "a headset pulled changed a pick that was not its microphone");
	/* (a pick iOS made with the headset in stays: only its coming changes it) */
	CHECK(hakios_mic_source_after(HAKIOS_MIC_SOURCE_MAIN, with.mics, &with) == HAKIOS_MIC_SOURCE_MAIN &&
	    hakios_mic_source_after(HAKIOS_MIC_SOURCE_HEADSET, with.mics, &with) == HAKIOS_MIC_SOURCE_HEADSET,
	    "a pick made with the headset in does not stay");
	CHECK(hakios_mic_source_after(HAKIOS_MIC_SOURCE_TOP, without.mics, &one) == HAKIOS_MIC_SOURCE_MAIN &&
	    hakios_mic_source_after(0x12345678, one.mics, &one) == HAKIOS_MIC_SOURCE_MAIN, "a pick of what is not there stays");
	CHECK(strcmp(hakios_mic_name(HEADSET), "Headset Microphone") == 0, "the headset's microphone has another name");
}

int
main(void)
{
	const struct hakios_mic_have one = { .mics = BIT(MAIN), .channels = 1 };
	const struct hakios_mic_have pick = { .mics = BIT(MAIN) | BIT(TOP), .channels = 1 };
	const struct hakios_mic_have pair = { .mics = BIT(MAIN) | BIT(TOP), .channels = 2 };
	const struct hakios_mic_have headset = { .mics = BIT(MAIN) | BIT(TOP) | BIT(HEADSET), .channels = 2 };
	uint32_t sources[8];

	/* the codec's driver is told a selection's microphones by number: the two headers number them alike */
	CHECK((unsigned)CS47L93_MIC_MAIN == HAKIOS_MIC_MAIN && (unsigned)CS47L93_MIC_TOP == HAKIOS_MIC_TOP &&
	    (unsigned)CS47L93_MIC_HEADSET == HAKIOS_MIC_HEADSET,
	    "the codec's microphones and the selection's are numbered differently");
	/* a selection's parts */
	CHECK(hakios_mic_select(MAIN, NONE) == 1 && hakios_mic_select(MAIN, TOP) == 0x0201, "a selection's word is wrong");
	CHECK(hakios_mic_select_mic(0x0201, 0) == MAIN && hakios_mic_select_mic(0x0201, 1) == TOP &&
	    hakios_mic_select_mic(0x0201, 2) == NONE, "a selection's microphones are wrong");
	CHECK(hakios_mic_select_channels(1) == 1 && hakios_mic_select_channels(0x0201) == 2, "a selection's channels are wrong");
	CHECK(hakios_mic_select_default() == 1, "the kernel does not start with the main microphone on one channel");

	/* what the kernel takes. One microphone, one channel (every phone until its switch is on): only that. */
	CHECK(hakios_mic_select_ok(hakios_mic_select(MAIN, NONE), &one), "the main microphone is refused");
	for (uint32_t s = 0; s <= 0xFFFF; s++) {
		CHECK(s == 1 || !hakios_mic_select_ok(s, &one), "with one microphone the kernel takes %#x", s);
	}
	CHECK(!hakios_mic_select_ok(0x10001, &one) && !hakios_mic_select_ok(0x80000001u, &pair), "bits above the word are taken");
	/* two to pick from, one channel */
	CHECK(hakios_mic_select_ok(hakios_mic_select(TOP, NONE), &pick) && hakios_mic_select_ok(hakios_mic_select(MAIN, NONE), &pick),
	    "a microphone there is, is refused");
	CHECK(!hakios_mic_select_ok(hakios_mic_select(MAIN, TOP), &pick), "two channels are taken where there is one");
	CHECK(!hakios_mic_select_ok(hakios_mic_select(HEADSET, NONE), &pick) && !hakios_mic_select_ok(hakios_mic_select(NONE, NONE), &pick)
	    && !hakios_mic_select_ok(hakios_mic_select(7, NONE), &pick) && !hakios_mic_select_ok(hakios_mic_select(NONE, TOP), &pick),
	    "a microphone there is not, is taken");
	/* two channels */
	CHECK(hakios_mic_select_ok(hakios_mic_select(MAIN, TOP), &pair) && hakios_mic_select_ok(hakios_mic_select(TOP, NONE), &pair) &&
	    hakios_mic_select_ok(hakios_mic_select(TOP, TOP), &pair), "a selection of two channels is refused");
	CHECK(!hakios_mic_select_ok(hakios_mic_select(MAIN, HEADSET), &pair) && !hakios_mic_select_ok(hakios_mic_select(MAIN, 9), &pair),
	    "a second channel's microphone that is not there is taken");

	/* what the plug-in asks for iOS's pick: always something the kernel takes, or nothing */
	CHECK(hakios_mic_select_for(MAIN, &one) == 1 && hakios_mic_select_for(TOP, &one) == 0 && hakios_mic_select_for(NONE, &one) == 0
	    && hakios_mic_select_for(99, &pair) == 0, "the selection for a pick with one microphone is wrong");
	CHECK(hakios_mic_select_for(MAIN, &pick) == hakios_mic_select(MAIN, NONE) && hakios_mic_select_for(TOP, &pick) ==
	    hakios_mic_select(TOP, NONE), "one channel: the pick is not the microphone recorded");
	CHECK(hakios_mic_select_for(MAIN, &pair) == hakios_mic_select(MAIN, TOP) && hakios_mic_select_for(TOP, &pair) ==
	    hakios_mic_select(MAIN, TOP), "two channels: not the bottom and the top microphone in that order");
	CHECK(hakios_mic_select_for(HEADSET, &headset) == hakios_mic_select(HEADSET, HEADSET) && hakios_mic_select_for(HEADSET, &pair)
	    == 0, "the headset's selection is wrong");
	for (unsigned mics = 0; mics < 16; mics++) {
		for (unsigned channels = 1; channels <= 2; channels++) {
			const struct hakios_mic_have h = { .mics = mics, .channels = channels };

			for (unsigned mic = 0; mic < 8; mic++) {
				uint32_t s = hakios_mic_select_for(mic, &h);

				CHECK(s == 0 || hakios_mic_select_ok(s, &h), "mics %#x, %u channels: the plug-in would ask %#x for %u, "
				    "which the kernel refuses", mics, channels, s, mic);
				CHECK((s != 0) == hakios_mic_has(&h, mic), "mics %#x: a selection for %u that %s", mics, mic,
				    s ? "is not there" : "is there is missing");
				/* (the capture's width is the device's: the plug-in's stream has h.channels, so must the selection) */
				CHECK(s == 0 || hakios_mic_select_channels(s) == channels, "mics %#x: %u channels asked where the stream has %u",
				    mics, hakios_mic_select_channels(s), channels);
			}
		}
	}

	/* what iOS is shown */
	CHECK(hakios_mic_sources(&one, sources, 8) == 1 && sources[0] == 0x696d6963, "one microphone is not the one source 'imic'");
	CHECK(hakios_mic_sources(&pair, sources, 8) == 2 && sources[0] == 0x696d6963 && sources[1] == 0x736d6963,
	    "two microphones are not 'imic' and 'smic'");
	CHECK(hakios_mic_sources(&headset, sources, 8) == 3 && sources[2] == 0x656d6963, "the headset's is not 'emic'");
	CHECK(hakios_mic_sources(&headset, sources, 2) == 2, "more sources are written than there is room for");
	for (unsigned mic = 0; mic < 8; mic++) {
		CHECK(hakios_mic_of_source(hakios_mic_source(mic)) == (mic < HAKIOS_MIC_COUNT ? mic : NONE), "microphone %u's source "
		    "does not lead back to it", mic);
	}
	CHECK(hakios_mic_of_source(0) == NONE && hakios_mic_of_source(0x626d6963) == NONE, "a source nobody has is a microphone");
	CHECK(strcmp(hakios_mic_name(MAIN), "Bottom") == 0 && strcmp(hakios_mic_name(TOP), "Top") == 0 &&
	    hakios_mic_name(NONE)[0] == 0 && hakios_mic_name(77)[0] == 0, "a microphone's name is wrong");
	test_headset();

	if (failures != 0) {
		printf("mic_select_test: %d FAILED\n", failures);
		return 1;
	}
	printf("mic_select_test: the selections the kernel takes, the plug-in's asks and iOS's sources hold\n");
	return 0;
}
