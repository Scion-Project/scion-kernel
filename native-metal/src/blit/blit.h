/* SPDX-License-Identifier: MIT */
/* A blit, as it waits in its command buffer. */
#ifndef NM_BLIT_H
#define NM_BLIT_H

#include "objects.h"

/* A blit, recorded with the pass boundary it sits at (`at`: after pass at - 1, before pass at) and run there by the
 * completion thread on the CPU (see the blit encoder below). */
enum mmd_blit_kind { MMD_BLIT_COPY_BUFFER, MMD_BLIT_FILL, MMD_BLIT_COPY_TEXTURE, MMD_BLIT_BUFFER_TO_TEXTURE,
                     MMD_BLIT_TEXTURE_TO_BUFFER, MMD_BLIT_MIPMAPS };
struct mmd_blit_op {
   enum mmd_blit_kind kind;
   unsigned at, seq;
   NmbBuffer *sb, *db;
   NmbTexture *st, *dt;
   uint64_t so, dof, size, bpr, sl, dl, sx, sy, dx, dy, w, h;
   uint64_t sz, dz, d, bpi; /* z origins and depth (3D textures), the buffer's bytes per image */
   uint8_t value;
};

/* -- blit.c -- */

bool mo_mipmap_format(uint64_t format, unsigned *channels, bool *srgb);

/* -- blit_cpu.c -- */

bool mo_blit_run(NmbDevice *d, const struct mmd_blit_op *op);

/* -- blit_gpu.c -- */

void mo_gpu_blit_destroy(NmbDevice *d);
void mo_blits_to_gpu(NmbCommandBuffer *cb, unsigned first);

#endif /* NM_BLIT_H */
