/* SPDX-License-Identifier: MIT */
/*
 * Images -- textures and render targets, and views of them, in the GPU's own layout -- and samplers.
 */
#ifndef MM_IMAGE_H
#define MM_IMAGE_H

#include <stdbool.h>
#include <stdint.h>

#include "mm_device.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { MM_FMT_RGBA8_UNORM = 70, MM_FMT_BGRA8_UNORM = 80 };

/* Textures: a linear 2D image over a GPU buffer (the IOSurface path imports exactly this: base, row pitch). A gpu_base
 * of 0 is a memoryless target (MTLStorageModeMemoryless): it lives in the tile buffer only, never loaded or stored. */
struct mm_image *mm_image_new(struct mm_device *, uint64_t mtl_format, uint32_t width, uint32_t height,
                              uint64_t gpu_base, uint32_t row_pitch);
/* A compressed format the images take (N11: the 2D ASTC formats, LDR, sRGB and HDR -- sampled, never a target). */
bool mm_image_compressed_format(uint64_t mtl_format);
/* Levels: an image of `levels` in Mesa's linear layout (row_pitch 0; mm_image_size says how much memory), a view of
 * some levels (as a format of the same size, mtl_format 0: the image's), what a level of the view is. */
uint64_t mm_image_size(uint64_t mtl_format, uint32_t width, uint32_t height, unsigned levels);
struct mm_image *mm_image_new_levels(struct mm_device *, uint64_t mtl_format, uint32_t width, uint32_t height,
                                     unsigned levels, uint64_t gpu_base, uint32_t row_pitch);
/* A 1D image (one_d: MTLTextureType1D, height 1, a 1D descriptor) or a 2D one; mm_image_is_1d says which. */
struct mm_image *mm_image_new_dim(struct mm_device *, uint64_t mtl_format, bool one_d, uint32_t width, uint32_t height,
                                  unsigned levels, uint64_t gpu_base, uint32_t row_pitch);
bool mm_image_is_1d(const struct mm_image *);
/* AFBC (16x16 sparse, with YTR for RGB): for GPU-only private 2D render targets on Bifrost v6. */
uint64_t mm_image_afbc_modifier(uint64_t mtl_format, uint32_t width, uint32_t height, unsigned levels);
uint64_t mm_image_size_afbc(uint64_t mtl_format, uint32_t width, uint32_t height, unsigned levels);
struct mm_image *mm_image_new_afbc(struct mm_device *, uint64_t mtl_format, uint32_t width, uint32_t height,
                                   unsigned levels, uint64_t gpu_base);
bool mm_image_is_afbc(const struct mm_image *);
/* Every level's AFBC header block set to 0 (a plain black, what Mesa's panfrost writes at creation) through `cpu`, the
 * image's memory as the CPU sees it; the bytes written (0 for an image that is not AFBC or no `cpu`). A header left as
 * it was -- a recycled BO's old contents -- gives the GPU body offsets anywhere: its reads fault (GPU fault 1215).
 * The tests' twin: mm_afbc_zero_mutation 1 writes nothing (and still says the bytes). */
uint64_t mm_image_afbc_zero_headers(const struct mm_image *, void *cpu);
extern unsigned mm_afbc_zero_mutation;
/* A 3D image (MTLTextureType3D) of `levels` in Mesa's linear layout (mm_image_size_3d says how much memory); its view
 * covers every z slice. mm_image_level_3d: a level's z slices and their stride (1 and 0 for a 1D or 2D image). */
struct mm_image *mm_image_new_3d(struct mm_device *, uint64_t mtl_format, uint32_t width, uint32_t height,
                                 uint32_t depth, unsigned levels, uint64_t gpu_base);
uint64_t mm_image_size_3d(uint64_t mtl_format, uint32_t width, uint32_t height, uint32_t depth, unsigned levels);
bool mm_image_is_3d(const struct mm_image *);
void mm_image_level_3d(const struct mm_image *, unsigned level, uint32_t *depth, uint64_t *z_stride);
/* A cube image (MTLTextureTypeCube) of `levels`, size x size a face, in Mesa's linear layout: six array layers, the
 * faces +X -X +Y -Y +Z -Z (Metal's slices 0..5), each a whole chain of levels, mm_image_face_stride bytes apart
 * (mm_image_size_cube says how much memory); its view is a CUBE descriptor over the six. mm_image_face_stride is 0
 * for any other image. */
struct mm_image *mm_image_new_cube(struct mm_device *, uint64_t mtl_format, uint32_t size, unsigned levels,
                                   uint64_t gpu_base);
uint64_t mm_image_size_cube(uint64_t mtl_format, uint32_t size, unsigned levels);
bool mm_image_is_cube(const struct mm_image *);
uint64_t mm_image_face_stride(const struct mm_image *);
/* A 2D array (MTLTextureType2DArray): `layers` 2D images, each a chain of levels, mm_image_face_stride bytes apart in
 * Mesa's linear layout (mm_image_size_array says how much memory); its view is every layer. mm_image_layers: 1, 6 for a
 * cube, the array's layers. mm_image_new_layer_view: one layer of one level as a 2D image (a pass's target, a 2D view
 * of a slice). */
struct mm_image *mm_image_new_array(struct mm_device *, uint64_t mtl_format, uint32_t width, uint32_t height,
                                    unsigned layers, unsigned levels, uint64_t gpu_base);
uint64_t mm_image_size_array(uint64_t mtl_format, uint32_t width, uint32_t height, unsigned layers, unsigned levels);
struct mm_image *mm_image_new_msaa(struct mm_device *, uint64_t mtl_format, uint32_t width, uint32_t height,
                                   unsigned samples, uint64_t gpu_base);
uint64_t mm_image_size_msaa(uint64_t mtl_format, uint32_t width, uint32_t height, unsigned samples);
unsigned mm_image_layers(const struct mm_image *);
uint64_t mm_image_layer_offset(const struct mm_image *);
struct mm_image *mm_image_new_layer_view(const struct mm_image *, unsigned layer, unsigned level);
struct mm_image *mm_image_new_view(const struct mm_image *, uint64_t mtl_format, unsigned first_level,
                                   unsigned last_level);
unsigned mm_image_levels(const struct mm_image *);
/* Metal's swizzle on the image's sampled view: MTLTextureSwizzleChannels as four bytes, red's lowest (each an
 * MTLTextureSwizzle: 0 zero, 1 one, 2 red, 3 green, 4 blue, 5 alpha), 0 the identity. Only sampling reads through it, as
 * Metal swizzles reads: a pass's attachment and a kernel's write use other descriptors. False (said) for a byte over 5. */
bool mm_image_swizzle(struct mm_image *, uint32_t metal_swizzle);
void mm_image_level(const struct mm_image *, unsigned level, uint32_t *width, uint32_t *height, uint64_t *offset,
                    uint32_t *row_pitch);
void mm_image_destroy(struct mm_image *);
/* generateMipmapsForTexture on the CPU for any filterable colour format (src/encoder.c, Mesa's util_format): whether
 * the format can, and one level from the level above it (sizes and row pitches in bytes). */
bool mm_mipmap_format_ok(uint64_t mtl_format);
bool mm_mipmap_level_cpu(uint64_t mtl_format, const uint8_t *src, uint32_t sw, uint32_t sh, uint32_t sp, uint8_t *dst,
                         uint32_t dw, uint32_t dh, uint32_t dp);
uint64_t mm_image_gpu(const struct mm_image *);
uint32_t mm_image_row_pitch(const struct mm_image *);

/* MTLSamplerMinMagFilter (0 nearest, 1 linear) and MTLSamplerAddressMode (0 clamp to edge, 2 repeat, 3 mirror). */
struct mm_sampler *mm_sampler_new_packed(struct mm_device *, const uint32_t words[8]);
/* The packed SAMPLER's eight words (tests). */
const uint32_t *mm_sampler_words(const struct mm_sampler *);
struct mm_sampler *mm_sampler_new(struct mm_device *, uint32_t min_filter, uint32_t mag_filter, uint32_t s_address,
                                  uint32_t t_address);
void mm_sampler_destroy(struct mm_sampler *);
/* A Metal pixel format as a depth or a stencil attachment: 1 depth (Depth16Unorm, Depth32Float), 2 stencil (Stencil8),
 * 0 neither or one this driver does not take (Depth24Unorm_Stencil8: not an iOS format; Depth32Float_Stencil8 and its
 * X32_Stencil8 view: two planes in one texture, not yet). */
unsigned mm_zs_format_kind(uint64_t mtl_format);
/* tests: 1 a written texture's record without its size (the continuation), 2 the job without its attribute tables */
extern unsigned mm_image_mutation;

#ifdef __cplusplus
}
#endif
#endif /* MM_IMAGE_H */
