/* SPDX-License-Identifier: MIT */
/*
 * The Metal objects: the bridge's nmb_* ABI (tools/ios27/metal2/bridge/NativeMetalObjects.h) as mmd_*, over the GPU's
 * own half. Every mmd_* has its nmb_*'s type exactly (gen/mmd_abi.h is generated from the header and declares them), so
 * the frontend's per-process switch can take either table. What is not here is generated too (gen/stubs.c) and refuses
 * with MM_DRIVER ": not supported: <name>"; a refusal is the frontend's cue to fall back to metal2vulkan for the process
 * (docs/ios27/NATIVE-METAL.md, §7).
 *
 * Plain C11: no type of a GPU's or of its compiler's is visible here. This header is what every file of it needs.
 */
#ifndef NM_OBJECTS_H
#define NM_OBJECTS_H

#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L /* clock_gettime */
#endif
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "mm_device.h"
#include "mm_gpu.h"
#include "mm_image.h"
#include "mm_log.h"
#include "mm_objects.h"
#include "mm_pass.h"
#include "mm_pipeline.h"
#include "mm_shader.h"
#include "mmd_abi.h"

#define MMD_REFUSE(...)                                                                                        \
   do {                                                                                                         \
      mm_set_call(__func__ + 4);                                                                                \
      mm_set_error(__VA_ARGS__);                                                                                \
   } while (0)

/* A refusal on behalf of a named call (for helpers the mmd_* entry points share) */
#define MO_REFUSE(call, ...)                                                                                   \
   do {                                                                                                         \
      mm_set_call(call);                                                                                        \
      mm_set_error(__VA_ARGS__);                                                                                \
   } while (0)

/* The call a refusal below this point belongs to (mm_set_refusal_hook), for errors raised in src/air.c and the
 * encoder; cleared when the call succeeds. */
#define MMD_CALL() mm_set_call(__func__ + 4)

static inline double
mo_now(void)
{
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

#endif /* NM_OBJECTS_H */
