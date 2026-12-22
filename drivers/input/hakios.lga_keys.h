/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's three keys: which pads, and what is believed of them. Plain C, run on a computer
 * (tools/lga-keys-test.sh); hakios.lga_keys.c reads the pads and tells iOS. Nothing here or there writes a register.
 *
 * All three are pads of the CPM's pin controller, whose registers are always powered. Each reads 0 while its key is held.
 *   power        pad 0x30   a copy of the main PMIC's power-key line, which the PMIC pulls low (open drain); pulled up
 *   volume down  pad 0x33   the key to ground; pulled up
 *   volume up    pad 0x34   the key to ground; the pad's own pull is off, so the board has to pull it up
 *
 * What a wrong reading must not become is a key held for ever, or presses nobody made. So, beside hakios.key_state.h's
 * rules (two looks that agree; nothing believed of a key until it was seen released):
 *   the pad      a look counts only while the pad is set as it was found at the start and is not driven. A controller that
 *                reads all zeros or all ones is not there: no key of it is believed. Either way a held key is let go
 *   too long     a key held for 20 s is let go, and not believed until it is seen released. No use of iOS's needs so long
 *   too often    a pad that changed more than 40 times within a second is no key: left alone for the rest of the run
 *
 * Sources: the phone's stock device tree (gpio-keys, the pin controller's line names and pad settings), Google's factory
 * image CP3A.261005.005. That the level alone, read this way, works all three keys under iOS, and that an unpowered
 * controller shows as all three held at once, are findings of Anders Madsen's Pixel 10 Pro port (MIT; NOTICE), whose
 * keys are on the same pads: facts, no code. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_KEYS_H_
#define _HAKIOS_LGA_KEYS_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.key_state.h"
#include "hakios.lga_pad.h"

enum lga_key_id { LGA_KEY_POWER, LGA_KEY_VOLUME_DOWN, LGA_KEY_VOLUME_UP, LGA_KEYS };

struct lga_key_wiring {
	const char *name;
	uint32_t pad;                   /* of LGA_GPIO_CPM */
	uint8_t pull;                   /* as the stock kernel has it: 0 none, 2 up */
};

static const struct lga_key_wiring lga_key_wiring[LGA_KEYS] = {
	[LGA_KEY_POWER] = { "power", 0x30, 2 },
	[LGA_KEY_VOLUME_DOWN] = { "volume down", 0x33, 2 },
	[LGA_KEY_VOLUME_UP] = { "volume up", 0x34, 0 },
};

#define LGA_KEYS_IDLE_MS        30u             /* between looks while nothing changes: 33 wake-ups a second */
#define LGA_KEYS_CHANGE_MS      8u              /* ... while a change waits for its second look */
#define LGA_KEYS_HELD_MS        20000u
#define LGA_KEYS_CHANGES        40u             /* a second, at most */

/* what a look at a key found; the first four are hakios.key_state.h's */
enum lga_key_saw {
	LGA_KEY_NOTHING = HAKIOS_KEY_NOTHING,
	LGA_KEY_RELEASED = HAKIOS_KEY_RELEASED,
	LGA_KEY_DOWN = HAKIOS_KEY_DOWN,
	LGA_KEY_UP = HAKIOS_KEY_UP,
	LGA_KEY_PAD_CHANGED,            /* the pad is not as it was found: not believed until it is, and is seen released */
	LGA_KEY_TOO_LONG,
	LGA_KEY_TOO_OFTEN
};

struct lga_keys {
	struct hakios_key key[LGA_KEYS];        /* .held is what iOS should think, whatever the reason */
	struct lga_pad_state found[LGA_KEYS];
	bool pad_ok[LGA_KEYS];
	bool level[LGA_KEYS];
	uint32_t changes[LGA_KEYS];             /* of the level or the pad, since second_ms */
	uint64_t down_ms[LGA_KEYS];
	uint64_t second_ms;
};

/* the controller answered: not every register of the three pads zero, and none all ones */
static inline bool
lga_keys_there(const struct lga_pad_state s[LGA_KEYS])
{
	bool some = false;
	for (unsigned i = 0; i < LGA_KEYS; i++) {
		if (s[i].function == UINT32_MAX) {
			return false;
		}
		some = some || s[i].function != 0 || s[i].pull != 0 || s[i].driven || s[i].out_level || s[i].level;
	}
	return some;
}

/* the pad is set as the stock kernel sets it; if not that is said, and the key still watched */
static inline bool
lga_key_as_stock(enum lga_key_id id, const struct lga_pad_state *s)
{
	return lga_pad_function_of(s->function) == LGA_PAD_PLAIN && s->pull == lga_key_wiring[id].pull && !s->driven;
}

/* nothing more believed of a key until it is seen released, twice as ever */
static inline void
lga_key_doubt(struct hakios_key *k)
{
	k->held = false;
	k->live = false;
	k->last = true;
}

/* the first look. False: no controller there, nothing to watch */
static inline bool
lga_keys_begin(struct lga_keys *k, const struct lga_pad_state s[LGA_KEYS], uint64_t now_ms)
{
	if (!lga_keys_there(s)) {
		return false;
	}
	for (unsigned i = 0; i < LGA_KEYS; i++) {
		k->found[i] = s[i];
		k->pad_ok[i] = true;
		k->level[i] = s[i].level;
		k->changes[i] = 0;
		k->down_ms[i] = 0;
		hakios_key_begin(&k->key[i], !s[i].driven, !s[i].level);        /* a driven pad reads what drives it */
	}
	k->second_ms = now_ms;
	return true;
}

/* one key's part of a look; there: the controller answered */
static inline enum lga_key_saw
lga_key_look(struct lga_keys *k, enum lga_key_id id, const struct lga_pad_state *s, bool there, uint64_t now_ms)
{
	struct hakios_key *key = &k->key[id];
	const struct lga_pad_state *found = &k->found[id];
	bool ok = there && s->function == found->function && s->pull == found->pull && !s->driven;
	enum hakios_key_saw saw;

	if (!key->usable) {
		return LGA_KEY_NOTHING;
	}
	if (ok != k->pad_ok[id] || s->level != k->level[id]) {
		k->changes[id]++;
	}
	k->level[id] = s->level;
	if (k->changes[id] > LGA_KEYS_CHANGES) {
		lga_key_doubt(key);
		key->usable = false;
		return LGA_KEY_TOO_OFTEN;
	}
	if (!ok) {
		bool first = k->pad_ok[id];
		k->pad_ok[id] = false;
		lga_key_doubt(key);
		return first ? LGA_KEY_PAD_CHANGED : LGA_KEY_NOTHING;
	}
	k->pad_ok[id] = true;
	saw = hakios_key_look(key, !s->level);
	if (saw == HAKIOS_KEY_DOWN) {
		k->down_ms[id] = now_ms;
	} else if (key->held && now_ms - k->down_ms[id] >= LGA_KEYS_HELD_MS) {
		lga_key_doubt(key);
		return LGA_KEY_TOO_LONG;
	}
	return (enum lga_key_saw)saw;
}

/* every look after the first; saw[] is what it found of each key */
static inline void
lga_keys_look(struct lga_keys *k, const struct lga_pad_state s[LGA_KEYS], uint64_t now_ms, enum lga_key_saw saw[LGA_KEYS])
{
	bool there = lga_keys_there(s), second = now_ms - k->second_ms >= 1000;
	for (unsigned i = 0; i < LGA_KEYS; i++) {
		if (second) {
			k->changes[i] = 0;
		}
		saw[i] = lga_key_look(k, (enum lga_key_id)i, &s[i], there, now_ms);
	}
	if (second) {
		k->second_ms = now_ms;
	}
}

/* how long until the next look: short only while a key that is believed has changed and waits to be looked at again */
static inline uint32_t
lga_keys_wait_ms(const struct lga_keys *k)
{
	for (unsigned i = 0; i < LGA_KEYS; i++) {
		if (k->key[i].usable && k->key[i].live && k->key[i].last != k->key[i].held) {
			return LGA_KEYS_CHANGE_MS;
		}
	}
	return LGA_KEYS_IDLE_MS;
}

/* any key left to watch */
static inline bool
lga_keys_any(const struct lga_keys *k)
{
	return k->key[LGA_KEY_POWER].usable || k->key[LGA_KEY_VOLUME_DOWN].usable || k->key[LGA_KEY_VOLUME_UP].usable;
}

#endif /* _HAKIOS_LGA_KEYS_H_ */
