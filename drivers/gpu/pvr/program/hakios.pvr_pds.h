/* SPDX-License-Identifier: MIT-0 */
/*
 * The small programs a PowerVR 71.x core runs before each shader. Its "PDS" unit starts a program for every task of a
 * job; the program puts a few words into the shader's input registers and says which shader to run. Plain C with no
 * kernel headers (tools/pvr_program_test.c).
 *
 * A program is two pieces of the PDS heap: code, a word an instruction, and data, the constants the code names by
 * their place. Four instructions are here: put 64 bits into the inputs, start a shader, signal a fence, stop.
 *
 * Sources: the output instruction, the destination words and a shader's launch words from the Pixel 10 Pro port's
 * native/metal/streams (Anders Madsen, MIT; see NOTICE); the branch, the fence and the stop measured on programs the
 * stock driver writes for shaders of this project's own.
 */
#ifndef _HAKIOS_PVR_PDS_H_
#define _HAKIOS_PVR_PDS_H_

#include <stdint.h>

#define PVR_PDS_CONSTANTS       192u            /* words of data the code can name; behind them its variables */
#define PVR_PDS_ALIGN           16u
#define PVR_PDS_STOP            0xd2800000u

/* a task that sets a workgroup up goes on; every other task goes `n` instructions further */
#define PVR_PDS_UNLESS_SETUP(n) (0xdcb40000u | (n))

/* what an output instruction does with the 64 bits it names */
enum pvr_pds_out {
	PVR_PDS_INPUTS = 1,     /* into the shader's input registers; the second operand says which */
	PVR_PDS_SHADER = 2,     /* the shader they describe is started */
	PVR_PDS_FENCE = 3,
};
#define PVR_PDS_LAST            (1u << 26)      /* ... and the program is over */
#define PVR_PDS_TASK            (1u << 27)      /* ... only in a task that has work */

/* `data`: the first of two words of data, an even place. `with`: the second operand's place, one word */
static inline uint32_t
pvr_pds_out(enum pvr_pds_out what, uint32_t data, uint32_t with, uint32_t flags)
{
	return 0xf0000000u | flags | with << 11 | (data / 2) << 3 | (uint32_t)what;
}

/*
 * The second operand of PVR_PDS_INPUTS: 64 bits go to input registers `input` and the next, an even number. `last`: no
 * more inputs follow, the shader may have them. Registers come in fours: a bit a register of the four that is written,
 * and two bits a register for the word it gets.
 */
static inline uint32_t
pvr_pds_inputs(uint32_t input, int last)
{
	const uint32_t lane = input & 2;

	return (last ? 1u << 31 : 0) | (input / 4) << 13 | 3u << lane | 1u << (4 + 2 * (lane + 1));
}

/* the 64 bits of PVR_PDS_SHADER. code: an offset in the shaders' heap. temps: registers the shader works with */
static inline uint64_t
pvr_pds_shader(uint32_t code, uint32_t temps)
{
	return (uint64_t)(code >> 2) | (uint64_t)((temps + 1) / 2) << 33;
}

#endif /* _HAKIOS_PVR_PDS_H_ */
