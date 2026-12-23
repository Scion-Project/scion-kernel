/* SPDX-License-Identifier: MIT-0 */
/* The phone's GPU: struct pvr_gpu over the kernel's service. */
#ifndef PVR_KERNEL_H
#define PVR_KERNEL_H

#include "pvr_gpu.h"
#include "pvr_service.h"

/* The connection is the GPU's from here on, and closed with it (mm_gpu_close()), or at once when the answer is NULL: another
 * version of the interface, another core than the compiler makes shaders for, or no memory. The error is set then */
struct mm_gpu *pvr_kernel_open(struct pvr_service service);

#endif /* PVR_KERNEL_H */
