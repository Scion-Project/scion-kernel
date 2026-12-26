/* SPDX-License-Identifier: MIT */
/*
 * Argument buffers: what a compiled function takes out of them. Metal has the names of buffers, textures and samplers in
 * the bytes of such a buffer, and leaves it to the GPU to follow them. Here a draw follows them (src/encode/argument_buffers.c), and
 * the function finds what they name in slots of its own, as it finds everything else.
 */
#ifndef MM_ARGBUF_H
#define MM_ARGBUF_H

#include <stdbool.h>
#include <stdint.h>

#include "mm_driver.h"
#include "mm_pass.h"

#ifdef __cplusplus
extern "C" {
#endif

struct air_shader_info;
struct mm_air_function;

enum mm_argbuf_kind { MM_ARGBUF_BUFFER, MM_ARGBUF_TEXTURE, MM_ARGBUF_SAMPLER };
/* A texture's, for the one that stands in where none is named */
enum mm_argbuf_shape { MM_ARGBUF_2D, MM_ARGBUF_3D, MM_ARGBUF_CUBE };

/* Eight bytes of a set: where they are, and the slot of the function that has what they name */
struct mm_argbuf_member {
   uint8_t set;    /* Metal's index of the buffer the set is in */
   uint8_t kind;   /* enum mm_argbuf_kind */
   uint8_t index;  /* the slot: of buffers, textures or samplers */
   uint8_t shape;  /* enum mm_argbuf_shape */
   uint32_t offset;
};

/* No more than there are slots. All of it is in a shader cache's entry: zeros where nothing is */
#define MM_ARGBUF_MOST (MM_MAX_BUFFERS + MM_MAX_TEXTURES + MM_MAX_SAMPLERS)
struct mm_argbuf {
   uint32_t count;
   struct mm_argbuf_member member[MM_ARGBUF_MOST];
};

/* What a translation says the function takes. False, with the error set: a slot past the last there is -- of a member or
 * of an argument of its own, whichever: a table is not written past its end */
bool mm_argbuf_take(struct mm_argbuf *, const char *function, const struct air_shader_info *);

/* Whether functions get what they take out of a set at all. Where not, no program is given a name to put into one */
bool mm_argument_buffers(void);

/* A compiled function's, from the back end; NULL: it takes nothing out of a set */
const struct mm_argbuf *mm_pipeline_argbuf(const struct mm_pipeline *, unsigned stage /* 0 vertex, 1 fragment */);
const struct mm_argbuf *mm_kernel_argbuf(const struct mm_kernel *);

#ifdef __cplusplus
}
#endif
#endif /* MM_ARGBUF_H */
