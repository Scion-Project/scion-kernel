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
/* The function `name` of shader file `name`.bc; the library it is in is the caller's to end */
struct mm_air_function *test_function(const char *name, struct mm_air_library **library);

void test_memory(void);
void test_images(void);
void test_states(void);
/* cache: an empty directory for compiled shaders */
void test_pipelines(const char *cache);
void test_pictures_drawn(void);
void test_passes_in_order(void);

#endif /* DRIVER_TEST_H */
