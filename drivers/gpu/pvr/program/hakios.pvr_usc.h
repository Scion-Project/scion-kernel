/* SPDX-License-Identifier: MIT-0 */
/*
 * Instructions of a PowerVR 71.x core's shader processor ("USC"), as far as the kernel's own programs need them:
 * registers stored to memory, and the end. Shaders for apps are not made here: that is a compiler's work, outside the
 * kernel. Plain C with no kernel headers (tools/pvr_program_test.c).
 *
 * Source: measured. The vendor's compiler was given shaders and instructions of this project's own, one field changed
 * at a time, and the words it made were compared. None of its code or its shaders is here.
 */
#ifndef _HAKIOS_PVR_USC_H_
#define _HAKIOS_PVR_USC_H_

#include <stdint.h>

#define PVR_USC_STORE_WORDS     4u
#define PVR_USC_STORE_MAX       64u             /* bytes one instruction stores, a multiple of 4 */
#define PVR_USC_INPUTS_MAX      64u

/* what an instruction that finishes later is waited for by: one of the shader's four counters */
#define PVR_USC_COUNTER_0       1u

/* `bytes` from input registers `data` on, to the address in input registers `address` and the next. Counter 0 says
 * when it is through */
static inline void
pvr_usc_store(uint32_t out[PVR_USC_STORE_WORDS], uint32_t address, uint32_t data, uint32_t bytes)
{
	out[0] = 0x0004044eu | data << 25;
	out[1] = 0x180c021cu | address << 10;
	out[2] = 0x000003f0u | bytes << 21;
	out[3] = 0x83000004u;
}

/* the shader is over once the counters in `wait` are through */
static inline uint32_t
pvr_usc_end(uint32_t wait)
{
	return 0x8000031cu | wait << 10;
}

#endif /* _HAKIOS_PVR_USC_H_ */
