/* SPDX-License-Identifier: MIT-0 */
/* The least all parts of the streams' test share. The compiler's instructions and the kernel's words use some names for
 * different things: pvr_stream_test_tiny.c has the first, all others the second. */
#ifndef PVR_STREAM_CHECK_H
#define PVR_STREAM_CHECK_H

#include <stdio.h>
#include <stdlib.h>

extern unsigned checks;

#define CHECK(c) do { \
	checks++; \
	if (!(c)) { \
		fprintf(stderr, "%s: line %d: %s\n", __FILE__, __LINE__, #c); \
		exit(1); \
	} \
} while (0)

/* pvr_stream_test_tiny.c */
void test_tiny(void);

#endif /* PVR_STREAM_CHECK_H */
