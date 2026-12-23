/* SPDX-License-Identifier: MIT-0 */
#include "pvr_stream_test.h"

#include "hakios.pvr_heap.h"

#define HEAP_BYTES      (24u << 20)

static const uint64_t bases[PVR_ROOMS] = {
	PVR_HEAP_GENERAL_BASE + 0x123450000ull, PVR_HEAP_PDS_BASE + 0x10000, PVR_HEAP_USC_BASE + 0x7f0000, PVR_HEAP_LISTS_BASE + 0x80000000u,
	PVR_HEAP_RECORDS_BASE, PVR_HEAP_STATES_BASE + 0x4000,
};
static const uint64_t starts[PVR_ROOMS] = {
	PVR_HEAP_GENERAL_BASE, PVR_HEAP_PDS_BASE, PVR_HEAP_USC_BASE, PVR_HEAP_LISTS_BASE, PVR_HEAP_RECORDS_BASE, PVR_HEAP_STATES_BASE,
};
static uint8_t *heap[PVR_ROOMS];
static uint32_t given[PVR_ROOMS];
static struct pvr_rooms *live;

/* what was never written is easily seen */
#define UNWRITTEN       0xa5u

void
memory_more(struct pvr_rooms *rooms, enum pvr_room_kind kind)
{
	/* a page between two pieces that is nobody's: what goes over the end is outside */
	const uint32_t at = given[kind];

	CHECK(at + PIECE + 0x4000 <= HEAP_BYTES);
	given[kind] = at + PIECE + 0x4000;
	rooms->room[kind] = (struct pvr_room){ .cpu = heap[kind] + at, .gpu = bases[kind] + at, .size = PIECE };
}

void
memory_begin(struct pvr_rooms *rooms)
{
	live = rooms;
	for (unsigned kind = 0; kind < PVR_ROOMS; kind++) {
		if (heap[kind] == NULL) {
			heap[kind] = malloc(HEAP_BYTES);
			CHECK(heap[kind] != NULL);
			given[kind] = HEAP_BYTES;
		}
		memset(heap[kind], UNWRITTEN, given[kind]);
		given[kind] = 0;
		memory_more(rooms, (enum pvr_room_kind)kind);
	}
}

const uint32_t *
memory_at(uint64_t gpu, uint32_t words)
{
	CHECK((gpu & 3) == 0);
	for (unsigned kind = 0; kind < PVR_ROOMS; kind++) {
		const struct pvr_room *room = &live->room[kind];
		uint64_t at = gpu - bases[kind];

		if (gpu < bases[kind] || at >= given[kind]) {
			continue;
		}
		CHECK(at % (PIECE + 0x4000) + words * 4 <= PIECE);
		/* the piece that is written now: only so far. The core reads the small programs' data in fours of words */
		CHECK(gpu < room->gpu || gpu + words * 4 <= room->gpu + ((room->used + 15) & ~15u));
		return (const uint32_t *)(const void *)(heap[kind] + at);
	}
	fprintf(stderr, "nothing at %llx\n", (unsigned long long)gpu);
	CHECK(!"memory");
	return NULL;
}

const uint32_t *
memory_in(enum pvr_room_kind kind, uint32_t offset, uint32_t words)
{
	return memory_at(starts[kind] + offset, words);
}

uint64_t
memory_put(const uint32_t *words, uint32_t n)
{
	if (live->room[PVR_ROOM_GENERAL].size - live->room[PVR_ROOM_GENERAL].used < n * 4 + 16) {
		memory_more(live, PVR_ROOM_GENERAL);
	}
	return pvr_room_put(live, PVR_ROOM_GENERAL, words, n, 16);
}

uint32_t
random_below(uint32_t n)
{
	static uint64_t state = 0x2545f4914f6cdd1dull;

	state ^= state << 13;
	state ^= state >> 7;
	state ^= state << 17;
	return (uint32_t)(state >> 32) % n;
}
