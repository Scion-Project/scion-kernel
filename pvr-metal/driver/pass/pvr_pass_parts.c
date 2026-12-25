/* SPDX-License-Identifier: MIT-0 */
#include "pvr_pass_parts.h"

#include "mm_log.h"

#include <stdlib.h>

#define PVR_PARTS_FIRST 8u

bool
pvr_wrote_stale(const struct pvr_wrote *wrote, const struct pvr_reach *reach)
{
	if (reach->bytes == 0) {
		return false;
	}
	for (unsigned i = 0; i < wrote->n; i++) {
		if ((reach->image || wrote->at[i].image) && reach->gpu < wrote->at[i].to && wrote->at[i].from < reach->gpu + reach->bytes) {
			return true;
		}
	}
	return wrote->more_images || (wrote->more && reach->image);
}

void
pvr_wrote_add(struct pvr_wrote *wrote, const struct pvr_reach *reach)
{
	if (!reach->written || reach->bytes == 0) {
		return;
	}
	/* a kernel in a loop writes the same again */
	for (unsigned i = 0; i < wrote->n; i++) {
		if (wrote->at[i].from == reach->gpu && wrote->at[i].to >= reach->gpu + reach->bytes && wrote->at[i].image == reach->image) {
			return;
		}
	}
	if (wrote->n == PVR_WROTE_MOST) {
		wrote->more = true;
		wrote->more_images = wrote->more_images || reach->image;
		return;
	}
	wrote->at[wrote->n].from = reach->gpu;
	wrote->at[wrote->n].to = reach->gpu + reach->bytes;
	wrote->at[wrote->n++].image = reach->image;
}

bool
pvr_parts_add(struct pvr_parts *parts, const struct pvr_user_job *job)
{
	const unsigned room = parts->room != 0 ? parts->room * 2 : PVR_PARTS_FIRST;
	struct pvr_user_job *more;

	if (parts->n == parts->room) {
		if ((more = realloc(parts->job, room * sizeof(*more))) == NULL) {
			mm_set_error(MM_DRIVER ": out of memory");
			return false;
		}
		parts->job = more;
		parts->room = room;
	}
	parts->job[parts->n++] = *job;
	return true;
}
