/* SPDX-License-Identifier: MIT-0 */
/*
 * A small model of a PowerVR 71.x core that runs compute jobs, for the tests: behind tools/pvr_fw_model.h's firmware
 * it walks the page tables, reads the list of blocks, runs the PDS programs and the few shader instructions there
 * are, and stores to memory. It is written from what the stock driver's lists and programs look like and shares no
 * line with the headers under test. What the hardware would hang or fault on counts in `core.wrong`.
 */
#ifndef PVR_CORE_MODEL_H
#define PVR_CORE_MODEL_H

#include "pvr_fw_model.h"

static struct {
	unsigned wrong, dispatches, fences, tasks, setups, stores;
	bool lazy;              /* says that it is done and does nothing */
	uint64_t root;
	uint32_t cached[4096][2], n_cached;     /* stores not written back: offset, value */
	uint32_t shift;         /* the size of its pages, which real ones have in a register */
} core;

#define WRONG(x) do { if (x) { core.wrong++; if (core.wrong < 10) printf("pvr_core_model: line %d: %s\n", __LINE__, #x); } } while (0)

/* a GPU address to an offset in the reserved range; 0: not mapped, or not there */
static uint32_t
core_walk(uint64_t va)
{
	const uint64_t pc = core.root - fw.reserved_pa + (va >> 30 & 1023) * 4;
	uint64_t pd, pt, e;

	if (va >> 40) return 0;
	e = m((uint32_t)pc);
	if (!(e & 1)) return 0;
	pd = ((e & 0xfffffff0) << 8) - fw.reserved_pa + (va >> 21 & 511) * 8;
	e = m64((uint32_t)pd);
	if (!(e & 1)) return 0;
	{
		const uint32_t shift = core.shift;
		pt = (e & 0xffffffffe0) - fw.reserved_pa + (va & 0x1fffff) / (1u << shift) * 8;
		e = m64((uint32_t)pt);
		if (!(e & 1)) return 0;
		return (uint32_t)((e & 0xfffffff000 & ~((1ull << shift) - 1)) - fw.reserved_pa + (va & ((1u << shift) - 1)));
	}
}

static uint32_t
core_read(uint64_t va)
{
	const uint32_t at = core_walk(va);
	WRONG(at == 0 || (va & 3));
	return at == 0 ? 0 : m(at & ~3u);
}

static void
core_shader(uint32_t code, uint32_t temps, const uint32_t in[16], uint32_t ready)
{
	uint64_t pc = 0xe000000000ull + ((uint64_t)code << 2);
	uint32_t waits = 0;

	(void)temps;
	for (int i = 0; i < 16; i++) {
		const uint32_t w = core_read(pc);
		if ((w & 0xfffff0ff) == 0x8000001c && (w >> 8 & 3) == 3) {       /* the end, after some counters */
			WRONG((waits & ~(w >> 10 & 15)) != 0);          /* a store still under way */
			return;
		}
		if ((w & 0x01ffffff) == 0x4044e) {
			const uint32_t w1 = core_read(pc + 4), w2 = core_read(pc + 8), w3 = core_read(pc + 12);
			const uint32_t data = w >> 25, base = w1 >> 10 & 63, bytes = w2 >> 21;
			WRONG((w1 & 0xffff03ff) != 0x180c021c || (w2 & 0x1fffff) != 0x3f0 || w3 != 0x83000004 || bytes == 0 || (bytes & 3));
			WRONG((base & 1) || base + 1 > 15 || data + bytes / 4 > 16);
			for (uint32_t k = 0; k < bytes / 4 && data + k < 16 && base < 15; k++) {
				const uint64_t va = ((uint64_t)in[base + 1] << 32 | in[base]) + 4 * k;
				const uint32_t at = core_walk(va);
				WRONG(!(ready >> base & 1) || !(ready >> (base + 1) & 1) || !(ready >> (data + k) & 1));
				WRONG(at == 0 || core.n_cached == 4096);
				if (at != 0 && core.n_cached < 4096) {
					core.cached[core.n_cached][0] = at;
					core.cached[core.n_cached++][1] = in[data + k];
				}
			}
			core.stores++;
			waits |= 1;
			pc += 16;
			continue;
		}
		WRONG(true);
		return;
	}
	WRONG(true);            /* it never ends */
}

/* a PDS program: `setup` tells the task that sets a workgroup up from the rest. Fences signalled */
static uint32_t
core_pds(uint32_t data_at, uint32_t code_at, uint32_t quads, bool setup, uint32_t room)
{
	uint32_t in[16] = { 0 }, ready = 0, fences = 0, pc = 0;
	bool closed = false;

	for (int steps = 0; steps < 32; steps++) {
		const uint32_t w = core_read(0xda00000000ull + code_at + pc * 4);
		if (w == 0xd2800000) return fences;
		if (w >> 16 == 0xdcb4) {
			pc += setup ? 1 : (w & 0xffff);
			continue;
		}
		if ((w & 0xf3f00000) == 0xf0000000) {
			const uint32_t a = (w >> 3 & 255) * 2, b = w >> 11 & 511;
			uint32_t lo, hi, with;
			WRONG(a + 1 >= quads * 4 || b >= quads * 4);
			lo = core_read(0xda00000000ull + data_at + a * 4);
			hi = core_read(0xda00000000ull + data_at + a * 4 + 4);
			with = core_read(0xda00000000ull + data_at + b * 4);
			switch (w & 7) {
			case 1:
				for (uint32_t k = 0; k < 4; k++) {
					if (with >> k & 1) {
						const uint32_t to = (with >> 13 & 63) * 4 + k;
						WRONG(to >= room || to >= 16 || closed);
						if (to < 16) { in[to] = (with >> (4 + 2 * k) & 3) ? hi : lo; ready |= 1u << to; }
					}
				}
				closed = with >> 31;
				break;
			case 2:
				WRONG((hi & 1) || with != 0 || (ready != 0 && !closed));
				core_shader(lo, (hi >> 1) * 2, in, ready);
				core.tasks++;
				break;
			case 3:
				WRONG(lo != 1 || hi != 0 || with != 0);
				fences++;
				break;
			default:
				WRONG(true);
			}
			if (w >> 26 & 1) return fences;
			pc++;
			continue;
		}
		WRONG(true);
		return fences;
	}
	WRONG(true);
	return fences;
}

/* the job whose payload is at `body` in the ring, of the context at `cx`. true: done */
static bool
core_compute(uint32_t cx, uint32_t body, uint32_t size)
{
	uint64_t list = m64(body + 0x18);

	core.root = m64(fw_at(m(cx + 0x68), 0x40));
	(void)fw_at(m(cx + 0x10), 16);
	WRONG(size != 128 || m(body) != 0 || m(body + 0x50) != 1 || m64(body + 0x28) != 0x1402083);
	WRONG(core_walk(m64(body + 0x08) << 2) == 0 || core_walk(m64(body + 0x10) << 2) == 0);
	WRONG(core_walk(m64(body + 0x20)) == 0 || (m64(body + 0x20) & 0xff) || core_walk(m64(body + 0x20) + 0x7ff) == 0);
	WRONG(core_walk(m64(body + 0x30)) == 0 || (m64(body + 0x30) & 0x7f) || core_walk(m64(body + 0x30) + 0x3ff) == 0);
	WRONG(m64(body + 0x20) < m64(body + 0x30) + 0x400 && m64(body + 0x30) < m64(body + 0x20) + 0x800);
	if (core.lazy) return true;
	for (int n = 0; n < 16; n++, list += 32) {
		uint32_t w[8];
		for (int i = 0; i < 8; i++) w[i] = core_read(list + 4u * i);
		if (w[0] >> 30 == 0) {
			const uint32_t quads = w[0] >> 1 & 63, room = (w[0] >> 12 & 127) * 2;
			const uint32_t local = ((w[7] >> 20) + 1) * ((w[7] >> 10 & 1023) + 1) * ((w[7] & 1023) + 1);
			WRONG(!(w[0] & 1) || (w[0] >> 7 & 31) != 1 || (w[0] >> 19) != 0 || (w[1] & 15) || (w[2] & 15) || quads == 0);
			WRONG((w[6] & 0x1ffffff) != 0x1000 || w[6] >> 25 != (local * 8 < 128 ? local * 8 : 0));
			core.dispatches++;
			for (uint64_t g = 0; g < (uint64_t)(w[3] + 1) * (w[4] + 1) * (w[5] + 1) && g < 64; g++) {
				const uint32_t before = core.stores;
				core.setups++;
				(void)core_pds(w[1], w[2], quads, true, room);
				WRONG(core.stores != before);
				for (uint32_t i = 0; i < local; i++) (void)core_pds(w[1], w[2], quads, false, room);
			}
			continue;
		}
		WRONG(w[0] >> 30 != 3 || !(w[0] >> 27 & 1) || (w[0] & 0x7ffffff) != 2 || (w[1] & 12) != 4 || (w[2] & 15));
		WRONG(w[3] || w[4] || w[5] || w[6] != 0x10000000 || w[7]);
		if (w[0] >> 30 != 3) return false;
		WRONG(core_pds(w[1] & ~15u, w[2], 1, false, 0) != 1);
		core.fences++;
		if (w[0] >> 28 & 1) {
			WRONG(!(w[1] & 2) || core.fences < 2);
			return true;
		}
		WRONG(w[1] & 2);
	}
	WRONG(true);            /* the list never ends */
	return false;
}

static void
core_write_back(void)
{
	for (uint32_t i = 0; i < core.n_cached; i++) {
		mem[core.cached[i][0] / 4] = core.cached[i][1];
	}
	core.n_cached = 0;
}

/* the core put behind the firmware, fresh */
static void
core_there(void)
{
	memset(&core, 0, sizeof(core));
	core.shift = 14;
	fw.compute = core_compute;
	fw.write_back = core_write_back;
}

#endif
