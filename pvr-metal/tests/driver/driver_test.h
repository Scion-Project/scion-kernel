/* SPDX-License-Identifier: MIT-0 */
/* The parts of the Metal driver's test (pvr-metal/tests/pvr-driver-test.sh). */
#ifndef DRIVER_TEST_H
#define DRIVER_TEST_H

#include <stdbool.h>
#include <stdint.h>

#include "mm_shader.h"
#include "pvr_device.h"
#include "pvr_fake.h"

#include "hakios.pvr_heap.h"

/* counted; the first wrong ones are printed */
void test_check(bool right, const char *what, long at);
uint32_t test_random(void);

struct test_gpu {
	struct pvr_fake *fake;
	struct mm_device *device;
};
struct test_gpu test_open(void);
void test_close(struct test_gpu *t);
/* what is in shader file `name`.bc, until the next call */
const void *test_code(const char *name, size_t *size);
/* The function `name` of shader file `name`.bc; the library it is in is the caller's to end */
struct mm_air_function *test_function(const char *name, struct mm_air_library **library);

void test_memory(void);
void test_images(void);
void test_states(void);
/* cache: a directory for compiled shaders, empty for the first */
void test_pipelines(const char *cache);
void test_builtins(const char *cache);
void test_pictures_drawn(void);
void test_samples(void);
void test_passes_in_order(void);
void test_passes_in_parts(void);
void test_pictures_on_the_core(void);
void test_lines_on_the_core(void);
void test_rows_on_the_core(void);
void test_metal(void);
void test_argument_buffers(void);
void test_grids_of_threads(void);
void test_many_links(void);
void test_four_pictures(void);
void test_small_pictures(void);
void test_kernel_service(void);

#endif /* DRIVER_TEST_H */
