/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's three keys (drivers/input/keys/hakios.lga_keys.h) on this machine: tools/lga-keys-test.sh runs it. The keys are
 * pads of a made-up pin controller, three registers each, read through hakios.lga_pad.h as the kernel reads them; time is a
 * number that goes on by what the header asks to wait. The numbers here are the phone's, written out again and not taken
 * from the header.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.lga_keys.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "lga-keys-test: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

enum { POWER, DOWN, UP };                       /* the order in the header, checked below */

static uint32_t regs[57][5];                    /* the CPM's 57 pads: +0x00 to +0x10 */
static unsigned writes;
static struct lga_keys k;
static uint64_t now;
static char said[4096];                         /* every event: the key's letter, then what was seen */
static unsigned looks;

static uint32_t
rd(void *ctx, uint32_t off)
{
	(void)ctx;
	CHECK(off / 4096 < 57 && off % 4096 <= 16 && off % 4 == 0);
	return regs[off / 4096][off % 4096 / 4];
}

static void
wr(void *ctx, uint32_t off, uint32_t v)
{
	(void)ctx;
	(void)off;
	(void)v;
	writes++;
}

static const struct lga_pads pads = { rd, wr, NULL, 57 };

static void
read_keys(struct lga_pad_state s[3])
{
	for (unsigned i = 0; i < 3; i++) {
		CHECK(lga_pad_read(&pads, lga_key_wiring[i].pad, &s[i]));
	}
}

/* the phone as Android has it, no key held: 48 power, 51 volume down, 52 volume up */
static void
phone(void)
{
	memset(regs, 0, sizeof(regs));
	regs[48][1] = regs[51][1] = regs[52][1] = 1;
	regs[48][2] = regs[51][2] = 2;
	regs[52][2] = 0;
	regs[48][4] = regs[51][4] = regs[52][4] = 1;
	now = 5000;
	said[0] = 0;
	looks = 0;
}

static void
hold(unsigned key, bool held)
{
	static const unsigned pad[3] = { 48, 51, 52 };
	regs[pad[key]][4] = held ? 0 : 1;
}

static bool
begin(void)
{
	struct lga_pad_state s[3];
	read_keys(s);
	return lga_keys_begin(&k, s, now);
}

/* one look, after the wait the header asks for */
static void
look(void)
{
	struct lga_pad_state s[3];
	enum lga_key_saw saw[3];
	uint32_t wait = lga_keys_wait_ms(&k);
	CHECK(wait == 30 || wait == 8);
	now += wait;
	looks++;
	read_keys(s);
	lga_keys_look(&k, s, now, saw);
	for (unsigned i = 0; i < 3; i++) {
		if (saw[i] != LGA_KEY_NOTHING && strlen(said) + 3 < sizeof(said)) {
			char two[3] = { "pdu"[i], ".RDUCLO"[saw[i]], 0 };
			strcat(said, two);
		}
	}
}

static void
pass(uint64_t ms)
{
	uint64_t until = now + ms;
	while (now < until) {
		look();
	}
}

static bool
heard(const char *what)
{
	bool same = strcmp(said, what) == 0;
	if (!same) {
		fprintf(stderr, "lga-keys-test: heard \"%s\", not \"%s\"\n", said, what);
	}
	said[0] = 0;
	return same;
}

static void
wiring(void)
{
	CHECK(LGA_KEYS == 3 && LGA_KEY_POWER == 0 && LGA_KEY_VOLUME_DOWN == 1 && LGA_KEY_VOLUME_UP == 2);
	CHECK(lga_key_wiring[POWER].pad == 48 && lga_key_wiring[DOWN].pad == 51 && lga_key_wiring[UP].pad == 52);
	CHECK(strcmp(lga_key_wiring[POWER].name, "power") == 0 && strcmp(lga_key_wiring[DOWN].name, "volume down") == 0 &&
	    strcmp(lga_key_wiring[UP].name, "volume up") == 0);
	CHECK(LGA_KEY_NOTHING == 0 && LGA_KEY_RELEASED == 1 && LGA_KEY_DOWN == 2 && LGA_KEY_UP == 3 && LGA_KEY_PAD_CHANGED == 4 &&
	    LGA_KEY_TOO_LONG == 5 && LGA_KEY_TOO_OFTEN == 6);
}

static void
presses(void)
{
	/* each key alone: its own down within 40 ms, its own up within 40 ms */
	for (unsigned i = 0; i < 3; i++) {
		static const char *const down[3] = { "pD", "dD", "uD" }, *const up[3] = { "pU", "dU", "uU" };
		uint64_t at;
		phone();
		CHECK(begin());
		pass(500);
		CHECK(heard("") && !k.key[i].held);
		hold(i, true);
		at = now;
		while (!k.key[i].held) {
			look();
			CHECK(now - at <= 40);
		}
		CHECK(heard(down[i]) && k.key[i].presses == 1);
		pass(3000);
		CHECK(heard("") && k.key[i].held);
		hold(i, false);
		at = now;
		while (k.key[i].held) {
			look();
			CHECK(now - at <= 40);
		}
		CHECK(heard(up[i]) && k.key[(i + 1) % 3].presses == 0 && k.key[(i + 2) % 3].presses == 0);
	}
	/* power and volume up together, as for a screenshot, and all three: each its own */
	phone();
	CHECK(begin());
	hold(POWER, true);
	hold(UP, true);
	pass(100);
	CHECK(heard("pDuD") && k.key[POWER].held && k.key[UP].held && !k.key[DOWN].held);
	hold(UP, false);
	pass(100);
	CHECK(heard("uU") && k.key[POWER].held);
	hold(POWER, false);
	pass(100);
	CHECK(heard("pU"));
	hold(POWER, true);
	hold(UP, true);
	hold(DOWN, true);
	pass(100);
	CHECK(heard("pDdDuD"));
	hold(POWER, false);
	hold(UP, false);
	hold(DOWN, false);
	pass(100);
	CHECK(heard("pUdUuU"));
	/* contacts that bounce between two looks: one press */
	hold(DOWN, true);
	look();
	hold(DOWN, false);
	look();
	hold(DOWN, true);
	look();
	look();
	hold(DOWN, true);
	pass(100);
	CHECK(heard("dD") && k.key[DOWN].presses == 2);
	hold(DOWN, false);
	pass(100);
	CHECK(heard("dU"));
}

static void
waits(void)
{
	/* a minute with nothing held: 30 ms apart, 2000 looks; a held key costs no more; the same for one held from the start */
	phone();
	CHECK(begin());
	pass(60000);
	CHECK(looks == 2000);
	hold(UP, true);
	pass(100);
	looks = 0;
	pass(6000);
	CHECK(looks == 200 && k.key[UP].held);
	phone();
	hold(POWER, true);
	CHECK(begin());
	pass(60000);
	CHECK(looks == 2000);
}

static void
start_held(void)
{
	/* a finger on the power key, or a pad that reads low, while the kernel starts: nothing until it is let go */
	phone();
	hold(POWER, true);
	CHECK(begin());
	pass(120000);
	CHECK(heard("") && !k.key[POWER].held && k.key[POWER].presses == 0);
	hold(UP, true);                         /* the others are not kept waiting */
	pass(100);
	CHECK(heard("uD"));
	hold(POWER, false);
	pass(100);
	CHECK(heard("pR"));
	hold(POWER, true);
	pass(100);
	CHECK(heard("pD"));
}

static void
too_long(void)
{
	/* power stuck: let go after 20 s, once, and a key again when it is released */
	phone();
	CHECK(begin());
	hold(POWER, true);
	pass(100);
	CHECK(heard("pD"));
	pass(19500);
	CHECK(heard("") && k.key[POWER].held);
	pass(600);
	CHECK(heard("pL") && !k.key[POWER].held);
	pass(100000);
	CHECK(heard("") && !k.key[POWER].held && k.key[POWER].presses == 1);
	hold(POWER, false);
	pass(100);
	CHECK(heard("pR"));
	hold(POWER, true);
	pass(100);
	hold(POWER, false);
	pass(100);
	CHECK(heard("pDpU") && k.key[POWER].presses == 2);
	/* the 20 s are counted from each press, not from the first */
	hold(POWER, true);
	pass(15000);
	hold(POWER, false);
	pass(100);
	hold(POWER, true);
	pass(15000);
	CHECK(heard("pDpUpD") && k.key[POWER].held);
}

static void
too_often(void)
{
	/* a pad that changes at every look: given up within two seconds, let go, and never listened to again */
	phone();
	CHECK(begin());
	pass(5000);
	hold(UP, true);
	pass(100);
	CHECK(heard("uD"));
	for (unsigned i = 0; i < 200; i++) {
		hold(UP, i % 2 != 0);
		look();
	}
	CHECK(heard("uO") && !k.key[UP].held && !k.key[UP].usable && lga_keys_any(&k));
	hold(UP, false);
	pass(1000);
	hold(UP, true);
	pass(1000);
	CHECK(heard("") && !k.key[UP].held);
	hold(DOWN, true);
	pass(100);
	CHECK(heard("dD"));
	/* fast fingers are not that: seven presses a second, for more than a minute */
	phone();
	CHECK(begin());
	for (unsigned i = 0; i < 1200; i++) {
		hold(DOWN, i % 2 == 0);
		pass(50);
	}
	CHECK(k.key[DOWN].presses == 600 && k.key[DOWN].usable && !k.key[DOWN].held);
}

static void
pad_changed(void)
{
	struct lga_pad_state s[3];

	/* the pad put on another function, or its pull changed, or driven, while the key is held: let go, said once */
	static const struct { unsigned reg; uint32_t v; } ways[] = { { 1, 2 }, { 2, 0 }, { 2, 2 + 8 }, { 1, 0 } };
	for (unsigned w = 0; w < 4; w++) {
		uint32_t was;
		phone();
		CHECK(begin());
		hold(POWER, true);
		pass(100);
		CHECK(heard("pD"));
		was = regs[48][ways[w].reg];
		regs[48][ways[w].reg] = ways[w].v;
		pass(1000);
		CHECK(heard("pC") && !k.key[POWER].held && k.key[POWER].usable);
		hold(DOWN, true);
		pass(100);
		CHECK(heard("dD"));
		/* back as it was, still held: not a press. Released, then pressed: one */
		regs[48][ways[w].reg] = was;
		pass(1000);
		CHECK(heard(""));
		hold(POWER, false);
		pass(100);
		CHECK(heard("pR"));
		hold(POWER, true);
		pass(100);
		CHECK(heard("pD"));
	}
	/* the whole controller gone, all zeros, then all ones: no three keys held at once */
	for (unsigned ones = 0; ones < 2; ones++) {
		phone();
		CHECK(begin());
		pass(100);
		memset(regs, ones ? 0xff : 0, sizeof(regs));
		pass(30000);
		CHECK(heard("pCdCuC") && !k.key[POWER].held && !k.key[DOWN].held && !k.key[UP].held);
	}
	/* gone from the start: said so, nothing watched */
	phone();
	memset(regs, 0, sizeof(regs));
	CHECK(!begin());
	memset(regs, 0xff, sizeof(regs));
	CHECK(!begin());
	/* one register of one pad is enough to say it is there */
	for (unsigned i = 0; i < 4; i++) {
		static const uint32_t one[4][2] = { { 1, 1 }, { 2, 2 }, { 4, 1 }, { 2, 4 } };
		memset(regs, 0, sizeof(regs));
		regs[52][one[i][0]] = one[i][1];
		read_keys(s);
		CHECK(lga_keys_there(s));
	}
	/* a boot loader that left the function word at 0 for all three: still keys, and gone when everything reads 0 */
	phone();
	regs[48][1] = regs[51][1] = regs[52][1] = 0;
	CHECK(begin());
	hold(UP, true);
	pass(100);
	CHECK(heard("uD"));
	memset(regs, 0, sizeof(regs));
	pass(1000);
	CHECK(heard("pCdCuC") && !k.key[UP].held);
	/* a pad driven from the start is no key's, and with all three driven there is nothing to watch */
	phone();
	regs[48][2] |= 8;
	regs[48][4] = 1;
	CHECK(begin() && !k.key[POWER].usable && k.key[DOWN].usable && lga_keys_any(&k));
	hold(POWER, true);
	pass(1000);
	CHECK(heard(""));
	regs[51][2] |= 8;
	CHECK(begin() && lga_keys_any(&k));
	regs[52][2] |= 8;
	CHECK(begin() && !lga_keys_any(&k));
	regs[48][2] = 2;                        /* power alone left */
	CHECK(begin() && lga_keys_any(&k));
}

static void
as_stock(void)
{
	struct lga_pad_state s[3];
	phone();
	read_keys(s);
	CHECK(lga_key_as_stock(LGA_KEY_POWER, &s[0]) && lga_key_as_stock(LGA_KEY_VOLUME_DOWN, &s[1]) && lga_key_as_stock(LGA_KEY_VOLUME_UP, &s[2]));
	s[0].pull = 0;
	CHECK(!lga_key_as_stock(LGA_KEY_POWER, &s[0]));
	s[1].function = 2;
	CHECK(!lga_key_as_stock(LGA_KEY_VOLUME_DOWN, &s[1]));
	s[2].driven = true;
	CHECK(!lga_key_as_stock(LGA_KEY_VOLUME_UP, &s[2]));
}

/* anything at all on the pads: what is reported held always came down once, never for over 20.1 s, and nothing is written */
static void
anything(void)
{
	srandom(5);
	for (unsigned run = 0; run < 300; run++) {
		uint64_t since[3] = { 0 };
		bool was[3] = { false };
		phone();
		for (unsigned i = 0; i < 3; i++) {
			hold(i, random() % 3 == 0);
		}
		CHECK(begin());
		for (unsigned i = 0; i < 4000; i++) {
			switch (random() % 400) {
			case 0:
				regs[48 + 3 * (random() % 2)][1] = (uint32_t)random() % 3;
				break;
			case 1:
				regs[51][2] = (uint32_t)random() % 16;
				break;
			case 2: case 3: case 4: case 5: case 6: case 7:
				hold((unsigned)random() % 3, random() % 2 != 0);
				break;
			case 8:
				regs[48][1] = regs[51][1] = 1;
				regs[51][2] = 2;
				break;
			default:
				break;
			}
			said[0] = 0;
			look();
			for (unsigned n = 0; n < 3; n++) {
				bool held = k.key[n].held;
				CHECK(!held || (k.key[n].usable && k.key[n].live));
				if (held && !was[n]) {
					char down[3] = { "pdu"[n], 'D', 0 };
					CHECK(strstr(said, down) != NULL);
					since[n] = now;
				}
				CHECK(!held || now - since[n] <= 20100);
				was[n] = held;
			}
		}
	}
	CHECK(writes == 0);
}

int
main(void)
{
	wiring();
	presses();
	waits();
	start_held();
	too_long();
	too_often();
	pad_changed();
	as_stock();
	anything();
	printf("lga-keys-test: the three keys, alone and together; nothing stuck, nothing made up, nothing written\n");
	return 0;
}
