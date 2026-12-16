/* SPDX-License-Identifier: MIT-0 */
/*
 * HakiosAudio.driver's headphone route (audio_plugin.c): what the plug-in shows the HAL of the jack, and whose samples
 * it gives the kernel, worked out here with nothing of CoreAudio so that tools/audio_route_test.c can check it on a
 * computer (tools/audio-route-test.sh).
 *
 * What iOS 27 needs to show wired headphones (docs/ios27/AUDIO-ROUTES.md): the virtual audio device makes its wired
 * headphones port from the device it knows as "Codec", when that device has kAudioDevicePropertyJackIsConnected in
 * its output scope; it makes a wired microphone port when the same property is there in the input scope. So:
 *
 *   - "Codec" has an output (stereo, the speaker's format) only where the kernel knows a jack (it answers
 *     HAKIOS_AUDIO_GET_ROUTE: the Galaxy S9 with cs47l93_hp=1, off by default). Elsewhere nothing changes.
 *   - Its JackIsConnected is there in the output and global scopes, never the input one: there is no headset
 *     microphone yet, and a wired microphone port with nothing behind it would take iOS's recordings into silence.
 *     The speaker has no jack property any more (it had one before: a headphones route never came of it).
 *   - Both outputs write to the same node, /dev/hakios-audio; the kernel sends what it gets to the headphones while
 *     they have the sound, to the speakers otherwise. So that one never plays what was meant for the other:
 *       the codec's output is given to the kernel only while the kernel says the headphones have the sound (asked on
 *       every I/O cycle, not only by the half-second watch: pulled out, what iOS still plays to the headphones' port
 *       for the moment before it hears of it is dropped, not played out of the speakers);
 *       the speaker's output is dropped only while the headphones have the sound and the codec's output is being
 *       written (a write in the last ROUTE_RECENT_NS: both at once, iOS moving from one to the other); alone, it
 *       plays wherever the kernel sends it, as before, so a phone whose iOS makes no headphones port keeps the sound
 *       it has today. (The codec device also runs for the microphone alone: that is not "its output runs".)
 *
 * The earpiece (the receiver; boot-arg audio_receiver=1, off by default). The virtual audio device makes its receiver
 * port of "Codec" when the codec has a mute control (kAudioDevicePropertyMute) on output element 3, and its speaker
 * port of it with one on element 4; the physical output behind a port is the driver's, which on an iPhone follows those
 * mutes. So with the switch the codec has its output (even without a jack) and a mute on element 3 only (never 4: the
 * speaker is the "Speaker" device here), muted until the HAL unmutes it. While it is unmuted and the headphones do not
 * have the sound, what iOS plays to the codec is the receiver's: one channel, (L+R)/2, to the left I2S slot, which on
 * the Galaxy S9 is the top amplifier, the earpiece (MAX98512 0x39, at the receiver's level: hakios.max98512.c), and
 * silence to the right one, the bottom amplifier, the loudspeaker. No amplifier's level is changed: the earpiece
 * plays at the level it has in the speaker route, and the loudspeaker plays nothing.
 */
#ifndef HAKIOS_AUDIO_ROUTE_H
#define HAKIOS_AUDIO_ROUTE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ROUTE_SCOPE_GLOBAL      0x676c6f62u     /* 'glob' */
#define ROUTE_SCOPE_INPUT       0x696e7074u     /* 'inpt' */
#define ROUTE_SCOPE_OUTPUT      0x6f757470u     /* 'outp' */

enum route_device { ROUTE_DEVICE_SPEAKER, ROUTE_DEVICE_CODEC, ROUTE_DEVICE_OTHER };

/* the codec device has its output (the headphones) */
static inline bool
route_codec_has_output(bool route_known)
{
	return route_known;
}

/* the device has kAudioDevicePropertyJackIsConnected in this scope */
static inline bool
route_has_jack(enum route_device device, bool route_known, uint32_t scope)
{
	return device == ROUTE_DEVICE_CODEC && route_known && scope != ROUTE_SCOPE_INPUT;
}

/* where what the codec's output writes now goes */
enum route_target { ROUTE_TO_HEADPHONES, ROUTE_TO_RECEIVER, ROUTE_DROP };

static inline enum route_target
route_codec_target(bool headphones, bool receiver_unmuted)
{
	return headphones ? ROUTE_TO_HEADPHONES : receiver_unmuted ? ROUTE_TO_RECEIVER : ROUTE_DROP;
}

/* what the codec's output writes now goes to the kernel (the headphones or the earpiece) */
static inline bool
route_take_codec(bool headphones, bool receiver_unmuted)
{
	return route_codec_target(headphones, receiver_unmuted) != ROUTE_DROP;
}

#define ROUTE_RECEIVER_ELEMENT  3u      /* the codec's output element whose mute is the receiver's */

/* the device has kAudioDevicePropertyMute at this scope and element: the codec's output, element 3, with the switch */
static inline bool
route_has_receiver_mute(enum route_device device, bool receiver_enabled, uint32_t scope, uint32_t element)
{
	return device == ROUTE_DEVICE_CODEC && receiver_enabled && scope == ROUTE_SCOPE_OUTPUT &&
	       element == ROUTE_RECEIVER_ELEMENT;
}

/* the earpiece's samples, in place: stereo 16-bit frames to (L+R)/2 on the left (the top amplifier), 0 on the right */
static inline void
route_receiver_mix(int16_t *samples, uint32_t frames)
{
	for (uint32_t i = 0; i < frames; i++) {
		int sum = (int)samples[2 * i] + (int)samples[2 * i + 1];

		samples[2 * i] = (int16_t)(sum / 2);
		samples[2 * i + 1] = 0;
	}
}

/*
 * "NAME=1" is one of the boot-args (kern.bootargs: words parted by spaces). Only "=1" turns a switch on; NAME=10,
 * XNAME=1 and NAME=1X do not.
 */
static inline bool
route_boot_arg_on(const char *args, const char *name)
{
	size_t n = 0;

	if (args == NULL || name == NULL || name[0] == '\0') {
		return false;
	}
	while (name[n] != '\0') {
		n++;
	}
	for (const char *p = args; *p != '\0'; p++) {
		size_t i = 0;

		if (p != args && p[-1] != ' ' && p[-1] != '\t') {
			continue;
		}
		while (i < n && p[i] == name[i]) {
			i++;
		}
		if (i == n && p[n] == '=' && p[n + 1] == '1' && (p[n + 2] == '\0' || p[n + 2] == ' ' || p[n + 2] == '\t')) {
			return true;
		}
	}
	return false;
}

#define ROUTE_RECENT_NS         100000000ull    /* 100 ms: ten of the HAL's I/O cycles */

/* the codec's output has been written lately (last_ns 0: never) */
static inline bool
route_codec_output_recent(uint64_t now_ns, uint64_t last_ns)
{
	return last_ns != 0 && now_ns >= last_ns && now_ns - last_ns < ROUTE_RECENT_NS;
}

/*
 * What the speaker's output writes now goes to the kernel: not while the codec's output has the sound (the headphones,
 * or the earpiece unmuted) and is being written.
 */
static inline bool
route_take_speaker(bool codec_has_sound, bool codec_output_running)
{
	return !(codec_has_sound && codec_output_running);
}

/* the watch's new answer is a change the HAL is told of */
static inline bool
route_changed(uint32_t generation_was, uint32_t generation_now)
{
	return generation_was != generation_now;
}

#endif /* HAKIOS_AUDIO_ROUTE_H */
