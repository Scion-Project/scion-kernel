/* SPDX-License-Identifier: MIT-0 */
/* One render pipeline: a strip of four corners over the picture with it, a few times with other inputs. */
#import "reference.h"

#include <string.h>

static id<MTLFunction>
reference_function(id<MTLLibrary> library, const struct mm_journal_function *f, NSString **why)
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
	function = [library newFunctionWithName:@(mm_journal_name(f->name)) constantValues:values error:&error];
	*why = function != nil ? nil : [NSString stringWithFormat:@"no %s: %@", f->name, error.localizedDescription];
	return function;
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
	p.depthAttachmentPixelFormat = (MTLPixelFormat)d->depth_format;
	return p;
}

/* a target with something in it already, and what the GPU leaves there */
static id<MTLTexture>
reference_target(struct reference *r, struct reference_case *c, uint64_t format, uint32_t index)
{
	const struct NmbTextureDescriptor t = { .type = MTLTextureType2D, .format = format, .width = c->side, .height = c->side,
		.depth = 1, .levels = 1, .samples = 1, .array_length = 1, .usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead };
	NSData *texels = compare_texel(format) != 0 ? reference_texels(&t, 5 + index) : nil;
	id<MTLTexture> texture = texels != nil ? reference_texture(r->device, &t, texels) : nil;
	FILE *f = c->f;

	if (texture == nil) {
		c->why = [NSString stringWithFormat:@"a target of format %llu", format];
		return nil;
	}
	compare_put(f, COMPARE_TARGET, 0, index, &t, sizeof(t), texels.bytes, (uint32_t)texels.length);
	[c->after addObject:^{
		NSData *is = reference_read(texture, &t);

		compare_put(f, COMPARE_TARGET | COMPARE_AFTER, 0, index, &t, sizeof(t), is.bytes, (uint32_t)is.length);
	}];
	return texture;
}

static bool
reference_targets(struct reference *r, struct reference_case *c, const struct NmbRenderPipelineDescriptor *d, MTLRenderPassDescriptor *pass)
{
	for (uint32_t i = 0; i < 8; i++) {
		if (d->colors[i].format != 0) {
			if ((pass.colorAttachments[i].texture = reference_target(r, c, d->colors[i].format, i)) == nil) {
				return false;
			}
			pass.colorAttachments[i].loadAction = MTLLoadActionLoad;
			pass.colorAttachments[i].storeAction = MTLStoreActionStore;
		}
	}
	if (d->depth_format != 0) {
		pass.depthAttachment.texture = reference_target(r, c, d->depth_format, COMPARE_DEPTH);
		pass.depthAttachment.loadAction = MTLLoadActionLoad;
		pass.depthAttachment.storeAction = MTLStoreActionStore;
	}
	return d->depth_format == 0 || pass.depthAttachment.texture != nil;
}

/* every fragment's depth stays, whatever was there */
static id<MTLDepthStencilState>
reference_depth(struct reference *r)
{
	MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new];

	d.depthCompareFunction = MTLCompareFunctionAlways;
	d.depthWriteEnabled = YES;
	return [r->device newDepthStencilStateWithDescriptor:d];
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
	if (journal->d.depth_format != 0) {
		[e.render setDepthStencilState:reference_depth(r)];
	}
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
reference_put_pipeline(struct reference *r, struct reference_case *c, const struct mm_journal_render *j)
{
	const struct mm_journal_function *f[2] = { &j->v, &j->f };

	compare_put(c->f, COMPARE_PIPELINE, 0, 0, &j->d, sizeof(j->d), NULL, 0);
	if (r->corners != nil) {
		compare_put(c->f, COMPARE_LIBRARY, COMPARE_VERTEX, 0, r->corners_path, (uint32_t)strlen(r->corners_path) + 1, NULL, 0);
	}
	for (uint32_t i = 0; i < 2; i++) {
		reference_put_function(c, COMPARE_VERTEX + i, mm_journal_name(f[i]->name));
		for (unsigned k = 0; k < f[i]->count; k++) {
			reference_put_constant(c, COMPARE_VERTEX + i, k, &f[i]->c[k]);
		}
	}
}

/* `tries` until `kept` of them have covered something, with corners that lean every other time */
void
reference_pipeline_cases(struct reference *r, NSString *name, unsigned n, struct mm_journal_render *j, const struct reference_tries *t)
{
	NSString *why = nil;
	id<MTLFunction> vertex = reference_function(r->corners != nil ? r->corners : r->library, &j->v, &why);
	id<MTLFunction> fragment = why == nil ? reference_function(r->library, &j->f, &why) : nil;
	MTLRenderPipelineReflection *says = nil;
	id<MTLRenderPipelineState> state;
	NSError *error = nil;
	unsigned kept = 0;

	if (why != nil) {
		reference_no(r, name, why);
		return;
	}
	state = [r->device newRenderPipelineStateWithDescriptor:reference_pipeline(&j->d, vertex, fragment)
	    options:MTLPipelineOptionBindingInfo | MTLPipelineOptionBufferTypeInfo reflection:&says error:&error];
	if (state == nil) {
		reference_no(r, name, error.localizedDescription);
		return;
	}
	for (unsigned i = 0; i < t->tries && kept < t->kept; i++) {
		struct reference_case c = { .random = 0x9e3779b9u * (n + i + 1) | 1, .side = t->side };
		bool good;

		if (!reference_open(r, &c, [name stringByAppendingFormat:@"-%u", i])) {
			return;
		}
		reference_put_pipeline(r, &c, j);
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
