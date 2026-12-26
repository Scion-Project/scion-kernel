/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of tools/ios27/video/mfc27_frames.h (tools/mfc-frames-test.sh builds it under the sanitizers): a pool that
 * gives a released frame out again at once, as VideoToolbox's does, and a client that shows a picture some pictures
 * after it was given out: none is written again before it was shown. And the copy: every sample right, the rows' ends
 * of the target untouched, shapes that differ refused with nothing written.
 */
#include <stdio.h>
#include <stdlib.h>

#include "ios27/video/mfc27_frames.h"

static int failed;

#define CHECK(what, ok) do { if (!(ok)) { printf("FAILED: %s (line %d)\n", what, __LINE__); failed++; } } while (0)

/* pictures 0, 1, 2 ... through the ring; each is looked at `late` pictures after it was given out */
static unsigned
wrong_pictures(unsigned count, unsigned late, unsigned *most_out)
{
	enum { FRAMES = 64, PICTURES = 1000 };
	static int content[FRAMES], frame_of[PICTURES];
	bool out[FRAMES] = { false };
	struct mfc27_held held = { .count = count };
	unsigned wrong = 0, taken = 0;

	*most_out = 0;
	for (int n = 0; n < PICTURES; n++) {
		int f = 0;
		int *back;

		while (f < FRAMES && out[f]) {
			f++;
		}
		if (f == FRAMES) {
			return PICTURES;
		}
		out[f] = true;
		taken++;
		content[f] = n;
		frame_of[n] = f;
		*most_out = taken > *most_out ? taken : *most_out;
		back = mfc27_hold(&held, &content[f]);
		if (back != NULL) {
			out[back - content] = false;
			taken--;
		}
		if (n >= (int)late && content[frame_of[n - (int)late]] != n - (int)late) {
			wrong++;
		}
	}
	return wrong;
}

static void
holding(void)
{
	unsigned most;

	CHECK("1080p: 20", mfc27_held_count(1920, 1080) == 20 && mfc27_held_count(1920, 1088) == 20);
	CHECK("small: 20, not more", mfc27_held_count(176, 144) == 20 && mfc27_held_count(0, 0) == 20);
	CHECK("1440p: what 64 MB hold", mfc27_held_count(2560, 1440) == 12);
	CHECK("4K: the least", mfc27_held_count(3840, 2160) == 6);
	for (unsigned count = MFC27_HELD_LEAST; count <= MFC27_HELD_MOST; count++) {
		for (unsigned late = 0; late <= count; late++) {
			CHECK("no picture written again while held", wrong_pictures(count, late, &most) == 0);
		}
		CHECK("... and one is, just after", wrong_pictures(count, count + 1, &most) > 0);
		CHECK("no more frames than held and one", most == count + 1);
	}
	CHECK("a client 12 pictures behind: wrong with 6", wrong_pictures(6, 12, &most) > 0);
	CHECK("... right with 20", wrong_pictures(20, 12, &most) == 0);

	struct mfc27_held unset = { .count = 0 };
	int x;

	CHECK("a ring that is not set holds nothing", mfc27_hold(&unset, &x) == &x);
	unset.count = MFC27_HELD_MOST + 1;
	CHECK("... nor one set too large", mfc27_hold(&unset, &x) == &x);
}

static void
picture(size_t width, size_t height, size_t from_row, size_t to_row)
{
	struct mfc27_plane from[2] = { { NULL, from_row, width, height }, { NULL, from_row, width / 2, height / 2 } };
	struct mfc27_plane to[2] = { { NULL, to_row, width, height }, { NULL, to_row, width / 2, height / 2 } };
	bool right = true;

	for (unsigned i = 0; i < 2; i++) {
		from[i].base = malloc(from_row * from[i].height);
		to[i].base = malloc(to_row * to[i].height);
		for (size_t n = 0; n < from_row * from[i].height; n++) {
			from[i].base[n] = (uint8_t)((n * 31 + n / 251 + i) % 253);
		}
		memset(to[i].base, 0xfe, to_row * to[i].height);
	}
	CHECK("a picture of one shape is copied", mfc27_copy(to, from));
	for (unsigned i = 0; i < 2; i++) {
		for (size_t y = 0; y < to[i].height; y++) {
			for (size_t x = 0; x < to_row; x++) {
				right = right && to[i].base[y * to_row + x] == (x < width ? from[i].base[y * from_row + x] : 0xfe);
			}
		}
	}
	CHECK("every sample, and nothing past a row's end", right);

	/* shapes that are not one: nothing is written */
	for (unsigned what = 0; what < 8; what++) {
		struct mfc27_plane a[2] = { to[0], to[1] }, b[2] = { from[0], from[1] };
		bool same = true;

		switch (what) {
		case 0: a[0].width--; break;
		case 1: a[1].height--; break;
		case 2: a[1].row = width - 1; break;
		case 3: b[1].row = width - 1; break;
		case 4: a[1].base = NULL; break;
		case 5: b[0].base = NULL; break;
		case 6: a[0].height = b[0].height = 0; break;
		case 7: a[1].width = b[1].width = 0; break;
		}
		memset(to[0].base, 0xfe, to_row * height);
		CHECK("another shape is refused", !mfc27_copy(a, b));
		for (size_t n = 0; n < to_row * height; n++) {
			same = same && to[0].base[n] == 0xfe;
		}
		CHECK("... with nothing written", same);
	}
	for (unsigned i = 0; i < 2; i++) {
		free(from[i].base);
		free(to[i].base);
	}
}

int
main(void)
{
	holding();
	picture(64, 32, 64, 64);
	picture(176, 144, 176, 192);
	picture(180, 146, 192, 180);
	picture(854, 482, 864, 896);
	if (failed != 0) {
		printf("mfc_frames_test: %d FAILED\n", failed);
		return 1;
	}
	printf("mfc_frames_test: pictures stay held until they were shown, and are copied whole\n");
	return 0;
}
