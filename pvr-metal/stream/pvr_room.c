/* SPDX-License-Identifier: MIT-0 */
#include "pvr_room.h"

#include "hakios.pvr_heap.h"

#include <string.h>

/* The core fetches shaders ahead of what it runs. How far is not known: this much is kept free behind the last one */
#define PVR_ROOM_AHEAD  256u

enum pvr_result
pvr_no(struct pvr_say *say, const char *why)
{
	say->why = why;
	return PVR_NO;
}

static uint32_t
pvr_room_up(uint32_t n, uint32_t align)
{
	return (n + align - 1) & ~(align - 1);
}

/* what is lost to the alignment is not known before it is taken: the worst is counted */
void
pvr_need(struct pvr_need *need, enum pvr_room_kind kind, uint32_t bytes, uint32_t align)
{
	need->bytes[kind] += bytes + align - 1;
}

enum pvr_result
pvr_rooms_have(const struct pvr_rooms *rooms, const struct pvr_need *need, struct pvr_say *say)
{
	for (unsigned kind = 0; kind < PVR_ROOMS; kind++) {
		const struct pvr_room *room = &rooms->room[kind];
		const uint32_t behind = kind == PVR_ROOM_SHADERS ? PVR_ROOM_AHEAD : 0;

		if (need->bytes[kind] != 0 && (room->used > room->size || room->size - room->used < need->bytes[kind] + behind)) {
			say->full = (enum pvr_room_kind)kind;
			return PVR_FULL;
		}
	}
	return PVR_OK;
}

void *
pvr_room_take(struct pvr_rooms *rooms, enum pvr_room_kind kind, uint32_t bytes, uint32_t align, uint64_t *gpu)
{
	struct pvr_room *room = &rooms->room[kind];
	const uint32_t at = pvr_room_up(room->used, align);

	room->used = at + bytes;
	*gpu = room->gpu + at;
	return room->cpu + at;
}

uint64_t
pvr_room_put(struct pvr_rooms *rooms, enum pvr_room_kind kind, const uint32_t *words, uint32_t n, uint32_t align)
{
	uint64_t gpu;
	void *cpu = pvr_room_take(rooms, kind, n * 4, align, &gpu);

	if (n != 0) {
		memcpy(cpu, words, n * 4);
	}
	return gpu;
}

uint32_t
pvr_room_offset(enum pvr_room_kind kind, uint64_t gpu)
{
	static const uint64_t base[PVR_ROOMS] = {
		[PVR_ROOM_GENERAL] = PVR_HEAP_GENERAL_BASE, [PVR_ROOM_PROGRAMS] = PVR_HEAP_PDS_BASE, [PVR_ROOM_SHADERS] = PVR_HEAP_USC_BASE,
		[PVR_ROOM_LISTS] = PVR_HEAP_LISTS_BASE, [PVR_ROOM_RECORDS] = PVR_HEAP_RECORDS_BASE, [PVR_ROOM_STATES] = PVR_HEAP_STATES_BASE,
	};

	return (uint32_t)(gpu - base[kind]);
}
