/* SPDX-License-Identifier: MIT-0 */
/*
 * What hakios.lga_gpu_work.c needs of hakios.lga_gpu_device.c: the kernel's memory for the GPU, and the GPU handed over to
 * programs.
 */
#ifndef _HAKIOS_LGA_GPU_DEVICE_H_
#define _HAKIOS_LGA_GPU_DEVICE_H_

#include "hakios.pvr_pages.h"

struct lga_gpu_work;
struct pvr_client_memory;

extern const struct pvr_pages_io hakios_lga_gpu_pages;
/* room for a client's memory, PVR_CLIENT_MEMORIES zeros, never given back. NULL: none */
struct pvr_client_memory *hakios_lga_gpu_handles(void);

/* behind lga_gpu_work_queues(): programs may come, and this thread is the GPU's from now on. Does not return */
void hakios_lga_gpu_device(struct lga_gpu_work *work) __attribute__((noreturn));

#endif /* _HAKIOS_LGA_GPU_DEVICE_H_ */
