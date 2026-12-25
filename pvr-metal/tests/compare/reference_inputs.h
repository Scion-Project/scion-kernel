/* SPDX-License-Identifier: MIT-0 */
/* What a shader is given to read: made up from what Metal's reflection says of it, the same for the same number. */
#ifndef REFERENCE_INPUTS_H
#define REFERENCE_INPUTS_H

#import <Metal/Metal.h>

#include "compare_case.h"

#define REFERENCE_VERTICES      4u
#define REFERENCE_VERTEX        48u     /* bytes: a place of four floats, two texture places of two, a colour of four halves */

/* xorshift: any start but 0 */
uint32_t reference_random(uint32_t *state);

enum reference_constants { REFERENCE_ZEROS, REFERENCE_ONES, REFERENCE_RANDOM };
/* the bytes of a function constant. `state` is for REFERENCE_RANDOM */
void reference_constant(uint8_t to[16], MTLDataType type, enum reference_constants what, uint32_t *state);

/* The bytes of a buffer. NULL: nothing that numbers alone could make, and why */
NSMutableData *reference_buffer(id<MTLBufferBinding> binding, uint32_t *state, NSString **why);
/* A rectangle that is nearly all of the picture, as a strip; `leans`: its corners have a w each */
NSMutableData *reference_vertices(bool leans);
/* The same in the layout a pipeline describes. Attributes by what they are called: position, colour, else a texture's place */
NSMutableData *reference_attributes(const struct NmbRenderPipelineDescriptor *d, NSArray<MTLVertexAttribute *> *named, uint32_t buffer, bool leans);

/* Smooth colours, so that a texture's filter may differ a little and the picture does too. In every level and layer */
NSMutableData *reference_texels(const struct NmbTextureDescriptor *texture, uint32_t which);
id<MTLTexture> reference_texture(id<MTLDevice> device, const struct NmbTextureDescriptor *texture, NSData *texels);
/* what a binding asks for. false: nothing here can be bound there */
bool reference_describe(id<MTLTextureBinding> binding, struct NmbTextureDescriptor *texture);
NSMutableData *reference_read(id<MTLTexture> from, const struct NmbTextureDescriptor *texture);

#endif /* REFERENCE_INPUTS_H */
