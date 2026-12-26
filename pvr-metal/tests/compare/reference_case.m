/* SPDX-License-Identifier: MIT-0 */
/* A file on its way: its head, and all that a stage reads, put into the file and into Metal's encoder at once. */
#import "reference.h"

#include <stdlib.h>
#include <string.h>

void
reference_no(struct reference *r, NSString *name, NSString *why)
{
	r->not_made++;
	printf("- %s: %s\n", name.UTF8String, [why stringByReplacingOccurrencesOfString:@"\n" withString:@" "].UTF8String);
}

bool
reference_open(struct reference *r, struct reference_case *c, NSString *name)
{
	snprintf(c->name, sizeof(c->name), "%s/%s.case", r->to, name.UTF8String);
	c->f = fopen(c->name, "wb");
	c->after = [NSMutableArray array];
	c->why = nil;
	if (c->f == NULL) {
		return false;
	}
	compare_put(c->f, COMPARE_LIBRARY, 0, 0, r->path, (uint32_t)strlen(r->path) + 1, NULL, 0);
	return true;
}

void
reference_close(struct reference *r, struct reference_case *c, bool keep)
{
	for (void (^each)(void) in c->after) {
		if (keep) {
			each();
		}
	}
	c->after = nil;
	fclose(c->f);
	if (keep) {
		r->made++;
		printf("+ %s\n", c->name);
	} else {
		remove(c->name);
	}
}

/* -- functions -- */

void
reference_put_function(struct reference_case *c, uint32_t stage, const char *name)
{
	compare_put(c->f, COMPARE_FUNCTION, stage, 0, name, (uint32_t)strlen(name) + 1, NULL, 0);
}

void
reference_put_constant(struct reference_case *c, uint32_t stage, uint32_t i, const struct NmbConstant *from)
{
	struct compare_constant to = { .type = from->type, .index = from->index, .length = (uint32_t)from->length, .named = from->name != NULL };

	snprintf(to.name, sizeof(to.name), "%s", from->name != NULL ? from->name : "");
	memcpy(to.bytes, from->bytes, from->length);
	compare_put(c->f, COMPARE_CONSTANT, stage, i, &to, sizeof(to), NULL, 0);
}

/* -- what a stage reads -- */

bool
reference_bind_buffer(struct reference *r, struct reference_case *c, const struct reference_encoder *e, uint32_t index, NSData *data, bool writes)
{
	id<MTLBuffer> buffer = [r->device newBufferWithBytes:data.bytes length:data.length options:MTLResourceStorageModeShared];
	const uint32_t stage = e->stage;
	FILE *f = c->f;

	compare_put(f, COMPARE_BUFFER, stage, index, data.bytes, (uint32_t)data.length, NULL, 0);
	if (stage == COMPARE_COMPUTE) {
		[e->compute setBuffer:buffer offset:0 atIndex:index];
	} else if (stage == COMPARE_VERTEX) {
		[e->render setVertexBuffer:buffer offset:0 atIndex:index];
	} else {
		[e->render setFragmentBuffer:buffer offset:0 atIndex:index];
	}
	if (writes) {
		[c->after addObject:^{
			compare_put(f, COMPARE_BUFFER | COMPARE_AFTER, stage, index, buffer.contents, (uint32_t)buffer.length, NULL, 0);
		}];
	}
	return buffer != nil;
}

static bool
reference_bind_texture(struct reference *r, struct reference_case *c, const struct reference_encoder *e, id<MTLTextureBinding> binding)
{
	const uint32_t stage = e->stage, index = (uint32_t)binding.index;
	struct NmbTextureDescriptor t;
	id<MTLTexture> texture;
	NSData *texels;
	FILE *f = c->f;

	if (!reference_describe(binding, &t) || (texels = reference_texels(&t, index)) == nil || (texture = reference_texture(r->device, &t, texels)) == nil) {
		c->why = [NSString stringWithFormat:@"a texture of type %lu, %lu of them", (unsigned long)binding.textureType, (unsigned long)binding.arrayLength];
		return false;
	}
	compare_put(f, COMPARE_TEXTURE, stage, index, &t, sizeof(t), texels.bytes, (uint32_t)texels.length);
	if (stage == COMPARE_COMPUTE) {
		[e->compute setTexture:texture atIndex:index];
	} else if (stage == COMPARE_VERTEX) {
		[e->render setVertexTexture:texture atIndex:index];
	} else {
		[e->render setFragmentTexture:texture atIndex:index];
	}
	if (binding.access != MTLBindingAccessReadOnly) {
		[c->after addObject:^{
			NSData *is = reference_read(texture, &t);

			compare_put(f, COMPARE_TEXTURE | COMPARE_AFTER, stage, index, &t, sizeof(t), is.bytes, (uint32_t)is.length);
		}];
	}
	return true;
}

static void
reference_bind_sampler(struct reference *r, struct reference_case *c, const struct reference_encoder *e, uint32_t index)
{
	const struct NmbSamplerDescriptor s = { .min_filter = 1, .mag_filter = 1, .mip_filter = !c->by_texel, .normalized = !c->by_texel, .max_anisotropy = 1,
	    .lod_max = 1000 };
	MTLSamplerDescriptor *d = [MTLSamplerDescriptor new];
	id<MTLSamplerState> sampler;

	d.minFilter = d.magFilter = MTLSamplerMinMagFilterLinear;
	d.mipFilter = c->by_texel ? MTLSamplerMipFilterNotMipmapped : MTLSamplerMipFilterNearest;
	d.normalizedCoordinates = !c->by_texel;
	c->sampled = true;
	d.lodMaxClamp = s.lod_max;
	sampler = [r->device newSamplerStateWithDescriptor:d];
	compare_put(c->f, COMPARE_SAMPLER, e->stage, index, &s, sizeof(s), NULL, 0);
	if (e->stage == COMPARE_COMPUTE) {
		[e->compute setSamplerState:sampler atIndex:index];
	} else if (e->stage == COMPARE_VERTEX) {
		[e->render setVertexSamplerState:sampler atIndex:index];
	} else {
		[e->render setFragmentSamplerState:sampler atIndex:index];
	}
}

static bool
reference_bind(struct reference *r, struct reference_case *c, const struct reference_encoder *e, id<MTLBinding> binding)
{
	const uint32_t index = (uint32_t)binding.index;

	switch (binding.type) {
	case MTLBindingTypeBuffer: {
		NSString *why = nil;
		NSData *data = reference_buffer((id<MTLBufferBinding>)binding, &c->random, &why);

		c->why = why;
		return data != nil && reference_bind_buffer(r, c, e, index, data, binding.access != MTLBindingAccessReadOnly);
	}
	case MTLBindingTypeThreadgroupMemory: {
		const NSUInteger each = ((id<MTLThreadgroupBinding>)binding).threadgroupMemoryDataSize;
		const uint32_t bytes = (uint32_t)MIN(MAX(each * 64, 1024), 16384);

		[e->compute setThreadgroupMemoryLength:bytes atIndex:index];
		compare_put(c->f, COMPARE_GROUP_MEMORY, e->stage, index, &bytes, sizeof(bytes), NULL, 0);
		return true;
	}
	case MTLBindingTypeTexture:
		return reference_bind_texture(r, c, e, (id<MTLTextureBinding>)binding);
	case MTLBindingTypeSampler:
		reference_bind_sampler(r, c, e, index);
		return true;
	default:
		c->why = [NSString stringWithFormat:@"something of kind %ld is bound", (long)binding.type];
		return false;
	}
}

bool
reference_bind_all(struct reference *r, struct reference_case *c, const struct reference_encoder *e, NSArray<id<MTLBinding>> *bindings)
{
	NSMutableDictionary<NSString *, id<MTLBinding>> *places = [NSMutableDictionary dictionary];

	for (id<MTLBinding> b in bindings) {
		NSString *place = [NSString stringWithFormat:@"%02ld %03lu", (long)b.type, (unsigned long)b.index];

		if (places[place] == nil || b.isUsed) {
			places[place] = b;
		}
	}
	for (NSString *place in [places.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
		id<MTLBinding> b = places[place];

		/* a vertex buffer that the pipeline describes, or that has no type, has corners in it */
		if (b.type == MTLBindingTypeBuffer && ([b.name hasPrefix:@"vertexBuffer."] || [b.name isEqualToString:@"vertex_buffer"])) {
			continue;
		}
		if (!reference_bind(r, c, e, b)) {
			return false;
		}
	}
	return true;
}
