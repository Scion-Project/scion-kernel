/* SPDX-License-Identifier: MIT-0 */
#ifndef PVR_VERTEX_FETCH_H
#define PVR_VERTEX_FETCH_H

#include "pvr_stage.h"

/* an attribute's four components for the vertex or the instance at work, 32 bits each */
nir_def *pvr_vertex_fetch(nir_builder *b, const struct pvr_attribute *attribute);

#endif /* PVR_VERTEX_FETCH_H */
