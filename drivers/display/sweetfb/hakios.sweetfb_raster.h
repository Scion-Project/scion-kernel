/* SPDX-License-Identifier: MIT-0 */
/*
 * Portable CPU rasterizer primitives for the first Frankel software-rendered UI.
 *
 * The surface describes a caller-owned, 32-bit framebuffer. Channel masks are
 * supplied by the framebuffer discovery layer; this code never guesses the
 * Pixel 10's ABL format, address, stride, or mapping. Pixels are native-endian
 * 32-bit words. Source images passed to blit are canonical ARGB8888 words.
 *
 * This header has no XNU dependencies and is host-testable. It does not map
 * physical memory, discover ABL state, program the DPU, or present a frame.
 */
#ifndef HAKIOS_SWEETFB_RASTER_H
#define HAKIOS_SWEETFB_RASTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct hsr_surface {
	uint8_t *pixels;
	size_t length;
	uint32_t width;
	uint32_t height;
	uint32_t stride;       /* bytes, including row padding */
	uint32_t red_mask;
	uint32_t green_mask;
	uint32_t blue_mask;
	uint32_t alpha_mask;   /* zero means opaque X channel */
};

struct hsr_rect {
	int32_t x;
	int32_t y;
	uint32_t width;
	uint32_t height;
};

struct hsr_damage {
	bool valid;
	struct hsr_rect bounds; /* union of all changed pixels since last take */
};

struct hsr_image {
	const uint32_t *pixels; /* canonical 0xAARRGGBB */
	size_t length;          /* bytes */
	uint32_t width;
	uint32_t height;
	uint32_t stride;        /* pixels, including row padding */
};

static inline bool
hsr_size_mul(size_t a, size_t b, size_t *out)
{
	return !__builtin_mul_overflow(a, b, out);
}

static inline bool
hsr_channel_shift(uint32_t mask, unsigned *shift)
{
	unsigned n = 0;
	if (mask == 0) {
		return false;
	}
	while ((mask & 1u) == 0) {
		mask >>= 1;
		n++;
	}
	if (mask != 0xffu || (n & 7u) != 0 || n > 24) {
		return false;
	}
	*shift = n;
	return true;
}

static inline bool
hsr_surface_valid(const struct hsr_surface *s)
{
	size_t row_bytes, total;
	unsigned rs, gs, bs, as = 0;
	uint32_t used;
	if (s == NULL || s->pixels == NULL || s->width == 0 || s->height == 0) {
		return false;
	}
	if (!hsr_channel_shift(s->red_mask, &rs) ||
	    !hsr_channel_shift(s->green_mask, &gs) ||
	    !hsr_channel_shift(s->blue_mask, &bs)) {
		return false;
	}
	if (s->alpha_mask != 0 && !hsr_channel_shift(s->alpha_mask, &as)) {
		return false;
	}
	used = s->red_mask | s->green_mask | s->blue_mask | s->alpha_mask;
	if ((s->red_mask & s->green_mask) || (s->red_mask & s->blue_mask) ||
	    (s->green_mask & s->blue_mask) ||
	    (s->alpha_mask & (s->red_mask | s->green_mask | s->blue_mask)) ||
	    used == 0) {
		return false;
	}
	if (!hsr_size_mul((size_t)s->width, 4u, &row_bytes) ||
	    (size_t)s->stride < row_bytes ||
	    !hsr_size_mul((size_t)s->height, (size_t)s->stride, &total)) {
		return false;
	}
	return total <= s->length;
}

static inline uint8_t
hsr_component(uint32_t argb, unsigned shift)
{
	return (uint8_t)(argb >> shift);
}

static inline uint32_t
hsr_pack(const struct hsr_surface *s, uint32_t argb)
{
	unsigned rs, gs, bs, as = 0;
	uint32_t v;
	(void)hsr_channel_shift(s->red_mask, &rs);
	(void)hsr_channel_shift(s->green_mask, &gs);
	(void)hsr_channel_shift(s->blue_mask, &bs);
	v = ((uint32_t)hsr_component(argb, 16) << rs) |
	    ((uint32_t)hsr_component(argb, 8) << gs) |
	    ((uint32_t)hsr_component(argb, 0) << bs);
	if (s->alpha_mask != 0) {
		(void)hsr_channel_shift(s->alpha_mask, &as);
		v |= ((argb >> 24) & 0xffu) << as;
	}
	return v;
}

static inline uint32_t
hsr_unpack(const struct hsr_surface *s, uint32_t pixel)
{
	unsigned rs, gs, bs, as = 0;
	uint32_t a = 0xffu;
	(void)hsr_channel_shift(s->red_mask, &rs);
	(void)hsr_channel_shift(s->green_mask, &gs);
	(void)hsr_channel_shift(s->blue_mask, &bs);
	if (s->alpha_mask != 0) {
		(void)hsr_channel_shift(s->alpha_mask, &as);
		a = (pixel >> as) & 0xffu;
	}
	return (a << 24) |
	       (((pixel >> rs) & 0xffu) << 16) |
	       (((pixel >> gs) & 0xffu) << 8) |
	       ((pixel >> bs) & 0xffu);
}

static inline uint32_t
hsr_blend(uint32_t src, uint32_t dst)
{
	uint32_t a = src >> 24;
	uint32_t inv = 255u - a;
	uint32_t r = (((src >> 16) & 0xffu) * a + ((dst >> 16) & 0xffu) * inv + 127u) / 255u;
	uint32_t g = (((src >> 8) & 0xffu) * a + ((dst >> 8) & 0xffu) * inv + 127u) / 255u;
	uint32_t b = ((src & 0xffu) * a + (dst & 0xffu) * inv + 127u) / 255u;
	return 0xff000000u | (r << 16) | (g << 8) | b;
}

static inline bool
hsr_clip_rect(const struct hsr_surface *s, struct hsr_rect in, struct hsr_rect *out)
{
	int64_t left = in.x, top = in.y;
	int64_t right = left + (int64_t)in.width;
	int64_t bottom = top + (int64_t)in.height;
	if (in.width == 0 || in.height == 0 || right <= 0 || bottom <= 0 ||
	    left >= (int64_t)s->width || top >= (int64_t)s->height) {
		return false;
	}
	if (left < 0) left = 0;
	if (top < 0) top = 0;
	if (right > (int64_t)s->width) right = s->width;
	if (bottom > (int64_t)s->height) bottom = s->height;
	out->x = (int32_t)left;
	out->y = (int32_t)top;
	out->width = (uint32_t)(right - left);
	out->height = (uint32_t)(bottom - top);
	return true;
}

static inline void
hsr_damage_add(struct hsr_damage *d, struct hsr_rect r)
{
	int64_t l, t, rr, bb, ol, ot, orr, ob;
	if (d == NULL || r.width == 0 || r.height == 0) return;
	if (!d->valid) {
		d->bounds = r;
		d->valid = true;
		return;
	}
	l = r.x; t = r.y; rr = l + r.width; bb = t + r.height;
	ol = d->bounds.x; ot = d->bounds.y;
	orr = ol + d->bounds.width; ob = ot + d->bounds.height;
	if (l < ol) ol = l;
	if (t < ot) ot = t;
	if (rr > orr) orr = rr;
	if (bb > ob) ob = bb;
	d->bounds.x = (int32_t)ol;
	d->bounds.y = (int32_t)ot;
	d->bounds.width = (uint32_t)(orr - ol);
	d->bounds.height = (uint32_t)(ob - ot);
}

/* Take and clear accumulated damage. Returns false when no pixels changed. */
static inline bool
hsr_damage_take(struct hsr_damage *d, struct hsr_rect *out)
{
	if (d == NULL || out == NULL || !d->valid) return false;
	*out = d->bounds;
	d->valid = false;
	return true;
}

static inline uint32_t
hsr_load_pixel(const struct hsr_surface *s, uint32_t x, uint32_t y)
{
	uint32_t v;
	memcpy(&v, s->pixels + (size_t)y * s->stride + (size_t)x * 4u, sizeof(v));
	return v;
}

static inline void
hsr_store_pixel(struct hsr_surface *s, uint32_t x, uint32_t y, uint32_t v)
{
	memcpy(s->pixels + (size_t)y * s->stride + (size_t)x * 4u, &v, sizeof(v));
}

/* Fill a clipped rectangle with canonical ARGB8888, blending when alpha < 255. */
static inline bool
hsr_fill_rect(struct hsr_surface *s, struct hsr_rect rect, uint32_t argb, struct hsr_damage *damage)
{
	struct hsr_rect c;
	uint32_t x, y, a = argb >> 24;
	if (!hsr_surface_valid(s) || !hsr_clip_rect(s, rect, &c) || a == 0) return false;
	for (y = (uint32_t)c.y; y < (uint32_t)c.y + c.height; y++) {
		for (x = (uint32_t)c.x; x < (uint32_t)c.x + c.width; x++) {
			uint32_t out = argb;
			if (a != 255u) out = hsr_blend(argb, hsr_unpack(s, hsr_load_pixel(s, x, y)));
			hsr_store_pixel(s, x, y, hsr_pack(s, out));
		}
	}
	hsr_damage_add(damage, c);
	return true;
}

/* Copy an unscaled canonical ARGB8888 source rectangle, clipping both surfaces. */
static inline bool
hsr_blit(struct hsr_surface *dst, int32_t dx, int32_t dy,
    const struct hsr_image *src, uint32_t sx, uint32_t sy, uint32_t width, uint32_t height,
    struct hsr_damage *damage)
{
	int64_t left = dx, top = dy;
	uint64_t sw, sh, skip_x = 0, skip_y = 0;
	size_t source_stride_bytes, source_bytes;
	uint32_t x, y;
	uint32_t min_x = 0, min_y = 0, max_x = 0, max_y = 0;
	bool wrote = false;
	if (!hsr_surface_valid(dst) || src == NULL || src->pixels == NULL ||
	    src->width == 0 || src->height == 0 || width == 0 || height == 0 ||
	    src->stride < src->width ||
	    !hsr_size_mul((size_t)src->stride, sizeof(uint32_t), &source_stride_bytes) ||
	    !hsr_size_mul((size_t)src->height, source_stride_bytes, &source_bytes)) {
		return false;
	}
	if (source_bytes > src->length || sx >= src->width || sy >= src->height) return false;
	sw = src->width - sx;
	sh = src->height - sy;
	if (width > sw) width = (uint32_t)sw;
	if (height > sh) height = (uint32_t)sh;
	if (left < 0) { skip_x = (uint64_t)(-left); left = 0; }
	if (top < 0) { skip_y = (uint64_t)(-top); top = 0; }
	if (skip_x >= width || skip_y >= height || left >= dst->width || top >= dst->height) return false;
	if (width - skip_x > (uint64_t)dst->width - (uint64_t)left)
		width = (uint32_t)((uint64_t)dst->width - (uint64_t)left + skip_x);
	if (height - skip_y > (uint64_t)dst->height - (uint64_t)top)
		height = (uint32_t)((uint64_t)dst->height - (uint64_t)top + skip_y);
	width -= (uint32_t)skip_x;
	height -= (uint32_t)skip_y;
	if (width == 0 || height == 0) return false;
	for (y = 0; y < height; y++) {
		for (x = 0; x < width; x++) {
			uint32_t pixel = src->pixels[(size_t)(sy + (uint32_t)skip_y + y) * src->stride + sx + (uint32_t)skip_x + x];
			uint32_t a = pixel >> 24;
			uint32_t px = (uint32_t)left + x, py = (uint32_t)top + y;
			if (a == 0) continue;
			if (a != 255u) pixel = hsr_blend(pixel, hsr_unpack(dst, hsr_load_pixel(dst, px, py)));
			hsr_store_pixel(dst, px, py, hsr_pack(dst, pixel));
			if (!wrote) {
				min_x = max_x = px;
				min_y = max_y = py;
				wrote = true;
			} else {
				if (px < min_x) min_x = px;
				if (py < min_y) min_y = py;
				if (px > max_x) max_x = px;
				if (py > max_y) max_y = py;
			}
		}
	}
	/* A fully transparent source changes no framebuffer pixels and creates no damage. */
	if (!wrote) return false;
	hsr_damage_add(damage, (struct hsr_rect){(int32_t)min_x, (int32_t)min_y,
	    max_x - min_x + 1u, max_y - min_y + 1u});
	return true;
}

#endif /* HAKIOS_SWEETFB_RASTER_H */
