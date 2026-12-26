/* SPDX-License-Identifier: MIT-0 */
#import "reference.h"

#include <string.h>

static MTLFunctionConstantValues *
kernel_constants(id<MTLFunction> function, bool set, NSMutableArray<NSData *> *said)
{
	MTLFunctionConstantValues *values = [MTLFunctionConstantValues new];

	for (MTLFunctionConstant *k in function.functionConstantsDictionary.allValues) {
		struct compare_constant c = { .type = k.type, .index = k.index, .length = 16 };

		reference_constant(c.bytes, k.type, set ? REFERENCE_ONES : REFERENCE_ZEROS, NULL);
		[values setConstantValue:c.bytes type:k.type atIndex:k.index];
		[said addObject:[NSData dataWithBytes:&c length:sizeof(c)]];
	}
	return values;
}

/* way: 1 with constants of 1 and not 0, 2 with samplers that count texels. Whether it has a sampler */
static bool
kernel_dispatch(struct reference *r, NSString *name, unsigned n, unsigned way)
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
		function = [r->library newFunctionWithName:name constantValues:kernel_constants(function, set, constants) error:&error];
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
	} else if (c.why == nil) {
		c.why = @"nothing to give it";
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

int
reference_kernels(struct reference *r, const char *text)
{
	unsigned n = 0;

	for (NSString *name in [r->library.functionNames sortedArrayUsingSelector:@selector(compare:)]) {
		n++;
		@autoreleasepool {
			if ((text == NULL || strstr(name.UTF8String, text) != NULL) && [r->library newFunctionWithName:name].functionType == MTLFunctionTypeKernel) {
				for (unsigned set = 0; set < 2; set++) {
					if (kernel_dispatch(r, name, n, set)) {
						kernel_dispatch(r, name, n, set | 2);
					}
				}
			}
		}
	}
	return 0;
}
