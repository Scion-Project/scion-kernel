/* SPDX-License-Identifier: MIT-0 */
/* A render pipeline's description as the compiler takes it. */
#ifndef PVR_RENDER_STATE_H
#define PVR_RENDER_STATE_H

#include "pvr_pipeline_object.h"

/* Both: false, with the error set. `slot_at` is chosen here: buffers that Metal's own numbers do not reach for this function */
bool pvr_render_targets(const struct mm_pipeline_desc *desc, struct mm_pipeline *pipeline, struct pvr_fragment_state *state);
bool pvr_render_attributes(const struct mm_pipeline_desc *desc, struct mm_pipeline *pipeline, struct pvr_vertex_state *state);

#endif /* PVR_RENDER_STATE_H */
