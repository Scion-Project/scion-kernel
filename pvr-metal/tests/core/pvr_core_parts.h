/* SPDX-License-Identifier: MIT-0 */
/* The parts of the software core among themselves (pvr_core.h is what others use). */
#ifndef PVR_CORE_PARTS_H
#define PVR_CORE_PARTS_H

#include "pvr_core.h"

#include <stdbool.h>
#include <stddef.h>

#define PVR_CORE_TILE           32u     /* pixels: a tile's side */
#define PVR_CORE_TASK           128u    /* instances */
#define PVR_CORE_PIXEL_WORDS    8u
#define PVR_CORE_SAMPLES        8u      /* the most a pixel can have */
#define PVR_CORE_UNWRITTEN      0xa5b7c3d1u     /* what nobody wrote yet */

/* the end: one sentence, and which number it is about */
_Noreturn void pvr_core_stop(const char *why, uint64_t with);

/* -- shaders (pvr_core_memory.c) -- */

/* what a small program says of the shader it starts */
struct pvr_core_shader {
	const uint32_t *words;
	unsigned count;                 /* as far as there is memory: the shader ends itself */
	uint32_t temps;
	bool meets;                     /* it waits for its whole group */
	bool each_sample;
	uint32_t pixel;                 /* the words of a pixel it writes, a bit each: the start of a tile */
};
struct pvr_core_shader pvr_core_shader(struct pvr_core *core, uint32_t low, uint32_t high);

/* registers a small program filled; what it left out nobody may read */
struct pvr_core_shared {
	uint32_t n, word[512];
	uint8_t there[512];
};

/* what the instances of a job's shaders have in common */
struct pvr_core_job {
	struct pvr_core *core;
	uint32_t scratch;               /* bytes an instance has for itself; the job says it */
};

/* `n` instances, empty; at least a task */
struct pvr_sim *pvr_core_sims(struct pvr_core *core, unsigned n);
/* instance `i` of task `task`, with everything that does not depend on what kind it is */
void pvr_core_instance(const struct pvr_core_job *job, struct pvr_sim *sim, const struct pvr_core_shader *shader,
    const struct pvr_core_shared *shared, unsigned task, unsigned i);
void pvr_core_run(struct pvr_sim *sims, unsigned n, const struct pvr_core_shader *shader);

/* -- what a draw is (pvr_core_list.c, pvr_core_state.c) -- */

struct pvr_core_stencil {
	uint32_t compare, fail, depth_fail, pass, read, write, reference;
};

/* how much is known of a fragment before its shader ran: enum pvr_seen (hakios.pvr_ppp.h) */
enum { PVR_CORE_SEEN_OPAQUE = 0, PVR_CORE_SEEN_THROUGH = 1, PVR_CORE_SEEN_HOLES = 2, PVR_CORE_SEEN_LATE = 5 };

/* one side of a triangle */
struct pvr_core_side {
	uint32_t shape, seen, depth;
	bool keeps_depth;
	struct pvr_core_stencil stencil;
};

struct pvr_core_state {
	struct pvr_core_side side[2];   /* front, back */
	bool stencil, bias, reads_depth, sized, clips_depth, front_is_ccw, numbered;
	uint32_t cull;                  /* a bit for each side */
	uint32_t clips;                 /* a bit for each clip distance */
	uint32_t tile[4];               /* first and last, across and down; the last below the first: nothing */
	float middle[2], half[2], near, depth;
	uint32_t outputs, smooth, flat, linear;
};

/* the words of a block, in the order the first of them says; false: some are left over */
bool pvr_core_state(struct pvr_core_state *state, const uint32_t *w, uint32_t n);

struct pvr_core_draw {
	struct pvr_core_state state;
	uint32_t scissor[4], viewport[4];       /* x0, y0, x1, y1 */
	float bias[3];                          /* constant, slope, clamp */
	uint32_t samples;                       /* a bit for each that is drawn to */
	/* vertices */
	struct pvr_core_shader vertex;
	struct pvr_core_shared vertex_shared;
	bool bases;                             /* two more inputs: the draw's first vertex and first instance */
	uint32_t primitive;                     /* enum pvr_core_primitive */
	bool restarts, indexed, wide;
	uint64_t indices;
	uint32_t index_bytes, count, instances, first, first_instance;
	int32_t base;
	/* fragments */
	struct pvr_core_shader fragment;
	struct pvr_core_shared fragment_shared;
	bool decides;                           /* the record says that it may not be there */
	uint32_t coefficients;
	const uint32_t *iterate;                /* the words of the program that makes them; NULL: there is none */
	uint32_t iterate_words;
};

enum pvr_core_primitive { PVR_CORE_POINTS, PVR_CORE_LINES, PVR_CORE_LINE_STRIP, PVR_CORE_TRIANGLES, PVR_CORE_TRIANGLE_STRIP };

struct pvr_core_dispatch {
	uint32_t groups[3], size[3];
	struct pvr_core_shared shared;
	struct pvr_core_shader shader, setup;
	bool ids, own;                          /* instances are told their place; the setup its group's */
};

/* -- a picture -- */

struct pvr_user_pass;
struct pvr_user_grid;
struct pvr_user_stores;
struct pvr_user_background;

/* what the core keeps of a picture while it is drawn, a pixel after the other, and of each its samples: pvr_core_storage() */
struct pvr_core_picture {
	struct pvr_core_job job;
	const struct pvr_user_pass *pass;
	uint32_t width, height, samples, pixel_words;
	uint32_t *pixel;                        /* `pixel_words` of each sample */
	uint32_t *depth;                        /* as the image has it: a float's bits, or 16 or 24 bits */
	uint8_t *stencil;
	bool *drawn;                            /* tiles that something is in, since the picture began or was last put aside */
	uint64_t draws;
	uint32_t tiles_x, tiles_y;
};

static inline size_t
pvr_core_storage(const struct pvr_core_picture *p, uint32_t x, uint32_t y, uint32_t sample)
{
	return ((size_t)y * p->width + x) * p->samples + sample;
}

typedef void pvr_core_draws(struct pvr_core_picture *picture, const struct pvr_core_draw *draw);
void pvr_core_list(struct pvr_core_picture *picture, uint64_t root, pvr_core_draws *each);
typedef void pvr_core_dispatches(struct pvr_core_job *job, const struct pvr_core_dispatch *dispatch);
void pvr_core_grid_list(struct pvr_core_job *job, uint64_t list, const struct pvr_grid_parts *parts, pvr_core_dispatches *each);

/* the program that starts a fragment shader, or a tile's first or last one: an offset in its heap */
struct pvr_core_shader pvr_core_launch(struct pvr_core *core, uint32_t offset);
void pvr_core_loads(struct pvr_core_shared *shared, uint32_t registers, uint32_t code, uint32_t data, uint32_t data_words);

/* pvr_core_target.c: the pixels before anything is drawn. start: the program that makes them */
void pvr_core_tiles_start(struct pvr_core_picture *picture, const struct pvr_user_background *start);
/* pvr_core_store.c: into memory. all: also of tiles nothing is in */
void pvr_core_tiles_store(struct pvr_core_picture *picture, const struct pvr_user_stores *stores, bool all);
/* ... and one image of them */
struct pvr_core_store {
	uint64_t va;
	uint32_t pack, word, srgb, swizzle[4], stride;
	bool normalised, halves, rows, averages;
	uint32_t x, y;                          /* log2 of its sides, if it is not in rows */
};
/* pvr_core_pack.c: a pixel as the image has it; how many bytes that are */
uint32_t pvr_core_pack(uint8_t to[16], const struct pvr_core_store *s, const uint32_t *pixel);
/* one pixel out of `n` samples, `apart` words from one to the next */
void pvr_core_average(uint32_t to[PVR_CORE_PIXEL_WORDS], const struct pvr_core_store *s, const uint32_t *sample, uint32_t apart, uint32_t n);

/* pvr_core_depth.c. store: into memory, else from there */
void pvr_core_depth_clear(struct pvr_core_picture *picture);
void pvr_core_depth_move(struct pvr_core_picture *picture, bool depth, bool stencil, bool store, bool all);
/* whether a fragment this deep is seen, by the storage of its sample; `acts`: what comes of it is kept */
bool pvr_core_seen(struct pvr_core_picture *picture, const struct pvr_core_state *state, bool back, size_t at, float depth, bool acts);
/* the least step of a depth so large, for a bias */
double pvr_core_depth_step(const struct pvr_core_picture *picture, double most);

/* pvr_core_vertex.c: the vertices of a draw, and what is made of them */
void pvr_core_draw(struct pvr_core_picture *picture, const struct pvr_core_draw *draw);

/* -- a triangle (pvr_core_triangle.c) -- */

#define PVR_CORE_CLIPS  8u

struct pvr_core_plane {
	double x, y, at;                        /* its value at a place, in pixels: x * X + y * Y + at */
};

struct pvr_core_triangle {
	const struct pvr_core_draw *draw;
	bool back;
	uint32_t number;
	bool square;                            /* a point: no edges, but sides */
	double side[4];                         /* ... where they are: left, top, right, bottom */
	bool line;                              /* no edges either, but ends */
	double end[2][2];
	struct pvr_core_plane edge[3];          /* what a corner counts, over w */
	struct pvr_core_plane over_w, depth, clip[PVR_CORE_CLIPS];
	uint32_t clips;
	uint32_t box[4];                        /* the pixels it can be in: x0, y0, x1, y1 */
	uint32_t (*coefficient)[3];             /* draw->coefficients: enum pvr_plane */
};

/* corners: draw->state.outputs words each. false: nothing of it is seen */
bool pvr_core_triangle(struct pvr_core_triangle *t, const struct pvr_core_picture *picture, const uint32_t *corner[3]);
bool pvr_core_point(struct pvr_core_triangle *t, const struct pvr_core_picture *picture, const uint32_t *corner);
/* pvr_core_line.c. pvr_core_leaves: whether it has the pixel whose middle is there */
bool pvr_core_line(struct pvr_core_triangle *t, const struct pvr_core_picture *picture, const uint32_t *corner[2]);
bool pvr_core_leaves(const struct pvr_core_triangle *t, const double place[2]);
/* whether a place is in it, and how deep it is there */
bool pvr_core_inside(const struct pvr_core_triangle *t, const double place[2], float *depth);
/* where in a pixel one of `n` samples is, a power of two of them */
void pvr_core_sample_place(uint32_t n, uint32_t sample, double place[2]);

/* what a triangle and a line share: a plane from its values at the corners, each over its w already; the rectangles nothing is
 * drawn outside of; the box around corners in front of the eye; the bias of a depth; the clip distances */
struct pvr_core_plane pvr_core_blend(const struct pvr_core_plane edge[3], double a, double b, double c);
void pvr_core_rectangles(struct pvr_core_triangle *t, const struct pvr_core_picture *picture);
void pvr_core_around(struct pvr_core_triangle *t, const double corner[3][3]);
void pvr_core_bias(struct pvr_core_triangle *t, const struct pvr_core_picture *picture, double most);
void pvr_core_clips(struct pvr_core_triangle *t, const uint32_t *corner[3]);

/* pvr_core_iterate.c: the coefficients, from the words of its corners, whose w is `w`; of a point also from where in it
 * something is, across and down */
void pvr_core_iterate(struct pvr_core_triangle *t, const uint32_t *corner[3], const double w[3], const struct pvr_core_plane *place);

/* pvr_core_fragment.c */
void pvr_core_fragments(struct pvr_core_picture *picture, const struct pvr_core_triangle *t);

/* pvr_core_compute.c */
void pvr_core_dispatch(struct pvr_core_job *job, const struct pvr_core_dispatch *dispatch);

/* -- numbers -- */

float pvr_core_float(uint32_t bits);
uint32_t pvr_core_bits(float f);

#endif /* PVR_CORE_PARTS_H */
