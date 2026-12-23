/* SPDX-License-Identifier: MIT-0 */
/* The triangle's shaders run on this project's simulator of the core (pvr-metal/compiler/sim). */
#include "pvr_triangle_core.h"
#include "pvr_sim.h"
#include "pvr_stream_check.h"

#include <string.h>

#define MOST    32u     /* words of a shader here */

static struct pvr_sim sim;

static void
run(const uint32_t *words, uint32_t temps, const uint32_t shared[2])
{
	CHECK(temps != 0);                      /* the simulator would give it all there are */
	sim.temps = temps;
	pvr_sim_give(&sim.shared[0], shared[0]);
	pvr_sim_give(&sim.shared[1], shared[1]);
	if (!pvr_sim_run(&sim, words, MOST)) {
		fprintf(stderr, "a shader stopped: %s\n", sim.wrong);
		CHECK(!"it stopped");
	}
	CHECK(sim.last);
}

void
core_vertex(const uint32_t *words, uint32_t temps, uint32_t inputs, const uint32_t shared[2], uint32_t number, uint32_t out[4])
{
	pvr_sim_reset(&sim);
	CHECK(inputs == 2);
	pvr_sim_give(&sim.input[0], number);
	pvr_sim_give(&sim.input[1], 0);
	run(words, temps, shared);
	CHECK(sim.results == 4);
	memcpy(out, sim.result, 16);
}

uint32_t
core_fragment(const uint32_t *words, uint32_t temps, const uint32_t shared[2])
{
	static uint32_t pixel[1];

	pvr_sim_reset(&sim);
	pixel[0] = 0xdeadbeef;
	sim.pixel = pixel;
	sim.pixel_words = 1;
	pvr_sim_give(&sim.special[PVR_SPECIAL_SAMPLES], 1);     /* the triangle covers it */
	run(words, temps, shared);
	CHECK(sim.colored && !sim.told);
	return pixel[0];
}
