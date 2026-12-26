/* SPDX-License-Identifier: MIT-0 */
/* What questions are made of: memory, textures, one kernel's run, one pass of draws. Nothing is given back before the process ends. */
#ifndef PVR_ASK_WORK_H
#define PVR_ASK_WORK_H

#include "ask.h"

#define ASK_COUNT(of)   ((unsigned)(sizeof(of) / sizeof((of)[0])))
#define ASK_BUFFERS     4u
#define ASK_TEXTURES    4u

/* MTLPixelFormat, MTLTextureType and the like, those that are used here */
enum {
	ASK_R8 = 10, ASK_RG8 = 30, ASK_RGBA8 = 70, ASK_RGBA8_SRGB = 71, ASK_BGRA8 = 80, ASK_BGRA8_SRGB = 81, ASK_RGB10A2 = 90, ASK_BGR10A2 = 94,
	ASK_B5G6R5 = 40, ASK_A1BGR5 = 41, ASK_ABGR4 = 42, ASK_BGR5A1 = 43,
	ASK_RGBA16F = 115, ASK_RGBA32F = 125, ASK_R32F = 55, ASK_RG16F = 65, ASK_R16F = 25, ASK_DEPTH32F = 252,
	ASK_ASTC_4x4 = 204, ASK_ASTC_4x4_SRGB = 186, ASK_ETC2_RGB8 = 180, ASK_STENCIL8 = 253,
};
enum { ASK_2D = 2, ASK_2D_ARRAY = 3, ASK_CUBE = 5, ASK_3D = 7 };
enum { ASK_READ = 1, ASK_WRITE = 2, ASK_TARGET = 4 };
enum { ASK_NEAREST = 0, ASK_LINEAR = 1 };
enum { ASK_NO_MIPS = 0, ASK_NEAREST_MIP = 1, ASK_LINEAR_MIP = 2 };
enum { ASK_POINTS = 0, ASK_LINES = 1, ASK_TRIANGLES = 3, ASK_STRIP = 4 };
enum { ASK_ALWAYS = 7, ASK_LESS = 1, ASK_EQUAL = 2 };

struct ask_corner {
	float at[4], color[4], more[4];
};

/* -- things -- */

/* `bytes` may be NULL: zeroes */
struct NmbBuffer *ask_buffer(struct ask_gpu *gpu, const void *bytes, size_t n);
struct NmbTextureDescriptor ask_describe(uint64_t type, uint64_t format, uint64_t width, uint64_t height, uint64_t usage);
/* `texels`: every layer after the other, each with its levels, or NULL */
struct NmbTexture *ask_texture(struct ask_gpu *gpu, const struct NmbTextureDescriptor *t, const void *texels);
struct NmbTexture *ask_target(struct ask_gpu *gpu, uint64_t format, uint64_t width, uint64_t height);
/* clamped to the edge, places from 0 to 1 */
struct NmbSampler *ask_sampler(struct ask_gpu *gpu, uint64_t filter, uint64_t mips);
/* its first level and layer. free() it */
void *ask_texels(struct NmbTexture *texture);
void ask_shown(struct ask_answer *a, const char *what, struct NmbTexture *texture);
double ask_now_ms(void);

/* -- a kernel -- */

struct ask_kernel {
	const char *name;
	struct NmbBuffer *buffers[ASK_BUFFERS];
	/* a small constant at buffer `bytes_at`, when bytes_n is not 0 */
	const void *bytes;
	uint32_t bytes_n, bytes_at;
	struct NmbTexture *textures[ASK_TEXTURES];
	struct NmbSampler *sampler;
	uint32_t group_memory;
	uint64_t threads[3], group[3];  /* 0: 1; a group of 0: up to 32, so that all are whole */
};
/* put among `commands`; ask_kernel(): on its own, and waited for */
bool ask_kernel_in(struct ask_gpu *gpu, struct NmbCommandBuffer *commands, const struct ask_kernel *k);
bool ask_kernel(struct ask_gpu *gpu, const struct ask_kernel *k);

/* -- a pass -- */

struct ask_draw {
	const char *vertex, *fragment;
	struct NmbBuffer *corners;
	/* for buffer 1 of the vertices */
	const void *bytes;
	uint32_t bytes_n;
	struct NmbTexture *texture;
	struct NmbSampler *sampler;
	/* how each target is blended: 0, or 1: by alpha with colours that are multiplied already, or 2: added */
	uint32_t blend;
	const struct NmbDepthStencilDescriptor *depth;
	uint32_t stencil;               /* the reference */
	uint32_t primitive, count, instances;
	struct NmbBuffer *indices;      /* of 16 bits */
};

/* cleared to a quarter, a half, three quarters and 1, and stored. `depth` may be NULL: cleared to 1 */
struct NmbRenderPassDescriptor ask_pass_of(struct NmbTexture *color, struct NmbTexture *depth);
bool ask_pass_in(struct ask_gpu *gpu, struct NmbCommandBuffer *commands, const struct NmbRenderPassDescriptor *pass, const struct ask_draw *draws, unsigned n);
bool ask_pass(struct ask_gpu *gpu, const struct NmbRenderPassDescriptor *pass, const struct ask_draw *draws, unsigned n);

#endif /* PVR_ASK_WORK_H */
