/* SPDX-License-Identifier: MIT-0 */
/*
 * A small model of a PowerVR core's firmware for the tests: it reads the kernel's ring, runs contexts' rings, writes
 * fences and sends messages, all in an array that stands for the GPU's reserved memory. It is written from the
 * layout's description and shares only the numbers with the code under test. What a real firmware would trip over
 * (a pointer out of place, a head in the wrong place, a ring overrun, a page table it cannot walk) counts in `wrong`.
 */
#ifndef PVR_FW_MODEL_H
#define PVR_FW_MODEL_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.pvr_fwif_71.h"
#include "hakios.pvr_fwif_71_job.h"
#include "hakios.pvr_fwshare.h"

#define FW_CONTEXTS 256
static uint32_t *mem;
static struct {
	unsigned wrong, unflushed, rings;
	uint32_t ran[4096], n_ran;              /* jobs done: context id << 16 | number */
	uint32_t context[FW_CONTEXTS], n_contexts, end[FW_CONTEXTS];
	uint32_t forgets, types[4096], n_types;
	uint32_t drops, ran_at_drop;            /* the cache emptied: how often, and how many jobs had run the last time */
	bool hold_forget, hold_jobs, hold_write_back, hold_drop, deaf;      /* told to do nothing of one kind, or nothing at all */
	uint32_t hang_job;                      /* the job (as in ran) that never finishes */
	bool hung;
	uint32_t reserved_pa;
	bool (*compute)(uint32_t cx, uint32_t body, uint32_t size);     /* a core (tools/pvr_core_model.h), or none */
	void (*write_back)(void);
	/* the two halves of a picture (tools/pvr_draw_model.h), or none. false: not done yet */
	bool (*sort)(uint32_t cx, uint32_t body, uint32_t size);
	bool (*colour)(uint32_t cx, uint32_t body, uint32_t size, bool spill);
	bool (*answer)(uint32_t cmd);           /* to a message of the firmware's; false: one it did not ask for */
	uint32_t target[FW_CONTEXTS];           /* of the job that runs in each */
	uint32_t cleaned[4096][2], n_cleaned;   /* what it let go of: the kind and the block */
	bool stubborn;                          /* never lets go */
	bool confused;                          /* does not know what it is to let go of */
} fw;

static uint32_t m(uint32_t off) { return mem[off / 4]; }
static uint64_t m64(uint32_t off) { return (uint64_t)mem[off / 4 + 1] << 32 | mem[off / 4]; }

static void
wr32(void *ctx, uint32_t off, uint32_t value)
{
	(void)ctx;
	if ((off & 3) || off < PVR71_MAIN_HEAP || off >= PVR71_RAW_SIZE) {
		fw.wrong++;
		return;
	}
	mem[off / 4] = value;
	fw.unflushed++;
}

static uint32_t
rd32(void *ctx, uint32_t off)
{
	(void)ctx;
	if ((off & 3) || off < PVR71_MAIN_HEAP || off >= PVR71_RAW_SIZE) {
		fw.wrong++;
		return 0xffffffffu;
	}
	return mem[off / 4];
}

static void flush(void *ctx) { (void)ctx; fw.unflushed = 0; }

/* a pointer as the firmware holds it, to `len` bytes of the shared part */
static uint32_t
fw_at(uint32_t pointer, uint32_t len)
{
	const uint32_t off = pointer - PVR71_VA_UNCACHED;
	if (pointer < PVR71_VA_UNCACHED + PVR71_MAIN_HEAP || off > PVR71_RAW_SIZE - len || (off & 3)) {
		fw.wrong++;
		return PVR71_MAIN_HEAP;
	}
	return off;
}

static bool
fw_step(uint32_t slot)
{
	const uint32_t cx = fw.context[slot], ctl = fw_at(m(cx), 0x20), bytes = m(ctl + 0xc) + 1, ring = fw_at(m(cx + 4), bytes), id = m(cx + 0x6c);
	uint32_t r = m(ctl + 4), type, size, number;

	if (r == fw.end[slot]) {
		return false;
	}
	if (r + 16 > bytes || (r & 7)) {
		fw.wrong++;
		return false;
	}
	type = m(ring + r);
	size = m(ring + r + 4);
	number = m(ring + r + 8);
	fw.wrong += r + 16 + size > bytes || (size & 7) || m(ring + r + 12) != number;
	if (size > bytes - r - 16) {
		return false;
	}
	switch (type) {
	case 0x2abc00d4:
	case 0x2abc00d7:
		fw.wrong += size == 0 || (type == 0x2abc00d7 && (size != 8 || m(cx + 0xe0) != 3));
		for (uint32_t i = 0; i < size; i += 8) {
			if (m(fw_at(m(ring + r + 16 + i), 4)) != m(ring + r + 20 + i)) {
				mem[(cx + 0x60) / 4] = m(ring + r + 16 + i);
				return false;
			}
		}
		break;
	case 0x2abc00d5:
		fw.wrong += size != 8 && size != 16;
		if (fw.hold_jobs) {
			return false;
		}
		if (fw.hang_job == (id << 16 | number)) {
			fw.hung = true;
			return false;
		}
		for (uint32_t i = 0; i < size; i += 8) {
			mem[fw_at(m(ring + r + 16 + i), 4) / 4] = m(ring + r + 20 + i);
		}
		if (fw.target[slot] != 0) {
			mem[(fw.target[slot] + 0xc4) / 4]++;
			fw.target[slot] = 0;
		}
		fw.ran[fw.n_ran++ % 4096] = id << 16 | number;
		break;
	case 0x2abc80d2:
		fw.wrong += size != 0;
		break;
	case 0x2abc80cd:
		fw.wrong += size == 0 || m(cx + 0xe0) != 4;
		if (fw.compute != NULL) {
			if (!fw.compute(cx, ring + r + 16, size)) {
				return false;
			}
			break;
		}
		for (uint32_t i = 0; i < size; i += 4) {
			fw.wrong += m(ring + r + 16 + i) != (number << 16 | i / 4);     /* what the test puts there */
		}
		break;
	case 0x2abc80c9:
	case 0x2abc80cb:
		fw.wrong += m(cx + 0xe0) != (type == 0x2abc80c9 ? 2 : 3);
		fw.target[slot] = fw_at(m(ring + r + 20), 0x100);
		if (fw.hang_job == (id << 16 | number)) {
			fw.hung = true;
			return false;
		}
		if (!(type == 0x2abc80c9 ? fw.sort != NULL && fw.sort(cx, ring + r + 16, size) : fw.colour != NULL && fw.colour(cx, ring + r + 16, size, false))) {
			return false;
		}
		break;
	case 0x2abc80cc:                /* only when the lists are full, and then not from here */
		fw.wrong += m(cx + 0xe0) != 3 || m(ring + r + 16 + size) != 0x2abc80cb || m(ring + r + 20 + size) != size;
		break;
	case 0x2abc00dd:
		fw.wrong += r + 16 + size != bytes;
		break;
	default:
		fw.wrong++;
		return false;
	}
	r = (r + 16 + size) & (bytes - 1);
	mem[(ctl + 4) / 4] = r;
	mem[(ctl + 8) / 4] = r;
	return true;
}

static void
fw_kick(uint32_t cmd)
{
	const uint32_t cx = fw_at(m(cmd + 8), PVR71_SZ_CONTEXT), mc = fw_at(m(cx + 0x68), 0x40), last = m(cmd + 0x10);
	uint32_t i;

	fw.wrong += (last != PVR71_RING_SIZE - 1 && last != 0x7fff) || m(cmd + 0x14) > 3 || (m(cmd + 0xc) & 15) != 0 || m(cmd + 0xc) > last;
	fw.wrong += (m(cx + 0xe0) == 2 || m(cx + 0xe0) == 3) != (m(cmd + 0x14) != 0);
	for (i = 0; i < m(cmd + 0x14) && i < 3; i++) {
		mem[fw_at(m(cmd + 0x18 + 4 * i), 8) / 4]++;
	}
	fw.wrong += m64(cx + 8) != PVR71_RAW_HEAP_VA + (m(cx + 4) & ~PVR71_VA_UNCACHED) || m(cx + 0x24) != 2 || m(cx + 0x84) >> 24 != 0;
	fw.wrong += m(fw_at(m(cx), 0x20) + 0xc) != last || m(fw_at(m(cx), 0x20)) != 0;
	fw.wrong += m64(mc) < fw.reserved_pa + PVR71_MAIN_HEAP || m64(mc) >= fw.reserved_pa + PVR71_RAW_SIZE || (m64(mc) & 0xfff) || m(mc + 8) != 0xffffffffu;
	for (i = 0; i < fw.n_contexts && fw.context[i] != cx; i++) {
	}
	if (i == fw.n_contexts) {
		if (i == FW_CONTEXTS) {
			fw.wrong++;
			return;
		}
		fw.context[fw.n_contexts++] = cx;
	}
	fw.end[i] = m(cmd + 0xc);
}

/* does it let go of something: bit 1 when a job still has it. Whose a job is, is not looked at but for a target's */
static uint32_t
fw_clean_up(uint32_t what, uint32_t at)
{
	bool busy = fw.stubborn;

	fw.wrong += what > 3 || (what == 2) != (what == 2 && m(at + 0x58) == 0x40000000u + (at & ~0xfffu) + 0x200);
	if (what == 1 || what == 2) {
		busy |= m(at + 0xc0) != m(at + 0xc4);
	}
	for (uint32_t i = 0; i < fw.n_contexts; i++) {
		const bool rests = m(fw_at(m(fw.context[i]), 0x20) + 4) == fw.end[i];
		if (what == 3 && m(fw.context[i] + 0xe0) != 4) {
			busy |= !rests;
		}
		if (what == 0 && fw.context[i] == at) {
			busy |= !rests;
			if (!busy) {
				fw.n_contexts--;
				fw.context[i] = fw.context[fw.n_contexts];
				fw.end[i] = fw.end[fw.n_contexts];
				fw.target[i] = fw.target[fw.n_contexts];
				break;
			}
		}
	}
	if (!busy) {
		fw.cleaned[fw.n_cleaned % 4096][0] = what;
		fw.cleaned[fw.n_cleaned++ % 4096][1] = at;
	}
	return busy ? 2 : 0;
}

/* everything it can do now */
static void
fw_run(const struct pvr_share *s)
{
	bool more = true;
	uint32_t answer;

	fw.wrong += fw.unflushed != 0;
	if (fw.deaf) {
		return;
	}
	while (m(s->kccb_ctl + 4) != m(s->kccb_ctl)) {
		const uint32_t slot = m(s->kccb_ctl + 4), cmd = s->kccb + slot * PVR71_SZ_KCCB_CMD;
		fw.types[fw.n_types++ % 4096] = m(cmd);
		if ((m(cmd) == PVR71_CMD_FORGET && fw.hold_forget) || (m(cmd) == 0x2abc0068 && (m(cmd + 12) == 1 ? fw.hold_drop : fw.hold_write_back))) {
			break;
		}
		answer = 0;
		switch (m(cmd)) {
		case 0x2abc0065:
			fw_kick(cmd);
			break;
		case 0x2abc0071:
			fw.wrong += m(cmd + 0x24) != m(cmd + 8) + 0x1e0;
			fw_kick(cmd);
			fw_kick(cmd + 0x1c);
			break;
		case 0x2abc0069:
			answer = fw.confused ? 1u << 3 : fw_clean_up(m(cmd + 8), fw_at(m(cmd + 12), 0x100));
			break;
		case 0x2abc006c:
		case 0x2abc006d:
			fw.wrong += fw.answer == NULL || !fw.answer(cmd);
			break;
		case 0x2abc0066:
			fw.wrong += m(cmd + 8) != 0x807;
			mem[fw_at(m(cmd + 12), 4) / 4] = m(cmd + 16);
			fw.forgets++;
			break;
		case 0x2abc0068:
			if (m(cmd + 12) == 1) {
				fw.wrong += (m(cmd + 8) | m(cmd + 16) | m(cmd + 20) | m(cmd + 24) | m(cmd + 28)) != 0;
				fw.drops++;
				fw.ran_at_drop = fw.n_ran;
				break;
			}
			fw.wrong += m(cmd + 12) != 0x100 || fw.n_contexts == 0 || fw_at(m(cmd + 8), PVR71_SZ_CONTEXT) == 0;
			if (fw.write_back != NULL) {
				fw.write_back();
			}
			break;
		case 0x2abc00c8:
			fw.wrong += m(cmd + 8) != 1 || m(cmd + 12) != 1;
			mem[(s->sysdata + 8) / 4] = 0;
			break;
		case PVR71_CMD_HEALTH:
		case PVR71_CMD_STATEFLAGS:
			break;
		default:
			fw.wrong++;
		}
		mem[(s->kccb_rtn + slot * 4) / 4] |= 1 | answer;
		mem[(s->kccb_ctl + 4) / 4] = (slot + 1) & 0x3ff;
	}
	while (more) {
		more = false;
		for (uint32_t i = 0; i < fw.n_contexts; i++) {
			more |= fw_step(i);
		}
	}
}

/* a message for the kernel: its words from the type on. false: the ring is full */
static bool
fw_say(const struct pvr_share *s, const uint32_t *words, uint32_t n)
{
	const uint32_t w = m(s->fwccb_ctl), next = (w + 1) & 0x1f;

	if (next == m(s->fwccb_ctl + 4)) {
		return false;
	}
	memset(&mem[(s->fwccb + w * 0x70) / 4], 0, 0x70);
	memcpy(&mem[(s->fwccb + w * 0x70) / 4], words, n * 4);
	mem[s->fwccb_ctl / 4] = next;
	return true;
}

#endif
