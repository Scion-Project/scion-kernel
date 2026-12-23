/* SPDX-License-Identifier: MIT-0 */
/*
 * The memory-to-memory scaler's Y'CbCr to 'BGRA' transfer: plain C, included by hakios.m2m_core.h, whose geometry and
 * filter it uses. What iOS's JPEG and HEIF decoding asks for when it wants a picture to draw (a wallpaper, 420f to BGRA).
 *
 * Each destination pixel takes Y' at its own position and Cb Cr at the same one (sited as in the header above), filtered
 * as every other transfer is, and then ITU-T H.273's equations: with E'Y in 0 .. 1 and E'Pb E'Pr in -0.5 .. 0.5,
 *   R = Y + 2 (1 - Kr) Pr,   B = Y + 2 (1 - Kb) Pb,   G = (Y - Kr R - Kb B) / (1 - Kr - Kb)
 * Kr and Kb are the source's: matrix coefficients 1 (BT.709), 9 (BT.2020), and BT.601 (5, 6) for those and for every other
 * value, also none: an untagged picture is a JPEG's, and JFIF is BT.601. Alpha is 255. No change of primaries or of the
 * transfer function.
 */
#ifndef HAKIOS_M2M_RGB_H
#define HAKIOS_M2M_RGB_H

#define M2M_RGB_SHIFT   30

/* Factors from a filtered code (doubled, times 256, less its zero) to an 8-bit output, times 2^M2M_RGB_SHIFT. */
struct m2m_csc {
	int64_t y, r_cr, g_cb, g_cr, b_cb;
};

static inline void
m2m_csc_get(uint32_t matrix, const struct m2m_range *r, struct m2m_csc *c)
{
	int64_t kr = 2990, kb = 1140, one = 10000;      /* in ten thousandths */

	if (matrix == 1) {
		kr = 2126; kb = 722;
	} else if (matrix == 9) {
		kr = 2627; kb = 593;
	}
	int64_t unit = (int64_t)255 << M2M_RGB_SHIFT, cspan = 256 * r->c_span2;
	c->y = unit / (256 * r->y_span2);
	c->r_cr = unit / cspan * 2 * (one - kr) / one;
	c->b_cb = unit / cspan * 2 * (one - kb) / one;
	c->g_cr = -(c->r_cr * kr / (one - kr - kb));
	c->g_cb = -(c->b_cb * kb / (one - kr - kb));
}

static inline uint8_t
m2m_to8(int64_t v)
{
	v = (v + ((int64_t)1 << (M2M_RGB_SHIFT - 1))) >> M2M_RGB_SHIFT;
	return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v;
}

static inline void
m2m_run_to_bgra(const struct m2m_job *j, const struct m2m_range *sr)
{
	const struct m2m_plane *dp = &j->dst.plane[0];
	struct m2m_geom gy, gc;
	struct m2m_csc m;

	m2m_geom_get(j, 0, &gy);
	m2m_geom_get(j, 1, &gc);
	m2m_csc_get(j->matrix, sr, &m);
	for (uint32_t k = 0; k < j->dh; k++) {
		uint8_t *o = dp->base + (size_t)(j->dy + k) * dp->bytes_per_row + (size_t)j->dx * 4;
		for (uint32_t i = 0; i < j->dw; i++, o += 4) {
			int64_t px, py;
			m2m_map(&gy, j->dw, j->dh, 2 * (int64_t)i + 1, 2 * (int64_t)k + 1, &px, &py);
			int64_t y = (2 * m2m_sample(j, 0, sr->bits, 0, 1, &gy, px, py) - sr->y_black2 * 256) * m.y;
			int64_t cb = 2 * m2m_sample(j, 1, sr->bits, 0, 2, &gc, px, py) - sr->c_mid2 * 256;
			int64_t cr = 2 * m2m_sample(j, 1, sr->bits, 1, 2, &gc, px, py) - sr->c_mid2 * 256;
			o[0] = m2m_to8(y + cb * m.b_cb);
			o[1] = m2m_to8(y + cb * m.g_cb + cr * m.g_cr);
			o[2] = m2m_to8(y + cr * m.r_cr);
			o[3] = 255;
		}
	}
}

#endif /* HAKIOS_M2M_RGB_H */
