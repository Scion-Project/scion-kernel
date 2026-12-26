/* SPDX-License-Identifier: MIT-0 */
/* Loads, stores and atomics, through what the caller calls memory. */
#include "pvr_sim_parts.h"
#include "pvr_sim_image.h"

static bool
pvr_sim_number(struct pvr_sim *sim, const uint32_t *f, enum pvr_field bank, uint32_t *out)
{
	*out = f[bank + 1];
	return f[bank] == PVR_BANK_NUMBER || pvr_sim_stop(sim, "a load or store whose size is not in it");
}

/* what PVR_TEXEL has above the address */
#define PVR_SIM_ADDRESS (((uint64_t)1 << (32u + PVR_TEXEL_FORMAT)) - 1u)

/* a texel where PVR_TEXEL said, as wide as it said */
static bool
pvr_sim_store_texel(struct pvr_sim *sim, const uint32_t *f)
{
	uint64_t address;
	uint32_t data[4], bytes;

	if (f[PVR_ROWS_BANK] != PVR_BANK_NUMBER || f[PVR_ROWS] != 1 || f[PVR_BYTES_BANK] != PVR_BANK_NUMBER || f[PVR_BYTES] != 4 ||
	    (f[PVR_OFF_BANK] | f[PVR_STRIDE_BANK] | f[PVR_SKIP]) != 0) {
		return pvr_sim_stop(sim, "a texel stored with a field that is not known");
	}
	if (!pvr_sim_get_pair(sim, f[PVR_ADDR_BANK], f[PVR_ADDR], &address)) {
		return false;
	}
	bytes = pvr_sim_texel_bytes((uint32_t)(address >> (32u + PVR_TEXEL_FORMAT)));
	for (uint32_t i = 0; i < 4; i++) {
		if (!pvr_sim_get(sim, f[PVR_DATA_BANK], f[PVR_DATA] + i, &data[i])) {
			return false;
		}
	}
	if (bytes == 0 || !sim->memory.write(sim->memory.owner, address & PVR_SIM_ADDRESS, data, bytes)) {
		return pvr_sim_stop(sim, "a texel stored where there is no image");
	}
	sim->stored = sim->count;
	sim->written = sim->placed;
	sim->fences = 0;
	return true;
}

static bool
pvr_sim_atomic(struct pvr_sim *sim, const uint32_t *f, uint64_t address)
{
	uint32_t was, with, now, looked_for;

	address &= PVR_SIM_ADDRESS;
	if ((address & 3u) != 0 || !sim->memory.read(sim->memory.owner, address, &was, sizeof(was))) {
		return pvr_sim_stop(sim, "an atomic on memory that is not there");
	}
	if (!pvr_sim_get(sim, f[PVR_DATA_BANK], f[PVR_DATA], &with)) {
		return false;
	}
	switch (f[PVR_ATOMIC]) {
	case PVR_ATOMIC_ADD: now = was + with; break;
	case PVR_ATOMIC_EXCHANGE: now = with; break;
	case PVR_ATOMIC_UMIN: now = with < was ? with : was; break;
	case PVR_ATOMIC_UMAX: now = with > was ? with : was; break;
	case PVR_ATOMIC_SMIN: now = (int32_t)with < (int32_t)was ? with : was; break;
	case PVR_ATOMIC_SMAX: now = (int32_t)with > (int32_t)was ? with : was; break;
	case PVR_ATOMIC_AND: now = was & with; break;
	case PVR_ATOMIC_OR: now = was | with; break;
	case PVR_ATOMIC_XOR: now = was ^ with; break;
	case PVR_ATOMIC_COMPARE:
		if (!pvr_sim_get(sim, f[PVR_DATA_BANK], f[PVR_DATA] + 1u, &looked_for)) {
			return false;
		}
		now = was == looked_for ? with : was;
		break;
	default: return pvr_sim_stop(sim, "an atomic that is not known");
	}
	if (!sim->memory.write(sim->memory.owner, address, &now, sizeof(now))) {
		return pvr_sim_stop(sim, "an atomic on memory that is not there");
	}
	sim->stored = sim->count;
	return f[PVR_DST_BANK] == PVR_BANK_NONE || pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], was, PVR_SIM_MEMORY);
}

/* one byte or one half. What a load leaves in the rest of the register is not known: something no shader may count on */
static bool
pvr_sim_narrow(struct pvr_sim *sim, const uint32_t *f, uint64_t address, uint32_t bytes)
{
	uint32_t mask = bytes == 1 ? 0xffu : 0xffffu, word = 0;
	uint16_t half;
	uint8_t byte;

	if (address % bytes != 0) {
		return pvr_sim_stop(sim, "a load or store of a half that lies in two");
	}
	if (f[PVR_OP] == PVR_MEMORY_LOAD) {
		if (sim->memory.read(sim->memory.owner, address, bytes == 1 ? (void *)&byte : (void *)&half, bytes)) {
			word = bytes == 1 ? byte : half;
		} else if (!pvr_sim_open(sim, "a load from memory that is not there")) {
			return false;
		}
		return pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], word | (0xa5c396e1u & ~mask), PVR_SIM_MEMORY);
	}
	if (f[PVR_OP] != PVR_MEMORY_STORE) {
		return pvr_sim_stop(sim, "something else than a load or a store");
	}
	if (!pvr_sim_get(sim, f[PVR_DATA_BANK], f[PVR_DATA], &word)) {
		return false;
	}
	byte = (uint8_t)word;
	half = (uint16_t)word;
	if (!sim->memory.write(sim->memory.owner, address, bytes == 1 ? (void *)&byte : (void *)&half, bytes) &&
	    !pvr_sim_open(sim, "a store to memory that is not there")) {
		return false;
	}
	sim->stored = sim->count;
	return true;
}

bool
pvr_sim_memory(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	uint32_t rows, stride = 0, bytes, offset = 0, word;
	uint64_t address;

	if (f[PVR_OP] == PVR_MEMORY_FENCE) {
		/* one that was not waited for is no other one */
		sim->fences += sim->given[PVR_SIM_MEMORY] <= sim->through[PVR_SIM_MEMORY];
		sim->fence = sim->drained = sim->count;
		return (f[PVR_X32] == 2 && f[PVR_COHERENT] == 1) || pvr_sim_stop(sim, "a fence that is not known");
	}
	if (sim->fence > sim->through[PVR_SIM_MEMORY]) {
		return pvr_sim_stop(sim, "a load or store after the group met and before a fence was waited for");
	}
	if ((f[PVR_X7] | f[PVR_X11] | f[PVR_X26] | f[PVR_X28] | f[PVR_X30] | f[PVR_X32]) != 0 ||
	    (f[PVR_COHERENT] != (f[PVR_OP] == PVR_MEMORY_ATOMIC) && f[PVR_OP] != PVR_MEMORY_STORE_TEXEL)) {
		return pvr_sim_stop(sim, "a load or store with a field that is not known");
	}
	if (f[PVR_OP] == PVR_MEMORY_STORE_TEXEL) {
		return pvr_sim_store_texel(sim, f);
	}
	if (!pvr_sim_get_pair(sim, f[PVR_ADDR_BANK], f[PVR_ADDR], &address) ||
	    (f[PVR_OFF_BANK] != PVR_BANK_NONE && !pvr_sim_get(sim, f[PVR_OFF_BANK], f[PVR_OFF], &offset)) ||
	    !pvr_sim_number(sim, f, PVR_ROWS_BANK, &rows) || !pvr_sim_number(sim, f, PVR_BYTES_BANK, &bytes)) {
		return false;
	}
	address += offset;
	if (f[PVR_OP] == PVR_MEMORY_ATOMIC && f[PVR_SKIP] == 0) {
		return pvr_sim_atomic(sim, f, address);
	}
	if (!pvr_sim_number(sim, f, PVR_STRIDE_BANK, &stride)) {
		return false;
	}
	address += (uint64_t)f[PVR_SKIP] * stride;
	if (rows == 1 && (bytes == 1 || bytes == 2)) {
		return pvr_sim_narrow(sim, f, address, bytes);
	}
	if (rows == 0 || bytes == 0 || bytes % 4 != 0 || (address & 3u) != 0) {
		return pvr_sim_stop(sim, "a load or store that is not of whole words");
	}
	for (uint32_t i = 0; i < rows * (bytes / 4); i++) {
		uint64_t at = address + (uint64_t)(i / (bytes / 4)) * stride + (uint64_t)(i % (bytes / 4)) * 4u;

		if (f[PVR_OP] == PVR_MEMORY_LOAD) {
			word = 0;
			if (!sim->memory.read(sim->memory.owner, at, &word, 4) && !pvr_sim_open(sim, "a load from memory that is not there")) {
				return false;
			}
			if (!pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST] + i, word, PVR_SIM_MEMORY)) {
				return false;
			}
		} else if (f[PVR_OP] == PVR_MEMORY_STORE) {
			if (!pvr_sim_get(sim, f[PVR_DATA_BANK], f[PVR_DATA] + i, &word)) {
				return false;
			}
			if (!sim->memory.write(sim->memory.owner, at, &word, 4) && !pvr_sim_open(sim, "a store to memory that is not there")) {
				return false;
			}
			sim->stored = sim->count;
		} else {
			return pvr_sim_stop(sim, "something else than a load or a store");
		}
	}
	return true;
}
