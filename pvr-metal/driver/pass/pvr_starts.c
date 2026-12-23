/* SPDX-License-Identifier: MIT-0 */
#include "pvr_starts.h"

#include "mm_log.h"
#include "pvr_device.h"
#include "pvr_pipeline_object.h"

#include <stdlib.h>
#include <string.h>

struct pvr_starts_one {
	struct pvr_starts_one *next;
	struct pvr_start_state state;
	struct pvr_program program;
	struct pvr_shader shader;
	struct pvr_shelf_use use;
};

void
pvr_starts_begin(struct pvr_starts *starts)
{
	*starts = (struct pvr_starts){ 0 };
	pthread_mutex_init(&starts->lock, NULL);
}

static void
pvr_starts_drop(struct mm_device *dev, struct pvr_starts_one *one)
{
	pvr_shelf_drop(&dev->shelf, &one->use);
	pvr_program_end(&one->program);
	free(one);
}

void
pvr_starts_end(struct mm_device *dev)
{
	while (dev->starts.first != NULL) {
		struct pvr_starts_one *one = dev->starts.first;

		dev->starts.first = one->next;
		pvr_starts_drop(dev, one);
	}
	pthread_mutex_destroy(&dev->starts.lock);
}

static struct pvr_starts_one *
pvr_starts_new(struct mm_device *dev, const struct pvr_start_state *state)
{
	struct pvr_starts_one *one = calloc(1, sizeof(*one));
	bool made;

	if (one == NULL) {
		mm_set_error(MM_DRIVER ": out of memory");
		return NULL;
	}
	memcpy(&one->state, state, sizeof(*state));     /* and what is between its parts: it is compared as bytes */
	if (!pvr_start_compile(state, &one->program)) {
		mm_set_error(MM_DRIVER ": not supported: the start of a pass on such targets: %s", one->program.wrong);
		made = false;
	} else {
		pvr_shelf_open(&dev->shelf);
		made = pvr_shader_shelve(dev, &one->shader, &one->program, &one->use, "the start of a pass");
		pvr_shelf_close(&dev->shelf);
	}
	if (!made) {
		pvr_starts_drop(dev, one);
		return NULL;
	}
	return one;
}

const struct pvr_shader *
pvr_starts_find(struct mm_device *dev, const struct pvr_start_state *state)
{
	struct pvr_starts *starts = &dev->starts;
	struct pvr_starts_one *one;

	pthread_mutex_lock(&starts->lock);
	for (one = starts->first; one != NULL && memcmp(&one->state, state, sizeof(*state)) != 0; one = one->next) {
	}
	if (one == NULL && (one = pvr_starts_new(dev, state)) != NULL) {
		one->next = starts->first;
		starts->first = one;
		starts->made++;
	}
	pthread_mutex_unlock(&starts->lock);
	return one != NULL ? &one->shader : NULL;
}
