/* SPDX-License-Identifier: MIT-0 */
/* The driver's own small shaders: run where the simulator knows what they do, taken apart where it does not. */
#include "pvr_stream_check.h"

#include "hakios.pvr_cdm.h"
#include "isa/pvr_make.h"
#include "pvr_tiny.h"
#include "sim/pvr_sim.h"

#include <string.h>

#define OWN     0xb812ffff00ull         /* the lower word runs over within it */
#define BYTES   0x810u

static struct {
	uint32_t slot;
	uint32_t word[3];
	unsigned stores;
} stored;

static bool
own_read(void *owner, uint64_t address, void *out, unsigned bytes)
{
	(void)owner; (void)address; (void)out; (void)bytes;
	return false;
}

/* only where that group's part starts, 12 bytes in any number of pieces */
static bool
own_write(void *owner, uint64_t address, const void *in, unsigned bytes)
{
	const uint64_t at = address - (OWN + (uint64_t)stored.slot * BYTES);

	(void)owner;
	if (at + bytes > sizeof(stored.word)) {
		return false;
	}
	memcpy((uint8_t *)stored.word + at, in, bytes);
	stored.stores += bytes;
	return true;
}

static void
test_group(void)
{
	static struct pvr_sim sim;
	uint32_t w[PVR_TINY_WORDS];
	const uint32_t n = pvr_tiny_group(w, 6, 9);

	CHECK(n <= PVR_TINY_WORDS);
	sim.memory = (struct pvr_sim_memory){ .read = own_read, .write = own_write };
	for (uint32_t cluster = 0; cluster < 9; cluster++) {
		for (uint32_t group = 0; group < 128; group++) {
			memset(&stored, 0, sizeof(stored));
			stored.slot = cluster * 128 + group;
			pvr_sim_reset(&sim);
			sim.temps = PVR_TINY_GROUP_TEMPS;
			for (uint32_t i = 0; i < 3; i++) {
				pvr_sim_give(&sim.input[i], 1000 * i + group);
			}
			pvr_sim_give(&sim.shared[6], (uint32_t)OWN);
			pvr_sim_give(&sim.shared[7], (uint32_t)(OWN >> 32));
			pvr_sim_give(&sim.shared[9], BYTES);
			pvr_sim_give(&sim.special[PVR_SPECIAL_GROUP], group);
			pvr_sim_give(&sim.special[PVR_SPECIAL_CLUSTER], cluster);
			if (!pvr_sim_run(&sim, w, n)) {
				fprintf(stderr, "the group's shader: %s\n", sim.wrong);
				CHECK(!"it stopped");
			}
			CHECK(stored.stores == 12 && stored.word[0] == group && stored.word[1] == 1000 + group && stored.word[2] == 2000 + group);
		}
	}
	CHECK(stored.slot < PVR_CDM_GROUPS && stored.slot + 1 == PVR_CDM_GROUPS);
}

/* both ways through the flush: each writes back once, waits for it, and comes to the end */
static void
test_flush(void)
{
	uint32_t w[PVR_TINY_WORDS];
	const uint32_t n = pvr_tiny_flush(w);

	CHECK(n <= PVR_TINY_WORDS && PVR_TINY_FLUSH_SHAREDS * 4 == sizeof(pvr_tiny_flush_shared));
	for (uint32_t way = 0; way < 2; way++) {
		uint32_t at = 0, memory = 0, steps = 0;
		bool end = false;

		while (!end) {
			struct pvr_instruction in;
			const unsigned words = pvr_isa_decode(&w[at], n - at, &in);

			CHECK(words != 0 && ++steps < 20);
			memory += in.kind == PVR_MEMORY;
			end = in.kind == PVR_FLOW && in.field[PVR_OP] == PVR_FLOW_END;
			if (in.kind == PVR_FLOW && in.field[PVR_OP] == PVR_FLOW_BRANCH && (in.field[PVR_COND] == PVR_BRANCH_ALWAYS || way == 1)) {
				at += in.field[PVR_OFF];
			} else {
				at += words;
			}
			CHECK(at <= n);
		}
		CHECK(memory == 3);
	}
}

void
test_tiny(void)
{
	uint32_t w[PVR_TINY_WORDS];
	struct pvr_sim *sim = calloc(1, sizeof(*sim));

	CHECK(sim != NULL);
	pvr_sim_reset(sim);
	CHECK(pvr_sim_run(sim, w, pvr_tiny_nothing(w)));
	free(sim);
	test_group();
	test_flush();
}
