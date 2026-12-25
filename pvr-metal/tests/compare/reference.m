/* SPDX-License-Identifier: MIT-0 */
/*
 *	reference draws LIBRARY TO JOURNAL                      every render pipeline of the front end's journal
 *	reference kernels LIBRARY TO [TEXT]                     every kernel of a library, or those with TEXT in their names
 *	reference fragments LIBRARY TO LIST CORNERS [TEXT]      every fragment function of LIST, with vertex functions out of the
 *	                                                        library CORNERS. corners.py makes LIST and CORNERS' source
 *	reference library SOURCE TO                             a library out of Metal's language, without Xcode
 */
#import "reference.h"

#include <string.h>

@interface NSObject (reference_library)
- (BOOL)serializeToURL:(NSURL *)url error:(NSError **)error;
@end

static id<MTLLibrary>
reference_library(id<MTLDevice> device, const char *path)
{
	NSError *error = nil;
	id<MTLLibrary> library = [device newLibraryWithURL:[NSURL fileURLWithPath:@(path)] error:&error];

	if (library == nil) {
		fprintf(stderr, "%s: %s\n", path, error.localizedDescription.UTF8String);
		exit(1);
	}
	return library;
}

static int
reference_make_library(id<MTLDevice> device, const char *source, const char *to)
{
	NSError *error = nil;
	NSString *text = [NSString stringWithContentsOfFile:@(source) encoding:NSUTF8StringEncoding error:&error];
	id library = text == nil ? nil : [device newLibraryWithSource:text options:nil error:&error];

	/* no header has it */
	if (library == nil || ![library serializeToURL:[NSURL fileURLWithPath:@(to)] error:&error]) {
		fprintf(stderr, "%s: %s\n", source, error.localizedDescription.UTF8String);
		return 1;
	}
	return 0;
}

int
main(int argc, char **argv)
{
	@autoreleasepool {
		const char *what = argc >= 4 ? argv[1] : "";
		struct reference r = { .device = MTLCreateSystemDefaultDevice() };
		int result;

		if (strcmp(what, "library") == 0) {
			return reference_make_library(r.device, argv[2], argv[3]);
		}
		if (!(strcmp(what, "kernels") == 0 || (strcmp(what, "draws") == 0 && argc == 5) || (strcmp(what, "fragments") == 0 && argc >= 6))) {
			fprintf(stderr, "usage: %s draws LIBRARY TO JOURNAL | kernels LIBRARY TO [TEXT] | fragments LIBRARY TO LIST CORNERS [TEXT] | library SOURCE TO\n", argv[0]);
			return 2;
		}
		r.path = argv[2];
		r.to = argv[3];
		r.queue = [r.device newCommandQueue];
		r.library = reference_library(r.device, r.path);
		if (what[0] == 'f') {
			r.corners_path = argv[5];
			r.corners = reference_library(r.device, r.corners_path);
			result = reference_fragments(&r, @(argv[4]), argc > 6 ? argv[6] : NULL);
		} else {
			result = what[0] == 'd' ? reference_draws(&r, @(argv[4])) : reference_kernels(&r, argc > 4 ? argv[4] : NULL);
		}
		printf("reference: %u files, %u times none\n", r.made, r.not_made);
		return result;
	}
}
