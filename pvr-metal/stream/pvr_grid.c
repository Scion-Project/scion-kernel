/* SPDX-License-Identifier: MIT-0 */
#include "pvr_grid.h"

#include "pvr_tiny.h"

#include <string.h>

#define PVR_WORDS_ALIGN         16u
#define PVR_CODE_ALIGN          64u
#define PVR_GRID_PIECE_WORDS    (PVR_CDM_PIECE_BYTES / 4u)
#define PVR_FENCE_DATA_WORDS    4u

/* -- what is written once -- */

static uint32_t
pvr_grid_program(struct pvr_rooms *rooms, const uint32_t *w, uint32_t n)
{
	return pvr_room_offset(PVR_ROOM_PROGRAMS, pvr_room_put(rooms, PVR_ROOM_PROGRAMS, w, n, PVR_PDS_ALIGN));
}

static uint32_t
pvr_grid_shader(struct pvr_rooms *rooms, const uint32_t *w, uint32_t n)
{
	return pvr_room_offset(PVR_ROOM_SHADERS, pvr_room_put(rooms, PVR_ROOM_SHADERS, w, n, PVR_CODE_ALIGN));
}

static void
pvr_grid_flush_make(struct pvr_grid_parts *parts, struct pvr_rooms *rooms)
{
	uint32_t w[PVR_TINY_WORDS], program[PVR_SHARED_SHADER_WORDS];
	const uint32_t shader = pvr_grid_shader(rooms, w, pvr_tiny_flush(w));
	const struct pvr_load load = { .count = PVR_TINY_FLUSH_SHAREDS,
		.va = pvr_room_put(rooms, PVR_ROOM_GENERAL, pvr_tiny_flush_shared, PVR_TINY_FLUSH_SHAREDS, PVR_WORDS_ALIGN) };
	const struct pvr_piece piece = pvr_shared_shader_piece(program, &load, shader, 0);

	parts->flush_data = pvr_grid_program(rooms, program, piece.words);
	parts->flush_code = parts->flush_data + pvr_piece_code(&piece) * 4;
	parts->flush_words = piece.data_words;
}

enum pvr_result
pvr_grid_parts_make(struct pvr_grid_parts *parts, struct pvr_rooms *rooms, struct pvr_say *say)
{
	static const uint32_t fence_data[PVR_FENCE_DATA_WORDS] = { 1 };
	const uint32_t fence_code[] = { PVR_PDS_UNLESS_SETUP(2), PVR_PDS_STOP, pvr_pds_out(PVR_PDS_FENCE, 0, 2, PVR_PDS_LAST), PVR_PDS_STOP };
	struct pvr_need need = { 0 };
	enum pvr_result result;
	uint32_t w[PVR_TINY_WORDS];

	pvr_need(&need, PVR_ROOM_SHADERS, sizeof(w), PVR_CODE_ALIGN);
	pvr_need(&need, PVR_ROOM_SHADERS, sizeof(w), PVR_CODE_ALIGN);
	pvr_need(&need, PVR_ROOM_GENERAL, sizeof(pvr_tiny_flush_shared), PVR_WORDS_ALIGN);
	pvr_need(&need, PVR_ROOM_PROGRAMS, PVR_SHARED_SHADER_WORDS * 4, PVR_PDS_ALIGN);
	pvr_need(&need, PVR_ROOM_PROGRAMS, sizeof(fence_data), PVR_PDS_ALIGN);
	pvr_need(&need, PVR_ROOM_PROGRAMS, sizeof(fence_code), PVR_PDS_ALIGN);
	if ((result = pvr_rooms_have(rooms, &need, say)) != PVR_OK) {
		return result;
	}
	parts->nothing = pvr_grid_shader(rooms, w, pvr_tiny_nothing(w));
	pvr_grid_flush_make(parts, rooms);
	parts->fence_data = pvr_grid_program(rooms, fence_data, PVR_FENCE_DATA_WORDS);
	parts->fence_code = pvr_grid_program(rooms, fence_code, sizeof(fence_code) / 4);
	return PVR_OK;
}

/* -- a pipeline -- */

static const struct pvr_shared *
pvr_kernel_shared(const struct pvr_program *program, enum pvr_shared_kind kind)
{
	for (unsigned i = 0; i < program->n_shared; i++) {
		if (program->shared[i].kind == kind) {
			return &program->shared[i];
		}
	}
	return NULL;
}

/* the shader before a group's first instance, or the one that does nothing */
static uint32_t
pvr_kernel_setup(const struct pvr_program *program, const struct pvr_grid_parts *parts, struct pvr_rooms *rooms)
{
	uint32_t w[PVR_TINY_WORDS];

	if (program->group_bytes == 0) {
		return parts->nothing;
	}
	return pvr_grid_shader(rooms, w, pvr_tiny_group(w, pvr_kernel_shared(program, PVR_SHARED_GROUP_MEMORY)->at,
	    pvr_kernel_shared(program, PVR_SHARED_GROUP_BYTES)->at));
}

/* The registers in parts. Two loads for one register could come in any order, so the groups' are left out of the others:
 * they come from `arguments` if that is not 0 */
static uint32_t
pvr_kernel_loads(struct pvr_load load[PVR_LOADS_MOST], const struct pvr_kernel *kernel, uint64_t gpu, uint64_t arguments)
{
	const uint32_t end = kernel->shader->program->shared_words, at = kernel->groups_at;
	uint32_t n;

	if (at == PVR_SHAREDS_MOST) {
		return pvr_shared_split(load, gpu, 0, end);
	}
	n = pvr_shared_split(load, gpu, 0, at);
	load[n++] = (struct pvr_load){ arguments != 0 ? arguments : gpu + at * 4, at, 3 };
	return n + pvr_shared_split(&load[n], gpu, at + 3, end);
}

enum pvr_result
pvr_kernel_make(struct pvr_kernel *kernel, const struct pvr_shader *shader, const struct pvr_grid_parts *parts,
    struct pvr_rooms *rooms, struct pvr_say *say)
{
	const struct pvr_program *program = shader->program;
	const struct pvr_shared *groups = pvr_kernel_shared(program, PVR_SHARED_GROUPS);
	struct pvr_group_start start = { .shader = shader->code, .temps = program->temps, .ids = program->local_ids,
		.meets = program->meets, .own = program->group_bytes != 0, .setup_temps = program->group_bytes != 0 ? PVR_TINY_GROUP_TEMPS : 0 };
	uint32_t w[PVR_GROUP_PIECE_WORDS], code[PVR_SHARED_CODE_WORDS];
	struct pvr_load load[PVR_LOADS_MOST];
	struct pvr_need need = { 0 };
	struct pvr_piece piece;
	enum pvr_result result;

	if (start.own && (pvr_kernel_shared(program, PVR_SHARED_GROUP_MEMORY) == NULL || pvr_kernel_shared(program, PVR_SHARED_GROUP_BYTES) == NULL)) {
		return pvr_no(say, "groups with memory of their own that the shader is not told of");
	}
	pvr_need(&need, PVR_ROOM_SHADERS, PVR_TINY_WORDS * 4, PVR_CODE_ALIGN);
	pvr_need(&need, PVR_ROOM_PROGRAMS, sizeof(w), PVR_PDS_ALIGN);
	pvr_need(&need, PVR_ROOM_PROGRAMS, sizeof(code), PVR_PDS_ALIGN);
	if ((result = pvr_rooms_have(rooms, &need, say)) != PVR_OK) {
		return result;
	}
	start.setup = pvr_kernel_setup(program, parts, rooms);
	piece = pvr_group_piece(w, &start);
	*kernel = (struct pvr_kernel){ .shader = shader, .data = pvr_grid_program(rooms, w, piece.words), .data_words = piece.data_words,
		.inputs = pvr_group_inputs(&start), .loads = shader->shared_loads, .shared_code = shader->shared_code,
		.groups_at = groups != NULL ? groups->at : PVR_SHAREDS_MOST };
	kernel->code = kernel->data + pvr_piece_code(&piece) * 4;
	if (groups != NULL) {
		kernel->loads = pvr_kernel_loads(load, kernel, 0, 0);
		kernel->shared_code = pvr_grid_program(rooms, code, pvr_shared_code(code, kernel->loads));
	}
	return PVR_OK;
}

/* -- the list -- */

void
pvr_grid_begin(struct pvr_grid *grid, struct pvr_rooms *rooms, const struct pvr_grid_parts *parts)
{
	*grid = (struct pvr_grid){ .rooms = rooms, .parts = parts };
}

/* whether so many words more need another piece: every one keeps room for the way to the next */
static bool
pvr_grid_over(const struct pvr_grid *grid, uint32_t words)
{
	return grid->piece == NULL || (uint32_t)(grid->at - grid->piece) + words + PVR_CDM_LINK_WORDS > PVR_GRID_PIECE_WORDS;
}

static enum pvr_result
pvr_grid_have(const struct pvr_grid *grid, struct pvr_need *need, uint32_t words, struct pvr_say *say)
{
	if (pvr_grid_over(grid, words)) {
		pvr_need(need, PVR_ROOM_GENERAL, PVR_CDM_PIECE_BYTES, PVR_CDM_PIECE_BYTES);
	}
	return pvr_rooms_have(grid->rooms, need, say);
}

static void
pvr_grid_open(struct pvr_grid *grid, uint32_t words)
{
	uint32_t *piece;
	uint64_t gpu;

	if (!pvr_grid_over(grid, words)) {
		return;
	}
	piece = pvr_room_take(grid->rooms, PVR_ROOM_GENERAL, PVR_CDM_PIECE_BYTES, PVR_CDM_PIECE_BYTES, &gpu);
	if (grid->piece == NULL) {
		grid->list = gpu;
	} else {
		pvr_cdm_link(grid->at, gpu);
	}
	grid->at = grid->piece = piece;
}

/* -- a dispatch -- */

static enum pvr_result
pvr_grid_look(const struct pvr_dispatch_state *s, struct pvr_say *say)
{
	const struct pvr_shader *shader = s->kernel->shader;

	if (s->arguments != 0 && ((s->arguments & 3) != 0 || s->arguments >> 40 != 0)) {
		return pvr_no(say, "arguments where there is no memory");
	}
	if (s->arguments != 0 && (s->part != NULL || pvr_kernel_shared(shader->program, PVR_SHARED_GRID) != NULL)) {
		return pvr_no(say, "a grid only the core knows the size of, and a shader that asks for it");
	}
	if (shader->scratch != 0 && s->bindings->scratch == 0) {
		return pvr_no(say, "a shader that needs scratch and was given none");
	}
	if (shader->program->group_bytes != 0 && (s->group_memory == 0 || (s->group_bytes & 15) != 0 || s->group_bytes < shader->program->group_bytes)) {
		return pvr_no(say, "groups that need more memory than they were given");
	}
	return PVR_OK;
}

/* what the shader is told of the grid */
static struct pvr_grid_words
pvr_grid_own(const struct pvr_dispatch_state *s)
{
	struct pvr_grid_words own = { .group_memory = s->group_memory, .group_bytes = s->group_bytes };

	memcpy(own.groups, s->groups, sizeof(own.groups));
	memcpy(own.size, s->size, sizeof(own.size));
	for (unsigned i = 0; i < 3; i++) {
		own.instances[i] = s->groups[i] * s->size[i];
	}
	if (s->part != NULL) {
		memcpy(own.groups, s->part->groups, sizeof(own.groups));
		memcpy(own.instances, s->part->instances, sizeof(own.instances));
		memcpy(own.first_group, s->part->first_group, sizeof(own.first_group));
		memcpy(own.first_instance, s->part->first_instance, sizeof(own.first_instance));
	}
	return own;
}

/* the block that fills the shared registers */
static void
pvr_grid_shared(struct pvr_grid *grid, const struct pvr_dispatch_state *s)
{
	const struct pvr_kernel *kernel = s->kernel;
	const struct pvr_program *program = kernel->shader->program;
	const uint32_t n = program->shared_words;
	const struct pvr_grid_words own = pvr_grid_own(s);
	uint32_t word[PVR_SHAREDS_MOST], data[PVR_SHARED_DATA_WORDS];
	struct pvr_load load[PVR_LOADS_MOST];
	uint64_t gpu;

	pvr_shared_words(word, program, kernel->shader->tables, s->bindings, &own);
	gpu = pvr_room_put(grid->rooms, PVR_ROOM_GENERAL, word, n, PVR_WORDS_ALIGN);
	pvr_kernel_loads(load, kernel, gpu, s->arguments);
	pvr_cdm_once(grid->at, pvr_grid_program(grid->rooms, data, pvr_shared_data(data, load, kernel->loads)), kernel->shared_code,
	    pvr_shared_data_words(kernel->loads), n, 0);
	grid->at += PVR_CDM_WORDS;
}

static uint32_t
pvr_grid_flags(const struct pvr_dispatch_state *s)
{
	const struct pvr_program *program = s->kernel->shader->program;
	const bool several = (uint64_t)s->size[0] * s->size[1] * s->size[2] > PVR_CDM_TASK;

	return (program->atomics ? PVR_USER_GRID_ATOMICS : 0) | (program->meets && several ? PVR_USER_GRID_WAITS : 0);
}

enum pvr_result
pvr_grid_dispatch(struct pvr_grid *grid, const struct pvr_dispatch_state *s, struct pvr_say *say)
{
	const struct pvr_kernel *kernel = s->kernel;
	const struct pvr_program *program = kernel->shader->program;
	struct pvr_dispatch d = { .data = kernel->data, .code = kernel->code, .data_words = kernel->data_words, .inputs = kernel->inputs,
		.temps = program->temps, .arguments = s->arguments, .own = program->group_bytes != 0, .meets = program->meets };
	uint32_t block[PVR_CDM_WORDS], words;
	struct pvr_need need = { 0 };
	enum pvr_result result;

	if (s->arguments == 0 && (s->groups[0] == 0 || s->groups[1] == 0 || s->groups[2] == 0)) {
		return PVR_OK;
	}
	if ((result = pvr_grid_look(s, say)) != PVR_OK) {
		return result;
	}
	memcpy(d.groups, s->groups, sizeof(d.groups));
	memcpy(d.local, s->size, sizeof(d.local));
	if ((words = pvr_cdm_dispatch(block, &d)) == 0) {
		return pvr_no(say, "a group with more instances than the core can start");
	}
	pvr_need(&need, PVR_ROOM_GENERAL, program->shared_words * 4, PVR_WORDS_ALIGN);
	pvr_need(&need, PVR_ROOM_PROGRAMS, PVR_SHARED_DATA_WORDS * 4, PVR_PDS_ALIGN);
	if ((result = pvr_grid_have(grid, &need, 2 * PVR_CDM_WORDS, say)) != PVR_OK) {
		return result;
	}
	pvr_grid_open(grid, 2 * PVR_CDM_WORDS);
	if (kernel->loads != 0) {
		pvr_grid_shared(grid, s);
	}
	memcpy(grid->at, block, words * 4);
	grid->at += words;
	grid->scratch = kernel->shader->scratch > grid->scratch ? kernel->shader->scratch : grid->scratch;
	grid->flags |= pvr_grid_flags(s);
	grid->running = true;
	return PVR_OK;
}

/* -- between dispatches, and behind the last -- */

#define PVR_GRID_SETTLE_WORDS   (2 * PVR_CDM_WORDS)

/* what was stored is in memory, and everything before this is through */
static void
pvr_grid_settle(struct pvr_grid *grid)
{
	const struct pvr_grid_parts *parts = grid->parts;

	if (grid->running) {
		pvr_cdm_once(grid->at, parts->flush_data, parts->flush_code, parts->flush_words, PVR_TINY_FLUSH_SHAREDS, PVR_CDM_AFTER_SHADERS);
		pvr_cdm_fence(grid->at + PVR_CDM_WORDS, parts->fence_data, parts->fence_code, false);
		grid->at += PVR_GRID_SETTLE_WORDS;
		grid->running = false;
	}
}

enum pvr_result
pvr_grid_barrier(struct pvr_grid *grid, struct pvr_say *say)
{
	struct pvr_need need = { 0 };
	enum pvr_result result;

	if (!grid->running) {
		return PVR_OK;
	}
	if ((result = pvr_grid_have(grid, &need, PVR_GRID_SETTLE_WORDS, say)) == PVR_OK) {
		pvr_grid_open(grid, PVR_GRID_SETTLE_WORDS);
		pvr_grid_settle(grid);
	}
	return result;
}

enum pvr_result
pvr_grid_end(struct pvr_grid *grid, struct pvr_user_job *job, struct pvr_say *say)
{
	const uint32_t words = PVR_GRID_SETTLE_WORDS + PVR_CDM_WORDS;
	struct pvr_need need = { 0 };
	enum pvr_result result;

	if ((result = pvr_grid_have(grid, &need, words, say)) != PVR_OK) {
		return result;
	}
	pvr_grid_open(grid, words);
	pvr_grid_settle(grid);
	pvr_cdm_fence(grid->at, grid->parts->fence_data, grid->parts->fence_code, true);
	grid->at += PVR_CDM_WORDS;
	memset(job, 0, sizeof(*job));
	job->queue = PVR_USER_COMPUTE;
	job->size = sizeof(*job);
	job->grid.list = grid->list;
	job->grid.scratch = grid->scratch;
	job->grid.flags = grid->flags;
	return PVR_OK;
}
