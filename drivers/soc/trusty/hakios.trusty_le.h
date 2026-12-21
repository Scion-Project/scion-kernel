/*
 * Little-endian fields put into and taken out of bytes that are shared with Trusty: nothing shared is read or
 * written as a C structure. Plain C.
 */
#ifndef _HAKIOS_TRUSTY_LE_H_
#define _HAKIOS_TRUSTY_LE_H_

#include <stdint.h>

static inline void
trusty_p16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static inline void
trusty_p32(uint8_t *p, uint32_t v)
{
	trusty_p16(p, (uint16_t)v);
	trusty_p16(p + 2, (uint16_t)(v >> 16));
}

static inline void
trusty_p64(uint8_t *p, uint64_t v)
{
	trusty_p32(p, (uint32_t)v);
	trusty_p32(p + 4, (uint32_t)(v >> 32));
}

static inline uint16_t
trusty_g16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static inline uint32_t
trusty_g32(const uint8_t *p)
{
	return (uint32_t)trusty_g16(p) | (uint32_t)trusty_g16(p + 2) << 16;
}

#endif
