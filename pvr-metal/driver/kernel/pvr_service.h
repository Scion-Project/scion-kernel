/* SPDX-License-Identifier: MIT-0 */
/*
 * A connection to the kernel's service for the GPU (hakios.pvr_user.h), as bare as it is: calls, and memory mapped. On the
 * phone it is IOKit's (pvr_service.c); a test puts its own kernel here.
 */
#ifndef PVR_SERVICE_H
#define PVR_SERVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hakios.pvr_user.h"

struct pvr_service_ops {
	/* `arg` goes in and comes out; 0, or the kernel's word for why not */
	uint32_t (*call)(void *ctx, enum pvr_user_call call, void *arg, size_t bytes);
	/* a handle's memory, or PVR_USER_STATUS_TYPE; NULL: not mapped */
	void *(*map)(void *ctx, uint32_t type);
	void (*unmap)(void *ctx, uint32_t type, void *cpu);
	/* the kernel ends the jobs and has all memory back */
	void (*close)(void *ctx);
};

struct pvr_service {
	const struct pvr_service_ops *ops;
	void *ctx;
};

/* the phone's. False, with the error set: there is none */
bool pvr_service_open(struct pvr_service *service);

#endif /* PVR_SERVICE_H */
