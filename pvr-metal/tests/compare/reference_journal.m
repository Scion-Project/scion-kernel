/* SPDX-License-Identifier: MIT-0 */
/* The render pipelines of the front end's journal (native-metal/tools/mm_journal.h). */
#import "reference.h"

#include <stdlib.h>
#include <string.h>

#define JOURNAL_TRIES           8u      /* until a draw covers something */
#define JOURNAL_KEPT            2u      /* files of one pipeline */
#define JOURNAL_KEPT_GENERIC    48u     /* ... of one whose shader has every function in it, and a buffer that says which */

static uint64_t
journal_target_format(uint64_t format)
{
	/* 550 to 555: Core Animation's wide colours, which native-metal keeps as halves (native-metal/src/held) and a CPU cannot look into */
	return format >= 550 && format <= 555 ? MTLPixelFormatRGBA16Float : format;
}

static bool
journal_is_generic(const struct mm_journal_function *f)
{
	for (unsigned i = 0; i < f->count; i++) {
		if (f->c[i].name != NULL && strcmp(f->c[i].name, "fc_generic") == 0) {
			return *(const uint8_t *)f->c[i].bytes != 0;
		}
	}
	return false;
}

static void
journal_line(struct reference *r, struct mm_journal_render *j, unsigned n)
{
	/* a shader of thousands of instructions gets a small picture: a software core plays this */
	static const struct reference_tries usual = { JOURNAL_KEPT, JOURNAL_TRIES, 64 };
	static const struct reference_tries generic = { JOURNAL_KEPT_GENERIC, JOURNAL_KEPT_GENERIC * JOURNAL_TRIES / JOURNAL_KEPT, 32 };
	const char *dot = strrchr(j->label, '.');

	for (unsigned i = 0; i < 8; i++) {
		j->d.colors[i].format = journal_target_format(j->d.colors[i].format);
	}
	reference_pipeline_cases(r, [NSString stringWithFormat:@"%04u-%s", n, dot != NULL ? dot + 1 : j->label], n * JOURNAL_KEPT_GENERIC * JOURNAL_TRIES, j,
	    journal_is_generic(&j->f) ? &generic : &usual);
}

/* the lines tell of times too: a pipeline is told from another by all that is behind its name */
int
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
				journal_line(r, &j, n++);
			}
		}
		free(copy);
	}
	return 0;
}
