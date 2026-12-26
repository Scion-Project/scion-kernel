// tests/argument-encoder-test.mm: ArgumentEncoder.h against a real device's encoder (macOS only; run argument-encoder-test.sh).
//   1. the argument buffers of air-stages/sample.metal, an encoder from the function: every index set in both, the bytes the same
//   2. lists of descriptors, 4000 by chance of every type of number, texture, sampler and pointer: the same
//   3. what ours does when a program asks for what is not there: nothing is written
#import <Metal/Metal.h>
#include <atomic>
#import "../ArgumentEncoder.h"
#include "device-library.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// what there is to set
static id<MTLDevice> device;
static id<MTLBuffer> data;
static id<MTLTexture> picture;
static id<MTLSamplerState> look;
typedef airreflect::ArgumentPlace Place;

static NSUInteger setOne(id<MTLArgumentEncoder> e, id<MTLBuffer> into, Place::Kind kind, NSUInteger index)
{
	void *number;
	switch (kind) {
	case Place::Buffer: [e setBuffer:data offset:16 * index atIndex:index]; return 0;
	case Place::Texture: [e setTexture:picture atIndex:index]; return 0;
	case Place::Sampler: [e setSamplerState:look atIndex:index]; return 0;
	default: break;
	}
	number = [e constantDataAtIndex:index];
	return number ? (NSUInteger)((char *)number - (char *)into.contents) : NSNotFound;
}
static void same(const char *what, id<MTLArgumentEncoder> theirs, id<MTLArgumentEncoder> ours, const std::vector<std::pair<NSUInteger, Place::Kind>> &indices)
{
	const NSUInteger room = theirs.encodedLength * 2 + 256;
	id<MTLBuffer> a = [device newBufferWithLength:room options:0], b = [device newBufferWithLength:room options:0];
	CHECK(ours && theirs.encodedLength == ours.encodedLength && theirs.alignment == ours.alignment, "%s: the device's is %lu bytes aligned to %lu, ours %lu to %lu",
	      what, (unsigned long)theirs.encodedLength, (unsigned long)theirs.alignment, (unsigned long)ours.encodedLength, (unsigned long)ours.alignment);
	[theirs setArgumentBuffer:a startOffset:256 arrayElement:1];
	[ours setArgumentBuffer:b startOffset:256 arrayElement:1];
	for (auto &i : indices) {
		const NSUInteger x = setOne(theirs, a, i.second, i.first), y = setOne(ours, b, i.second, i.first);
		CHECK(x == y, "%s: number %lu is at %ld, ours at %ld", what, (unsigned long)i.first, (long)x, (long)y);
	}
	for (NSUInteger i = 0; i < room; i += 8) {
		const uint64_t x = *(uint64_t *)((char *)a.contents + i), y = *(uint64_t *)((char *)b.contents + i);
		CHECK(x == y, "%s: at %lu the device writes %llx, ours %llx", what, (unsigned long)i, x, y);
	}
}

static void functions(id<MTLLibrary> library, NBKSource *source)
{
	const Place::Kind B = Place::Buffer, T = Place::Texture, S = Place::Sampler, C = Place::Constant;
	id<MTLFunction> f = noted(library, source, @"sets");
	MTLAutoreleasedArgument real = nil;
	id mine = nil;
	id<MTLArgumentEncoder> theirs = [f newArgumentEncoderWithBufferIndex:2 reflection:&real], ours = NBEncoderOfFunction(device, f, 2, &mine);
	same("sets", theirs, ours, {{3, B}, {5, T}, {6, T}, {7, T}, {10, C}, {11, C}, {12, C}, {13, S}, {14, B}, {15, C}, {16, C}, {17, C}, {18, C}, {19, T}, {20, C},
				    {21, T}, {22, C}, {23, C}, {24, C}, {25, C}, {26, B}, {27, C}, {28, B}, {29, B}, {30, S}, {31, S}});
	CHECK([[mine name] isEqualToString:real.name] && [mine index] == real.index && [mine bufferDataSize] == real.bufferDataSize, "sets: the reflection is %s", [mine description].UTF8String);
	same("the set inside", [theirs newArgumentEncoderForBufferAtIndex:26], [ours newArgumentEncoderForBufferAtIndex:26], {{0, T}, {1, B}, {2, S}});
	CHECK(![ours newArgumentEncoderForBufferAtIndex:14], "a pointer to numbers leads to an argument buffer");
	f = noted(library, source, @"set");
	same("set", [f newArgumentEncoderWithBufferIndex:0], NBEncoderOfFunction(device, f, 0, NULL), {{0, T}, {1, B}, {2, S}});
	CHECK(!NBEncoderOfFunction(device, f, 1, NULL), "a buffer of numbers has an encoder");
	CHECK(!NBEncoderOfFunction(device, f, 7, NULL), "a buffer that is not there has an encoder");

	// nothing is written where the index is of another kind, is none, or lies past the end
	id<MTLBuffer> b = [device newBufferWithLength:ours.encodedLength options:0];
	[ours setArgumentBuffer:b offset:0];
	[ours setTexture:picture atIndex:3];
	[ours setBuffer:data offset:0 atIndex:10];
	[ours setSamplerState:look atIndex:4];
	[ours setTexture:picture atIndex:32];
	CHECK(![ours constantDataAtIndex:3] && ![ours constantDataAtIndex:99], "numbers where there are none");
	[ours setArgumentBuffer:b offset:16];
	[ours setSamplerState:look atIndex:31];
	for (NSUInteger i = 0; i < b.length; i++) CHECK(!((char *)b.contents)[i], "byte %lu was written", (unsigned long)i);
	[ours setArgumentBuffer:b offset:0];
	[ours setTexture:picture atIndex:5];
	[ours setTexture:nil atIndex:5];
	CHECK(!((uint64_t *)b.contents)[1], "no texture is not zero");
}

static void descriptors(void)
{
	static const struct { unsigned first, count; } types[] = {{3, 13}, {16, 13}, {29, 28}, {58, 3}, {81, 8}};
	unsigned x = 1;
	auto chance = [&](unsigned n) { x = x * 1103515245u + 12345; return (x >> 12) % n; };
	for (unsigned round = 0; round < 4000 && failures < 20; round++) {
		NSMutableArray *list = [NSMutableArray array];
		std::vector<std::pair<NSUInteger, Place::Kind>> indices;
		NSUInteger next = chance(4);
		NSMutableString *what = [NSMutableString stringWithFormat:@"list %u:", round];
		for (unsigned n = 1 + chance(8); n; n--) {
			auto &t = types[round % 3 ? chance(5) : 3];
			MTLArgumentDescriptor *a = [MTLArgumentDescriptor argumentDescriptor];
			a.dataType = (MTLDataType)(t.first + chance(t.count));
			a.arrayLength = chance(3) ? 0 : chance(6);
			a.textureType = MTLTextureType2D;
			a.index = next;
			const Place::Kind kind = a.dataType == MTLDataTypeTexture ? Place::Texture : a.dataType == MTLDataTypeSampler ? Place::Sampler :
						 a.dataType == MTLDataTypePointer ? Place::Buffer : Place::Constant;
			for (NSUInteger i = 0; i < MAX(a.arrayLength, (NSUInteger)1); i++) indices.push_back({next + i, kind});
			next += MAX(a.arrayLength, (NSUInteger)1) + chance(3);
			[list insertObject:a atIndex:chance((unsigned)list.count + 1)];
		}
		bool numbers = false;
		for (MTLArgumentDescriptor *a in list) {
			const bool number = a.dataType < MTLDataTypeTexture || a.dataType > MTLDataTypePointer;
			if (number && !numbers && !chance(4)) a.constantBlockAlignment = 16u << chance(4);      // only the first of a block may ask
			numbers = number;
			[what appendFormat:@" #%lu type %lu x %lu to %lu,", (unsigned long)a.index, (unsigned long)a.dataType, (unsigned long)a.arrayLength, (unsigned long)a.constantBlockAlignment];
		}
		same(what.UTF8String, [device newArgumentEncoderWithArguments:list], NBEncoderOfDescriptors(device, list), indices);
	}
	MTLArgumentDescriptor *a = [MTLArgumentDescriptor argumentDescriptor];
	a.dataType = MTLDataTypeRenderPipeline;
	CHECK(!NBEncoderOfDescriptors(device, @[a]), "a render pipeline has a place");
	CHECK(!NBEncoderOfDescriptors(device, @[]), "an empty list has an encoder");
}

int main(int, char **argv)
{
	@autoreleasepool {
		device = MTLCreateSystemDefaultDevice();
		if (!device) { printf("argument-encoder-test: no Metal device: skipped\n"); return 0; }
		NBKSource *source = [NBKSource new];
		id<MTLLibrary> library = compiled(device, @(argv[1]), nil, source);
		if (!library) return source.data ? 0 : 1;
		data = [device newBufferWithLength:4096 options:0];
		picture = [device newTextureWithDescriptor:[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:4 height:4 mipmapped:NO]];
		MTLSamplerDescriptor *d = [MTLSamplerDescriptor new];
		d.supportArgumentBuffers = YES;
		look = [device newSamplerStateWithDescriptor:d];
		functions(library, source);
		descriptors();
		if (failures) { printf("argument-encoder-test: %d FAILED\n", failures); return 1; }
		printf("argument-encoder-test: 3 argument buffers of functions and 4000 lists of descriptors: the bytes the device's own encoder writes (%s)\n", device.name.UTF8String);
	}
	return 0;
}
