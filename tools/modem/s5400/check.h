/* SPDX-License-Identifier: MIT-0 */
/* check.h: what the parts of tools/modem/s5400-codec-test.sh share: a check that says its line, and the end's count */
#ifndef S5400_CHECK_H
#define S5400_CHECK_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks, failed;

#define CHECK(c, what) do { \
	checks++; \
	if (!(c)) { \
		failed++; \
		printf("%s:%d: %s\n", __FILE__, __LINE__, what); \
	} \
} while (0)

static inline int
report(const char *part)
{
	printf("s5400 %s: %u checks, %u failed\n", part, checks, failed);
	return failed != 0;
}

/* numbers that look random and are the same each time */
static inline uint32_t
rnd(void)
{
	static uint32_t x = 0x5400;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return x;
}

static inline uint32_t
le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline void
put32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++) {
		p[i] = (uint8_t)(v >> 8 * i);
	}
}

#endif /* S5400_CHECK_H */
