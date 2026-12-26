/* SPDX-License-Identifier: MIT-0 */
#include "pvr_pipeline_object.h"

#include "mm_log.h"

#include <stdlib.h>

/* what every compute list needs is made with the first kernel. The shelf is open */
static bool
pvr_parts_have(struct mm_device *dev)
{
	struct pvr_say say = { 0 };
	enum pvr_result result;

	if (dev->has_parts) {
		return true;
	}
	do {
		result = pvr_grid_parts_make(&dev->parts, &dev->shelf.rooms, &say);
	} while (pvr_shelf_again(&dev->shelf, &dev->parts_use, &result, &say, 0));
	if (result != PVR_OK) {
		mm_set_error(MM_DRIVER ": what compute jobs need: %s", say.why);
	}
	return dev->has_parts = result == PVR_OK;
}

static bool
pvr_kernel_shelve(struct mm_kernel *k, const char *name)
{
	struct mm_device *dev = k->device;
	struct pvr_say say = { 0 };
	enum pvr_result result;

	if (!pvr_parts_have(dev) || !pvr_shader_shelve(dev, &k->shader, &k->compiled.program, &k->use, name)) {
		return false;
	}
	do {
		result = pvr_kernel_make(&k->kernel, &k->shader, &dev->parts, &dev->shelf.rooms, &say);
	} while (pvr_shelf_again(&dev->shelf, &k->use, &result, &say, 0));
	if (result != PVR_OK) {
		mm_set_error(MM_DRIVER ": not supported: function %s: %s", name, say.why);
	}
	return result == PVR_OK;
}

struct mm_kernel *
mm_kernel_new(struct mm_device *dev, const struct mm_air_function *function)
{
	struct mm_kernel *k = calloc(1, sizeof(*k));
	bool made;

	if (k == NULL) {
		mm_set_error(MM_DRIVER ": out of memory");
		return NULL;
	}
	k->device = dev;
	if ((made = pvr_compile_kernel(dev, function, &k->compiled))) {
		pvr_shelf_open(&dev->shelf);
		made = pvr_kernel_shelve(k, mm_air_function_name(function));
		pvr_shelf_close(&dev->shelf);
		pvr_wants_take(&k->wants, &k->compiled);
	}
	if (!made) {
		mm_kernel_destroy(k);
		return NULL;
	}
	return k;
}

void
mm_kernel_destroy(struct mm_kernel *k)
{
	if (k != NULL) {
		pvr_shelf_drop(&k->device->shelf, &k->use);
		pvr_program_end(&k->compiled.program);
		free(k);
	}
}

bool
mm_argument_buffers(void)
{
	return true;
}

const struct mm_argbuf *
mm_kernel_argbuf(const struct mm_kernel *k)
{
	return &k->compiled.facts.argbuf;
}

void
mm_kernel_get_props(const struct mm_kernel *k, struct mm_kernel_props *out)
{
	const struct pvr_facts *facts = &k->compiled.facts;
	const struct pvr_program *program = &k->compiled.program;

	*out = (struct mm_kernel_props){
		.static_threadgroup_bytes = facts->threadgroup_bytes,
		.threadgroup_arg = facts->threadgroup_arg != 0,
		.threadgroup_arg_base = facts->threadgroup_arg_base,
		.device_buffers = facts->device_buffers,
		.constant_buffers = facts->constant_buffers,
		.textures = pvr_program_textures(program),
		.samplers = pvr_program_samplers(program),
		.images = facts->images,
		.work_registers = program->temps,
		.scratch_bytes = program->scratch_bytes,
	};
}
