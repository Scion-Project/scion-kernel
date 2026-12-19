/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/sweetfb_rec_test.c: drivers/display/sweetfb/hakios.sweetfb_rec.h on a host, over synthetic swap records (no
 * Apple data: every record here is made up, with each build's field offsets). The reader below is the kernel's
 * (iokit/Kernel/arm/SweetFramebuffer.cpp: sweet_fb_swap_id(), present(), the brightness read), so what it finds in a
 * normalised record is what the kernel will find. Built with -DSFR_TEST_SKIP the records reach the reader unconverted,
 * which must fail (tools/sweetfb-rec-test.sh runs both).
 *   sweetfb_rec_test [seeds]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../drivers/display/sweetfb/hakios.sweetfb_rec.h"

#define REC_MAX 0x600   /* SweetFramebuffer.cpp's SWEET_FB_SWAP_REC_MAX: the user client's buffer */

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t get32(const uint8_t *r, uint32_t o) { uint32_t v; memcpy(&v, r + o, 4); return v; }
static void put32(uint8_t *r, uint32_t o, uint32_t v) { memcpy(r + o, &v, 4); }

/* the kernel's reading of a record: the iPadOS 18 / iOS 27.2 shift by its tell, then the fields */
struct seen { uint32_t id, ids[4], mask; int32_t a[4][4], b[4][4]; int bright_set; double bright; };
static struct seen
kernel_read(const uint8_t *rec)
{
	struct seen s;
	const uint32_t sh = get32(rec, 0x98) != 0 && get32(rec, 0x50) == 0 ? 0x48 : 0;
	s.id = get32(rec, 0x50 + sh);
	s.mask = get32(rec, 0x104 + sh);
	for (int l = 0; l < 4; l++) {
		s.ids[l] = get32(rec, 0x54 + sh + 4 * l);
		memcpy(s.a[l], rec + 0x64 + sh + 16 * l, 16);
		memcpy(s.b[l], rec + 0xc4 + sh + 16 * l, 16);
	}
	s.bright_set = rec[0x354];
	memcpy(&s.bright, rec + 0x35e, 8);
	return s;
}

/* a made-up frame and the record one build's IOMobileFramebuffer would make of it */
struct frame { uint32_t id, ids[4], mask; int32_t a[4][4], b[4][4]; int bright_set; double bright; };
enum build { IOS16, IPADOS18, B24B156, C24C69 };
static const size_t sizes[] = { 0x46c, 0x514, SFR_SIZE_24B156, SFR_SIZE_24C69 };

static void
make(uint8_t *rec, enum build b, const struct frame *f, unsigned seed)
{
	const uint32_t at = b == IOS16 ? 0x50 : b == C24C69 ? 0xd8 : 0x98;
	const uint32_t bs = b == C24C69 ? 0x3b4 : 0x354, bd = b == C24C69 ? 0x3be : 0x35e;
	srand(seed);
	/* the bytes no field of ours lives in carry the record's other fields: noise, except where each build's own
	 * record is zero (the shift's tell: 0x50 is zero in every record with the fields further in) */
	for (size_t i = 0; i < sizes[b]; i++) {
		rec[i] = (uint8_t)rand();
	}
	if (b != IOS16) {
		put32(rec, 0x50, 0);
	}
	if (b == IOS16) {
		memset(rec + 0x98, 0, 4);
	}
	put32(rec, at, f->id);
	for (int l = 0; l < 4; l++) {
		put32(rec, at + 4 + 4 * l, f->ids[l]);
		memcpy(rec + at + 0x14 + 16 * l, f->a[l], 16);
		memcpy(rec + at + 0x74 + 16 * l, f->b[l], 16);
	}
	put32(rec, at + 0xb4, f->mask);
	if (b == B24B156 || b == C24C69) {
		rec[bs] = (uint8_t)f->bright_set;
		memcpy(rec + bd, &f->bright, 8);
	}
}

static void
random_frame(struct frame *f)
{
	f->id = 1 + (uint32_t)(rand() % 100000);
	f->mask = (uint32_t)(rand() % 16) | 1u;
	for (int l = 0; l < 4; l++) {
		f->ids[l] = (f->mask & (1u << l)) ? 1 + (uint32_t)(rand() % 4000) : 0;
		for (int k = 0; k < 4; k++) {
			f->a[l][k] = rand() % 3000;
			f->b[l][k] = rand() % 3000;
		}
	}
	f->bright_set = rand() % 2;
	f->bright = (double)(rand() % 1000) / 7.0;
}

static int
same(const struct seen *s, const struct frame *f, int bright)
{
	if (s->id != f->id || s->mask != f->mask || memcmp(s->ids, f->ids, sizeof f->ids) ||
	    memcmp(s->a, f->a, sizeof f->a) || memcmp(s->b, f->b, sizeof f->b)) {
		return 0;
	}
	return !bright || (s->bright_set == f->bright_set && s->bright == f->bright);
}

static int
normalise(uint8_t *out, size_t outsz, const uint8_t *in, size_t insz)
{
#ifdef SFR_TEST_SKIP
	memset(out, 0, outsz);
	memcpy(out, in, insz < outsz ? insz : outsz);
	return SFR_COPIED;
#else
	return sfr_normalise(out, outsz, in, insz);
#endif
}

int
main(int argc, char **argv)
{
	const int seeds = argc > 1 ? atoi(argv[1]) : 300;
	static uint8_t in[0x1000], out[REC_MAX], plain[REC_MAX];
	for (int seed = 1; seed <= seeds; seed++) {
		struct frame f;
		srand((unsigned)seed * 7919u);
		random_frame(&f);
		for (int b = IOS16; b <= C24C69; b++) {
			make(in, (enum build)b, &f, (unsigned)seed);
			int r = normalise(out, sizeof out, in, sizes[b]);
			struct seen s = kernel_read(out);
			CHECK(same(&s, &f, b >= B24B156), "seed %d build %d: the kernel reads swap %u mask %#x layer 0 surface %u, "
			    "made swap %u mask %#x surface %u", seed, b, s.id, s.mask, s.ids[0], f.id, f.mask, f.ids[0]);
			if (b != C24C69) {
				/* the records the kernel already reads pass byte for byte */
				memset(plain, 0, sizeof plain);
				memcpy(plain, in, sizes[b] < sizeof plain ? sizes[b] : sizeof plain);
				CHECK(r == SFR_COPIED && !memcmp(out, plain, sizeof out), "seed %d build %d: not copied as it came", seed, b);
			} else {
				CHECK(r == SFR_REBUILT, "seed %d: a 24C69 record not rebuilt (%d)", seed, r);
			}
		}
	}
	/* a buffer too small for a rebuilt record is refused and left alone */
	{
		uint8_t small[0x100];
		memset(small, 0xa5, sizeof small);
		memset(in, 0x11, SFR_SIZE_24C69);
#ifndef SFR_TEST_SKIP
		CHECK(sfr_normalise(small, sizeof small, in, SFR_SIZE_24C69) == SFR_REFUSED && small[0] == 0xa5,
		    "a 0x100-byte buffer took a 24C69 record");
#endif
	}
	if (fails) {
		printf("sweetfb_rec_test: %d failures\n", fails);
		return 1;
	}
	printf("sweetfb_rec_test: %d frames x 4 builds (iOS 16, iPadOS 18, 24B156, 24C69): the kernel reads each frame as made\n", seeds);
	return 0;
}
