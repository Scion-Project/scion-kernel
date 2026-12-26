/* SPDX-License-Identifier: MIT-0 */
#import "reference_inputs.h"

#include <math.h>
#include <string.h>

uint32_t
reference_random(uint32_t *state)
{
	*state ^= *state << 13;
	*state ^= *state >> 17;
	*state ^= *state << 5;
	return *state;
}

static float
reference_part(uint32_t *state)
{
	return (float)(reference_random(state) >> 8) / 16777216.0f;
}

/* -- numbers: MTLDataType has them in rows of four, one to four parts, and the matrices by columns, then rows -- */

static bool
reference_scalars(uint8_t *to, MTLDataType type, uint32_t *state)
{
	static const struct { MTLDataType first; uint8_t bytes; } rows[] = { { MTLDataTypeFloat, 4 }, { MTLDataTypeHalf, 2 }, { MTLDataTypeInt, 4 },
		{ MTLDataTypeUInt, 4 }, { MTLDataTypeShort, 2 }, { MTLDataTypeUShort, 2 }, { MTLDataTypeChar, 1 }, { MTLDataTypeUChar, 1 }, { MTLDataTypeBool, 1 } };

	for (unsigned r = 0; r < sizeof(rows) / sizeof(rows[0]); r++) {
		const MTLDataType first = rows[r].first;

		for (unsigned i = 0; type >= first && type < first + 4 && i <= type - first; i++) {
			const float f = reference_part(state);
			/* never 0: they divide by it */
			const uint32_t some = reference_random(state) >> 8, whole = first == MTLDataTypeBool ? some & 1 : 1 + some % 3;
			const __fp16 half = f;

			memcpy(to + i * rows[r].bytes, first == MTLDataTypeFloat ? (const void *)&f : first == MTLDataTypeHalf ? (const void *)&half : &whole, rows[r].bytes);
		}
		if (type >= first && type < first + 4) {
			return true;
		}
	}
	return false;
}

/* a function constant: a switch is on or off, a number is small, and a row of whole numbers is a row of switches */
void
reference_constant(uint8_t to[16], MTLDataType type, enum reference_constants what, uint32_t *state)
{
	const bool real = type >= MTLDataTypeFloat && type <= MTLDataTypeFloat4, half = type >= MTLDataTypeHalf && type <= MTLDataTypeHalf4;
	const bool row = type > MTLDataTypeUInt && type <= MTLDataTypeUInt4, one = !real && !half && !row;

	memset(to, 0, 16);
	for (unsigned i = 0; i < 4 && what != REFERENCE_ZEROS; i++) {
		const float f = what == REFERENCE_ONES ? 1 : reference_part(state);
		const __fp16 h = f;
		const uint32_t some = what == REFERENCE_ONES ? 1 : reference_random(state) & reference_random(state);

		if (real || row) {
			memcpy(to + 4 * i, real ? (const void *)&f : &some, 4);
		} else if (half) {
			memcpy(to + 2 * i, &h, 2);
		}
		if (one && i == 0) {
			to[0] = (uint8_t)(what == REFERENCE_ONES ? 1 : (some >> 8) % (type == MTLDataTypeBool ? 2 : 5));
		}
	}
}

/* one on the diagonal, and next to nothing elsewhere: places stay about where they are */
static bool
reference_matrix(uint8_t *to, MTLDataType type, uint32_t *state)
{
	const bool half = type >= MTLDataTypeHalf2x2 && type <= MTLDataTypeHalf4x4;
	const unsigned at = (unsigned)(type - (half ? MTLDataTypeHalf2x2 : MTLDataTypeFloat2x2)), columns = at / 3 + 2, rows = at % 3 + 2;

	if (!half && (type < MTLDataTypeFloat2x2 || type > MTLDataTypeFloat4x4)) {
		return false;
	}
	for (unsigned c = 0; c < columns; c++) {
		for (unsigned r = 0; r < rows; r++) {
			/* the last row of four stays 0, 0, 0, 1: no w but one */
			const float f = (c == r ? 1.0f : 0.0f) + (r < 3 && c < 3 ? (reference_part(state) - 0.5f) / 16 : 0);
			const __fp16 h = f;
			const size_t place = c * (rows == 3 ? 4 : rows) + r;

			memcpy(to + place * (half ? 2 : 4), half ? (const void *)&h : (const void *)&f, half ? 2 : 4);
		}
	}
	return true;
}

/* names that say more than their type: Core Animation's, and SwiftUI's */
static bool
reference_named(uint8_t *to, NSString *name, MTLDataType type, uint32_t *state)
{
	static const struct { const char *name; MTLDataType type; float value[4]; } known[] = {
		{ "texture_matrix", MTLDataTypeFloat4, { 1, 1, 0, 0 } }, { "chroma_matrix", MTLDataTypeFloat4, { 1, 1, 0, 0 } },
		{ "min", MTLDataTypeFloat2, { -0.9f, -0.9f } }, { "max", MTLDataTypeFloat2, { 0.9f, 0.9f } },
		{ "st_min", MTLDataTypeFloat2, { 0, 0 } }, { "st_max", MTLDataTypeFloat2, { 1, 1 } },
	};
	/* RenderBox's shader for everything (uber_fragment): each is one of so many functions */
	static const struct { const char *name; uint32_t functions; } pieces[] = { { "fragment_shape", 10 }, { "fragment_color", 14 }, { "fragment_output", 3 } };

	for (unsigned i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
		if (type == known[i].type && [name isEqualToString:@(known[i].name)]) {
			memcpy(to, known[i].value, type == MTLDataTypeFloat4 ? 16 : 8);
			return true;
		}
	}
	for (unsigned i = 0; i < sizeof(pieces) / sizeof(pieces[0]); i++) {
		if (type == MTLDataTypeShort && [name isEqualToString:@(pieces[i].name)]) {
			memcpy(to, &(uint16_t){ (uint16_t)((reference_random(state) >> 8) % pieces[i].functions) }, 2);
			return true;
		}
	}
	/* which one of its many functions a shader for everything is to be */
	if ([name hasSuffix:@"_function"] && type == MTLDataTypeUChar) {
		to[0] = reference_random(state) >> 8 & 0x7f;
		return true;
	}
	return false;
}

/* a long row of numbers is a curve to look something up in (RenderBox has sRGB's, there and back, 4096 halves each): smooth, for
 * whoever rounds the place a last bit apart sees the next number, not any other */
static bool
reference_curve(uint8_t *to, MTLArrayType *array)
{
	const bool half = array.elementType == MTLDataTypeHalf;

	if (array.arrayLength < 256 || (!half && array.elementType != MTLDataTypeFloat)) {
		return false;
	}
	for (NSUInteger i = 0; i < array.arrayLength; i++) {
		const float f = sqrtf((float)i / (float)(array.arrayLength - 1));
		const __fp16 h = f;

		memcpy(to + i * array.stride, half ? (const void *)&h : (const void *)&f, half ? 2 : 4);
	}
	return true;
}

static bool reference_struct(uint8_t *to, MTLStructType *type, uint32_t *state);

static bool
reference_value(uint8_t *to, NSString *name, MTLDataType type, MTLStructType *structure, MTLArrayType *array, uint32_t *state)
{
	/* RenderBox's row of switches in a buffer, whose parts of a few bits the reflection cannot tell apart */
	if (type == MTLDataTypeStruct && [name isEqualToString:@"shader_state"]) {
		reference_constant(to, MTLDataTypeUInt4, REFERENCE_RANDOM, state);
		return true;
	}
	if (type == MTLDataTypeStruct) {
		return structure != nil && reference_struct(to, structure, state);
	}
	if (type != MTLDataTypeArray) {
		return reference_named(to, name, type, state) || reference_scalars(to, type, state) || reference_matrix(to, type, state);
	}
	if (reference_curve(to, array)) {
		return true;
	}
	for (NSUInteger i = 0; i < array.arrayLength; i++) {
		if (!reference_value(to + i * array.stride, name, array.elementType, array.elementStructType, array.elementArrayType, state)) {
			return false;
		}
	}
	return array != nil;
}

static bool
reference_struct(uint8_t *to, MTLStructType *type, uint32_t *state)
{
	for (MTLStructMember *m in type.members) {
		if (!reference_value(to + m.offset, m.name, m.dataType, m.structType, m.arrayType, state)) {
			return false;
		}
	}
	return true;
}

/* a buffer that only the shader knows the inside of: numbers from 0 to 1, and here and there how far on in a buffer to look */
static void
reference_untold(uint8_t *to, uint32_t *state)
{
	reference_scalars(to, MTLDataTypeFloat4, state);
	for (unsigned i = 0; i < 4; i++) {
		if (reference_random(state) >> 8 & 1) {
			memcpy(to + 4 * i, &(uint32_t){ (reference_random(state) >> 8) % 32 * 16 }, 4);
		}
	}
}

NSMutableData *
reference_buffer(id<MTLBufferBinding> binding, uint32_t *state, NSString **why)
{
	const NSUInteger each = binding.bufferDataSize != 0 ? binding.bufferDataSize : 16;
	const NSUInteger n = each >= 65536 ? 1 : each * 64 > 16384 ? 64 : (16384 + each - 1) / each;
	/* a value's last part can be past where the next one starts */
	NSMutableData *data = [NSMutableData dataWithLength:each * n + 256];
	uint8_t *to = data.mutableBytes;

	for (NSUInteger i = 0; i < n; i++) {
		if (binding.bufferDataSize == 0) {
			reference_untold(to + i * each, state);
		} else if (!reference_value(to + i * each, binding.name, binding.bufferDataType, binding.bufferStructType, nil, state)) {
			*why = [NSString stringWithFormat:@"a buffer with more than numbers in it"];
			return nil;
		}
	}
	return data;
}

/* -- vertices -- */

static void
reference_corner(uint32_t i, bool leans, float place[4], float texture[2])
{
	static const float w[REFERENCE_VERTICES] = { 1, 1.3f, 0.8f, 1.1f };
	const float across = i & 1, down = i >> 1, by = leans ? w[i] : 1;

	memcpy(place, (const float[4]){ (across * 1.8f - 0.9f) * by, (0.9f - down * 1.8f) * by, 0.25f * by, by }, 16);
	memcpy(texture, (const float[2]){ across, down }, 8);
}

static void
reference_color(uint32_t i, float color[4])
{
	memcpy(color, (const float[4]){ 1 - 0.1f * i, 0.6f + 0.1f * i, 0.8f, 0.9f }, 16);
}

NSMutableData *
reference_vertices(bool leans)
{
	NSMutableData *data = [NSMutableData dataWithLength:REFERENCE_VERTICES * REFERENCE_VERTEX];

	for (uint32_t i = 0; i < REFERENCE_VERTICES; i++) {
		uint8_t *to = (uint8_t *)data.mutableBytes + i * REFERENCE_VERTEX;
		float place[4], texture[2], color[4];

		reference_corner(i, leans, place, texture);
		reference_color(i, color);
		memcpy(to, place, 16);
		memcpy(to + 16, texture, 8);
		memcpy(to + 24, texture, 8);
		for (unsigned k = 0; k < 4; k++) {
			const __fp16 half = color[k];

			memcpy(to + 32 + 2 * k, &half, 2);
		}
	}
	return data;
}

static void
reference_attribute(uint8_t *to, uint64_t format, const float value[4])
{
	const unsigned parts = format >= MTLVertexFormatFloat && format <= MTLVertexFormatFloat4 ? (unsigned)(format - MTLVertexFormatFloat) + 1 :
	    format >= MTLVertexFormatHalf2 && format <= MTLVertexFormatHalf4 ? (unsigned)(format - MTLVertexFormatHalf2) + 2 : 4;

	for (unsigned k = 0; k < parts; k++) {
		const __fp16 half = value[k];
		const uint8_t byte = (uint8_t)lrintf(fminf(fmaxf(value[k], 0), 1) * 255);

		if (format >= MTLVertexFormatFloat && format <= MTLVertexFormatFloat4) {
			memcpy(to + 4 * k, &value[k], 4);
		} else if (format >= MTLVertexFormatHalf2 && format <= MTLVertexFormatHalf4) {
			memcpy(to + 2 * k, &half, 2);
		} else {
			to[k] = byte;
		}
	}
}

NSMutableData *
reference_attributes(const struct NmbRenderPipelineDescriptor *d, NSArray<MTLVertexAttribute *> *named, uint32_t buffer, bool leans)
{
	const uint64_t stride = d->layouts[buffer].stride;
	NSMutableData *data = [NSMutableData dataWithLength:stride * REFERENCE_VERTICES + 64];

	for (uint32_t i = 0; i < REFERENCE_VERTICES; i++) {
		for (unsigned a = 0; a < 31; a++) {
			float place[4], texture[4] = { 0, 0, 0, 1 }, color[4];
			NSString *name = @"";

			if (d->attributes[a].format == 0 || d->attributes[a].buffer != buffer) {
				continue;
			}
			for (MTLVertexAttribute *n in named) {
				name = n.attributeIndex == a ? n.name.lowercaseString : name;
			}
			reference_corner(i, leans, place, texture);
			reference_color(i, color);
			reference_attribute((uint8_t *)data.mutableBytes + i * stride + d->attributes[a].offset, d->attributes[a].format,
			    [name containsString:@"pos"] || (name.length == 0 && a == 0) ? place : [name containsString:@"col"] ? color : texture);
		}
	}
	return data;
}

/* -- textures -- */

static void
reference_colour(float to[4], float u, float v, float w, uint32_t which)
{
	const float turn = 0.7f * (float)(which % 9);

	to[0] = 0.5f + 0.45f * sinf(2.5f * u + 1.5f * v + turn);
	to[1] = 0.5f + 0.45f * cosf(1.5f * u - 2.5f * v + 2 * turn + w);
	to[2] = 0.1f + 0.4f * u + 0.4f * v;
	to[3] = 0.95f - 0.4f * u * v - 0.1f * w;
}

/* false: a format that is not here */
static bool
reference_texel(uint8_t *to, uint64_t format, const float c[4])
{
	uint32_t word[4];
	uint16_t half[4];
	__fp16 f[4];

	for (unsigned i = 0; i < 4; i++) {
		f[i] = c[i];
		word[i] = (uint32_t)(c[i] * 7);
		half[i] = (uint16_t)word[i];
	}
	switch (format) {
	case MTLPixelFormatA8Unorm:
	case MTLPixelFormatR8Unorm: to[0] = (uint8_t)lrintf(c[0] * 255); return true;
	case MTLPixelFormatR16Float: memcpy(to, f, 2); return true;
	case MTLPixelFormatRG16Float: memcpy(to, f, 4); return true;
	case MTLPixelFormatRGBA16Float: memcpy(to, f, 8); return true;
	case MTLPixelFormatDepth32Float:
	case MTLPixelFormatR32Float: memcpy(to, c, 4); return true;
	case MTLPixelFormatRGBA32Float: memcpy(to, c, 16); return true;
	case MTLPixelFormatRGBA32Uint:
	case MTLPixelFormatRGBA32Sint: memcpy(to, word, 16); return true;
	case MTLPixelFormatRGBA16Uint:
	case MTLPixelFormatRGBA16Sint: memcpy(to, half, 8); return true;
	case MTLPixelFormatRGB10A2Unorm:
	case MTLPixelFormatBGR10A2Unorm:
		word[0] = (uint32_t)lrintf(c[0] * 1023) | (uint32_t)lrintf(c[1] * 1023) << 10 | (uint32_t)lrintf(c[2] * 1023) << 20 | (uint32_t)lrintf(c[3] * 3) << 30;
		memcpy(to, word, 4);
		return true;
	case MTLPixelFormatRG8Unorm: to[0] = (uint8_t)lrintf(c[0] * 255); to[1] = (uint8_t)lrintf(c[1] * 255); return true;
	case MTLPixelFormatRGBA8Unorm:
	case MTLPixelFormatRGBA8Unorm_sRGB:
	case MTLPixelFormatBGRA8Unorm:
	case MTLPixelFormatBGRA8Unorm_sRGB:
		for (unsigned i = 0; i < 4; i++) {
			to[i] = (uint8_t)lrintf(c[i] * 255);
		}
		return true;
	default: return false;
	}
}

NSMutableData *
reference_texels(const struct NmbTextureDescriptor *t, uint32_t which)
{
	NSMutableData *data = [NSMutableData dataWithLength:compare_place(t, compare_layers(t), 0)];
	const uint32_t bytes = compare_texel(t->format);

	for (uint32_t layer = 0; layer < compare_layers(t); layer++) {
		for (uint32_t level = 0; level < t->levels; level++) {
			uint8_t *to = (uint8_t *)data.mutableBytes + compare_place(t, layer, level);
			uint64_t size[3];

			compare_level(t, level, size);
			for (uint64_t i = 0; i < size[0] * size[1] * size[2]; i++) {
				const float u = ((float)(i % size[0]) + 0.5f) / (float)size[0], v = ((float)(i / size[0] % size[1]) + 0.5f) / (float)size[1];
				const float w = ((float)(i / size[0] / size[1]) + 0.5f) / (float)size[2] * (t->depth > 1 ? 1 : 0) + 0.2f * (float)(layer % 6);
				float c[4];

				reference_colour(c, u, v, w, which);
				if (!reference_texel(to + i * bytes, t->format, c)) {
					return nil;
				}
			}
		}
	}
	return data;
}

static MTLTextureDescriptor *
reference_descriptor(const struct NmbTextureDescriptor *t)
{
	MTLTextureDescriptor *d = [MTLTextureDescriptor new];

	d.textureType = (MTLTextureType)t->type;
	d.pixelFormat = (MTLPixelFormat)t->format;
	d.width = t->width;
	d.height = t->height;
	d.depth = t->depth;
	d.mipmapLevelCount = t->levels;
	d.arrayLength = t->array_length;
	d.usage = (MTLTextureUsage)t->usage;
	d.storageMode = MTLStorageModeShared;
	return d;
}

id<MTLTexture>
reference_texture(id<MTLDevice> device, const struct NmbTextureDescriptor *t, NSData *texels)
{
	id<MTLTexture> texture = [device newTextureWithDescriptor:reference_descriptor(t)];
	const uint32_t bytes = compare_texel(t->format);

	for (uint32_t layer = 0; layer < compare_layers(t) && texture != nil; layer++) {
		for (uint32_t level = 0; level < t->levels; level++) {
			uint64_t size[3];

			compare_level(t, level, size);
			[texture replaceRegion:MTLRegionMake3D(0, 0, 0, size[0], size[1], size[2]) mipmapLevel:level slice:layer
			    withBytes:(const uint8_t *)texels.bytes + compare_place(t, layer, level)
			    bytesPerRow:t->type == MTLTextureType1D || t->type == MTLTextureType1DArray ? 0 : size[0] * bytes
			    bytesPerImage:t->type == MTLTextureType3D ? size[0] * size[1] * bytes : 0];
		}
	}
	return texture;
}

NSMutableData *
reference_read(id<MTLTexture> from, const struct NmbTextureDescriptor *t)
{
	NSMutableData *data = [NSMutableData dataWithLength:compare_place(t, compare_layers(t), 0)];
	const uint32_t bytes = compare_texel(t->format);

	for (uint32_t layer = 0; layer < compare_layers(t); layer++) {
		for (uint32_t level = 0; level < t->levels; level++) {
			uint64_t size[3];

			compare_level(t, level, size);
			[from getBytes:(uint8_t *)data.mutableBytes + compare_place(t, layer, level)
			    bytesPerRow:t->type == MTLTextureType1D || t->type == MTLTextureType1DArray ? 0 : size[0] * bytes
			    bytesPerImage:t->type == MTLTextureType3D ? size[0] * size[1] * bytes : 0
			    fromRegion:MTLRegionMake3D(0, 0, 0, size[0], size[1], size[2]) mipmapLevel:level slice:layer];
		}
	}
	return data;
}

bool
reference_describe(id<MTLTextureBinding> binding, struct NmbTextureDescriptor *t)
{
	const bool writes = binding.access != MTLBindingAccessReadOnly;

	*t = (struct NmbTextureDescriptor){ .type = binding.textureType, .width = 32, .height = 32, .depth = 1, .levels = 3, .samples = 1,
		.array_length = 1, .usage = MTLTextureUsageShaderRead | (writes ? MTLTextureUsageShaderWrite : 0) };
	switch (binding.textureType) {
	case MTLTextureType1D: t->height = t->levels = 1; break;
	case MTLTextureType1DArray: t->height = t->levels = 1; t->array_length = 4; break;
	case MTLTextureType2D: break;
	case MTLTextureType2DArray: t->array_length = 4; break;
	case MTLTextureTypeCube: break;
	case MTLTextureTypeCubeArray: t->array_length = 2; break;
	case MTLTextureType3D: t->width = t->height = t->depth = 16; break;
	default: return false;
	}
	/* how many layers an array of textures wants is not said of one */
	if (binding.arrayLength > 1) {
		return false;
	}
	if (binding.isDepthTexture) {
		t->format = MTLPixelFormatDepth32Float;
		return true;
	}
	switch (binding.textureDataType) {
	case MTLDataTypeFloat:
	case MTLDataTypeHalf: t->format = writes ? MTLPixelFormatRGBA16Float : MTLPixelFormatRGBA8Unorm; return true;
	case MTLDataTypeUInt:
	case MTLDataTypeUShort: t->format = MTLPixelFormatRGBA16Uint; return true;
	case MTLDataTypeInt:
	case MTLDataTypeShort: t->format = MTLPixelFormatRGBA16Sint; return true;
	default: return false;
	}
}
