/* SPDX-License-Identifier: MIT-0 */
/*
 * Between the service programs open (hakios.pvr.cpp) and the phone's own half of the GPU driver, which has the core, its
 * firmware, a lock and a thread (drivers/soc/lga/gpu/hakios.lga_gpu_device.c). Plain C types only: the C++ side includes
 * it as it is.
 *
 * Every function but hakios_pvr_drawn() and hakios_pvr_used() may sleep, and none may be called with a lock held that ->back() or ->keep()
 * takes. What answers with an int says 0 or an errno:
 *   EINVAL     refused, and would be again
 *   ENOMEM     no room, in memory or among the numbers there are
 *   ENODEV     no more work from this connection, or no GPU
 *   EINTR      the thread is to die
 *   ETIMEDOUT  nothing moved for longer than anything takes
 */
#ifndef _HAKIOS_PVR_DEVICE_H_
#define _HAKIOS_PVR_DEVICE_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_user.h"

#ifdef __cplusplus
extern "C" {
#endif

/* memory of the caller's, inside whatever it keeps of it */
struct hakios_pvr_memory {
	/* where the memory at `off` is, and in *len how far it goes on from there, all whole 16 KiB. The device's lock is held */
	uint64_t (*where)(struct hakios_pvr_memory *m, uint64_t off, uint64_t *len);
	/* nothing on the GPU can reach it any more. No lock is held; from the GPU's thread, or from hakios_pvr_add() */
	void (*back)(struct hakios_pvr_memory *m);
	uint32_t surface;                       /* the IOSurface it is, or 0 */
	struct hakios_pvr_memory *next;         /* the device's */
};

struct hakios_pvr_connection;

/* hakios.pvr.cpp: the service made known. Once, by the phone's half when the GPU works */
void hakios_pvr_publish(void);

/* -- the phone's half -- */

void hakios_pvr_info(struct pvr_user_info *info);
/* status: a page of the caller's until hakios_pvr_drop() */
int hakios_pvr_open(struct pvr_user_status *status, struct hakios_pvr_connection **c);
/* no more work, whoever waits goes home, and all memory comes back in time */
void hakios_pvr_close(struct hakios_pvr_connection *c);
/* behind the close: the caller does not know `c` any more */
void hakios_pvr_drop(struct hakios_pvr_connection *c);
/* m comes back through ->back() whatever the answer, and after 0 not before hakios_pvr_free() or the close */
int hakios_pvr_add(struct hakios_pvr_connection *c, uint32_t heap, uint64_t size, bool read_only, struct hakios_pvr_memory *m,
    uint32_t *handle, uint64_t *gpu);
int hakios_pvr_free(struct hakios_pvr_connection *c, uint32_t handle);
/* the memory of a handle, or NULL: `keep` is called with it while it is surely there, so that it stays when freed meanwhile */
struct hakios_pvr_memory *hakios_pvr_keep(struct hakios_pvr_connection *c, uint32_t handle, void (*keep)(struct hakios_pvr_memory *m));
/* job: the kernel's own copy */
int hakios_pvr_submit(struct hakios_pvr_connection *c, struct pvr_user_job *job);
int hakios_pvr_wait(struct hakios_pvr_connection *c, struct pvr_user_wait *wait);
int hakios_pvr_written(struct hakios_pvr_connection *c, const struct pvr_user_written *written);
/*
 * Is no job drawing the surface any more, or within `ns`. c: those of this connection do not count; NULL, the display's
 * question: all do. It waits for no more than those jobs
 */
bool hakios_pvr_drawn(const struct hakios_pvr_connection *c, uint32_t surface, uint64_t ns);
/*
 * Has any program had the GPU. From then on a surface in memory may be newer than what the CPU's caches have of it, and who reads
 * one by the CPU (a display service that copies frames) drops those lines first
 */
bool hakios_pvr_used(void);

#ifdef __cplusplus
}
#endif

#endif /* _HAKIOS_PVR_DEVICE_H_ */
