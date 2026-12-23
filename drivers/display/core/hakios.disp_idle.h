/* SPDX-License-Identifier: MIT-0 */
/*
 * A panel that keeps its own picture refreshes the glass at its rate whether or not a new picture comes. So while none has
 * come for a while it can be put to a lower rate, and back before the next is sent. This is when, apart from the kernel so
 * that a host test can hold it (tools/disp_flip_test.c, tools/disp-flip-test.sh); the display core (hakios.disp_core.c) does it. Plain C, no kernel
 * header (a codec: tools/arch-layers.conf).
 */
#ifndef HAKIOS_DISP_IDLE_H
#define HAKIOS_DISP_IDLE_H

#include <stdbool.h>
#include <stdint.h>

struct disp_idle {
	uint32_t idle_hz;               /* 0: never */
	uint32_t full_hz;               /* what to go back to */
	uint64_t after_ns;
	uint64_t last_ns;               /* when a frame was last wanted */
	bool low;
	bool changing;                  /* the panel is being told */
};

/* the panel's rate was set by somebody who means it */
static inline void
disp_idle_full(struct disp_idle *i, uint32_t hz, uint64_t now_ns)
{
	i->full_hz = hz;
	i->low = false;
	i->last_ns = now_ns;
}

/* at a look: the rate to tell the panel now, or 0. `wanted`: a frame waits to be sent; `sending`: one is being sent. From
 * then until disp_idle_told() no frame is to be started */
static inline uint32_t
disp_idle_look(struct disp_idle *i, bool wanted, bool sending, uint64_t now_ns)
{
	if (wanted || sending) {
		i->last_ns = now_ns;
	}
	if (i->idle_hz == 0 || i->changing || sending || i->full_hz <= i->idle_hz) {
		return 0;
	}
	if (i->low && wanted) {
		i->changing = true;
		return i->full_hz;
	}
	if (!i->low && !wanted && now_ns - i->last_ns >= i->after_ns) {
		i->changing = true;
		return i->idle_hz;
	}
	return 0;
}

/* the panel was told, and took it or not. One that does not is left alone from then on */
static inline void
disp_idle_told(struct disp_idle *i, uint32_t hz, bool took, uint64_t now_ns)
{
	i->changing = false;
	i->last_ns = now_ns;
	if (took) {
		i->low = hz < i->full_hz;
	} else {
		i->idle_hz = 0;
	}
}

#endif /* HAKIOS_DISP_IDLE_H */
