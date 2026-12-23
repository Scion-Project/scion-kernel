/* SPDX-License-Identifier: MIT-0 */
/* What camera_clean.h says. */
#include "camera_clean.h"

#if defined(__ARM_NEON) || defined(CAMERA_FAST_NEON)
#include <arm_neon.h>
#include <math.h>

#define SHARPEN         0.6f
#define NO_SHARPER      5.0f            /* levels of noise in a middle grey at which edges are not raised any more */
#define PAST            6               /* levels past what is around */

void
isp_clean_plan(struct isp_clean *c, const struct isp *isp, const struct hakios_camera_frame *f, float samples, bool video_range)
{
	static const float grey[3] = { 0.299f, 0.587f, 0.114f };
	const float gain = f->gain_unity > 0 ? (float)f->gain / f->gain_unity : 1;
	float of[3][3];         /* what Y, Cb and Cr have of each of the sensor's colours */

	for (int j = 0; j < 3; j++) {
		const float (*m)[3] = isp->ccm;

		of[0][j] = grey[0] * m[0][j] + grey[1] * m[1][j] + grey[2] * m[2][j];
		of[1][j] = (m[2][j] - of[0][j]) / 1.772f;
		of[2][j] = (m[0][j] - of[0][j]) / 1.402f;
	}
	for (int i = 0; i < 64; i++) {
		const float y = 4 * i + 2, level = fminf(fmaxf(video_range ? (y - 16) / 219 : y / 255, 0), 1);
		const float light = level <= 0.04045f ? level / 12.92f : powf((level + 0.055f) / 1.055f, 2.4f);
		const float slope = light <= 0.0031308f ? 12.92f : 1.055f / 2.4f * powf(light, 1 / 2.4f - 1);    /* the curve's there */
		float square[3] = { 0, 0, 0 };

		for (int j = 0; j < 3; j++) {
			const float all = isp->wb[j] * isp->digital;
			const float one = (isp->noise[0] * light / all * gain + isp->noise[1] * gain * gain) * all * all / (samples * (j == 1 ? 2 : 1));

			for (int k = 0; k < 3; k++) {
				square[k] += of[k][j] * of[k][j] * one;
			}
		}
		for (int k = 0; k < 3; k++) {
			/* (Cb and Cr are the mean of four pixels, which share some of their samples: half the noise is what is left) */
			c->noise[i][k] = slope * sqrtf(square[k]) * (k == 0 ? (video_range ? 219 : 255) : (video_range ? 224 : 255) * 0.5f);
		}
		c->luma[i] = (uint8_t)fminf(4 * 2 * c->noise[i][0], 255);
		c->chroma[i] = (uint8_t)fminf(3 * fmaxf(c->noise[i][1], c->noise[i][2]) + 0.5f, 127);
	}
	c->sharpen = isp->soft ? 0 : (int16_t)(32767 * SHARPEN * fmaxf(1 - c->noise[29][0] / NO_SHARPER, 0));    /* (29: 18 % grey) */
}

static uint8x16x4_t
table(const uint8_t *of)
{
	const uint8x16x4_t t = { { vld1q_u8(of), vld1q_u8(of + 16), vld1q_u8(of + 32), vld1q_u8(of + 48) } };

	return t;
}

/* 16 times the difference to the mean around it, less three quarters of what is noise of it, and more of what is not */
static int16x8_t
clearer(int16x8_t here, int16x8_t mean, uint16x8_t noise, int16x8_t sharpen)
{
	const int16x8_t most = vreinterpretq_s16_u16(noise), off = vsubq_s16(vshlq_n_s16(here, 4), mean);
	const int16x8_t small = vmaxq_s16(vminq_s16(off, most), vnegq_s16(most)), edge = vsubq_s16(off, small);

	return vaddq_s16(vaddq_s16(mean, vshrq_n_s16(small, 2)), vaddq_s16(edge, vqrdmulhq_s16(edge, sharpen)));
}

/* one line's 1 2 1 across, of the low or the high eight of sixteen */
#define ACROSS(half, before, here, after) \
	vreinterpretq_s16_u16(vaddq_u16(vaddl_u8(half(before), half(after)), vshll_n_u8(half(here), 1)))

void
isp_clean_y(const struct isp_clean *c, const uint8_t *const line[3], const uint8_t *share, uint8_t *out, uint32_t width)
{
	const uint8x16x4_t noise = table(c->luma);
	const int16x8_t sharpen = vdupq_n_s16(c->sharpen);
	const uint8x16_t past = vdupq_n_u8(PAST);

	for (uint32_t x = 0; x < width; x += 16) {
		uint8x16_t least = vdupq_n_u8(255), most = vdupq_n_u8(0);
		int16x8_t lo[3], hi[3];
		const uint8x16_t here = vld1q_u8(line[1] + x);

		for (int i = 0; i < 3; i++) {
			const uint8x16_t b = vld1q_u8(line[i] + x - 1), h = vld1q_u8(line[i] + x), a = vld1q_u8(line[i] + x + 1);

			least = vminq_u8(least, vminq_u8(vminq_u8(b, h), a));
			most = vmaxq_u8(most, vmaxq_u8(vmaxq_u8(b, h), a));
			lo[i] = ACROSS(vget_low_u8, b, h, a);
			hi[i] = ACROSS(vget_high_u8, b, h, a);
		}
		const int16x8_t mean_lo = vaddq_s16(vaddq_s16(lo[0], lo[2]), vshlq_n_s16(lo[1], 1));
		const int16x8_t mean_hi = vaddq_s16(vaddq_s16(hi[0], hi[2]), vshlq_n_s16(hi[1], 1));
		/* quarters of a level times 16ths: to 16ths of a level */
		const uint8x16_t of = vqtbl4q_u8(noise, vshrq_n_u8(here, 2));
		const uint8x8_t times = vget_low_u8(vdupq_n_u8(share[x / CLEAN_BLOCK]));
		const uint8x16_t is = vcombine_u8(
		    vqrshrun_n_s16(clearer(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(here))), mean_lo, vshrq_n_u16(vmull_u8(vget_low_u8(of), times), 2), sharpen), 4),
		    vqrshrun_n_s16(clearer(vreinterpretq_s16_u16(vmovl_u8(vget_high_u8(here))), mean_hi, vshrq_n_u16(vmull_u8(vget_high_u8(of), times), 2), sharpen), 4));

		vst1q_u8(out + x, vminq_u8(vmaxq_u8(is, vqsubq_u8(least, past)), vqaddq_u8(most, past)));
	}
}

void
isp_clean_uv(const struct isp_clean *c, const uint8_t *const line[5], const uint8_t *y, const uint8_t *share, uint8_t *out, uint32_t width)
{
	/* lines and pixels off: the eight around it, and the eight around those that are on the same lines through it */
	static const int8_t at[16][2] = { { -1, -1 }, { -1, 0 }, { -1, 1 }, { 0, -1 }, { 0, 1 }, { 1, -1 }, { 1, 0 }, { 1, 1 },
		{ -2, -2 }, { -2, 0 }, { -2, 2 }, { 0, -2 }, { 0, 2 }, { 2, -2 }, { 2, 0 }, { 2, 2 } };
	const uint8x16x4_t noise = table(c->chroma);

	for (uint32_t x = 0; x < width; x += 16) {
		const uint8x16_t here = vld1q_u8(line[2] + x), bright = vshrq_n_u8(vld1q_u8(y + x), 2);
		const uint8x8_t times = vget_low_u8(vdupq_n_u8(share[x / CLEAN_BLOCK]));
		/* (a pixel's Cb and Cr lie where its two pixels of Y do: each has its own noise from the first of them) */
		const uint8x16_t of = vqtbl4q_u8(noise, vtrn1q_u8(bright, bright));
		const uint8x16_t like = vminq_u8(vcombine_u8(vqshrn_n_u16(vmull_u8(vget_low_u8(of), times), 4),
		    vqshrn_n_u16(vmull_u8(vget_high_u8(of), times), 4)), vdupq_n_u8(127));
		int16x8_t lo = vdupq_n_s16(0), hi = lo;

		for (int i = 0; i < 16; i++) {
			const uint8x16_t is = vld1q_u8(line[2 + at[i][0]] + x + 2 * at[i][1]);
			const uint8x16_t near = vcleq_u8(vabdq_u8(is, here), like);
			const int8x16_t off = vreinterpretq_s8_u8(vandq_u8(vsubq_u8(is, here), vandq_u8(near, vrev16q_u8(near))));

			lo = vaddw_s8(lo, vget_low_s8(off));
			hi = vaddw_s8(hi, vget_high_s8(off));
		}
		lo = vaddq_s16(vreinterpretq_s16_u16(vshll_n_u8(vget_low_u8(here), 4)), lo);
		hi = vaddq_s16(vreinterpretq_s16_u16(vshll_n_u8(vget_high_u8(here), 4)), hi);
		vst1q_u8(out + x, vcombine_u8(vqrshrun_n_s16(lo, 4), vqrshrun_n_s16(hi, 4)));
	}
}

#endif
