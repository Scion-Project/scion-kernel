/* SPDX-License-Identifier: MIT-0 */
/* Kernels in AIR, the form Apple's Metal compiler writes, all the way: mali-metal/shaders/<name>.ll says what each does. */
#include "pvr_nir_test.h"

#include "nir_air.h"

#define KERNEL_SIZE     40u             /* of a group */
#define KERNEL_GROUPS   5u
#define KERNEL_ADDS     1234u

static size_t
kernel_read(const char *file, void *to, size_t room)
{
	FILE *f = fopen(file, "rb");
	size_t n = f != NULL ? fread(to, 1, room, f) : 0;

	if (f != NULL) {
		fclose(f);
	}
	return n;
}

static struct run run;

/* mm_tg_cs: threadgroup memory of its own and of the dispatch's, a barrier */
static void
kernel_group(nir_builder *b)
{
	const uint32_t *out = (const uint32_t *)run.buffer[0], *info = (const uint32_t *)run.buffer[2];

	run.groups[0] = KERNEL_GROUPS;
	run.local[0] = KERNEL_SIZE;
	run.more_bytes = 128 * KERNEL_SIZE;
	((uint32_t *)run.buffer[1])[0] = KERNEL_ADDS;
	if (!test_run(b, &run)) {
		return;
	}
	for (unsigned i = 0; i < KERNEL_SIZE * KERNEL_GROUPS; i++) {
		uint32_t next = (i % KERNEL_SIZE + 1) % KERNEL_SIZE;

		test_check(out[2 * i] == next + KERNEL_ADDS, "kernel: its own array", out[2 * i], next + KERNEL_ADDS);
		test_check(out[2 * i + 1] == next + 2000, "kernel: the argument", out[2 * i + 1], next + 2000);
	}
	test_check(info[0] == KERNEL_GROUPS, "kernel: groups", info[0], KERNEL_GROUPS);
	test_check(info[1] == KERNEL_SIZE, "kernel: size", info[1], KERNEL_SIZE);
}

/* mm_scratch_cs: an array of its own */
static void
kernel_scratch(nir_builder *b)
{
	const uint32_t *out = (const uint32_t *)run.buffer[0];

	run.groups[0] = 2;
	run.local[0] = KERNEL_SIZE;
	((uint32_t *)run.buffer[1])[0] = KERNEL_ADDS;
	if (!test_run(b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 2 * KERNEL_SIZE; i++) {
		test_check(out[i] == (i & 15) * KERNEL_ADDS, "kernel: an array", out[i], (i & 15) * KERNEL_ADDS);
	}
}

void
test_kernel(const char *file)
{
	static const struct { const char *name; void (*test)(nir_builder *b); } kernels[] = {
		{ "mm_tg_cs", kernel_group }, { "mm_scratch_cs", kernel_scratch },
	};
	static uint8_t code[65536];
	const struct air_to_nir_options options = { .fold_through_scratch = true };
	struct air_shader_info about;
	const char *error = "cannot be read";
	void *all = ralloc_context(NULL);
	size_t size = kernel_read(file, code, sizeof(code));
	nir_builder b = { .shader = size != 0 ? air_to_nir(all, code, size, NULL, &options, &pvr_nir_options, &about, &error) : NULL };

	test_check(b.shader != NULL, file, 0, 1);
	if (b.shader == NULL) {
		fprintf(stderr, "%s: %s\n", file, error);
		ralloc_free(all);
		return;
	}
	memset(&run, 0, sizeof(run));
	run.groups[0] = run.groups[1] = run.groups[2] = run.local[1] = run.local[2] = 1;
	for (unsigned i = 0; i < ARRAY_SIZE(kernels); i++) {
		if (strstr(file, kernels[i].name) != NULL) {
			kernels[i].test(&b);
			ralloc_free(all);
			return;
		}
	}
	test_check(false, "a kernel nobody has a test for", 0, 1);
	ralloc_free(all);
}
