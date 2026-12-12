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
 */
#ifndef HAKIOS_AUDIO_ROUTE_H
#define HAKIOS_AUDIO_ROUTE_H

#include <stdbool.h>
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

/* what the codec's output writes now goes to the kernel */
static inline bool
route_take_codec(bool headphones)
{
	return headphones;
}

#define ROUTE_RECENT_NS         100000000ull    /* 100 ms: ten of the HAL's I/O cycles */

/* the codec's output has been written lately (last_ns 0: never) */
static inline bool
route_codec_output_recent(uint64_t now_ns, uint64_t last_ns)
{
	return last_ns != 0 && now_ns >= last_ns && now_ns - last_ns < ROUTE_RECENT_NS;
}

/* what the speaker's output writes now goes to the kernel */
static inline bool
route_take_speaker(bool headphones, bool codec_output_running)
{
	return !(headphones && codec_output_running);
}

/* the watch's new answer is a change the HAL is told of */
static inline bool
route_changed(uint32_t generation_was, uint32_t generation_now)
{
	return generation_was != generation_now;
}

#endif /* HAKIOS_AUDIO_ROUTE_H */
