/* SPDX-License-Identifier: MIT-0 */
/*
 * The shader compiler (compiler/nir, ir, back) end to end: shaders are built in NIR, compiled, run on the simulated
 * core (compiler/sim) and what they stored is compared with what it should be. Needs Mesa: pvr-nir-test.sh.
 *   pvr_nir_test [how many random programs [kernel.bc ...]]
 * PVR_SHOW=<name of a shader>: what becomes of it. PVR_FIRST=1: nothing more behind the first thing that is wrong
 */
#include "pvr_nir_test.h"

#include "util/u_debug.h"

unsigned test_checks, test_wrong;

#define TEST_SEED 0x9e3779b97f4a7c15ull

static uint64_t state = TEST_SEED;

uint32_t
test_random(void)
{
	state ^= state << 13;
	state ^= state >> 7;
	state ^= state << 17;
	return (uint32_t)(state >> 16);
}

uint64_t
test_number(unsigned bits)
{
	static const uint64_t edges[] = { 0, 1, 2, 3, 7, 8, 15, 16, 31, 32, 63, 64, 127, 128, 255, 256, 0x7fff, 0x8000, 0xffff, 0x10000,
	    0x7fffffff, 0x80000000, 0xffffffff, 0x100000000, 0x7fffffffffffffff, 0x8000000000000000, 0xffffffffffffffff };
	uint64_t value = (uint64_t)test_random() << 32 | test_random();

	if (test_random() % 3 == 0) {
		value = edges[test_random() % ARRAY_SIZE(edges)];
	} else if (test_random() % 3 == 0) {
		value >>= test_random() % 64;
	}
	return bits == 64 ? value : value & ((1ull << bits) - 1);
}

void
test_check(bool good, const char *what, uint64_t got, uint64_t want)
{
	test_checks++;
	if (!good && test_wrong++ < 40) {
		fprintf(stderr, "%s: 0x%llx, not 0x%llx\n", what, (unsigned long long)got, (unsigned long long)want);
	}
	if (!good && getenv("PVR_FIRST") != NULL) {
		exit(1);
	}
}

nir_builder
test_shader(const char *name, unsigned x, unsigned y, unsigned z)
{
	nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_COMPUTE, &pvr_nir_options, "%s", name);

	b.fp_math_ctrl = nir_fp_no_fast_math;   /* the answers are compared to the last bit, so Mesa has to keep to the text */
	b.shader->info.workgroup_size[0] = x;
	b.shader->info.workgroup_size[1] = y;
	b.shader->info.workgroup_size[2] = z;
	return b;
}

void
test_words_done(struct run *run)
{
	struct pvr_program about = run->program;

	pvr_program_end(&run->program);
	about.words = NULL;
	about.shared = NULL;
	about.tables = NULL;
	run->program = about;
}

bool
test_run(nir_builder *b, struct run *run)
{
	bool good, show = getenv("PVR_SHOW") != NULL && strcmp(getenv("PVR_SHOW"), b->shader->info.name) == 0;

	for (unsigned i = 0; i < 3 && !b->shader->info.workgroup_size_variable; i++) {
		run->local[i] = b->shader->info.workgroup_size[i];
	}
	nir_validate_shader(b->shader, "as the test built it");
	if (show) {
		nir_print_shader(b->shader, stderr);
	}
	good = pvr_nir_compile(b->shader, &run->program);
	if (show) {
		nir_print_shader(b->shader, stderr);
		run_print(&run->program);
	}
	if (!good) {
		run->wrong = run->program.wrong;
	} else {
		good = run_program(run);
	}
	if (!good) {
		fprintf(stderr, "%s: %s\n", b->shader->info.name, run->wrong);
	}
	test_check(good, "it runs", good, true);
	test_words_done(run);
	ralloc_free(b->shader);
	return good;
}

nir_def *
test_load(nir_builder *b, unsigned words, unsigned bits, unsigned buffer, nir_def *offset)
{
	return nir_load_ssbo(b, words, bits, nir_imm_int(b, buffer), offset, .align_mul = bits / 8);
}

void
test_store(nir_builder *b, nir_def *value, unsigned buffer, nir_def *offset)
{
	nir_store_ssbo(b, value, nir_imm_int(b, buffer), offset, .align_mul = value->bit_size / 8);
}

int
main(int argc, char **argv)
{
	/* each with random numbers of its own: a new test in one does not change what the others see */
	static void (*const tests[])(void) = { test_operations, test_memory, test_simd, test_textures, test_images, test_vertex, test_fragment, test_colors, test_starts,
		test_samples, test_meetings,
		test_numbers, test_halves };

	glsl_type_singleton_init_or_ref();
	for (unsigned i = 0; i < ARRAY_SIZE(tests); i++) {
		state = TEST_SEED + i;
		tests[i]();
	}
	state = TEST_SEED + ARRAY_SIZE(tests);
	for (int i = 2; i < argc; i++) {
		test_kernel(argv[i]);
	}
	test_programs(argc > 1 ? (unsigned)atoi(argv[1]) : 1500);
	glsl_type_singleton_decref();
	printf("pvr-nir: %u checks, %u wrong\n", test_checks, test_wrong);
	return test_wrong != 0;
}
