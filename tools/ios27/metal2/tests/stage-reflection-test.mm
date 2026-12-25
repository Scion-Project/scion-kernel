// tests/stage-reflection-test.mm: StageReflection.h against a real Metal stack (macOS only; run stage-reflection-test.sh).
// air-stages/sample.metal is compiled by the Mac's own device, which then says what its pipelines' reflection holds. The same
// library's bytes go through AirStages.h and StageReflection.h; every property a client can ask must come out the same.
//   -s FILE   also writes the library to FILE (what air-stages/module.ll was written from)
#import <Metal/Metal.h>
#include <atomic>
#include <unistd.h>
#import "../StageReflection.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void typeWords(NSMutableString *out, MTLType *t)
{
	if (!t) { [out appendString:@"nil"]; return; }
	[out appendFormat:@"%lu", (unsigned long)t.dataType];
	if (t.dataType == MTLDataTypeStruct) {
		[out appendString:@"{"];
		for (MTLStructMember *m in ((MTLStructType *)t).members) {
			[out appendFormat:@"%@@%lu:%lu", m.name, (unsigned long)m.offset, (unsigned long)m.dataType];
			MTLType *inner = m.structType ?: (MTLType *)m.arrayType;
			if (inner) { [out appendString:@"<"]; typeWords(out, inner); [out appendString:@">"]; }
			if (m.textureReferenceType) [out appendFormat:@" texel %lu type %lu", (unsigned long)m.textureReferenceType.textureDataType, (unsigned long)m.textureReferenceType.textureType];
			if (m.pointerType) [out appendFormat:@" to %lu size %lu", (unsigned long)m.pointerType.elementType, (unsigned long)m.pointerType.dataSize];
			[out appendString:@", "];
		}
		[out appendString:@"}"];
	} else if (t.dataType == MTLDataTypeArray) {
		MTLArrayType *a = (MTLArrayType *)t;
		[out appendFormat:@"[%lu x %lu stride %lu ", (unsigned long)a.arrayLength, (unsigned long)a.elementType, (unsigned long)a.stride];
		if (a.elementStructType) typeWords(out, a.elementStructType);
		[out appendString:@"]"];
	}
}
static NSString *bindingText(id<MTLBinding> b)
{
	NSMutableString *out = [NSMutableString stringWithFormat:@"%@ type %ld index %lu access %lu used %d argument %d", b.name, (long)b.type, (unsigned long)b.index,
		(unsigned long)b.access, b.used, b.argument];
	if (b.type == MTLBindingTypeBuffer) {
		id<MTLBufferBinding> q = (id<MTLBufferBinding>)b;
		[out appendFormat:@" align %lu size %lu data %lu ", (unsigned long)q.bufferAlignment, (unsigned long)q.bufferDataSize, (unsigned long)q.bufferDataType];
		typeWords(out, q.bufferStructType);
		[out appendFormat:@" pointer %lu %lu %lu", (unsigned long)q.bufferPointerType.elementType, (unsigned long)q.bufferPointerType.alignment, (unsigned long)q.bufferPointerType.dataSize];
	} else if (b.type == MTLBindingTypeThreadgroupMemory) {
		id<MTLThreadgroupBinding> q = (id<MTLThreadgroupBinding>)b;
		[out appendFormat:@" align %lu size %lu", (unsigned long)q.threadgroupMemoryAlignment, (unsigned long)q.threadgroupMemoryDataSize];
	} else if (b.type == MTLBindingTypeTexture) {
		id<MTLTextureBinding> q = (id<MTLTextureBinding>)b;
		[out appendFormat:@" type %lu texel %lu depth %d length %lu", (unsigned long)q.textureType, (unsigned long)q.textureDataType, q.depthTexture, (unsigned long)q.arrayLength];
	}
	return out;
}
static void compare(const char *what, NSArray *theirs, NSArray *ours)
{
	CHECK(theirs.count && theirs.count == ours.count, "%s: the device reports %lu bindings, ours are %lu", what, (unsigned long)theirs.count, (unsigned long)ours.count);
	for (NSUInteger i = 0; i < theirs.count && i < ours.count; i++) {
		NSString *a = bindingText(theirs[i]), *b = bindingText(ours[i]);
		if (getenv("V")) printf("%s: %s\n", what, a.UTF8String);
		CHECK([a isEqualToString:b], "%s:\n   the device: %s\n   ours:       %s", what, a.UTF8String, b.UTF8String);
	}
}
static void compareAttributes(const char *what, NSArray *theirs, NSArray *ours)
{
	CHECK(theirs.count == ours.count, "%s: the device reports %lu attributes, ours are %lu", what, (unsigned long)theirs.count, (unsigned long)ours.count);
	for (NSUInteger i = 0; i < theirs.count && i < ours.count; i++) {
		MTLVertexAttribute *a = theirs[i], *b = ours[i];
		CHECK([a.name isEqualToString:b.name] && a.attributeIndex == b.attributeIndex && a.attributeType == b.attributeType && a.active == b.active,
		      "%s: attribute %lu: %s %lu %lu, ours %s %lu %lu", what, (unsigned long)i, a.name.UTF8String, (unsigned long)a.attributeIndex, (unsigned long)a.attributeType,
		      b.name.UTF8String, (unsigned long)b.attributeIndex, (unsigned long)b.attributeType);
	}
}
// a function of the device's, with the record KernelLibraries.h keeps of ours
static id<MTLFunction> noted(id<MTLLibrary> library, NBKSource *source, NSString *name)
{
	id<MTLFunction> f = [library newFunctionWithName:name];
	NBKFunctionInfo *info = [NBKFunctionInfo new];
	info.source = source;
	info.name = name;
	objc_setAssociatedObject(f, &gNBKInfoKey, info, OBJC_ASSOCIATION_RETAIN);
	return f;
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		id<MTLDevice> device = MTLCreateSystemDefaultDevice();
		if (!device) { printf("stage-reflection-test: no Metal device: skipped\n"); return 0; }
		NSError *error = nil;
		MTLCompileOptions *compile = [MTLCompileOptions new];
		compile.languageVersion = MTLLanguageVersion3_0;
		id<MTLLibrary> library = [device newLibraryWithSource:[NSString stringWithContentsOfFile:@(argv[1]) encoding:NSUTF8StringEncoding error:nil] options:compile error:&error];
		if (!library) { printf("FAIL the device does not compile %s: %s\n", argv[1], error.localizedDescription.UTF8String); return 1; }
		NSURL *url = argc > 3 ? [NSURL fileURLWithPath:@(argv[3])] : [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingFormat:@"sb-stages.%d.metallib", getpid()]];
		if (!((BOOL(*)(id, SEL, id, NSError **))objc_msgSend)(library, NSSelectorFromString(@"serializeToURL:error:"), url, &error)) { printf("stage-reflection-test: the library's bytes are not to be had here: skipped\n"); return 0; }
		NBKSource *source = [NBKSource new];
		source.data = [NSData dataWithContentsOfURL:url];
		if (argc <= 3) unlink(url.fileSystemRepresentation);
		const MTLPipelineOption all = MTLPipelineOptionBindingInfo | MTLPipelineOptionBufferTypeInfo;

		for (NSString *name in @[@"buffers", @"textures", @"set"]) {
			id<MTLFunction> f = noted(library, source, name);
			MTLComputePipelineReflection *real = nil;
			CHECK([device newComputePipelineStateWithFunction:f options:all reflection:&real error:&error], "%s: %s", name.UTF8String, error.localizedDescription.UTF8String);
			compare(name.UTF8String, real.bindings, NBReflectCompute(f, all).bindings);
			CHECK(!NBReflectCompute(f, MTLPipelineOptionNone), "%s: reflection without being asked", name.UTF8String);
		}
		MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
		d.vertexFunction = noted(library, source, @"vs");
		d.fragmentFunction = noted(library, source, @"fs");
		d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
		static const struct { unsigned index; MTLVertexFormat format; unsigned buffer; } in[] = {
			{0, MTLVertexFormatFloat3, 0}, {3, MTLVertexFormatFloat2, 0}, {5, MTLVertexFormatUShort4, 7}, {6, MTLVertexFormatHalf4, 7} };
		MTLVertexDescriptor *vd = [MTLVertexDescriptor new];
		for (unsigned i = 0; i < 4; i++) {
			vd.attributes[in[i].index].format = in[i].format;
			vd.attributes[in[i].index].bufferIndex = in[i].buffer;
			vd.attributes[in[i].index].offset = 16 * i;
		}
		vd.layouts[0].stride = 32;
		vd.layouts[7].stride = 64;
		d.vertexDescriptor = vd;
		MTLRenderPipelineReflection *real = nil;
		CHECK([device newRenderPipelineStateWithDescriptor:d options:all reflection:&real error:&error], "render pipeline: %s", error.localizedDescription.UTF8String);
		MTLRenderPipelineReflection *ours = NBReflectRender(d, all);
		compare("vs", real.vertexBindings, ours.vertexBindings);
		compare("fs", real.fragmentBindings, ours.fragmentBindings);
		CHECK(!NBReflectRender(d, MTLPipelineOptionNone), "render reflection without being asked");
		for (NSString *name in @[@"vs", @"fs"]) {
			id<MTLFunction> f = noted(library, source, name);
			compareAttributes(name.UTF8String, f.vertexAttributes, NBStageAttributes(f));
		}
		CHECK(!NBReflectCompute([NSObject new], all), "a function whose library is not known has a reflection");
		if (failures) { printf("stage-reflection-test: %d FAILED\n", failures); return 1; }
		printf("stage-reflection-test: 3 kernels and a render pipeline: every binding and attribute as the device's own (%s)\n", device.name.UTF8String);
	}
	return 0;
}
