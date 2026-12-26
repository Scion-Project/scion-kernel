/* SPDX-License-Identifier: MIT-0 */
/*
 * What Apple's GPU makes of iOS's own shaders, written down for compare.c to be held against this project's driver. It runs on
 * a Mac with an Apple GPU, whose Metal takes iOS's libraries as they are. Of the libraries only their paths and names get
 * into the files. A line is printed for each: the file it made, or why there is none.
 */
#ifndef REFERENCE_H
#define REFERENCE_H

#import "reference_inputs.h"

#include "mm_journal.h"

struct reference {
	id<MTLDevice> device;
	id<MTLCommandQueue> queue;
	id<MTLLibrary> library;
	id<MTLLibrary> corners;                 /* where the vertex functions are. nil: in `library` */
	const char *path, *corners_path, *to;
	unsigned made, not_made;
};

/* -- a file on its way (reference_case.m). What is put into the encoder is put into it as well -- */

struct reference_case {
	FILE *f;
	char name[1024];
	uint32_t random, side;
	bool sampled, by_texel;                 /* it has a sampler; and that is to count texels, as many kernels think it does */
	NSMutableArray<void (^)(void)> *after;  /* what the GPU wrote gets behind the rest */
	NSString *why;
};

struct reference_encoder {
	id<MTLRenderCommandEncoder> render;
	id<MTLComputeCommandEncoder> compute;
	uint32_t stage;                         /* enum compare_stage */
};

void reference_no(struct reference *r, NSString *name, NSString *why);
bool reference_open(struct reference *r, struct reference_case *c, NSString *name);
void reference_close(struct reference *r, struct reference_case *c, bool keep);
void reference_put_function(struct reference_case *c, uint32_t stage, const char *name);
void reference_put_constant(struct reference_case *c, uint32_t stage, uint32_t i, const struct NmbConstant *from);

bool reference_bind_buffer(struct reference *r, struct reference_case *c, const struct reference_encoder *e, uint32_t index, NSData *data, bool writes);
/* every place of a stage once: of two that share one, what is used */
bool reference_bind_all(struct reference *r, struct reference_case *c, const struct reference_encoder *e, NSArray<id<MTLBinding>> *bindings);

/* -- a render pipeline (reference_draws.m) -- */

struct reference_tries {
	unsigned kept, tries;
	uint32_t side;                          /* pixels of the picture */
};

/* `n`: what its made up inputs come from. The names are the journal's (mm_journal_name) */
void reference_pipeline_cases(struct reference *r, NSString *name, unsigned n, struct mm_journal_render *j, const struct reference_tries *tries);

/* -- what there is to do -- */

int reference_draws(struct reference *r, NSString *journal);
int reference_fragments(struct reference *r, NSString *list, const char *text);
int reference_kernels(struct reference *r, const char *text);

#endif /* REFERENCE_H */
