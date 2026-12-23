/* SPDX-License-Identifier: MIT */
/* The CPU's way to texels that are not in rows. */
#include "blit/blit.h"
#include "device/device.h"
#include "texture/order.h"
#include "texture/texture.h"

/* The bytes of a box's rows, and how many rows it has: rows of blocks for a compressed format */
static uint64_t
mo_box_row(const NmbTexture *t, const struct mm_image_box *box, uint64_t *rows)
{
   uint32_t bw, bh;
   const uint64_t bytes = mo_block(mo_texture_format(t), &bw, &bh);
   *rows = (box->height + bh - 1) / bh;
   return (box->width + bw - 1) / bw * bytes;
}

bool
mo_order_blit(const struct mmd_blit_op *op, const struct mo_rows *from, const struct mo_rows *to)
{
   const bool ordered_from = op->st && mm_image_ordered(op->st->image);
   const bool ordered_to = op->dt && mm_image_ordered(op->dt->image);
   if (!ordered_from && !ordered_to)
      return false;
   const uint32_t w = (uint32_t)op->w, h = (uint32_t)op->h, d = op->d ? (uint32_t)op->d : 1;
   const struct mm_image_box source = {(uint32_t)op->sl, 0, (uint32_t)op->sx, (uint32_t)op->sy, (uint32_t)op->sz, w, h, d};
   const struct mm_image_box destination = {(uint32_t)op->dl, 0, (uint32_t)op->dx, (uint32_t)op->dy, (uint32_t)op->dz, w, h, d};
   if (!ordered_to) {
      mm_image_copy(op->st->image, mo_texture_cpu(op->st), &source, to->at, to->row, to->image, false);
      return true;
   }
   if (!ordered_from) {
      mm_image_copy(op->dt->image, mo_texture_cpu(op->dt), &destination, from->at, from->row, from->image, true);
      return true;
   }
   uint64_t rows;
   const uint64_t row = mo_box_row(op->st, &source, &rows);
   uint8_t *between = malloc(row * rows * d);
   if (!between) {
      mm_set_error(MM_DRIVER ": out of memory for a blit between two textures");
      return true;
   }
   mm_image_copy(op->st->image, mo_texture_cpu(op->st), &source, between, row, row * rows, false);
   mm_image_copy(op->dt->image, mo_texture_cpu(op->dt), &destination, between, row, row * rows, true);
   free(between);
   return true;
}

static struct mm_image_box
mo_level_box(const struct mo_level *at)
{
   return (struct mm_image_box){.level = at->level, .width = at->width, .height = at->height, .depth = 1};
}

bool
mo_level_open(struct mo_level *at, const NmbTexture *t, unsigned level, bool read)
{
   uint64_t offset, rows;
   *at = (struct mo_level){.texture = t, .level = level};
   mo_texture_level(t, level, &at->width, &at->height, &offset, &at->pitch);
   if (!mm_image_ordered(t->image)) {
      at->texels = mo_texture_cpu(t) + offset;
      return true;
   }
   const struct mm_image_box box = mo_level_box(at);
   at->pitch = (uint32_t)mo_box_row(t, &box, &rows);
   at->copied = true;
   at->texels = malloc(at->pitch * rows);
   if (at->texels && read)
      mm_image_copy(t->image, mo_texture_cpu(t), &box, at->texels, at->pitch, at->pitch * rows, false);
   return at->texels != NULL;
}

void
mo_level_close(struct mo_level *at, bool written)
{
   if (!at->copied)
      return;
   const struct mm_image_box box = mo_level_box(at);
   if (at->texels && written)
      mm_image_copy(at->texture->image, mo_texture_cpu(at->texture), &box, at->texels, at->pitch, 0, true);
   free(at->texels);
   *at = (struct mo_level){0};
}
