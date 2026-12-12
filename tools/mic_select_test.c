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

int
main(void)
{
	const struct hakios_mic_have one = { .mics = BIT(MAIN), .channels = 1 };
	const struct hakios_mic_have pick = { .mics = BIT(MAIN) | BIT(TOP), .channels = 1 };
	const struct hakios_mic_have pair = { .mics = BIT(MAIN) | BIT(TOP), .channels = 2 };
	const struct hakios_mic_have headset = { .mics = BIT(MAIN) | BIT(TOP) | BIT(HEADSET), .channels = 2 };
	uint32_t sources[8];

	/* the codec's driver is told a selection's microphones by number: the two headers number them alike */
	CHECK((unsigned)CS47L93_MIC_MAIN == HAKIOS_MIC_MAIN && (unsigned)CS47L93_MIC_TOP == HAKIOS_MIC_TOP,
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

	if (failures != 0) {
		printf("mic_select_test: %d FAILED\n", failures);
		return 1;
	}
	printf("mic_select_test: the selections the kernel takes, the plug-in's asks and iOS's sources hold\n");
	return 0;
}
