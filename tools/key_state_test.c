/* SPDX-License-Identifier: MIT-0 */
/*
 * One polled key (drivers/input/keys/hakios.key_state.h) on this machine: tools/key-state-test.sh runs it. First by hand, then a
 * million random looks against the lines the Galaxy S9's driver had before they were moved into the header: the two have to
 * say the same thing at every look, so the move changed nothing on that phone.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.key_state.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "key-state-test: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

/* what a string of looks makes of a key: '1' held, '0' not; one letter back for each look after the first */
static const char *
looks(const char *in, bool usable, struct hakios_key *k)
{
	static char out[128];
	size_t n = 0;
	hakios_key_begin(k, usable, in[0] == '1');
	for (const char *p = in + 1; *p != 0; p++) {
		out[n++] = ".RDU"[hakios_key_look(k, *p == '1')];
	}
	out[n] = 0;
	return out;
}

/* the S9's own lines as they were (hakios.exynos_keys.c at 052dc2b), what it did written down instead of done */
struct before { bool usable, live, held, last; uint32_t presses; };

static char
before_look(struct before *k, bool now)
{
	if (!k->usable) {
		return '.';
	}
	if (now != k->last) {
		k->last = now;
		return '.';
	}
	if (!k->live) {
		if (!now) {
			k->live = true;
			return 'R';
		}
		return '.';
	}
	if (now != k->held) {
		k->held = now;
		if (now) {
			k->presses++;
		}
		return now ? 'D' : 'U';
	}
	return '.';
}

int
main(void)
{
	struct hakios_key k;

	CHECK(HAKIOS_KEY_NOTHING == 0 && HAKIOS_KEY_RELEASED == 1 && HAKIOS_KEY_DOWN == 2 && HAKIOS_KEY_UP == 3);

	/* a press: down at the second look that agrees, and up the same way */
	CHECK(strcmp(looks("0011110000", true, &k), "..D...U..") == 0 && k.presses == 1 && !k.held && k.live);
	/* contacts that change at every look are never a press */
	CHECK(strcmp(looks("0101010100", true, &k), ".........") == 0 && k.presses == 0 && !k.held);
	/* a bounce while held is not a release, one while released is not a press */
	CHECK(strcmp(looks("0110110", true, &k), ".D....") == 0 && k.held && k.presses == 1);
	/* held at the start: nothing until it was seen released (twice), then as any key */
	CHECK(strcmp(looks("1111110011100", true, &k), "......R.D..U") == 0 && k.presses == 1);
	CHECK(strcmp(looks("1111111111", true, &k), ".........") == 0 && !k.live && !k.held && k.presses == 0);
	CHECK(strcmp(looks("1010100", true, &k), ".....R") == 0);
	/* two presses are two */
	CHECK(strcmp(looks("0110011001", true, &k), ".D.U.D.U.") == 0 && k.presses == 2);
	/* a pin that is no key's says nothing, whatever it reads */
	CHECK(strcmp(looks("0011001100", false, &k), ".........") == 0 && k.presses == 0 && !k.live && !k.held);

	/* two keys held together: each its own down and up, in the order they came */
	{
		struct hakios_key power, volume;
		static const char p[] = "0111111000", v[] = "0001110000";
		char said[64] = "";
		size_t n = 0;
		hakios_key_begin(&power, true, false);
		hakios_key_begin(&volume, true, false);
		for (size_t i = 1; p[i] != 0; i++) {
			enum hakios_key_saw a = hakios_key_look(&power, p[i] == '1'), b = hakios_key_look(&volume, v[i] == '1');
			if (a != HAKIOS_KEY_NOTHING) {
				said[n++] = 'p';
				said[n++] = ".RDU"[a];
			}
			if (b != HAKIOS_KEY_NOTHING) {
				said[n++] = 'v';
				said[n++] = ".RDU"[b];
			}
		}
		said[n] = 0;
		CHECK(strcmp(said, "pDvDvUpU") == 0);
	}

	/* the header against what the S9 ran before, with state left over from the run before each time */
	srandom(9810);
	for (unsigned run = 0; run < 2000; run++) {
		struct before was;
		bool usable = random() % 8 != 0, now = random() % 2 != 0;
		unsigned sticky = 1 + (unsigned)(random() % 12);
		hakios_key_begin(&k, usable, now);
		memset(&was, 0, sizeof(was));
		was.usable = usable;
		was.last = now;
		was.live = was.usable && !was.last;
		for (unsigned i = 0; i < 500; i++) {
			if (random() % sticky == 0) {
				now = !now;
			}
			CHECK(".RDU"[hakios_key_look(&k, now)] == before_look(&was, now));
			CHECK(k.usable == was.usable && k.live == was.live && k.held == was.held && k.last == was.last &&
			    k.presses == was.presses);
		}
	}
	printf("key-state-test: a key's looks as they should be, and as the Galaxy S9's were\n");
	return 0;
}
