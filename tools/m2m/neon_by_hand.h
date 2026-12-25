/* SPDX-License-Identifier: MIT-0 */
/*
 * The Advanced SIMD intrinsics drivers/media/m2m/hakios.m2m_fast.h uses, one element at a time in plain C, so that its test
 * also runs on a build machine that is not an arm64 one. Written from Arm's description of each (Arm C Language
 * Extensions). Not for a kernel. On an arm64 host the test uses <arm_neon.h> itself.
 */
#ifndef HAKIOS_NEON_BY_HAND_H
#define HAKIOS_NEON_BY_HAND_H

#include <stdint.h>
#include <string.h>

typedef struct { uint8_t v[8]; } uint8x8_t;
typedef struct { uint8_t v[16]; } uint8x16_t;
typedef struct { uint16_t v[4]; } uint16x4_t;
typedef struct { uint16_t v[8]; } uint16x8_t;
typedef struct { uint32_t v[4]; } uint32x4_t;
typedef struct { uint8x16_t val[2]; } uint8x16x2_t;
typedef struct { uint16x4_t val[2]; } uint16x4x2_t;
typedef struct { uint32x4_t val[2]; } uint32x4x2_t;

#define NEON_LANES(x)           (sizeof((x).v) / sizeof((x).v[0]))
#define NEON_LOAD(name, type, elem) \
	static inline type name(const elem *p) { type r; memcpy(r.v, p, sizeof(r.v)); return r; }
#define NEON_STORE(name, type, elem) \
	static inline void name(elem *p, type a) { memcpy(p, a.v, sizeof(a.v)); }
#define NEON_EACH(ret, name, args, expr) \
	static inline ret name args { ret r; for (unsigned i = 0; i < NEON_LANES(r); i++) { r.v[i] = expr; } return r; }

NEON_LOAD(vld1_u8, uint8x8_t, uint8_t)
NEON_LOAD(vld1q_u8, uint8x16_t, uint8_t)
NEON_LOAD(vld1_u16, uint16x4_t, uint16_t)
NEON_LOAD(vld1q_u16, uint16x8_t, uint16_t)
NEON_LOAD(vld1q_u32, uint32x4_t, uint32_t)
NEON_STORE(vst1_u8, uint8x8_t, uint8_t)
NEON_STORE(vst1q_u16, uint16x8_t, uint16_t)
NEON_STORE(vst1q_u32, uint32x4_t, uint32_t)

NEON_EACH(uint8x8_t, vqtbl1_u8, (uint8x16_t t, uint8x8_t n), n.v[i] < 16 ? t.v[n.v[i]] : 0)
NEON_EACH(uint8x8_t, vqtbl2_u8, (uint8x16x2_t t, uint8x8_t n), n.v[i] < 32 ? t.val[n.v[i] / 16].v[n.v[i] % 16] : 0)

NEON_EACH(uint8x8_t, vget_low_u8, (uint8x16_t a), a.v[i])
NEON_EACH(uint8x8_t, vget_high_u8, (uint8x16_t a), a.v[i + 8])
NEON_EACH(uint16x4_t, vget_low_u16, (uint16x8_t a), a.v[i])
NEON_EACH(uint16x4_t, vget_high_u16, (uint16x8_t a), a.v[i + 4])
NEON_EACH(uint8x16_t, vcombine_u8, (uint8x8_t a, uint8x8_t b), i < 8 ? a.v[i] : b.v[i - 8])
NEON_EACH(uint16x8_t, vcombine_u16, (uint16x4_t a, uint16x4_t b), i < 4 ? a.v[i] : b.v[i - 4])

NEON_EACH(uint8x16_t, vzip1q_u8, (uint8x16_t a, uint8x16_t b), i % 2 ? b.v[i / 2] : a.v[i / 2])
NEON_EACH(uint8x16_t, vzip2q_u8, (uint8x16_t a, uint8x16_t b), i % 2 ? b.v[8 + i / 2] : a.v[8 + i / 2])
NEON_EACH(uint16x4_t, neon_zip1_u16, (uint16x4_t a, uint16x4_t b), i % 2 ? b.v[i / 2] : a.v[i / 2])
NEON_EACH(uint16x4_t, neon_zip2_u16, (uint16x4_t a, uint16x4_t b), i % 2 ? b.v[2 + i / 2] : a.v[2 + i / 2])
NEON_EACH(uint32x4_t, neon_zip1q_u32, (uint32x4_t a, uint32x4_t b), i % 2 ? b.v[i / 2] : a.v[i / 2])
NEON_EACH(uint32x4_t, neon_zip2q_u32, (uint32x4_t a, uint32x4_t b), i % 2 ? b.v[2 + i / 2] : a.v[2 + i / 2])

static inline uint16x4x2_t
vzip_u16(uint16x4_t a, uint16x4_t b)
{
	return (uint16x4x2_t){ { neon_zip1_u16(a, b), neon_zip2_u16(a, b) } };
}

static inline uint32x4x2_t
vzipq_u32(uint32x4_t a, uint32x4_t b)
{
	return (uint32x4x2_t){ { neon_zip1q_u32(a, b), neon_zip2q_u32(a, b) } };
}

/* the same bits read as another type (this machine is little-endian, as the phones are) */
#define NEON_BITS(ret, name, type) static inline ret name(type a) { ret r; memcpy(&r, &a, sizeof(r)); return r; }
NEON_BITS(uint16x4_t, vreinterpret_u16_u8, uint8x8_t)
NEON_BITS(uint8x8_t, vreinterpret_u8_u16, uint16x4_t)
NEON_BITS(uint32x4_t, vreinterpretq_u32_u8, uint8x16_t)
NEON_BITS(uint8x16_t, vreinterpretq_u8_u32, uint32x4_t)

NEON_EACH(uint16x8_t, vmlal_u8, (uint16x8_t s, uint8x8_t a, uint8x8_t b), (uint16_t)(s.v[i] + (uint32_t)a.v[i] * b.v[i]))
NEON_EACH(uint16x8_t, vmlsl_u8, (uint16x8_t s, uint8x8_t a, uint8x8_t b), (uint16_t)(s.v[i] - (uint32_t)a.v[i] * b.v[i]))
NEON_EACH(uint32x4_t, vmovl_u16, (uint16x4_t a), a.v[i])
NEON_EACH(uint32x4_t, vaddw_u16, (uint32x4_t a, uint16x4_t b), a.v[i] + b.v[i])
NEON_EACH(uint32x4_t, vaddq_u32, (uint32x4_t a, uint32x4_t b), a.v[i] + b.v[i])
NEON_EACH(uint32x4_t, vmull_n_u16, (uint16x4_t a, uint16_t n), (uint32_t)a.v[i] * n)
NEON_EACH(uint32x4_t, vmlal_n_u16, (uint32x4_t s, uint16x4_t a, uint16_t n), s.v[i] + (uint32_t)a.v[i] * n)
NEON_EACH(uint32x4_t, vmulq_n_u32, (uint32x4_t a, uint32_t n), a.v[i] * n)
NEON_EACH(uint32x4_t, vmlaq_n_u32, (uint32x4_t s, uint32x4_t a, uint32_t n), s.v[i] + a.v[i] * n)

/* the shifts by a constant: functions here, the count is checked by the compiler there */
NEON_EACH(uint16x8_t, vshll_n_u8, (uint8x8_t a, unsigned n), (uint16_t)((uint32_t)a.v[i] << n))
NEON_EACH(uint16x4_t, vrshrn_n_u32, (uint32x4_t a, unsigned n), (uint16_t)(((uint64_t)a.v[i] + (1u << (n - 1))) >> n))
NEON_EACH(uint8x8_t, vrshrn_n_u16, (uint16x8_t a, unsigned n), (uint8_t)(((uint32_t)a.v[i] + (1u << (n - 1))) >> n))

#endif /* HAKIOS_NEON_BY_HAND_H */
