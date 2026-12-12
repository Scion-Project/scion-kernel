/* SPDX-License-Identifier: MIT-0 */
/*
 * Which microphones a phone has for iOS, and which of them a capture takes: what /dev/hakios-mic's two ioctls carry
 * between the audio server's plug-in (userland/src/audio_plugin.c, which has a copy of this file as
 * userland/src/hakios_mic_select.h: tools/mic-select-test.sh holds the two together) and the kernel
 * (drivers/audio/hakios.audio.c keeps the selection; the driver that listens, hakios.exynos_abox.c on the Galaxy S9,
 * says what there is and follows it). No kernel header: tools/mic_select_test.c runs it on a computer.
 *
 * A phone that says nothing has one microphone and one channel, as before, and both ioctls change nothing. And a
 * kernel that has more gives one channel of the main microphone until the plug-in selects otherwise: a plug-in that
 * does not know of this reads what it always has.
 *
 * iOS knows a microphone as a data source of the codec's input, a four-letter word. Its virtual audio device makes
 * the built-in microphone port of 'imic', 'smic', 'fmic' and a few more, and the wired microphone port of 'emic'
 * (docs/ios27/AUDIO-ROUTES.md); the names below are the ones it shows.
 */
#ifndef HAKIOS_MIC_SELECT_H
#define HAKIOS_MIC_SELECT_H

#include <stdbool.h>
#include <stdint.h>

/* the microphones (the Galaxy S9's codec numbers them the same: hakios.cs47l93_mic.h) */
#define HAKIOS_MIC_NONE         0u
#define HAKIOS_MIC_MAIN         1u      /* the bottom one, by the charging port */
#define HAKIOS_MIC_TOP          2u      /* the second one, at the top edge */
#define HAKIOS_MIC_HEADSET      3u      /* a wired headset's */
#define HAKIOS_MIC_COUNT        4u
#define HAKIOS_MIC_BIT(m)       (1u << (m))

/*
 * What there is (HAKIOS_MIC_GET_HAVE). `mics': the microphones a capture may take now, a mask of HAKIOS_MIC_BIT(); a
 * headset's comes and goes, and `generation' counts the changes. `channels': 1 or 2, fixed from boot: the most a
 * selection may have. `select': the selection in force; a read of /dev/hakios-mic gives its channels, interleaved.
 * `comes': the microphones that may come and go (a mask; a headset's where its plug is told apart, else 0): what is
 * worth watching.
 */
struct hakios_mic_have {
	uint32_t mics;
	uint32_t channels;
	uint32_t select;
	uint32_t generation;
	uint32_t comes;
};

/* a selection (HAKIOS_MIC_SET_SELECT): bits 0-7 the first channel's microphone, bits 8-15 the second's (0: there is none) */
static inline uint32_t
hakios_mic_select(unsigned first, unsigned second)
{
	return (first & 0xFFu) | (second & 0xFFu) << 8;
}

static inline unsigned
hakios_mic_select_mic(uint32_t select, unsigned channel)
{
	return channel == 0 ? select & 0xFFu : channel == 1 ? select >> 8 & 0xFFu : HAKIOS_MIC_NONE;
}

static inline unsigned
hakios_mic_select_channels(uint32_t select)
{
	return hakios_mic_select_mic(select, 1) != HAKIOS_MIC_NONE ? 2 : 1;
}

static inline bool
hakios_mic_has(const struct hakios_mic_have *have, unsigned mic)
{
	return mic > HAKIOS_MIC_NONE && mic < HAKIOS_MIC_COUNT && (have->mics & HAKIOS_MIC_BIT(mic)) != 0;
}

/* a selection the kernel takes: no more channels than there may be, each with a microphone there is, nothing else in the word */
static inline bool
hakios_mic_select_ok(uint32_t select, const struct hakios_mic_have *have)
{
	if ((select & ~0xFFFFu) != 0 || hakios_mic_select_channels(select) > have->channels) {
		return false;
	}
	for (unsigned channel = 0; channel < hakios_mic_select_channels(select); channel++) {
		if (!hakios_mic_has(have, hakios_mic_select_mic(select, channel))) {
			return false;
		}
	}
	return true;
}

/*
 * The selection for one microphone asked for. One channel: that microphone. Two: the bottom and the top one, the pair
 * iOS's own processing is given on an iPhone, whichever of the two was named; a headset's microphone on both.
 * 0 when the microphone is not there.
 */
static inline uint32_t
hakios_mic_select_for(unsigned mic, const struct hakios_mic_have *have)
{
	if (!hakios_mic_has(have, mic)) {
		return 0;
	}
	if (have->channels != 2) {
		return hakios_mic_select(mic, HAKIOS_MIC_NONE);
	}
	if (mic != HAKIOS_MIC_HEADSET && hakios_mic_has(have, HAKIOS_MIC_MAIN) && hakios_mic_has(have, HAKIOS_MIC_TOP)) {
		return hakios_mic_select(HAKIOS_MIC_MAIN, HAKIOS_MIC_TOP);
	}
	return hakios_mic_select(mic, mic);
}

/* what the kernel starts with and falls back to: the main microphone, one channel */
static inline uint32_t
hakios_mic_select_default(void)
{
	return hakios_mic_select(HAKIOS_MIC_MAIN, HAKIOS_MIC_NONE);
}

/* iOS's data source of a microphone, and back (0: none) */
#define HAKIOS_MIC_SOURCE_MAIN          0x696d6963u     /* 'imic' */
#define HAKIOS_MIC_SOURCE_TOP           0x736d6963u     /* 'smic' */
#define HAKIOS_MIC_SOURCE_HEADSET       0x656d6963u     /* 'emic' */

static inline uint32_t
hakios_mic_source(unsigned mic)
{
	return mic == HAKIOS_MIC_MAIN ? HAKIOS_MIC_SOURCE_MAIN : mic == HAKIOS_MIC_TOP ? HAKIOS_MIC_SOURCE_TOP :
	       mic == HAKIOS_MIC_HEADSET ? HAKIOS_MIC_SOURCE_HEADSET : 0;
}

static inline unsigned
hakios_mic_of_source(uint32_t source)
{
	for (unsigned mic = HAKIOS_MIC_NONE + 1; mic < HAKIOS_MIC_COUNT; mic++) {
		if (hakios_mic_source(mic) == source) {
			return mic;
		}
	}
	return HAKIOS_MIC_NONE;
}

static inline const char *
hakios_mic_name(unsigned mic)
{
	return mic == HAKIOS_MIC_MAIN ? "Bottom" : mic == HAKIOS_MIC_TOP ? "Top" : mic == HAKIOS_MIC_HEADSET ? "Headset Microphone" : "";
}

/* the data sources iOS is shown, in order; returns how many (at most HAKIOS_MIC_COUNT - 1) */
static inline unsigned
hakios_mic_sources(const struct hakios_mic_have *have, uint32_t *sources, unsigned max)
{
	unsigned n = 0;

	for (unsigned mic = HAKIOS_MIC_NONE + 1; mic < HAKIOS_MIC_COUNT; mic++) {
		if (hakios_mic_has(have, mic) && n < max) {
			sources[n++] = hakios_mic_source(mic);
		}
	}
	return n;
}

/* the codec's input has the jack's property (iOS makes a wired microphone's port of it): where a headset's plug is told apart */
static inline bool
hakios_mic_input_jack(const struct hakios_mic_have *have)
{
	return (have->comes & HAKIOS_MIC_BIT(HAKIOS_MIC_HEADSET)) != 0;
}

/*
 * iOS's pick once what there is has changed from `before' (a mask of microphones) to `have': a headset's microphone
 * that has just come is taken, as on any phone; otherwise the pick stays if its microphone is still there, and is the
 * bottom one's if not.
 */
static inline uint32_t
hakios_mic_source_after(uint32_t source, uint32_t before, const struct hakios_mic_have *have)
{
	if (hakios_mic_has(have, HAKIOS_MIC_HEADSET) && !(before & HAKIOS_MIC_BIT(HAKIOS_MIC_HEADSET))) {
		return HAKIOS_MIC_SOURCE_HEADSET;
	}
	return hakios_mic_has(have, hakios_mic_of_source(source)) ? source : HAKIOS_MIC_SOURCE_MAIN;
}

/* what there is after a headset came (or went), as the kernel keeps it; false when nothing changed */
static inline bool
hakios_mic_have_headset(struct hakios_mic_have *have, bool present)
{
	uint32_t mics = present ? have->mics | HAKIOS_MIC_BIT(HAKIOS_MIC_HEADSET) : have->mics & ~HAKIOS_MIC_BIT(HAKIOS_MIC_HEADSET);
	bool watched = hakios_mic_input_jack(have);

	have->comes |= HAKIOS_MIC_BIT(HAKIOS_MIC_HEADSET);
	if (mics == have->mics) {
		return !watched;
	}
	have->mics = mics;
	have->generation++;
	if (!hakios_mic_select_ok(have->select, have)) {
		have->select = hakios_mic_select_default();
	}
	return true;
}

/* the ioctls, on /dev/hakios-mic and on /dev/hakios-audio alike (whoever includes this has _IOR and _IOW: <sys/ioccom.h>) */
#define HAKIOS_MIC_GET_HAVE     _IOR('r', 3, struct hakios_mic_have)
#define HAKIOS_MIC_SET_SELECT   _IOW('r', 4, uint32_t)

#ifdef KERNEL
/* hakios.audio.c, for the driver that listens: what there is (once at boot, and when a headset comes or goes) ... */
void hakios_audio_input_have(uint32_t mics, uint32_t channels);
/* ... and the selection in force (it changes under a running capture: look at every turn) */
uint32_t hakios_audio_input_select(void);
/* ... and for the driver of a jack that tells a headset from headphones: one is in, or none (the first call says there is such a driver) */
void hakios_audio_input_headset(bool present);
#endif

#endif /* HAKIOS_MIC_SELECT_H */
