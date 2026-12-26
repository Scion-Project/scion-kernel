// ArgumentBuffers.h: what an argument buffer holds of our own textures and samplers, and the encoder that writes it there
// (ArgumentEncoder.h). Included by NativeBridgeMetalFrontend.mm.
//
// A driver that follows argument buffers finds a texture or a sampler by a name it gives it (mm_texture_resource_id,
// native-metal/src/memory/named.h). One that does not has no such name: gpuResourceID is the object's address, as it always was, and
// no encoder is given out, because what a program puts into a set would never be found.
#pragma once
#import "ArgumentEncoder.h"

static uint64_t NBTextureName(NmbTexture *t) {return nmd_texture_resource_id && t?nmd_texture_resource_id(t):(uint64_t)(uintptr_t)t;}
static uint64_t NBSamplerName(NmbSampler *s) {return nmd_sampler_resource_id && s?nmd_sampler_resource_id(s):(uint64_t)(uintptr_t)s;}
static MTLResourceID sweetResourceID(uint64_t name) {
 MTLResourceID r{};
 static_assert(sizeof(r)==sizeof(name),"MTLResourceID size");
 memcpy(&r,&name,sizeof(r));return r;
}
static MTLResourceID sweetResourceID(const void *p) {return sweetResourceID((uint64_t)(uintptr_t)p);}
static bool NBFollowsArgumentBuffers() {return nmd_texture_resource_id && nmd_sampler_resource_id;}
