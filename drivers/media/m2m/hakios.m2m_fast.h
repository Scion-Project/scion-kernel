/* SPDX-License-Identifier: MIT-0 */
/*
 * The memory-to-memory scaler's fast way for 8-bit Y'CbCr that keeps its range (hakios.m2m_core.h has the plain one, and
 * includes this file): what the camera preview, the video rotation and the thumbnails ask for. Included by
 * hakios.m2m_core.h only.
 *
 * Which source column a sample comes from depends only on its place along one side of the destination, and which source row
 * only on its place along the other: a transform turns by quarters, it never slants. So each source row is filtered once
 * across, 8 samples at a time (m2m_filter_row), the last few filtered rows are kept, and a line of the destination is two of
 * them mixed (m2m_mix_line), or the sum of the box's. The plain loops do the same sums for every sample on its own; here
 * they are taken in another order, without rounding in between, so the bytes are the same: tools/m2m/m2m_fast_test.c
 * compares them. A turned picture is made of lines written aside, 32 at a time, and transposed (m2m_turn_out).
 *
 * Whoever wants it gives it three things before including hakios.m2m_core.h: <arm_neon.h>, and memory to work in,
 * M2M_ALLOC(bytes) and M2M_FREE(pointer, bytes). Without them, or when M2M_ALLOC gives NULL, or for a picture under 32
 * bytes wide, the plain loops do the work.
 *
 * From danstronics/ios27-s9plus-exynos (25 December 2026), written for a Galaxy S9+ and run there; taken apart into the
 * functions below here.
 */
#ifndef HAKIOS_M2M_FAST_H
#define HAKIOS_M2M_FAST_H

#ifdef M2M_ALLOC
#define M2M_HAS_FAST    1

#define M2M_RING        8u      /* filtered rows kept (a power of two; two neighbours never share a place) */
#define M2M_TURN        32u     /* lines written aside before they are turned */

enum { M2M_WAY_ONE, M2M_WAY_TWO, M2M_WAY_BY_HAND };

struct m2m_group {              /* 8 samples of a filtered row: which bytes of the source row, and the second's weight */
	uint8_t ia[8], ib[8], f[8];     /* ia, ib: from base */
	uint32_t base;
	uint32_t way;                   /* the bytes lie within 16 (one table), within 32 (two), or wider apart */
};

struct m2m_fast {
	uint8_t *mem;
	size_t total;
	struct m2m_group *group;        /* e8 / 8 for each tap across */
	uint32_t *oa, *ob;              /* e8 for each tap across: the two source bytes of a sample, from the row's start */
	uint8_t *f;                     /* e8 for each tap across: the second one's weight */
	uint8_t *ring;                  /* M2M_RING filtered rows: 16 bits a sample with one tap across, else 32 */
	uint32_t *acc;                  /* the box's sum over the rows */
	uint8_t *out;                   /* the line being made; M2M_TURN of them for a turn */
	size_t z_line;
	int64_t held[M2M_RING];         /* the source row in each place of the ring, -1 none */
	uint32_t inner, outer;          /* samples along a line of work, and lines: k and i swapped in a turn */
	uint32_t e1, e8;                /* bytes of a line, and rounded up to 8 */
	int turned, straight;           /* straight: a line is a run of source bytes as they are */
};

static inline int64_t
m2m_clamp(int64_t v, int64_t lo, int64_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* The box's tap t of n, from the middle, along an axis of step k (as in m2m_sample). */
static inline int64_t
m2m_tap_offset(uint32_t t, uint32_t n, int64_t k)
{
	return n == 1 ? 0 : ((int64_t)(2 * t + 1) - (int64_t)n) * (k / (2 * (int64_t)n));
}

/* One source row filtered across: a * (256 - f) + b * f for every sample, summed over the taps. */
static inline void
m2m_filter_row(const struct m2m_fast *w, const uint8_t *row, uint32_t taps, void *line)
{
	const struct m2m_group *q = w->group;
	uint16_t *o16 = (uint16_t *)line;
	uint32_t *o32 = (uint32_t *)line;

	for (uint32_t t = 0; t < taps; t++) {
		const uint32_t *oa = w->oa + (size_t)t * w->e8, *ob = w->ob + (size_t)t * w->e8;
		for (uint32_t e = 0; e < w->e8; e += 8, q++) {
			uint8x8_t a, b, f = vld1_u8(q->f);
			if (q->way == M2M_WAY_ONE) {
				uint8x16_t s = vld1q_u8(row + q->base);
				a = vqtbl1_u8(s, vld1_u8(q->ia));
				b = vqtbl1_u8(s, vld1_u8(q->ib));
			} else if (q->way == M2M_WAY_TWO) {
				uint8x16x2_t s = { { vld1q_u8(row + q->base), vld1q_u8(row + q->base + 16) } };
				a = vqtbl2_u8(s, vld1_u8(q->ia));
				b = vqtbl2_u8(s, vld1_u8(q->ib));
			} else {
				uint8_t ta[8], tb[8];
				for (unsigned i = 0; i < 8; i++) {
					ta[i] = row[oa[e + i]];
					tb[i] = row[ob[e + i]];
				}
				a = vld1_u8(ta);
				b = vld1_u8(tb);
			}
			uint16x8_t v = vmlsl_u8(vmlal_u8(vshll_n_u8(a, 8), b, f), a, f);        /* at most 255 * 256 */
			if (taps == 1) {
				vst1q_u16(o16 + e, v);
			} else if (t == 0) {
				vst1q_u32(o32 + e, vmovl_u16(vget_low_u16(v)));
				vst1q_u32(o32 + e + 4, vmovl_u16(vget_high_u16(v)));
			} else {
				vst1q_u32(o32 + e, vaddw_u16(vld1q_u32(o32 + e), vget_low_u16(v)));
				vst1q_u32(o32 + e + 4, vaddw_u16(vld1q_u32(o32 + e + 4), vget_high_u16(v)));
			}
		}
	}
}

/* Two filtered rows mixed into a line of bytes: one tap each way. Rounded twice, as the plain loops do. */
static inline void
m2m_mix_line(const uint16_t *s0, const uint16_t *s1, uint32_t fy, uint32_t e8, uint8_t *o)
{
	uint16_t w0 = (uint16_t)(256 - fy), w1 = (uint16_t)fy;

	for (uint32_t e = 0; e < e8; e += 8) {
		uint16x8_t a = vld1q_u16(s0 + e), b = vld1q_u16(s1 + e);
		uint32x4_t lo = vmlal_n_u16(vmull_n_u16(vget_low_u16(a), w0), vget_low_u16(b), w1);
		uint32x4_t hi = vmlal_n_u16(vmull_n_u16(vget_high_u16(a), w0), vget_high_u16(b), w1);
		uint16x8_t v = vcombine_u16(vrshrn_n_u32(lo, 8), vrshrn_n_u32(hi, 8));
		vst1_u8(o + e, vrshrn_n_u16(v, 8));
	}
}

/* The same into the box's sum: at most 16 x 16 taps of 255 * 65536, which 32 bits hold. wide: 32 bits a sample. */
static inline void
m2m_add_line(const uint8_t *h0, const uint8_t *h1, int wide, uint32_t fy, uint32_t e8, int first, uint32_t *acc)
{
	for (uint32_t e = 0; e < e8; e += 4) {
		uint32x4_t a, b, v;
		if (wide) {
			a = vld1q_u32((const uint32_t *)(const void *)h0 + e);
			b = vld1q_u32((const uint32_t *)(const void *)h1 + e);
		} else {
			a = vmovl_u16(vld1_u16((const uint16_t *)(const void *)h0 + e));
			b = vmovl_u16(vld1_u16((const uint16_t *)(const void *)h1 + e));
		}
		v = vmlaq_n_u32(vmulq_n_u32(a, 256 - fy), b, fy);
		vst1q_u32(acc + e, first ? v : vaddq_u32(vld1q_u32(acc + e), v));
	}
}

/* 8 x 8 bytes */
static inline void
m2m_transpose8(const uint8_t *s, size_t sr, uint8_t *d, size_t dr)
{
	uint8x16_t r04 = vcombine_u8(vld1_u8(s), vld1_u8(s + 4 * sr));
	uint8x16_t r15 = vcombine_u8(vld1_u8(s + sr), vld1_u8(s + 5 * sr));
	uint8x16_t r26 = vcombine_u8(vld1_u8(s + 2 * sr), vld1_u8(s + 6 * sr));
	uint8x16_t r37 = vcombine_u8(vld1_u8(s + 3 * sr), vld1_u8(s + 7 * sr));
	/* rows 0 2 4 6 and 1 3 5 7 interleaved until each half register is a column */
	uint8x16_t a = vzip1q_u8(r04, r26), a2 = vzip2q_u8(r04, r26), b = vzip1q_u8(r15, r37), b2 = vzip2q_u8(r15, r37);
	uint8x16_t c = vzip1q_u8(a, b), c2 = vzip2q_u8(a, b), e = vzip1q_u8(a2, b2), e2 = vzip2q_u8(a2, b2);
	/* c: rows 0-3 of columns 0-3, c2: of 4-7; e, e2: rows 4-7 */
	uint32x4x2_t lo = vzipq_u32(vreinterpretq_u32_u8(c), vreinterpretq_u32_u8(e));
	uint32x4x2_t hi = vzipq_u32(vreinterpretq_u32_u8(c2), vreinterpretq_u32_u8(e2));
	uint8x16_t o[4] = { vreinterpretq_u8_u32(lo.val[0]), vreinterpretq_u8_u32(lo.val[1]),
		            vreinterpretq_u8_u32(hi.val[0]), vreinterpretq_u8_u32(hi.val[1]) };

	for (unsigned i = 0; i < 4; i++) {
		vst1_u8(d + 2 * i * dr, vget_low_u8(o[i]));
		vst1_u8(d + (2 * i + 1) * dr, vget_high_u8(o[i]));
	}
}

/* 4 x 4 pairs of bytes */
static inline void
m2m_transpose4x2(const uint8_t *s, size_t sr, uint8_t *d, size_t dr)
{
	uint16x4_t r0 = vreinterpret_u16_u8(vld1_u8(s)), r1 = vreinterpret_u16_u8(vld1_u8(s + sr));
	uint16x4_t r2 = vreinterpret_u16_u8(vld1_u8(s + 2 * sr)), r3 = vreinterpret_u16_u8(vld1_u8(s + 3 * sr));
	uint16x4x2_t a = vzip_u16(r0, r2), b = vzip_u16(r1, r3);
	uint16x4x2_t c = vzip_u16(a.val[0], b.val[0]), e = vzip_u16(a.val[1], b.val[1]);

	vst1_u8(d, vreinterpret_u8_u16(c.val[0]));
	vst1_u8(d + dr, vreinterpret_u8_u16(c.val[1]));
	vst1_u8(d + 2 * dr, vreinterpret_u8_u16(e.val[0]));
	vst1_u8(d + 3 * dr, vreinterpret_u8_u16(e.val[1]));
}

/* n lines of `inner` samples each, sr bytes apart, become n columns of the destination. */
static inline void
m2m_turn_out(const uint8_t *s, size_t sr, uint32_t n, uint32_t inner, unsigned comps, uint8_t *d, size_t dr)
{
	const uint32_t b = comps == 1 ? 8 : 4;

	for (uint32_t p0 = 0; p0 < inner; p0 += 32) {           /* 32 rows of the destination at a time: they stay cached */
		uint32_t p1 = inner - p0 > 32 ? p0 + 32 : inner;
		for (uint32_t q = 0; q < n; q += b) {
			for (uint32_t p = p0; p < p1; p += b) {
				const uint8_t *from = s + q * sr + (size_t)p * comps;
				uint8_t *to = d + p * dr + (size_t)q * comps;
				if (q + b <= n && p + b <= p1) {
					if (comps == 1) {
						m2m_transpose8(from, sr, to, dr);
					} else {
						m2m_transpose4x2(from, sr, to, dr);
					}
					continue;
				}
				for (uint32_t y = 0; y < b && q + y < n; y++) {
					for (uint32_t x = 0; x < b && p + x < p1; x++) {
						M2M_COPY(to + x * dr + (size_t)y * comps, from + y * sr + (size_t)x * comps, comps);
					}
				}
			}
		}
	}
}

/* Where each group of 8 reads: a table of 16 bytes, of 32, or one by one. A read never leaves the row. */
static inline void
m2m_fast_group(struct m2m_group *q, const uint32_t *ta, const uint32_t *tb, const uint8_t *tf, uint32_t row_bytes)
{
	uint32_t lo = ~0u, hi = 0;

	for (unsigned i = 0; i < 8; i++) {
		lo = ta[i] < lo ? ta[i] : lo;
		lo = tb[i] < lo ? tb[i] : lo;
		hi = ta[i] > hi ? ta[i] : hi;
		hi = tb[i] > hi ? tb[i] : hi;
		q->f[i] = tf[i];
	}
	uint32_t b16 = lo + 16 <= row_bytes ? lo : row_bytes - 16, b32 = lo + 32 <= row_bytes ? lo : row_bytes - 32;
	q->way = hi - b16 < 16 ? M2M_WAY_ONE : hi - b32 < 32 ? M2M_WAY_TWO : M2M_WAY_BY_HAND;
	q->base = q->way == M2M_WAY_ONE ? b16 : b32;
	for (unsigned i = 0; i < 8; i++) {
		q->ia[i] = q->way == M2M_WAY_BY_HAND ? 0 : (uint8_t)(ta[i] - q->base);
		q->ib[i] = q->way == M2M_WAY_BY_HAND ? 0 : (uint8_t)(tb[i] - q->base);
	}
}

/* The source bytes and weights of every sample along a line. */
static inline void
m2m_fast_columns(struct m2m_fast *w, const struct m2m_job *j, int chroma, const struct m2m_geom *g, uint32_t i0, uint32_t k0)
{
	const uint32_t comps = chroma ? 2 : 1, row_bytes = j->src.plane[chroma].width * comps;

	for (uint32_t t = 0; t < g->nx; t++) {
		uint32_t *ta = w->oa + (size_t)t * w->e8, *tb = w->ob + (size_t)t * w->e8;
		uint8_t *tf = w->f + (size_t)t * w->e8;
		int64_t ox = m2m_tap_offset(t, g->nx, g->kx);
		for (uint32_t p = 0, e = 0; p < w->inner; p++) {
			int64_t x, y;
			m2m_index_at(j, g, chroma, w->turned ? i0 : i0 + p, w->turned ? k0 + p : k0, ox, 0, &x, &y);
			int64_t x0 = m2m_floor32(x);
			for (uint32_t c = 0; c < comps; c++, e++) {
				ta[e] = (uint32_t)m2m_clamp(x0, g->lo_x, g->hi_x) * comps + c;
				tb[e] = (uint32_t)m2m_clamp(x0 + 1, g->lo_x, g->hi_x) * comps + c;
				tf[e] = (uint8_t)((x >> 24) & 0xff);
				w->straight &= tf[e] == 0 && ta[e] == ta[0] + e;
			}
		}
		for (uint32_t e = w->e1; e < w->e8; e++) {      /* the last group's rest: made, never written out */
			ta[e] = tb[e] = ta[w->e1 - 1];
			tf[e] = 0;
		}
		for (uint32_t e = 0; e < w->e8; e += 8) {
			m2m_fast_group(&w->group[(size_t)t * (w->e8 / 8) + e / 8], ta + e, tb + e, tf + e, row_bytes);
		}
	}
}

/* A source row filtered across, from the ring if it is still there. */
static inline const uint8_t *
m2m_fast_row(struct m2m_fast *w, const struct m2m_plane *sp, uint32_t taps, int64_t row)
{
	unsigned slot = (unsigned)row & (M2M_RING - 1);
	uint8_t *line = w->ring + (size_t)slot * w->z_line;

	if (w->held[slot] != row) {
		m2m_filter_row(w, sp->base + (size_t)row * sp->bytes_per_row, taps, line);
		w->held[slot] = row;
	}
	return line;
}

static inline int
m2m_fast_setup(struct m2m_fast *w, const struct m2m_geom *g, unsigned comps)
{
	const uint32_t nx = g->nx, n = g->nx * g->ny;

	w->e1 = w->inner * comps;
	w->e8 = (w->e1 + 7) & ~7u;
	w->straight = n == 1 && !w->turned;
	w->z_line = (size_t)w->e8 * (nx == 1 ? sizeof(uint16_t) : sizeof(uint32_t));
	for (unsigned i = 0; i < M2M_RING; i++) {
		w->held[i] = -1;
	}
	const size_t z_group = (size_t)(w->e8 / 8) * nx * sizeof(struct m2m_group), z_off = (size_t)w->e8 * nx * sizeof(uint32_t);
	const size_t z_acc = n == 1 ? 0 : (size_t)w->e8 * sizeof(uint32_t), z_f = (size_t)w->e8 * nx;
	const size_t z_out = (size_t)w->e8 * (w->turned ? M2M_TURN : 1);
	w->total = z_group + 2 * z_off + w->z_line * M2M_RING + z_acc + z_f + z_out;
	w->mem = (uint8_t *)M2M_ALLOC(w->total);
	if (w->mem == NULL) {
		return 0;
	}
	/* widest first: every part stays aligned */
	w->group = (struct m2m_group *)(void *)w->mem;
	w->oa = (uint32_t *)(void *)(w->mem + z_group);
	w->ob = w->oa + (size_t)w->e8 * nx;
	w->acc = w->ob + (size_t)w->e8 * nx;
	w->ring = (uint8_t *)w->acc + z_acc;
	w->f = w->ring + w->z_line * M2M_RING;
	w->out = w->f + z_f;
	return 1;
}

/* The destination samples [i0, i1) x [k0, k1) of one 8-bit plane, its codes kept as they are. 0: not done, nothing
 * written: the plain loops do it. */
static inline int
m2m_run_plane_fast(const struct m2m_job *j, int chroma, const struct m2m_geom *g, uint32_t i0, uint32_t i1, uint32_t k0,
    uint32_t k1)
{
	const struct m2m_plane *sp = &j->src.plane[chroma], *dp = &j->dst.plane[chroma];
	const unsigned comps = chroma ? 2 : 1;
	const uint32_t n = g->nx * g->ny;
	struct m2m_fast w;

	if (i0 >= i1 || k0 >= k1) {
		return 1;
	}
	if ((size_t)sp->width * comps < 32 || g->hi_x < g->lo_x || g->hi_y < g->lo_y) {
		return 0;
	}
	w.turned = (g->transform & M2M_XF_ROTATE_90) != 0;
	w.inner = w.turned ? k1 - k0 : i1 - i0;
	w.outer = w.turned ? i1 - i0 : k1 - k0;
	if (!m2m_fast_setup(&w, g, comps)) {
		return 0;
	}
	m2m_fast_columns(&w, j, chroma, g, i0, k0);

	for (uint32_t l = 0; l < w.outer; l++) {
		uint32_t i = w.turned ? i0 + l : i0, k = w.turned ? k0 : k0 + l, aside = w.turned ? l % M2M_TURN : 0;
		uint8_t *o = w.out + (size_t)aside * w.e8, *d = dp->base + (size_t)k * dp->bytes_per_row + (size_t)i * comps;
		for (uint32_t t = 0; t < g->ny; t++) {
			int64_t x, y;
			m2m_index_at(j, g, chroma, i, k, 0, m2m_tap_offset(t, g->ny, g->ky), &x, &y);
			int64_t ya = m2m_clamp(m2m_floor32(y), g->lo_y, g->hi_y), yb = m2m_clamp(m2m_floor32(y) + 1, g->lo_y, g->hi_y);
			uint32_t fy = (uint32_t)((y >> 24) & 0xff);
			if (w.straight && fy == 0) {
				o = sp->base + (size_t)ya * sp->bytes_per_row + w.oa[0];
				continue;
			}
			const uint8_t *h0 = m2m_fast_row(&w, sp, g->nx, ya), *h1 = fy == 0 ? h0 : m2m_fast_row(&w, sp, g->nx, yb);
			if (n == 1) {
				m2m_mix_line((const uint16_t *)(const void *)h0, (const uint16_t *)(const void *)h1, fy, w.e8, o);
			} else {
				m2m_add_line(h0, h1, g->nx != 1, fy, w.e8, t == 0, w.acc);
			}
		}
		if (n != 1) {
			for (uint32_t e = 0; e < w.e1; e++) {
				o[e] = (uint8_t)((((w.acc[e] / n + 128) >> 8) + 128) >> 8);
			}
		}
		if (!w.turned) {
			M2M_COPY(d, o, w.e1);
		} else if (aside == M2M_TURN - 1 || l == w.outer - 1) {
			m2m_turn_out(w.out, w.e8, aside + 1, w.inner, comps, d - (size_t)aside * comps, dp->bytes_per_row);
		}
	}
	M2M_FREE(w.mem, w.total);
	return 1;
}

#endif /* M2M_ALLOC */
#endif /* HAKIOS_M2M_FAST_H */
