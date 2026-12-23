/* SPDX-License-Identifier: MIT-0 */
#include "pvr_pipeline_object.h"

#include "mm_log.h"

uint32_t
pvr_program_least(const struct pvr_program *program)
{
	const uint32_t words = program->count * 4;

	return words > program->table_bytes ? words : program->table_bytes;
}

bool
pvr_shader_shelve(struct mm_device *dev, struct pvr_shader *shader, struct pvr_program *program, struct pvr_shelf_use *use, const char *name)
{
	struct pvr_say say = { 0 };
	enum pvr_result result;

	do {
		result = pvr_shader_place(shader, program, &dev->shelf.rooms, &say);
	} while (pvr_shelf_again(&dev->shelf, use, &result, &say, pvr_program_least(program)));
	if (result != PVR_OK) {
		mm_set_error(MM_DRIVER ": not supported: function %s: %s", name, say.why);
	} else {
		pvr_program_placed(program);
	}
	return result == PVR_OK;
}
