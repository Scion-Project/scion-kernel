/* SPDX-License-Identifier: MIT-0 */
#include "pvr_fake_memory.h"

#include "hakios.pvr_heap.h"
#include "pvr_fake.h"
#include "pvr_stream_test.h"

static struct pvr_fake *memory_of;

void
pvr_fake_memory(struct pvr_fake *fake)
{
	memory_of = fake;
}

const uint32_t *
memory_at(uint64_t gpu, uint32_t words)
{
	const uint32_t *at = pvr_fake_at(memory_of, gpu, (uint64_t)words * 4);

	CHECK((gpu & 3) == 0 && at != NULL);
	return at;
}

const uint32_t *
memory_in(enum pvr_room_kind kind, uint32_t offset, uint32_t words)
{
	static const uint64_t base[PVR_ROOMS] = { PVR_HEAP_GENERAL_BASE, PVR_HEAP_PDS_BASE, PVR_HEAP_USC_BASE, PVR_HEAP_LISTS_BASE,
		PVR_HEAP_RECORDS_BASE, PVR_HEAP_STATES_BASE };

	return memory_at(base[kind] + offset, words);
}
