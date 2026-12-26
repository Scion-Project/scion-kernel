/* SPDX-License-Identifier: MIT-0 */
/*
 * Every fragment function of a library, behind a vertex function that corners.py made for it: a library has the two halves of a
 * pipeline, but nothing says which belong together. The list is corners.py's too: a line has the fragment function, its vertex
 * function, the formats of what it draws to, "depth" where it gives one, and values for its row of switches (switches.py):
 * "INDEX=a,b,c,d".
 */
#import "reference.h"

#include <string.h>

#define FRAGMENT_WAYS   4u      /* with other constants each time, where it has any. The first two: all zeros, all ones */

/* the row for constant `index`, where the line has one */
static void
fragment_row(uint8_t to[16], NSUInteger index, NSArray<NSString *> *rows, unsigned way)
{
	NSArray<NSString *> *half = way < rows.count ? [rows[way] componentsSeparatedByString:@"="] : nil;
	NSArray<NSString *> *part = [half.lastObject componentsSeparatedByString:@","];

	for (unsigned i = 0; i < 4 && part.count == 4 && (NSUInteger)half[0].integerValue == index; i++) {
		memcpy(to + 4 * i, &(uint32_t){ (uint32_t)part[i].longLongValue }, 4);
	}
}

/* false: there are more than the journal has room for */
static bool
fragment_constants(struct mm_journal_function *f, id<MTLFunction> function, NSArray<NSString *> *rows, unsigned way, uint32_t random)
{
	const enum reference_constants what = rows.count != 0 ? REFERENCE_RANDOM : MIN(way, (unsigned)REFERENCE_RANDOM);

	f->count = 0;
	for (NSString *name in [function.functionConstantsDictionary.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
		MTLFunctionConstant *k = function.functionConstantsDictionary[name];

		if (f->count == MM_JOURNAL_CONSTANTS) {
			return false;
		}
		reference_constant(f->bytes[f->count], k.type, what, &random);
		fragment_row(f->bytes[f->count], k.index, rows, way);
		f->c[f->count] = (struct NmbConstant){ k.type, k.index, NULL, f->bytes[f->count], 16 };
		f->count++;
	}
	return true;
}

static void
fragment_line(struct reference *r, NSArray<NSString *> *line, unsigned n)
{
	static const struct reference_tries tries = { 1, 4, 32 };
	id<MTLFunction> function = [r->library newFunctionWithName:line[0]];
	NSPredicate *is_row = [NSPredicate predicateWithFormat:@"SELF CONTAINS '='"];
	NSArray<NSString *> *rows = [line filteredArrayUsingPredicate:is_row];
	const bool depth = [line containsObject:@"depth"];
	const NSUInteger formats = line.count - 2 - rows.count - depth;
	const unsigned ways = rows.count != 0 ? (unsigned)rows.count : function.functionConstantsDictionary.count != 0 ? FRAGMENT_WAYS : 1;
	static struct mm_journal_render j;

	for (unsigned way = 0; way < ways; way++) {
		NSString *name = [NSString stringWithFormat:@"%04u-%02u-%@", n, way, [line[0] stringByReplacingOccurrencesOfString:@"/" withString:@"_"]];

		memset(&j, 0, sizeof(j));
		snprintf(j.f.name, sizeof(j.f.name), "%s", line[0].UTF8String);
		snprintf(j.v.name, sizeof(j.v.name), "%s", line[1].UTF8String);
		if (!fragment_constants(&j.f, function, rows, way, 0x9e3779b9u * (64 * n + way + 1) | 1)) {
			reference_no(r, name, @"too many constants");
			return;
		}
		for (unsigned i = 0; i < formats && i < 8; i++) {
			j.d.colors[i].format = (uint64_t)line[i + 2].integerValue;
			j.d.colors[i].write_mask = 15;
			/* halves show more than bytes do, and bytes are what most of them draw to */
			if (i == 0 && (way & 1) != 0 && j.d.colors[i].format == MTLPixelFormatRGBA16Float) {
				j.d.colors[i].format = MTLPixelFormatBGRA8Unorm;
			}
		}
		j.d.depth_format = depth ? MTLPixelFormatDepth32Float : 0;
		reference_pipeline_cases(r, name.length < 200 ? name : [name substringToIndex:200], 4 * (64 * n + way), &j, &tries);
	}
}

int
reference_fragments(struct reference *r, NSString *list, const char *text)
{
	NSString *lines = [NSString stringWithContentsOfFile:list encoding:NSUTF8StringEncoding error:NULL];
	unsigned n = 0;

	if (lines == nil) {
		return 2;
	}
	for (NSString *line in [lines componentsSeparatedByString:@"\n"]) {
		NSArray<NSString *> *words = [line componentsSeparatedByString:@" "];

		n++;
		if (words.count > 2 && (text == NULL || strstr(line.UTF8String, text) != NULL)) {
			@autoreleasepool {
				fragment_line(r, words, n);
			}
		}
	}
	return 0;
}
