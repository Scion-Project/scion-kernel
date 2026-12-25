/* SPDX-License-Identifier: MIT-0 */
/* When memory can be used again (driver/memory): slots, and the shelf pipelines are on. */
#include "driver_test.h"

#include <stdlib.h>
#include <string.h>

/* passes come and go without a moment when there is none: a thing dropped is free once those it knew have gone */
static void
test_turns(void)
{
	struct pvr_turns turns;
	uint64_t first, second, dropped;

	pvr_turns_begin(&turns);
	test_check(pvr_turn_over(&turns, 0), "a turn that never was", 0);
	first = pvr_turn_enter(&turns);
	dropped = pvr_turn_now(&turns);
	test_check(!pvr_turn_over(&turns, dropped), "dropped while a pass is there", 0);
	second = pvr_turn_enter(&turns);
	test_check(!pvr_turn_over(&turns, dropped), "dropped while a pass is there, and another one began", 0);
	pvr_turn_leave(&turns, first);
	for (unsigned i = 0; i < 4 && !pvr_turn_over(&turns, dropped); i++) {
		uint64_t next = pvr_turn_enter(&turns);

		pvr_turn_leave(&turns, second);
		second = next;
	}
	test_check(pvr_turn_over(&turns, dropped), "all who knew it have gone, and there was always one", 0);
	dropped = pvr_turn_now(&turns);
	test_check(!pvr_turn_over(&turns, dropped), "the last pass still knows this one", 0);
	pvr_turn_leave(&turns, second);
	test_check(pvr_turn_over(&turns, dropped), "no pass at all", 0);
	pvr_turns_end(&turns);
}

/* against a model: which pass can know which slot. No slot may be given out again before those have gone */
#define TEST_SLOTS      6000u
#define TEST_PASSES     3u

static void
test_slots_reused(struct test_gpu *t)
{
	static struct pvr_slot have[TEST_SLOTS];
	static struct { uint64_t gpu, end; } known[TEST_PASSES][TEST_SLOTS];    /* by a pass that is there: the slots it saw go */
	static uint32_t says[TEST_SLOTS];
	unsigned n_known[TEST_PASSES] = { 0 }, n = 0, passes = 0, reused = 0, used = 0;
	uint64_t turn[TEST_PASSES] = { 0 };

	for (unsigned step = 0; step < 60000; step++) {
		struct pvr_slot slot;
		unsigned count;

		if (step % 200 == 0) {
			const unsigned p = passes++ % TEST_PASSES;

			if (passes > TEST_PASSES) {
				pvr_turn_leave(&t->device->turns, turn[p]);
			}
			n_known[p] = 0;
			turn[p] = pvr_turn_enter(&t->device->turns);
		}
		if (n > 0 && (n == TEST_SLOTS || test_random() % 9 < 4)) {
			const unsigned i = test_random() % n;

			for (unsigned p = 0; p < TEST_PASSES; p++) {
				if (n_known[p] < TEST_SLOTS) {
					known[p][n_known[p]].gpu = have[i].gpu;
					known[p][n_known[p]++].end = have[i].gpu + have[i].count * PVR_SLOT_BYTES;
				}
			}
			for (unsigned k = 0; k < have[i].count * PVR_SLOT_BYTES / 4u; k++) {
				test_check(have[i].words[k] == says[i], "a slot somebody else wrote to", i);
			}
			used -= have[i].count;
			pvr_slot_give(&t->device->states, &have[i]);
			test_check(have[i].words == NULL, "a slot that is given back is still held", i);
			have[i] = have[--n];
			says[i] = says[n];
			continue;
		}
		count = step % 4 != 0 ? 1u : 1u + test_random() % PVR_SLOTS_IN_A_ROW;
		if (!pvr_slot_take(&t->device->states, count, &slot)) {
			test_check(false, "no slot", step);
			break;
		}
		used += count;
		for (unsigned p = 0; p < TEST_PASSES; p++) {
			for (unsigned i = 0; i < n_known[p]; i++) {
				reused += known[p][i].gpu < slot.gpu + count * PVR_SLOT_BYTES && slot.gpu < known[p][i].end;
			}
		}
		for (unsigned k = 0; k < count * PVR_SLOT_BYTES / 4u; k++) {
			slot.words[k] = step;
		}
		says[n] = step;
		have[n++] = slot;
	}
	test_check(reused == 0, "slots used again while a pass knew them", reused);
	test_check(t->device->states.used >= used, "slots in use", t->device->states.used);
	test_check(t->device->states.n_blocks <= 14, "slots that never came back: blocks", t->device->states.n_blocks);
	for (unsigned i = 0; i < n; i++) {
		for (unsigned k = 0; i % 64 == 0 && k < n; k++) {
			test_check(k == i || have[k].gpu != have[i].gpu, "a slot that two have", i);
		}
		pvr_slot_give(&t->device->states, &have[i]);
	}
	for (unsigned p = 0; p < TEST_PASSES; p++) {
		pvr_turn_leave(&t->device->turns, turn[p]);
	}
}

static void
test_slots_refused(struct test_gpu *t)
{
	struct pvr_slot slot, all[PVR_BLOCK_SLOTS];
	struct pvr_slots slots;
	unsigned n = 0;

	pvr_slots_begin(&slots, &t->fake->gpu, &t->device->turns);
	while (n < PVR_BLOCK_SLOTS && pvr_slot_take(&slots, 1, &all[n])) {
		n++;
	}
	test_check(n == PVR_BLOCK_SLOTS && slots.n_blocks == 1, "a block full of slots", n);
	t->fake->memory_most = 1;
	test_check(!pvr_slot_take(&slots, 1, &slot) && slot.words == NULL, "a slot without memory", 0);
	t->fake->memory_most = 0;
	pvr_slot_give(&slots, &all[77]);
	test_check(pvr_slot_take(&slots, 1, &slot) && slots.n_blocks == 1, "the only free slot of a block", slots.n_blocks);
	pvr_slots_end(&slots);
}

/* something of `bytes` for one kind of room, as stream/pvr_pipeline.c puts things */
static uint64_t
test_shelve(struct pvr_shelf *shelf, struct pvr_shelf_use *use, enum pvr_room_kind kind, uint32_t bytes)
{
	struct pvr_need need = { 0 };
	struct pvr_say say = { 0 };
	enum pvr_result result;
	uint64_t gpu = 0;

	pvr_need(&need, kind, bytes, 256);
	pvr_shelf_open(shelf);
	do {
		if ((result = pvr_rooms_have(&shelf->rooms, &need, &say)) == PVR_OK) {
			memset(pvr_room_take(&shelf->rooms, kind, bytes, 256, &gpu), 0x5a, bytes);
		}
	} while (pvr_shelf_again(shelf, use, &result, &say, bytes));
	pvr_shelf_close(shelf);
	return result == PVR_OK ? gpu : 0;
}

static void
test_shelf(struct test_gpu *t)
{
	struct pvr_shelf *shelf = &t->device->shelf;
	struct pvr_shelf_use use[40] = { 0 }, large = { 0 };
	uint64_t gpu[40], turn;

	for (unsigned i = 0; i < 40; i++) {
		gpu[i] = test_shelve(shelf, &use[i], PVR_ROOM_SHADERS, 9000);
		test_check(gpu[i] != 0 && use[i].n == 1, "something on the shelf", i);
	}
	test_check(shelf->blocks == 6, "blocks for 40 of 9000 bytes", shelf->blocks);
	test_check(test_shelve(shelf, &large, PVR_ROOM_SHADERS, 300000) != 0, "something larger than a block", 0);
	test_check(shelf->blocks == 7, "... has one of its own", shelf->blocks);
	t->fake->memory_most = 1;
	test_check(test_shelve(shelf, &use[0], PVR_ROOM_GENERAL, 100) == 0, "no memory", 0);
	t->fake->memory_most = 0;

	turn = pvr_turn_enter(&t->device->turns);
	for (unsigned i = 0; i < 40; i++) {
		pvr_shelf_drop(shelf, &use[i]);
	}
	test_check(shelf->blocks == 7 && pvr_fake_at(t->fake, gpu[3], 9000) != NULL, "dropped under a pass", shelf->blocks);
	pvr_turn_leave(&t->device->turns, turn);
	pvr_shelf_open(shelf);
	pvr_shelf_close(shelf);
	test_check(shelf->blocks == 1 && pvr_fake_at(t->fake, gpu[3], 9000) == NULL, "dropped, and the pass has gone", shelf->blocks);
	pvr_shelf_drop(shelf, &large);
	test_check(shelf->blocks == 1, "the block that is filled stays", shelf->blocks);
}

void
test_memory(void)
{
	struct test_gpu t = test_open();

	test_turns();
	test_slots_reused(&t);
	test_slots_refused(&t);
	test_shelf(&t);
	test_close(&t);
}
