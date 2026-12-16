/*
 * SPDX-License-Identifier: MIT-0
 *
 * HakiosAudio.driver's way back to the kernel's speaker node (audio_plugin.c includes this file once).
 *
 * The plug-in opened /dev/hakios-audio once, in its initialize(), and never again: when that one open failed (the node not
 * there yet, or refused), every sound of the boot went nowhere ("stopped after 0.00 s (0 frames not taken ...)" with
 * nothing reaching ABOX: issue #402, iOS 16.5 on an SM-G960F/DS). Now a stream that starts with no node tries to open it
 * again: at most SINK_RETRY_TRIES tries a boot, never two within SINK_RETRY_GAP_NS, each one said on the console (the
 * first SINK_RETRY_SAID of them and the last), so the cause of the first failure stays readable and a node that never
 * comes costs nothing but a refused open now and then. Nothing changes on a boot whose first open worked.
 *
 * Written 9 December 2026. Host test: tools/audio-sink-test.sh. NOT RUN ON A PHONE.
 */
#ifndef HAKIOS_AUDIO_SINK_H
#define HAKIOS_AUDIO_SINK_H

#include <errno.h>
#include <stdint.h>

#define SINK_RETRY_TRIES        40                      /* tries after the first open, for the whole boot */
#define SINK_RETRY_GAP_NS       (500ull * 1000000ull)   /* at least this long between two tries */
#define SINK_RETRY_SAID         5                       /* failed tries said on the console */

struct sink_retry {
	unsigned tries;         /* tries made after initialize()'s open */
	uint64_t last_ns;       /* when the last one was made */
	int error;              /* errno of the last failed open (0: none yet) */
};

enum sink_retry_result {
	SINK_RETRY_OPENED,      /* *fd is the node, open */
	SINK_RETRY_FAILED,      /* tried now and refused: r->error says why */
	SINK_RETRY_NOT_NOW,     /* too soon after the last try */
	SINK_RETRY_GAVE_UP,     /* every try of the boot used */
};

/*
 * One try, if one is due at now_ns (any monotonic nanoseconds): open_node() is the open (returns a descriptor or -1 with
 * errno set).
 */
static inline enum sink_retry_result
sink_retry(struct sink_retry *r, uint64_t now_ns, int (*open_node)(void), int *fd)
{
	if (r->tries >= SINK_RETRY_TRIES) {
		return SINK_RETRY_GAVE_UP;
	}
	if (r->tries > 0 && now_ns - r->last_ns < SINK_RETRY_GAP_NS) {
		return SINK_RETRY_NOT_NOW;
	}
	r->tries++;
	r->last_ns = now_ns;
	*fd = open_node();
	if (*fd >= 0) {
		r->error = 0;
		return SINK_RETRY_OPENED;
	}
	r->error = errno;
	return SINK_RETRY_FAILED;
}

/* whether a failed try is one to say (the first few, and the last of the boot) */
static inline int
sink_retry_say(const struct sink_retry *r)
{
	return r->tries <= SINK_RETRY_SAID || r->tries == SINK_RETRY_TRIES;
}

#endif
