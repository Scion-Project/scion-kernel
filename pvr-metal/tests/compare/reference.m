/* SPDX-License-Identifier: MIT-0 */
/*
 * What Apple's GPU makes of iOS's own shaders, written down for compare.c to be held against this project's driver. It runs on
 * a Mac with an Apple GPU, whose Metal takes iOS's libraries as they are. Of the libraries only their paths and names get
 * into the files.
 *
 *	reference draws JOURNAL LIBRARY TO      every render pipeline of the front end's journal (native-metal/tools/mm_journal.h)
 *	reference kernels LIBRARY TO [TEXT]     every kernel of a library, or those with TEXT in their names
 *
 * A line for each: the file it made, or why there is none.
 */
#import "reference_inputs.h"

#include "mm_journal.h"

#include <stdlib.h>
#include <string.h>

#define REFERENCE_SIDE          64u     /* pixels */
#define REFERENCE_SIDE_GENERIC  32u     /* ... for shaders of thousands of instructions: a software core plays this */
#define REFERENCE_TRIES         8u      /* until a draw covers something */
#define REFERENCE_KEPT          2u      /* files of one pipeline */
#define REFERENCE_KEPT_GENERIC  48u     /* ... of one whose shader has every function in it, and a buffer that says which */

struct reference {
	id<MTLDevice> device;
	id<MTLCommandQueue> queue;
	id<MTLLibrary> library;
	const char *path, *to;
	unsigned made, not_made;
};

/* a file on its way. What is put into the encoder is put into it as well */
struct reference_case {
	FILE *f;
	char name[1024];
	uint32_t random, side;
	bool sampled, by_texel;                 /* it has a sampler; and that is to count texels, as many kernels think it does */
	NSMutableArray<void (^)(void)> *after;  /* what the GPU wrote gets behind the rest */
	NSString *why;
};

static void
reference_no(struct reference *r, NSString *name, NSString *why)
{
	r->not_made++;
	printf("- %s: %s\n", name.UTF8String, [why stringByReplacingOccurrencesOfString:@"\n" withString:@" "].UTF8String);
}

static bool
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

static void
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

static void
reference_put_function(struct reference_case *c, uint32_t stage, const char *name)
{
	compare_put(c->f, COMPARE_FUNCTION, stage, 0, name, (uint32_t)strlen(name) + 1, NULL, 0);
}

static void
reference_put_constant(struct reference_case *c, uint32_t stage, uint32_t i, const struct NmbConstant *from)
{
	struct compare_constant to = { .type = from->type, .index = from->index, .length = (uint32_t)from->length, .named = from->name != NULL };

	snprintf(to.name, sizeof(to.name), "%s", from->name != NULL ? from->name : "");
	memcpy(to.bytes, from->bytes, from->length);
	compare_put(c->f, COMPARE_CONSTANT, stage, i, &to, sizeof(to), NULL, 0);
}

static id<MTLFunction>
reference_journal_function(struct reference *r, const struct mm_journal_function *f, NSString **why)
{
	MTLFunctionConstantValues *values = [MTLFunctionConstantValues new];
	NSError *error = nil;
	id<MTLFunction> function;

	for (unsigned i = 0; i < f->count; i++) {
		if (f->c[i].name != NULL) {
			[values setConstantValue:f->c[i].bytes type:(MTLDataType)f->c[i].type withName:@(f->c[i].name)];
		} else {
			[values setConstantValue:f->c[i].bytes type:(MTLDataType)f->c[i].type atIndex:f->c[i].index];
		}
	}
	function = [r->library newFunctionWithName:@(mm_journal_name(f->name)) constantValues:values error:&error];
	*why = function != nil ? nil : [NSString stringWithFormat:@"no %s: %@", f->name, error.localizedDescription];
	return function;
}

/* -- what a stage reads -- */

struct reference_encoder {
	id<MTLRenderCommandEncoder> render;
	id<MTLComputeCommandEncoder> compute;
	uint32_t stage;                         /* enum compare_stage */
};

static bool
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

/* every place of a stage once: of two that share one, what is used */
static bool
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

/* -- draws -- */

static uint64_t
reference_target_format(uint64_t format)
{
	/* 550 to 555: Core Animation's wide colours, which native-metal keeps as halves (native-metal/src/held) and a CPU cannot look into */
	return format >= 550 && format <= 555 ? MTLPixelFormatRGBA16Float : format;
}

static MTLRenderPipelineDescriptor *
reference_pipeline(const struct NmbRenderPipelineDescriptor *d, id<MTLFunction> vertex, id<MTLFunction> fragment)
{
	MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new];
	MTLVertexDescriptor *v = [MTLVertexDescriptor new];

	p.vertexFunction = vertex;
	p.fragmentFunction = fragment;
	for (unsigned i = 0; i < 8; i++) {
		const struct NmbColorAttachment *from = &d->colors[i];
		MTLRenderPipelineColorAttachmentDescriptor *to = p.colorAttachments[i];

		if (from->format != 0) {
			to.pixelFormat = (MTLPixelFormat)from->format;
			to.writeMask = from->write_mask;
			to.blendingEnabled = from->blending != 0;
			to.sourceRGBBlendFactor = from->source_rgb;
			to.destinationRGBBlendFactor = from->destination_rgb;
			to.rgbBlendOperation = from->rgb_operation;
			to.sourceAlphaBlendFactor = from->source_alpha;
			to.destinationAlphaBlendFactor = from->destination_alpha;
			to.alphaBlendOperation = from->alpha_operation;
		}
	}
	for (unsigned i = 0; i < 31 && d->vertex_inputs != 0; i++) {
		if (d->attributes[i].format != 0) {
			v.attributes[i].format = (MTLVertexFormat)d->attributes[i].format;
			v.attributes[i].offset = d->attributes[i].offset;
			v.attributes[i].bufferIndex = d->attributes[i].buffer;
		}
		if (d->layouts[i].stride != 0) {
			v.layouts[i].stride = d->layouts[i].stride;
			v.layouts[i].stepFunction = (MTLVertexStepFunction)d->layouts[i].step_function;
			v.layouts[i].stepRate = d->layouts[i].step_rate;
		}
	}
	p.vertexDescriptor = v;
	return p;
}

static bool
reference_targets(struct reference *r, struct reference_case *c, const struct NmbRenderPipelineDescriptor *d, MTLRenderPassDescriptor *pass)
{
	FILE *f = c->f;

	for (uint32_t i = 0; i < 8; i++) {
		struct NmbTextureDescriptor t = { .type = MTLTextureType2D, .format = d->colors[i].format, .width = c->side, .height = c->side,
			.depth = 1, .levels = 1, .samples = 1, .array_length = 1, .usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead };
		id<MTLTexture> texture;
		NSData *texels;

		if (t.format == 0) {
			continue;
		}
		if ((texels = compare_texel(t.format) != 0 ? reference_texels(&t, 5 + i) : nil) == nil || (texture = reference_texture(r->device, &t, texels)) == nil) {
			c->why = [NSString stringWithFormat:@"a target of format %llu", t.format];
			return false;
		}
		compare_put(f, COMPARE_TARGET, 0, i, &t, sizeof(t), texels.bytes, (uint32_t)texels.length);
		pass.colorAttachments[i].texture = texture;
		pass.colorAttachments[i].loadAction = MTLLoadActionLoad;
		pass.colorAttachments[i].storeAction = MTLStoreActionStore;
		[c->after addObject:^{
			NSData *is = reference_read(texture, &t);

			compare_put(f, COMPARE_TARGET | COMPARE_AFTER, 0, i, &t, sizeof(t), is.bytes, (uint32_t)is.length);
		}];
	}
	return true;
}

static bool
reference_bind_vertices(struct reference *r, struct reference_case *c, const struct reference_encoder *e, const struct NmbRenderPipelineDescriptor *d,
    id<MTLFunction> vertex, NSArray<id<MTLBinding>> *bindings, bool leans)
{
	for (id<MTLBinding> b in bindings) {
		if (b.type != MTLBindingTypeBuffer || !b.isUsed) {
			continue;
		}
		if ([b.name hasPrefix:@"vertexBuffer."] && !reference_bind_buffer(r, c, e, (uint32_t)b.index,
		    reference_attributes(d, vertex.vertexAttributes, (uint32_t)b.index, leans), false)) {
			return false;
		}
		if ([b.name isEqualToString:@"vertex_buffer"] && !reference_bind_buffer(r, c, e, (uint32_t)b.index, reference_vertices(leans), false)) {
			return false;
		}
	}
	return true;
}

/* one try. How many pixels it drew: 0: nobody can compare that */
static uint64_t
reference_draw(struct reference *r, struct reference_case *c, const struct mm_journal_render *journal, id<MTLRenderPipelineState> state,
    MTLRenderPipelineReflection *says, id<MTLFunction> vertex, bool leans)
{
	const struct compare_draw draw = { MTLPrimitiveTypeTriangleStrip, 0, REFERENCE_VERTICES, 1, { 0.25f, 0.5f, 0.75f, 0.5f } };
	MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
	id<MTLBuffer> seen = [r->device newBufferWithLength:16 options:MTLResourceStorageModeShared];
	id<MTLCommandBuffer> commands = [r->queue commandBuffer];
	struct reference_encoder e = { 0 };

	if (!reference_targets(r, c, &journal->d, pass)) {
		return 0;
	}
	pass.visibilityResultBuffer = seen;
	e.render = [commands renderCommandEncoderWithDescriptor:pass];
	[e.render setRenderPipelineState:state];
	[e.render setVisibilityResultMode:MTLVisibilityResultModeCounting offset:0];
	[e.render setBlendColorRed:draw.blend[0] green:draw.blend[1] blue:draw.blend[2] alpha:draw.blend[3]];
	e.stage = COMPARE_VERTEX;
	if (reference_bind_vertices(r, c, &e, &journal->d, vertex, says.vertexBindings, leans) && reference_bind_all(r, c, &e, says.vertexBindings)) {
		e.stage = COMPARE_FRAGMENT;
		if (reference_bind_all(r, c, &e, says.fragmentBindings)) {
			[e.render drawPrimitives:(MTLPrimitiveType)draw.primitive vertexStart:draw.start vertexCount:draw.count instanceCount:draw.instances];
			compare_put(c->f, COMPARE_DRAW, 0, 0, &draw, sizeof(draw), NULL, 0);
		}
	}
	[e.render endEncoding];
	if (c->why != nil) {
		return 0;
	}
	[commands commit];
	[commands waitUntilCompleted];
	if (commands.error != nil) {
		c->why = commands.error.localizedDescription;
		return 0;
	}
	return *(const uint64_t *)seen.contents;
}

static void
reference_put_pipeline(struct reference_case *c, const struct mm_journal_render *j)
{
	const struct mm_journal_function *f[2] = { &j->v, &j->f };

	compare_put(c->f, COMPARE_PIPELINE, 0, 0, &j->d, sizeof(j->d), NULL, 0);
	for (uint32_t i = 0; i < 2; i++) {
		reference_put_function(c, COMPARE_VERTEX + i, mm_journal_name(f[i]->name));
		for (unsigned k = 0; k < f[i]->count; k++) {
			reference_put_constant(c, COMPARE_VERTEX + i, k, &f[i]->c[k]);
		}
	}
}

static bool
reference_is_generic(const struct mm_journal_function *f)
{
	for (unsigned i = 0; i < f->count; i++) {
		if (f->c[i].name != NULL && strcmp(f->c[i].name, "fc_generic") == 0) {
			return *(const uint8_t *)f->c[i].bytes != 0;
		}
	}
	return false;
}

static void
reference_journal_line(struct reference *r, struct mm_journal_render *j, unsigned n)
{
	NSString *name = [NSString stringWithFormat:@"%04u-%s", n, strrchr(j->label, '.') != NULL ? strrchr(j->label, '.') + 1 : j->label], *why = nil;
	id<MTLFunction> vertex = reference_journal_function(r, &j->v, &why);
	id<MTLFunction> fragment = why == nil ? reference_journal_function(r, &j->f, &why) : nil;
	MTLRenderPipelineReflection *says = nil;
	id<MTLRenderPipelineState> state;
	NSError *error = nil;
	const bool generic = reference_is_generic(&j->f);
	const unsigned most = generic ? REFERENCE_KEPT_GENERIC : REFERENCE_KEPT, tries = most * REFERENCE_TRIES / REFERENCE_KEPT;
	unsigned kept = 0;

	if (why != nil) {
		reference_no(r, name, why);
		return;
	}
	for (unsigned i = 0; i < 8; i++) {
		j->d.colors[i].format = reference_target_format(j->d.colors[i].format);
	}
	state = [r->device newRenderPipelineStateWithDescriptor:reference_pipeline(&j->d, vertex, fragment)
	    options:MTLPipelineOptionBindingInfo | MTLPipelineOptionBufferTypeInfo reflection:&says error:&error];
	if (state == nil) {
		reference_no(r, name, error.localizedDescription);
		return;
	}
	for (unsigned i = 0; i < tries && kept < most; i++) {
		struct reference_case c = { .random = 0x9e3779b9u * (n * REFERENCE_KEPT_GENERIC * REFERENCE_TRIES + i + 1) | 1, .side = generic ? REFERENCE_SIDE_GENERIC : REFERENCE_SIDE };
		bool good;

		if (!reference_open(r, &c, [name stringByAppendingFormat:@"-%u", i])) {
			return;
		}
		reference_put_pipeline(&c, j);
		good = reference_draw(r, &c, j, state, says, vertex, (i & 1) != 0) >= c.side * c.side / 8;
		reference_close(r, &c, good);
		kept += good;
		if (c.why != nil) {
			reference_no(r, name, c.why);
			return;
		}
	}
	if (kept == 0) {
		reference_no(r, name, @"nothing it draws can be seen");
	}
}

/* the lines tell of times too: a pipeline is told from another by all that is behind its name */
static int
reference_draws(struct reference *r, NSString *journal)
{
	NSString *text = [NSString stringWithContentsOfFile:journal encoding:NSUTF8StringEncoding error:NULL];
	NSMutableSet<NSString *> *had = [NSMutableSet set];
	unsigned n = 0;

	if (text == nil) {
		return 2;
	}
	mm_journal_read_names(text.UTF8String);
	for (NSString *line in [text componentsSeparatedByString:@"\n"]) {
		const NSRange label = [line rangeOfString:@" label="], end = [line rangeOfString:@" | qc "];
		static struct mm_journal_render j;
		NSString *is;
		char *copy;

		if (![line hasPrefix:@"R "] || label.location == NSNotFound) {
			continue;
		}
		is = [(end.location != NSNotFound ? [line substringToIndex:end.location] : line) substringFromIndex:label.location];
		if ([had containsObject:is]) {
			continue;
		}
		[had addObject:is];
		copy = strdup(line.UTF8String);
		if (mm_journal_render(copy, &j) && strcmp(j.f.name, "-") != 0) {
			@autoreleasepool {
				reference_journal_line(r, &j, n++);
			}
		}
		free(copy);
	}
	return 0;
}

/* -- kernels -- */

static MTLFunctionConstantValues *
reference_constants(id<MTLFunction> function, bool set, NSMutableArray<NSData *> *said)
{
	MTLFunctionConstantValues *values = [MTLFunctionConstantValues new];

	for (MTLFunctionConstant *k in function.functionConstantsDictionary.allValues) {
		const bool real = k.type >= MTLDataTypeFloat && k.type <= MTLDataTypeFloat4, half = k.type >= MTLDataTypeHalf && k.type <= MTLDataTypeHalf4;
		struct compare_constant c = { .type = k.type, .index = k.index, .length = 16 };

		for (unsigned i = 0; i < 4 && set; i++) {
			const float one = 1;
			const __fp16 one_half = 1;

			if (real) {
				memcpy(c.bytes + 4 * i, &one, 4);
			} else if (half) {
				memcpy(c.bytes + 2 * i, &one_half, 2);
			} else if (i == 0) {
				c.bytes[0] = 1;
			}
		}
		[values setConstantValue:c.bytes type:k.type atIndex:k.index];
		[said addObject:[NSData dataWithBytes:&c length:sizeof(c)]];
	}
	return values;
}

/* way: 1 with constants of 1 and not 0, 2 with samplers that count texels. Whether it has a sampler */
static bool
reference_dispatch(struct reference *r, NSString *name, unsigned n, unsigned way)
{
	const bool set = (way & 1) != 0;
	struct reference_case c = { .random = 0x9e3779b9u * (2 * n + way + 1) | 1, .by_texel = (way & 2) != 0 };
	NSMutableArray<NSData *> *constants = [NSMutableArray array];
	NSString *file = [NSString stringWithFormat:@"%05u-%u-%@", n, way, [name stringByReplacingOccurrencesOfString:@"/" withString:@"_"]];
	id<MTLFunction> function = [r->library newFunctionWithName:name];
	MTLComputePipelineReflection *says = nil;
	struct reference_encoder e = { .stage = COMPARE_COMPUTE };
	struct compare_groups groups = { .group = { 8, 4, 1 } };
	id<MTLCommandBuffer> commands = [r->queue commandBuffer];
	id<MTLComputePipelineState> state;
	NSError *error = nil;
	uint32_t i = 0;

	if (function.functionConstantsDictionary.count != 0) {
		function = [r->library newFunctionWithName:name constantValues:reference_constants(function, set, constants) error:&error];
	} else if (set) {
		return false;
	}
	state = function == nil ? nil : [r->device newComputePipelineStateWithFunction:function
	    options:MTLPipelineOptionBindingInfo | MTLPipelineOptionBufferTypeInfo reflection:&says error:&error];
	if (state == nil) {
		reference_no(r, file, error != nil ? error.localizedDescription : @"no such function");
		return false;
	}
	if (!reference_open(r, &c, file.length < 200 ? file : [file substringToIndex:200])) {
		return false;
	}
	if (state.maxTotalThreadsPerThreadgroup < 32) {
		groups.group[0] = state.maxTotalThreadsPerThreadgroup;
		groups.group[1] = 1;
	}
	for (unsigned k = 0; k < 3; k++) {
		groups.threads[k] = groups.group[k] * (k < 2 ? 2 : 1);
	}
	reference_put_function(&c, COMPARE_COMPUTE, name.UTF8String);
	for (NSData *k in constants) {
		compare_put(c.f, COMPARE_CONSTANT, COMPARE_COMPUTE, i++, k.bytes, (uint32_t)k.length, NULL, 0);
	}
	e.compute = [commands computeCommandEncoder];
	[e.compute setComputePipelineState:state];
	if (reference_bind_all(r, &c, &e, says.bindings)) {
		compare_put(c.f, COMPARE_GROUPS, 0, 0, &groups, sizeof(groups), NULL, 0);
		[e.compute dispatchThreadgroups:MTLSizeMake(2, 2, 1) threadsPerThreadgroup:MTLSizeMake(groups.group[0], groups.group[1], groups.group[2])];
	}
	[e.compute endEncoding];
	if (c.why == nil) {
		[commands commit];
		[commands waitUntilCompleted];
		c.why = commands.error.localizedDescription;
	}
	if (c.why == nil && c.after.count == 0) {
		c.why = @"it writes nothing";
	}
	reference_close(r, &c, c.why == nil);
	if (c.why != nil) {
		reference_no(r, file, c.why);
	}
	return c.sampled;
}

static int
reference_kernels(struct reference *r, const char *text)
{
	unsigned n = 0;

	for (NSString *name in [r->library.functionNames sortedArrayUsingSelector:@selector(compare:)]) {
		n++;
		@autoreleasepool {
			if ((text == NULL || strstr(name.UTF8String, text) != NULL) && [r->library newFunctionWithName:name].functionType == MTLFunctionTypeKernel) {
				for (unsigned set = 0; set < 2; set++) {
					if (reference_dispatch(r, name, n, set)) {
						reference_dispatch(r, name, n, set | 2);
					}
				}
			}
		}
	}
	return 0;
}

int
main(int argc, char **argv)
{
	@autoreleasepool {
		const bool draws = argc == 5 && strcmp(argv[1], "draws") == 0, kernels = argc >= 4 && strcmp(argv[1], "kernels") == 0;
		struct reference r = { .device = MTLCreateSystemDefaultDevice() };
		NSError *error = nil;
		int result;

		if (!draws && !kernels) {
			fprintf(stderr, "usage: %s draws JOURNAL LIBRARY TO | kernels LIBRARY TO [TEXT]\n", argv[0]);
			return 2;
		}
		r.path = argv[draws ? 3 : 2];
		r.to = argv[draws ? 4 : 3];
		r.queue = [r.device newCommandQueue];
		r.library = [r.device newLibraryWithURL:[NSURL fileURLWithPath:@(r.path)] error:&error];
		if (r.library == nil) {
			fprintf(stderr, "%s: %s\n", r.path, error.localizedDescription.UTF8String);
			return 1;
		}
		result = draws ? reference_draws(&r, @(argv[2])) : reference_kernels(&r, argc > 4 ? argv[4] : NULL);
		printf("reference: %u files, %u times none\n", r.made, r.not_made);
		return result;
	}
}
