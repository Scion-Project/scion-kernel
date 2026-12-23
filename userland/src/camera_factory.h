/* SPDX-License-Identifier: MIT-0 */
/*
 * What the factory measured of the very module a frame is from, on its way into the picture: the kernel's
 * kern.hakios.camera_factory (drivers/camera/lga/factory; the Pixel 10 with lga_cam_factory=2). Nothing of it is said or kept.
 *
 *   camera_factory_tune()    a tuning without a lens shading gets the module's; and the white balance's line of lights, which
 *                            is the model's, is moved to where this module sees the factory's three
 *   camera_shading_see()     asks the raw frames whether they are darkened the way the module's grid says, view after view,
 *   camera_shading_judge()   ... and when enough of them agree, says how much of it is in them: a sensor that corrects
 *                            itself already has none, and must not be corrected twice
 *
 * Plain C, tested on a computer (tools/camera-factory-test.sh). Not run on a phone.
 */
#ifndef CAMERA_FACTORY_H
#define CAMERA_FACTORY_H

#include <stdbool.h>
#include <stdint.h>
#include "camera_isp.h"

/* as drivers/camera/lga/factory/hakios.lga_factory.h has it (struct lga_factory_facts); the test holds the two together */
struct camera_factory {
	uint32_t        bytes;
	uint32_t        model, sensor;
	uint32_t        whole_width, whole_height;      /* the picture the grid lies over */
	uint32_t        white_good, grid_is;            /* 1 or 0; 1 brightness, 2 a gain, 0 none */
	uint16_t        white[3][2];                    /* red and blue over green, times 1024, at 5800, 4000 and 3100 K */
	uint16_t        grid[4][LSC_H][LSC_W];          /* R, Gr, Gb, B */
};

/* the raw frames' answer, one for a sensor */
struct camera_shading {
	double          weight, sum;            /* of the views' slopes */
	uint32_t        views, frames;          /* the views that counted; the frames there were */
	float           last[LSC_H][LSC_W];     /* the last view that counted */
	bool            judged;
};

/* the kernel's word on this frame's module; false when it has none or this program may not ask */
bool camera_factory_read(const struct hakios_camera_frame *f, struct camera_factory *c);
/* what was taken of it: bit 0 the lights, bit 1 the shading */
unsigned camera_factory_tune(struct isp_tuning *t, const struct camera_factory *c, const struct hakios_camera_frame *f);
/* one frame looked at; true when it was a new view and counts */
bool camera_shading_see(struct camera_shading *s, const struct isp_tuning *t, const struct hakios_camera_frame *f, const uint8_t *raw);
/*
 * True once, when it is known: *part is how much of the module's shading the raw frames have, 1 all of it. The caller switches
 * the correction off under CAMERA_SHADING_LEAST.
 */
bool camera_shading_judge(struct camera_shading *s, float *part);
#define CAMERA_SHADING_LEAST    0.4f

#endif /* CAMERA_FACTORY_H */
