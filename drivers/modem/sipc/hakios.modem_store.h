/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.modem_store.h: a modem's own files as this kernel serves them, and THE ONE PLACE THAT DECIDES WHAT A MODEM'S WRITE
 * REACHES: a copy in memory, and nothing else. What the phone has on Android's partitions (the modem's calibration and its
 * memory) is read once, by somebody else, and handed in as `base`; this keeps a pointer to it that cannot be written through.
 * There is no function here that takes a file, a partition or a device, and none is passed in: a write has nowhere else to go.
 *
 * So what the modem writes lasts until the power goes, and the next start is from the phone's own files again, as Android left
 * them. That is no half state: the modem gets its files whole at each start.
 *
 * Plain C over bytes; the caller has the memory and calls from one thread. Host test: tools/modem/s5400-codec-test.sh.
 * Must not: include anything that reaches a disk, log, say anything of a file's content.
 */
#ifndef HAKIOS_MODEM_STORE_H
#define HAKIOS_MODEM_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct modem_store {
	const uint8_t *base;                    /* the phone's own, as read; NULL: it has none */
	uint32_t base_size;
	uint8_t *now;                           /* what the modem reads and writes: `most` bytes, zero past `size` */
	uint32_t size, most;
	bool locked;                            /* the modem has not asked to write this one: writes are refused */
	uint32_t writes;
};

/* a file over the phone's own; `now` has `most` bytes. False: it does not fit */
static inline bool
modem_store_open(struct modem_store *s, const uint8_t *base, uint32_t base_size, uint8_t *now, uint32_t most, bool locked)
{
	if (now == NULL || base_size > most || (base == NULL && base_size != 0)) {
		return false;
	}
	*s = (struct modem_store){ .base = base, .base_size = base_size, .now = now, .size = base_size, .most = most, .locked = locked };
	memset(now, 0, most);
	if (base_size != 0) {
		memcpy(now, base, base_size);
	}
	return true;
}

static inline bool
modem_store_read(const struct modem_store *s, uint32_t at, uint8_t *data, uint32_t n)
{
	if (at > s->size || n > s->size - at) {
		return false;
	}
	memcpy(data, s->now + at, n);
	return true;
}

/* false: locked, or past its place; nothing has changed then */
static inline bool
modem_store_write(struct modem_store *s, uint32_t at, const uint8_t *data, uint32_t n)
{
	if (s->locked || at > s->most || n > s->most - at) {
		return false;
	}
	memcpy(s->now + at, data, n);
	if (at + n > s->size) {
		s->size = at + n;
	}
	s->writes++;
	return true;
}

#endif /* HAKIOS_MODEM_STORE_H */
