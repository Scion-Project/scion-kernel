/* SPDX-License-Identifier: MIT-0 */
/* Shaders of the driver's own that are too small for a compiler. How many words each has is returned. */
#ifndef PVR_TINY_H
#define PVR_TINY_H

#include <stdint.h>

#define PVR_TINY_WORDS 48u

/* only the end */
uint32_t pvr_tiny_nothing(uint32_t w[PVR_TINY_WORDS]);

/*
 * Before a group's first instance: which group it is (inputs 0 to 2) is stored where the instances look for it
 * (PVR_GROUP_ID), as pvr_nir_memory.c works that place out. memory, bytes: the shared registers of PVR_SHARED_GROUP_MEMORY and
 * PVR_SHARED_GROUP_BYTES
 */
#define PVR_TINY_GROUP_TEMPS   4u
uint32_t pvr_tiny_group(uint32_t w[PVR_TINY_WORDS], uint32_t memory, uint32_t bytes);

/* What shaders stored and the caches near them still have goes to where everybody sees it, and what they have that is old is
 * forgotten. It wants pvr_tiny_flush_shared in its shared registers */
#define PVR_TINY_FLUSH_SHAREDS 8u
extern const uint32_t pvr_tiny_flush_shared[PVR_TINY_FLUSH_SHAREDS];
uint32_t pvr_tiny_flush(uint32_t w[PVR_TINY_WORDS]);

#endif /* PVR_TINY_H */
