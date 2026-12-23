/* SPDX-License-Identifier: MIT-0 */
/*
 * Memory the makers of this folder write into. A driver hands them pieces of it, one of each kind, and changes a piece for
 * another when it is full; nothing here allocates, locks or gives anything back. What is written stays the GPU's until
 * the job that uses it is through.
 */
#ifndef PVR_ROOM_H
#define PVR_ROOM_H

#include <stdbool.h>
#include <stdint.h>

/* in the order of enum pvr_user_heap (hakios.pvr_user.h): each has to be memory of that heap */
enum pvr_room_kind {
	PVR_ROOM_GENERAL, PVR_ROOM_PROGRAMS, PVR_ROOM_SHADERS, PVR_ROOM_LISTS, PVR_ROOM_RECORDS, PVR_ROOM_STATES,
	PVR_ROOMS
};

struct pvr_room {
	uint8_t *cpu;                   /* written, never read */
	uint64_t gpu;                   /* a multiple of PVR_ROOM_ALIGN */
	uint32_t size, used;
};
#define PVR_ROOM_ALIGN  2048u
/* no single thing written here is larger. A room of this size is never too small for the next one */
#define PVR_ROOM_LEAST  0x4000u

struct pvr_rooms {
	struct pvr_room room[PVR_ROOMS];
};

enum pvr_result {
	PVR_OK,
	PVR_FULL,                       /* pvr_say.full has too little left: another piece of memory, and the same call again */
	PVR_NO,                         /* pvr_say.why */
};

struct pvr_say {
	enum pvr_room_kind full;
	const char *why;
};

enum pvr_result pvr_no(struct pvr_say *say, const char *why);

/* how much is about to be written, counted before anything is: a call that is told "full" has written nothing */
struct pvr_need {
	uint32_t bytes[PVR_ROOMS];
};
void pvr_need(struct pvr_need *need, enum pvr_room_kind kind, uint32_t bytes, uint32_t align);
enum pvr_result pvr_rooms_have(const struct pvr_rooms *rooms, const struct pvr_need *need, struct pvr_say *say);

/* `bytes` at a multiple of `align`, a power of two up to PVR_ROOM_ALIGN. There has to be room: pvr_rooms_have() */
void *pvr_room_take(struct pvr_rooms *rooms, enum pvr_room_kind kind, uint32_t bytes, uint32_t align, uint64_t *gpu);
/* ... with words copied into it; where they are for the GPU */
uint64_t pvr_room_put(struct pvr_rooms *rooms, enum pvr_room_kind kind, const uint32_t *words, uint32_t n, uint32_t align);

/* an address as an offset in its heap */
uint32_t pvr_room_offset(enum pvr_room_kind kind, uint64_t gpu);

#endif /* PVR_ROOM_H */
