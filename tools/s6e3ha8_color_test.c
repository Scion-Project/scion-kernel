/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9 panel's colour block (drivers/display/panel/s6e3ha8/hakios.s6e3ha8_color.h): the DF each panel_color mode sends,
 * checked against the register's layout written out by hand here (not through the header's index arithmetic), from a
 * made-up DF the panel "had" (bytes 1-18 arbitrary, the SCR scrambled). Then the same check given broken variants of
 * the builder (the pairs' corners swapped, the white trim on the wrong channel, the mirror not kept, byte 0 left as
 * read, bytes 1-18 lost): each must be caught.
 * usage: cc s6e3ha8_color_test.c && ./a.out
 */
#include <stdio.h>
#include <string.h>

#include "../drivers/display/panel/s6e3ha8/hakios.s6e3ha8_color.h"

static unsigned failures;

#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* the made-up DF the panel had */
static void
had(uint8_t df[HA8_DF_LEN])
{
	for (unsigned i = 0; i < HA8_DF_LEN; i++) {
		df[i] = (uint8_t)(i * 37 + 11);
	}
}

/* the layout by hand: corner (r, g, b) byte positions in DF, from the register's description */
struct place { const char *name; unsigned at[3]; uint8_t cube[3]; int mirror; };
static const struct place places[8] = {
	{ "C", { 31, 33, 35 }, { 0x00, 0xFF, 0xFF }, -1 }, { "R", { 32, 34, 36 }, { 0xFF, 0x00, 0x00 }, 19 },
	{ "M", { 37, 39, 41 }, { 0xFF, 0x00, 0xFF }, 25 }, { "G", { 38, 40, 42 }, { 0x00, 0xFF, 0x00 }, -1 },
	{ "Y", { 43, 45, 47 }, { 0xFF, 0xFF, 0x00 }, 22 }, { "B", { 44, 46, 48 }, { 0x00, 0x00, 0xFF }, -1 },
	{ "W", { 49, 51, 53 }, { 0xFF, 0xFF, 0xFF }, 28 }, { "K", { 50, 52, 54 }, { 0x00, 0x00, 0x00 }, -1 },
};

/* problems in `out' as the DF of `mode' made from `now'; quiet unless `say' */
static unsigned
problems(uint32_t mode, const uint8_t now[HA8_DF_LEN], const uint8_t out[HA8_DF_LEN], bool say)
{
	unsigned n = 0;
	const uint8_t white[3] = { 0xFF, 0xF7, 0xEF };

	if (out[0] != (mode == HA8_COLOR_BYPASS ? 0x00 : 0x01)) {
		n++;
		if (say) printf("  byte 0 %02x\n", out[0]);
	}
	for (unsigned i = 1; i <= 18; i++) {
		if (out[i] != now[i]) {
			n++;
			if (say) printf("  byte %u not kept\n", i);
		}
	}
	for (unsigned k = 0; k < 8; k++) {
		for (unsigned c = 0; c < 3; c++) {
			uint8_t want = mode == HA8_COLOR_D65 && k == 6 ? white[c] : places[k].cube[c];

			if (out[places[k].at[c]] != want) {
				n++;
				if (say) printf("  corner %s channel %u: %02x, not %02x\n", places[k].name, c, out[places[k].at[c]], want);
			}
			if (places[k].mirror >= 0 && out[places[k].mirror + c] != want) {
				n++;
				if (say) printf("  corner %s's repeat channel %u: %02x, not %02x\n", places[k].name, c,
				    out[places[k].mirror + c], want);
			}
		}
	}
	return n;
}

/* broken variants of ha8_color_df */
static bool
broken(unsigned v, uint32_t mode, const uint8_t now[HA8_DF_LEN], uint8_t out[HA8_DF_LEN])
{
	if (!ha8_color_df(mode, now, out)) {
		return false;
	}
	switch (v) {
	case 0: /* the pairs' corners swapped (first and second of each pair) */
		for (unsigned i = HA8_SCR_AT; i + 1 < HA8_DF_LEN; i += 2) {
			uint8_t t = out[i];
			out[i] = out[i + 1];
			out[i + 1] = t;
		}
		break;
	case 1: /* the white trim on the triples' order read as BGR */
		if (mode == HA8_COLOR_D65) {
			out[49] = 0xEF; out[53] = 0xFF;
		} else {
			out[0] ^= 1;
		}
		break;
	case 2: /* the repeat at 19-30 not kept */
		for (unsigned i = HA8_SCR_MIRROR; i < HA8_SCR_AT; i++) out[i] = now[i];
		break;
	case 3: /* byte 0 left as read */
		out[0] = now[0];
		break;
	case 4: /* bytes 1-18 lost */
		memset(out + 1, 0, 18);
		break;
	}
	return true;
}

int
main(void)
{
	uint8_t now[HA8_DF_LEN], out[HA8_DF_LEN];
	const uint32_t modes[3] = { HA8_COLOR_D65, HA8_COLOR_NATIVE, HA8_COLOR_BYPASS };
	unsigned checks = 0;

	had(now);
	for (unsigned m = 0; m < 3; m++) {
		memset(out, 0xAA, sizeof(out));
		CHECK(ha8_color_df(modes[m], now, out), "mode %s builds a DF", ha8_color_name(modes[m]));
		unsigned n = problems(modes[m], now, out, true);
		CHECK(n == 0, "mode %s: %u problems against the layout by hand", ha8_color_name(modes[m]), n);
		CHECK(ha8_scr_identity(out, modes[m] == HA8_COLOR_D65), "mode %s: the SCR is the identity (white aside in d65)",
		    ha8_color_name(modes[m]));
		CHECK(modes[m] != HA8_COLOR_D65 || !ha8_scr_identity(out, false), "d65: white is not where it is");
		checks += 4;
	}
	CHECK(!ha8_color_df(HA8_COLOR_ASIS, now, out), "panel_color=0 sends nothing");
	CHECK(!ha8_color_df(7, now, out), "an unknown mode sends nothing");
	checks += 2;
	for (unsigned i = 0; i < HA8_CORNERS; i++) {
		for (unsigned c = 0; c < 3; c++) {
			CHECK(ha8_scr_index((enum ha8_corner)i, c) == places[i].at[c], "corner %s channel %u at %u",
			    places[i].name, c, places[i].at[c]);
			checks++;
		}
	}
	/* every broken variant caught in at least one mode */
	for (unsigned v = 0; v < 5; v++) {
		unsigned caught = 0;

		for (unsigned m = 0; m < 3; m++) {
			memset(out, 0xAA, sizeof(out));
			if (broken(v, modes[m], now, out)) {
				caught += problems(modes[m], now, out, false) > 0;
			}
		}
		CHECK(caught > 0, "broken variant %u caught", v);
		checks++;
	}
	printf("s6e3ha8 colour: %u checks, %u failed\n", checks, failures);
	return failures ? 1 : 0;
}
