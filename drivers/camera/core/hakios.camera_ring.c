// SPDX-License-Identifier: MIT-0
/*
 * hakios.camera_ring.c: the ring of frames between a phone's camera hardware and /dev/hakios-camera, as the back end's
 * thread uses it. hakios.camera_core.h says who calls what.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <mach/mach_time.h>
#include <sys/systm.h>
#include "hakios.camera_core.h"

static LCK_GRP_DECLARE(cam_grp, "hakios-camera");
LCK_MTX_DECLARE(hakios_camera_lock, &cam_grp);
struct cam_ring hakios_camera_ring = { .newest_slot = -1 };

#define ring    hakios_camera_ring

bool
cam_ring_wanted(void)
{
	uint64_t idle;

	nanoseconds_to_absolutetime(CAM_IDLE_MS * NSEC_PER_MSEC, &idle);
	return !ring.failed && ring.open &&
	       mach_absolute_time() - __atomic_load_n(&ring.last_read, __ATOMIC_ACQUIRE) < idle;
}

void
cam_ring_wait(bool (*wake)(void))
{
	lck_mtx_lock(&hakios_camera_lock);
	while (!wake()) {
		struct timespec ts = { 0, 50 * NSEC_PER_MSEC };

		(void)msleep(&ring.last_read, &hakios_camera_lock, PZERO, "hakios-camera-idle", &ts);
	}
	lck_mtx_unlock(&hakios_camera_lock);
}

void
cam_ring_begin(void)
{
	lck_mtx_lock(&hakios_camera_lock);
	ring.running = true;
	lck_mtx_unlock(&hakios_camera_lock);
}

void
cam_ring_publish(int32_t slot, const struct cam_shot *shot)
{
	ring.shot[slot] = *shot;
	ring.newest = shot->sequence;
	ring.newest_slot = slot;
}

void
cam_ring_wake(void)
{
	wakeup(&ring.newest);
}

bool
cam_ring_manual(uint32_t *lines, uint32_t *again)
{
	if (!ring.manual_pending) {
		return false;
	}
	ring.manual_pending = false;
	*lines = ring.manual_lines;
	*again = ring.manual_again;
	return true;
}

bool
cam_ring_manual_over(void)
{
	if (!ring.manual || mach_absolute_time() <= ring.manual_until) {
		return false;
	}
	ring.manual = false;
	return true;
}

void
cam_ring_end(void)
{
	ring.running = false;
	ring.newest_slot = -1;          /* (the ring's frames are old by the next stream) */
	while (ring.readers != 0) {
		struct timespec ts = { 0, 10 * NSEC_PER_MSEC };

		(void)msleep(&ring.readers, &hakios_camera_lock, PZERO, "hakios-camera", &ts);
	}
}

void
cam_ring_fail(void)
{
	lck_mtx_lock(&hakios_camera_lock);
	ring.failed = true;
	lck_mtx_unlock(&hakios_camera_lock);
	wakeup(&ring.newest);
}
