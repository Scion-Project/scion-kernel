/* SPDX-License-Identifier: MIT-0 */
/*
 * A long list of a sensor's settings, found in the phone's own camera package at run time (none of it is in this
 * repository). There it is a run of pairs of two little-endian 64-bit numbers, a register and its value; a register of all
 * ones is a wait, its value in microseconds. No header says where or how long it is, and the place moves with each Android
 * update, so a list is known by its first pairs, and taken only when the pair where it should end is the one expected and
 * every pair in it could be a setting.
 *
 *   lga_cam_table_at()      whether a list begins at these bytes; the caller goes through the file in steps of 8
 *   lga_cam_table_whole()   the whole list, `before` pairs in front of its first pairs included
 *   lga_cam_table_pair()    one of them
 *
 * Plain C, tested as hakios.lga_fe.h says. Source: the form of the lists, their first and last pairs and their lengths were
 * read from the phone's own camera library by a separate reader, who wrote them down; nobody who wrote this file has opened
 * it. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_CAM_TABLE_H_
#define _HAKIOS_LGA_CAM_TABLE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LGA_CAM_TABLE_FILE      "/apex/com.google.pixel.camera.hal.apex"        /* on /vendor */
#define LGA_CAM_PAIR            16u             /* bytes */
#define LGA_CAM_PAIR_WAIT       0xffffffffu     /* as a register: wait */
#define LGA_CAM_WAIT_MOST_US    50000u          /* the longest wait believed; the longest known is 3000 */
#define LGA_CAM_KEYS            6

struct lga_cam_pair {
	uint32_t reg, value;
};

struct lga_cam_table {
	const char *name;
	struct lga_cam_pair first[LGA_CAM_KEYS];
	uint8_t keys;                           /* how many of first[] are known */
	struct lga_cam_pair last;
	uint16_t before;                        /* pairs of another list, needed too, that end where this one begins */
	uint16_t pairs;
};

#define LGA_CAM_TABLE_BYTES(t)  (((uint32_t)(t)->before + (t)->pairs) * LGA_CAM_PAIR)
#define LGA_CAM_TABLE_KEY_BYTES (LGA_CAM_KEYS * LGA_CAM_PAIR)

/* the main sensor's: its mode 0 lies directly before the settings it starts from */
static const struct lga_cam_table lga_cam_table_gn8 = {
	"main", { { 0xfcfc, 0x2003 }, { 0x4800, 0x0300 }, { 0x4802, 0 }, { 0x4804, 0x30 } }, 4, { 0x4c8a, 0x32 }, 392, 5397
};
static const struct lga_cam_table lga_cam_table_tele = {
	"telephoto", { { 0xfcfc, 0x4000 }, { 0x6010, 1 }, { LGA_CAM_PAIR_WAIT, 3000 }, { 0x6000, 5 }, { 0x6214, 0x7971 } }, 5, { 0x5b84, 8 }, 0, 371
};
static const struct lga_cam_table lga_cam_table_front = {
	"front", { { 0xfcfc, 0x4000 }, { 0x6000, 5 }, { 0x6214, 0x7971 }, { 0x6218, 0x7150 }, { 0x6028, 0x2000 }, { 0x90c8, 0 } }, 6, { 0x5b84, 8 }, 0, 364
};

/* false when it is not a setting of a 16-bit register nor a wait */
static inline bool
lga_cam_table_pair(const uint8_t *p, struct lga_cam_pair *pair)
{
	uint64_t v[2] = { 0, 0 };
	for (unsigned i = 0; i < LGA_CAM_PAIR; i++) {
		v[i / 8] |= (uint64_t)p[i] << (8 * (i % 8));
	}
	pair->reg = v[0] == ~0ULL ? LGA_CAM_PAIR_WAIT : (uint32_t)v[0];
	pair->value = (uint32_t)v[1];
	return v[0] == ~0ULL ? v[1] <= LGA_CAM_WAIT_MOST_US : v[0] <= 0xffff && v[1] <= 0xffff;
}

/* p has LGA_CAM_TABLE_KEY_BYTES */
static inline bool
lga_cam_table_at(const struct lga_cam_table *t, const uint8_t *p)
{
	for (unsigned i = 0; i < t->keys; i++) {
		struct lga_cam_pair is;
		if (!lga_cam_table_pair(p + i * LGA_CAM_PAIR, &is) || is.reg != t->first[i].reg || is.value != t->first[i].value) {
			return false;
		}
	}
	return true;
}

/* p has LGA_CAM_TABLE_BYTES(t) */
static inline const char *
lga_cam_table_whole(const struct lga_cam_table *t, const uint8_t *p)
{
	const uint32_t all = (uint32_t)t->before + t->pairs;
	struct lga_cam_pair is = { 0, 0 };
	if (!lga_cam_table_at(t, p + t->before * LGA_CAM_PAIR)) {
		return "a sensor's settings do not begin where they should";
	}
	for (uint32_t i = 0; i < all; i++) {
		if (!lga_cam_table_pair(p + i * LGA_CAM_PAIR, &is)) {
			return "a sensor's settings have something else among them";
		}
	}
	return is.reg == t->last.reg && is.value == t->last.value ? NULL : "a sensor's settings do not end where they should";
}

#endif /* _HAKIOS_LGA_CAM_TABLE_H_ */
