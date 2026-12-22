/* SPDX-License-Identifier: MIT-0 */
/*
 * What a touch report of FocalTech's FT3683U (hakios.ft3683u.h) means: the fingers in it, and from one report to the
 * next, which finger came down, moved or lifted. Plain C with no kernel headers; tools/ft3683u_test.c plays reports to
 * it (tools/ft3683u-test.sh). Nothing is trusted because it arrived: a report with a finger that cannot be, twice the
 * same finger, or more fingers than there are is dropped whole.
 *
 *   byte 1      the format in 7:4, how many points in 3:0
 *   format 2    8 bytes a point from byte 4: event 7:6 and X 15:12 | X 11:4 | finger 7:4 and Y 15:12 | Y 11:4 |
 *               X 3:0 and Y 3:0 | two widths | an angle. A sixteenth of a panel pixel
 *   format 0    6 bytes a point from byte 3: event 7:6 and X 11:8 | X 7:0 | finger 7:4 and Y 11:8 | Y 7:0 | two widths.
 *               A panel pixel. A finger of 10 or more ends the list
 *   the event   0 down, 1 up, 2 still down
 *
 * The reader polls, so it can see the same report twice, or an empty one between two of a finger that stays down, and
 * it can miss one. So: a report the same as the last is nothing new; a finger that is not in a report that has points
 * has lifted; and when nothing but empty reports came for FT3683U_QUIET_MS, every finger has. That time is a guess:
 * whether the chip sends empty reports at all while a finger rests waits for a phone (the driver counts them).
 *
 * Sources: as hakios.ft3683u.h (focaltech_core.c and focaltech_core.h: Android's driver makes tenths of a pixel of the
 * sixteenths, and the device tree's 0 to 10799 by 0 to 24239 are those tenths). That format 0 is in panel pixels is a guess from its
 * 12 bits; Android's driver for this phone expects format 2.
 */
#ifndef _HAKIOS_FT3683U_TOUCH_H_
#define _HAKIOS_FT3683U_TOUCH_H_

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define FT3683U_FINGERS         10
#define FT3683U_REPORT_BYTES    88              /* 4 and ten points of 8, then a time stamp in the last 4 */
#define FT3683U_QUIET_MS        150
#define FT3683U_CHANGES_MAX     FT3683U_FINGERS                  /* a finger does one thing in a report */

enum ft3683u_kind { FT3683U_EMPTY, FT3683U_POINTS, FT3683U_BROKEN };
enum ft3683u_change_type { FT3683U_DOWN, FT3683U_MOVE, FT3683U_UP };

struct ft3683u_panel {
	uint32_t width, height;                 /* pixels */
};

struct ft3683u_point {
	uint8_t finger;
	bool up;
	uint32_t x, y;                          /* sixteenths of a pixel */
};

struct ft3683u_change {
	enum ft3683u_change_type type;
	uint8_t finger;
	uint16_t x, y;                          /* 0 the left or top edge, 65535 the right or bottom one */
};

struct ft3683u_fingers {
	struct ft3683u_panel panel;
	bool down[FT3683U_FINGERS];
	uint16_t x[FT3683U_FINGERS], y[FT3683U_FINGERS];
	uint8_t last[FT3683U_REPORT_BYTES];
	uint32_t quiet_ms;                      /* how long empty reports alone have come */
	uint32_t broken, repeated, timed_out;   /* reports dropped, reports seen again, fingers lifted for want of reports */
	uint32_t empty_while_down;
};

static inline unsigned
ft3683u_parse_v2(const uint8_t *r, unsigned count, struct ft3683u_point *p)
{
	for (unsigned i = 0; i < count; i++) {
		const uint8_t *b = r + 4 + 8 * i;
		p[i] = (struct ft3683u_point){ (uint8_t)(b[2] >> 4), (b[0] >> 6) == 1,
			(uint32_t)(b[0] & 0xf) << 12 | (uint32_t)b[1] << 4 | b[4] >> 4,
			(uint32_t)(b[2] & 0xf) << 12 | (uint32_t)b[3] << 4 | (b[4] & 0xf) };
	}
	return count;
}

static inline unsigned
ft3683u_parse_plain(const uint8_t *r, struct ft3683u_point *p)
{
	unsigned n = 0;
	for (; n < FT3683U_FINGERS; n++) {
		const uint8_t *b = r + 3 + 6 * n;
		if ((b[2] >> 4) >= FT3683U_FINGERS) {
			break;
		}
		p[n] = (struct ft3683u_point){ (uint8_t)(b[2] >> 4), (b[0] >> 6) == 1,
			((uint32_t)(b[0] & 0xf) << 8 | b[1]) * 16, ((uint32_t)(b[2] & 0xf) << 8 | b[3]) * 16 };
	}
	return n;
}

/* *n points in p, which has room for FT3683U_FINGERS */
static inline enum ft3683u_kind
ft3683u_parse(const uint8_t r[FT3683U_REPORT_BYTES], struct ft3683u_point *p, unsigned *n)
{
	unsigned format = r[1] >> 4, count = r[1] & 0xf, seen = 0;
	*n = 0;
	if ((format != 0 && format != 2) || count > FT3683U_FINGERS) {
		return FT3683U_BROKEN;
	}
	unsigned points = format == 2 ? ft3683u_parse_v2(r, count, p) : ft3683u_parse_plain(r, p);
	for (unsigned i = 0; i < points; i++) {
		if (p[i].finger >= FT3683U_FINGERS) {
			return FT3683U_BROKEN;
		}
		if (count == 0 && !p[i].up) {   /* format 0: no finger is down and this one is: not a report yet */
			return FT3683U_EMPTY;
		}
		if (seen & (1u << p[i].finger)) {
			return FT3683U_BROKEN;
		}
		seen |= 1u << p[i].finger;
	}
	*n = points;
	return points == 0 ? FT3683U_EMPTY : FT3683U_POINTS;
}

static inline uint16_t
ft3683u_scale(uint32_t sixteenths, uint32_t pixels)
{
	uint32_t last = pixels * 16 - 1;
	return sixteenths >= last ? 65535 : (uint16_t)(sixteenths * 65535ull / last);
}

/* the pixel a scaled place is on: the way back, for who wants pixels. Rounded up, as the way there was rounded down */
static inline uint32_t
ft3683u_pixel(uint16_t scaled, uint32_t pixels)
{
	uint32_t last = pixels * 16 - 1;
	return (uint32_t)(((uint64_t)scaled * last + 65534) / 65535) / 16;
}

static inline bool
ft3683u_any_down(const struct ft3683u_fingers *f)
{
	bool any = false;
	for (unsigned i = 0; i < FT3683U_FINGERS; i++) {
		any = any || f->down[i];
	}
	return any;
}

/* every finger that is down and not in `keep` lifts where it was; how many changes were added */
static inline unsigned
ft3683u_lift(struct ft3683u_fingers *f, uint32_t keep, struct ft3683u_change *c)
{
	unsigned n = 0;
	for (unsigned i = 0; i < FT3683U_FINGERS; i++) {
		if (f->down[i] && !(keep & (1u << i))) {
			f->down[i] = false;
			c[n++] = (struct ft3683u_change){ FT3683U_UP, (uint8_t)i, f->x[i], f->y[i] };
		}
	}
	return n;
}

/* a report that came `ms` after the one before it: the changes it makes, in order; c has room for FT3683U_CHANGES_MAX */
static inline unsigned
ft3683u_take(struct ft3683u_fingers *f, const uint8_t r[FT3683U_REPORT_BYTES], uint32_t ms, struct ft3683u_change *c)
{
	struct ft3683u_point p[FT3683U_FINGERS];
	unsigned points, n = 0;
	uint32_t held = 0;
	enum ft3683u_kind kind = ft3683u_parse(r, p, &points);
	if (kind == FT3683U_BROKEN) {
		f->broken++;
		return 0;
	}
	if (kind == FT3683U_EMPTY) {
		if (!ft3683u_any_down(f)) {
			return 0;
		}
		f->empty_while_down++;
		f->quiet_ms += ms;
		if (f->quiet_ms < FT3683U_QUIET_MS) {
			return 0;
		}
		n = ft3683u_lift(f, 0, c);
		f->timed_out += n;
		f->quiet_ms = 0;
		memset(f->last, 0, sizeof(f->last));
		return n;
	}
	f->quiet_ms = 0;
	if (memcmp(f->last, r, sizeof(f->last)) == 0) {
		f->repeated++;
		return 0;
	}
	memcpy(f->last, r, sizeof(f->last));
	for (unsigned i = 0; i < points; i++) {
		held |= p[i].up ? 0 : 1u << p[i].finger;
	}
	n = ft3683u_lift(f, held, c);
	for (unsigned i = 0; i < points; i++) {
		unsigned id = p[i].finger;
		uint16_t x = ft3683u_scale(p[i].x, f->panel.width), y = ft3683u_scale(p[i].y, f->panel.height);
		if (p[i].up || (f->down[id] && f->x[id] == x && f->y[id] == y)) {
			continue;
		}
		c[n++] = (struct ft3683u_change){ f->down[id] ? FT3683U_MOVE : FT3683U_DOWN, (uint8_t)id, x, y };
		f->down[id] = true;
		f->x[id] = x;
		f->y[id] = y;
	}
	return n;
}

#endif /* _HAKIOS_FT3683U_TOUCH_H_ */
