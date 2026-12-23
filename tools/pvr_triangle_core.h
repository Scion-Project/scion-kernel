/* SPDX-License-Identifier: MIT-0 */
/* Between the two halves of tools/pvr_triangle_test.c: the compiler's instructions and the kernel's words use some names
 * for different things, so one unit has the first (pvr_triangle_core.c) and the other the second. */
#ifndef PVR_TRIANGLE_CORE_H
#define PVR_TRIANGLE_CORE_H

#include <stdbool.h>
#include <stdint.h>

/* one vertex on the simulated core: its four words. words: from where the shader starts */
void core_vertex(const uint32_t *words, uint32_t temps, uint32_t inputs, const uint32_t shared[2], uint32_t number, uint32_t out[4]);
/* one fragment, which is not told where it is: the word of its pixel */
uint32_t core_fragment(const uint32_t *words, uint32_t temps, const uint32_t shared[2]);

#endif /* PVR_TRIANGLE_CORE_H */
