/* SPDX-License-Identifier: MIT-0 */
/*
 * The few of Arm's NEON functions userland/src/camera_fast.c and camera_clean.c use, a lane at a time in plain C, so that a computer without them
 * can test it, with sanitizers (tools/camera-fast-test.sh). From the descriptions in Arm's published architecture manual. That
 * they are what the real ones do is checked where both can be had: the test's pictures have one checksum, here and on Arm.
 */
#ifndef TOOLS_NEON_H
#define TOOLS_NEON_H

#include <stdint.h>
#include <string.h>

#define LANES(type, element, n) typedef struct { element l[n]; } type
LANES(int8x16_t, int8_t, 16);
LANES(int8x8_t, int8_t, 8);
LANES(uint8x8_t, uint8_t, 8);
LANES(uint8x16_t, uint8_t, 16);
LANES(int16x4_t, int16_t, 4);
LANES(int16x8_t, int16_t, 8);
LANES(uint16x4_t, uint16_t, 4);
LANES(uint16x8_t, uint16_t, 8);
LANES(int32x4_t, int32_t, 4);
LANES(uint32x4_t, uint32_t, 4);
typedef struct { uint8x8_t val[2]; } uint8x8x2_t;
typedef struct { uint8x16_t val[2]; } uint8x16x2_t;
typedef struct { uint8x16_t val[4]; } uint8x16x4_t;
typedef struct { int16x8_t val[2]; } int16x8x2_t;

/* a function of n lanes, each as `is' says of its number i */
#define EACH(result, name, arguments, n, is) static inline result name arguments \
	{ result o; for (int i = 0; i < (n); i++) { o.l[i] = (__typeof__(o.l[0]))(is); } return o; }
#define LOAD(type, name, element) static inline type name(const element *p) { type o; memcpy(&o, p, sizeof(o)); return o; }
#define STORE(type, name, element) static inline void name(element *p, type v) { memcpy(p, &v, sizeof(v)); }
#define SAME(to, name, from) static inline to name(from v) { to o; memcpy(&o, &v, sizeof(o)); return o; }

static inline int64_t
neon_within(int64_t v, int64_t least, int64_t most)
{
	return v < least ? least : v > most ? most : v;
}

LOAD(uint8x16_t, vld1q_u8, uint8_t)
LOAD(int8x16_t, vld1q_s8, int8_t)
LOAD(int16x8_t, vld1q_s16, int16_t)
LOAD(uint16x8_t, vld1q_u16, uint16_t)
STORE(uint8x16_t, vst1q_u8, uint8_t)
STORE(int16x8_t, vst1q_s16, int16_t)
STORE(uint16x8_t, vst1q_u16, uint16_t)
SAME(int16x8_t, vreinterpretq_s16_u16, uint16x8_t)
SAME(uint8x16_t, vreinterpretq_u8_s16, int16x8_t)
SAME(int16x8_t, vreinterpretq_s16_u8, uint8x16_t)
SAME(int8x16_t, vreinterpretq_s8_u8, uint8x16_t)

static inline int16x8x2_t
vld2q_s16(const int16_t *p)
{
	int16x8x2_t o;
	int16_t all[16];

	memcpy(all, p, sizeof(all));
	for (int i = 0; i < 16; i++) {
		o.val[i & 1].l[i / 2] = all[i];
	}
	return o;
}

static inline void
vst2_u8(uint8_t *p, uint8x8x2_t v)
{
	uint8_t all[16];

	for (int i = 0; i < 16; i++) {
		all[i] = v.val[i & 1].l[i / 2];
	}
	memcpy(p, all, sizeof(all));
}

EACH(uint8x16_t, vdupq_n_u8, (uint8_t v), 16, v)
EACH(int16x8_t, vdupq_n_s16, (int16_t v), 8, v)
EACH(uint16x8_t, vdupq_n_u16, (uint16_t v), 8, v)
EACH(uint32x4_t, vdupq_n_u32, (uint32_t v), 4, v)
EACH(uint8x8_t, vget_low_u8, (uint8x16_t v), 8, v.l[i])
EACH(uint8x8_t, vget_high_u8, (uint8x16_t v), 8, v.l[i + 8])
EACH(int16x4_t, vget_low_s16, (int16x8_t v), 4, v.l[i])
EACH(int16x4_t, vget_high_s16, (int16x8_t v), 4, v.l[i + 4])
EACH(uint16x4_t, vget_low_u16, (uint16x8_t v), 4, v.l[i])
EACH(uint16x4_t, vget_high_u16, (uint16x8_t v), 4, v.l[i + 4])
EACH(uint8x16_t, vcombine_u8, (uint8x8_t a, uint8x8_t b), 16, i < 8 ? a.l[i] : b.l[i - 8])
EACH(int16x8_t, vcombine_s16, (int16x4_t a, int16x4_t b), 8, i < 4 ? a.l[i] : b.l[i - 4])
EACH(uint16x8_t, vcombine_u16, (uint16x4_t a, uint16x4_t b), 8, i < 4 ? a.l[i] : b.l[i - 4])
EACH(uint8x16_t, vqtbl1q_u8, (uint8x16_t t, uint8x16_t at), 16, at.l[i] < 16 ? t.l[at.l[i]] : 0)
EACH(uint8x16_t, vqtbl2q_u8, (uint8x16x2_t t, uint8x16_t at), 16, at.l[i] < 32 ? t.val[at.l[i] / 16].l[at.l[i] % 16] : 0)
EACH(uint8x16_t, vandq_u8, (uint8x16_t a, uint8x16_t b), 16, a.l[i] & b.l[i])
EACH(uint16x8_t, vmvnq_u16, (uint16x8_t a), 8, ~a.l[i])
EACH(int16x8_t, vbslq_s16, (uint16x8_t m, int16x8_t a, int16x8_t b), 8, (m.l[i] & a.l[i]) | (~m.l[i] & b.l[i]))
/* (a shift of 8 or more either way would be 0, and is not used) */
EACH(uint8x16_t, vshlq_u8, (uint8x16_t a, int8x16_t by), 16, by.l[i] < 0 ? a.l[i] >> -by.l[i] : a.l[i] << by.l[i])
EACH(int16x8_t, vshlq_n_s16, (int16x8_t a, int by), 8, (uint16_t)a.l[i] << by)
EACH(uint16x8_t, vshrq_n_u16, (uint16x8_t a, int by), 8, a.l[i] >> by)
EACH(uint16x8_t, vshll_n_u8, (uint8x8_t a, int by), 8, a.l[i] << by)
EACH(uint16x8_t, vmovl_u8, (uint8x8_t a), 8, a.l[i])
EACH(uint16x8_t, vaddw_u8, (uint16x8_t a, uint8x8_t b), 8, a.l[i] + b.l[i])
EACH(int16x8_t, vaddq_s16, (int16x8_t a, int16x8_t b), 8, a.l[i] + b.l[i])
EACH(int16x8_t, vsubq_s16, (int16x8_t a, int16x8_t b), 8, a.l[i] - b.l[i])
EACH(int16x8_t, vhaddq_s16, (int16x8_t a, int16x8_t b), 8, (a.l[i] + b.l[i]) >> 1)
EACH(int16x8_t, vrhaddq_s16, (int16x8_t a, int16x8_t b), 8, (a.l[i] + b.l[i] + 1) >> 1)
EACH(int16x8_t, vminq_s16, (int16x8_t a, int16x8_t b), 8, a.l[i] < b.l[i] ? a.l[i] : b.l[i])
EACH(uint16x8_t, vminq_u16, (uint16x8_t a, uint16x8_t b), 8, a.l[i] < b.l[i] ? a.l[i] : b.l[i])
EACH(int16x8_t, vqrdmulhq_s16, (int16x8_t a, int16x8_t b), 8, neon_within((2 * (int64_t)a.l[i] * b.l[i] + (1 << 15)) >> 16, INT16_MIN, INT16_MAX))
EACH(int32x4_t, vmull_s16, (int16x4_t a, int16x4_t b), 4, a.l[i] * b.l[i])
EACH(int32x4_t, vmull_n_s16, (int16x4_t a, int16_t b), 4, a.l[i] * b)
EACH(int32x4_t, vmlal_n_s16, (int32x4_t s, int16x4_t a, int16_t b), 4, (uint32_t)s.l[i] + (uint32_t)(a.l[i] * b))
EACH(uint32x4_t, vmlal_n_u16, (uint32x4_t s, uint16x4_t a, uint16_t b), 4, s.l[i] + (uint32_t)a.l[i] * b)
EACH(uint32x4_t, vmlsl_n_u16, (uint32x4_t s, uint16x4_t a, uint16_t b), 4, s.l[i] - (uint32_t)a.l[i] * b)
EACH(int16x4_t, vqrshrn_n_s32, (int32x4_t a, int by), 4, neon_within(((int64_t)a.l[i] + (1 << (by - 1))) >> by, INT16_MIN, INT16_MAX))
EACH(uint16x4_t, vqrshrun_n_s32, (int32x4_t a, int by), 4, neon_within(((int64_t)a.l[i] + (1 << (by - 1))) >> by, 0, UINT16_MAX))
EACH(uint16x4_t, vshrn_n_u32, (uint32x4_t a, int by), 4, a.l[i] >> by)
EACH(uint8x8_t, vmovn_u16, (uint16x8_t a), 8, a.l[i])
EACH(uint8x8_t, vqmovn_u16, (uint16x8_t a), 8, neon_within(a.l[i], 0, UINT8_MAX))
EACH(uint16x8_t, vpaddlq_u8, (uint8x16_t a), 8, a.l[2 * i] + a.l[2 * i + 1])
EACH(uint16x8_t, vpadalq_u8, (uint16x8_t s, uint8x16_t a), 8, s.l[i] + a.l[2 * i] + a.l[2 * i + 1])

/* camera_clean.c's */
EACH(int8x8_t, vget_low_s8, (int8x16_t v), 8, v.l[i])
EACH(int8x8_t, vget_high_s8, (int8x16_t v), 8, v.l[i + 8])
EACH(uint8x16_t, vqtbl4q_u8, (uint8x16x4_t t, uint8x16_t at), 16, at.l[i] < 64 ? t.val[at.l[i] / 16].l[at.l[i] % 16] : 0)
EACH(uint8x16_t, vtrn1q_u8, (uint8x16_t a, uint8x16_t b), 16, i & 1 ? b.l[i - 1] : a.l[i])
EACH(uint8x16_t, vrev16q_u8, (uint8x16_t a), 16, a.l[i ^ 1])
EACH(uint8x16_t, vminq_u8, (uint8x16_t a, uint8x16_t b), 16, a.l[i] < b.l[i] ? a.l[i] : b.l[i])
EACH(uint8x16_t, vmaxq_u8, (uint8x16_t a, uint8x16_t b), 16, a.l[i] > b.l[i] ? a.l[i] : b.l[i])
EACH(uint8x16_t, vqaddq_u8, (uint8x16_t a, uint8x16_t b), 16, neon_within(a.l[i] + b.l[i], 0, UINT8_MAX))
EACH(uint8x16_t, vqsubq_u8, (uint8x16_t a, uint8x16_t b), 16, neon_within(a.l[i] - b.l[i], 0, UINT8_MAX))
EACH(uint8x16_t, vsubq_u8, (uint8x16_t a, uint8x16_t b), 16, a.l[i] - b.l[i])
EACH(uint8x16_t, vabdq_u8, (uint8x16_t a, uint8x16_t b), 16, a.l[i] > b.l[i] ? a.l[i] - b.l[i] : b.l[i] - a.l[i])
EACH(uint8x16_t, vcleq_u8, (uint8x16_t a, uint8x16_t b), 16, a.l[i] <= b.l[i] ? 0xff : 0)
EACH(uint8x16_t, vshrq_n_u8, (uint8x16_t a, int by), 16, a.l[i] >> by)
EACH(uint16x8_t, vmull_u8, (uint8x8_t a, uint8x8_t b), 8, a.l[i] * b.l[i])
EACH(uint16x8_t, vaddl_u8, (uint8x8_t a, uint8x8_t b), 8, a.l[i] + b.l[i])
EACH(uint16x8_t, vaddq_u16, (uint16x8_t a, uint16x8_t b), 8, a.l[i] + b.l[i])
EACH(int16x8_t, vaddw_s8, (int16x8_t a, int8x8_t b), 8, a.l[i] + b.l[i])
EACH(int16x8_t, vmaxq_s16, (int16x8_t a, int16x8_t b), 8, a.l[i] > b.l[i] ? a.l[i] : b.l[i])
EACH(int16x8_t, vnegq_s16, (int16x8_t a), 8, -a.l[i])
EACH(int16x8_t, vshrq_n_s16, (int16x8_t a, int by), 8, a.l[i] >> by)
EACH(uint8x8_t, vqshrn_n_u16, (uint16x8_t a, int by), 8, neon_within(a.l[i] >> by, 0, UINT8_MAX))
EACH(uint8x8_t, vqrshrun_n_s16, (int16x8_t a, int by), 8, neon_within((a.l[i] + (1 << (by - 1))) >> by, 0, UINT8_MAX))

#undef LANES
#undef EACH
#undef LOAD
#undef STORE
#undef SAME

#endif /* TOOLS_NEON_H */
