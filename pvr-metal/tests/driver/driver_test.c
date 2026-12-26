/* SPDX-License-Identifier: MIT-0 */
/* The Metal driver for the Pixel 10's GPU, below native-metal's object layer, on a GPU of the process's own memory. */
#include "driver_test.h"

#include "mm_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_PRINTED    12u

static const char *test_shaders;
static unsigned long test_checks, test_wrong;

void
test_check(bool right, const char *what, long at)
{
	test_checks++;
	if (!right && test_wrong++ < TEST_PRINTED) {
		fprintf(stderr, "wrong: %s (%ld)%s%s\n", what, at, mm_last_error() != NULL ? "; last error: " : "", mm_last_error() != NULL ? mm_last_error() : "");
	}
}

uint32_t
test_random(void)
{
	static uint32_t x = 2463534242u;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return x;
}

struct test_gpu
test_open(void)
{
	struct test_gpu t = { .fake = pvr_fake_new() };

	t.device = mm_device_new(&t.fake->gpu.gpu);
	return t;
}

void
test_close(struct test_gpu *t)
{
	mm_device_destroy(t->device);
	for (unsigned heap = 0; heap < PVR_USER_HEAPS; heap++) {
		test_check(pvr_fake_live(t->fake, heap) == 0, "memory left when the device goes, heap", heap);
	}
	mm_gpu_close(&t->fake->gpu.gpu);
}

const void *
test_code(const char *name, size_t *size)
{
	static uint8_t code[65536];
	char path[512];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s.bc", test_shaders, name);
	if ((f = fopen(path, "rb")) == NULL) {
		fprintf(stderr, "no %s\n", path);
		exit(2);
	}
	*size = fread(code, 1, sizeof(code), f);
	fclose(f);
	return code;
}

struct mm_air_function *
test_function(const char *name, struct mm_air_library **library)
{
	struct mm_air_function *function;
	size_t size;
	const void *code = test_code(name, &size);

	*library = mm_air_library_new(code, size, true);
	function = *library != NULL ? mm_air_function_new(*library, name) : NULL;
	if (function == NULL) {
		fprintf(stderr, "%s: %s\n", name, mm_last_error());
		exit(2);
	}
	return function;
}

int
main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: %s SHADERS CACHE\n", argv[0]);
		return 2;
	}
	test_shaders = argv[1];
	test_kernel_service();
	test_memory();
	test_images();
	test_states();
	test_pipelines(argv[2]);
	test_pictures_drawn();
	test_samples();
	test_passes_in_order();
	test_passes_in_parts();
	test_pictures_on_the_core();
	test_lines_on_the_core();
	test_rows_on_the_core();
	test_builtins(argv[2]);
	test_metal();
	test_argument_buffers();
	test_grids_of_threads();
	test_many_links();
	test_four_pictures();
	test_small_pictures();
	printf("pvr-driver-test: %lu checks, %lu wrong\n", test_checks, test_wrong);
	return test_wrong != 0;
}
