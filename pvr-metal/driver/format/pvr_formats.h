/* SPDX-License-Identifier: MIT-0 */
/* Metal's pixel formats as this core has them. */
#ifndef PVR_FORMATS_H
#define PVR_FORMATS_H

#include "util/format/u_formats.h"

#include "pvr_pixel.h"

/* how a texture of such a format is looked at */
enum pvr_format_view {
	PVR_VIEW_PLAIN,
	PVR_VIEW_OPAQUE,                /* what is in memory as alpha counts as 1 */
	PVR_VIEW_ARGB,                  /* alpha first */
};

struct pvr_format {
	uint16_t mtl;                   /* MTLPixelFormat */
	uint8_t pixel;                  /* enum pvr_pixel, or PVR_PIXEL_NONE: `why` */
	uint8_t view;                   /* enum pvr_format_view */
	uint16_t pipe;                  /* enum pipe_format: the same for Mesa */
	bool held;                      /* not this core's: kept as RGBA16Float */
	const char *why;
};

/* NULL: no pixel format this driver has heard of */
const struct pvr_format *pvr_format_find(uint64_t mtl);
/* ... or with nothing in it but what one can be drawn to with */
bool pvr_format_is_target(const struct pvr_format *format);

/* how a pixel format is named by the shader compiler; PIPE_FORMAT_NONE: it has none here */
enum pipe_format mm_pipe_format(uint64_t mtl);
/* a vertex attribute's, by MTLVertexFormat */
enum pipe_format pvr_vertex_format(uint32_t mtl);

#endif /* PVR_FORMATS_H */
