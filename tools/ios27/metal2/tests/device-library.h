// tests/device-library.h: air-stages/sample.metal as the Mac's own device compiles it, for the tests that hold ours against a real one.
// Included after StageReflection.h.
#pragma once
#include <unistd.h>

// The library, and in `source` its bytes, which our side reads. `keep`: also left in that file. nil when it does not compile
// (source.data nil) or when its bytes are not to be had, which is no failure (source.data empty); either is said.
static id<MTLLibrary> compiled(id<MTLDevice> device, NSString *file, NSString *keep, NBKSource *source)
{
	NSError *error = nil;
	MTLCompileOptions *options = [MTLCompileOptions new];
	options.languageVersion = MTLLanguageVersion3_0;
	id<MTLLibrary> library = [device newLibraryWithSource:[NSString stringWithContentsOfFile:file encoding:NSUTF8StringEncoding error:nil] options:options error:&error];
	if (!library) { printf("FAIL the device does not compile %s: %s\n", file.UTF8String, error.localizedDescription.UTF8String); return nil; }
	NSURL *url = [NSURL fileURLWithPath:keep ?: [NSTemporaryDirectory() stringByAppendingFormat:@"sb-stages.%d.metallib", getpid()]];
	if (((BOOL(*)(id, SEL, id, NSError **))objc_msgSend)(library, NSSelectorFromString(@"serializeToURL:error:"), url, &error)) source.data = [NSData dataWithContentsOfURL:url];
	if (!keep) unlink(url.fileSystemRepresentation);
	if (source.data.length) return library;
	printf("the library's bytes are not to be had here: skipped\n");
	source.data = [NSData data];
	return nil;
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
