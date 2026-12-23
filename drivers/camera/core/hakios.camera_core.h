/* SPDX-License-Identifier: MIT-0 */
/*
 * The part of a camera driver that is the same whichever phone takes the pictures: what iOS's capture stack reads
 * (/dev/hakios-camera, sys/hakios.camera.h) and the ring of frames behind it. A phone's own driver (its back end) knows
 * sensors, power, links and DMA, and nothing of the node:
 *
 *   the back end's thread         the core (hakios.camera_ring.c)       the reader (hakios.camera_node.c)
 *   cam_ring_wait()          <--  sleeps until a stream is wanted  <--  open(), read()
 *   powers up, streams
 *   cam_ring_begin()              readers may wait a second now
 *   cam_ring_publish()       -->  the slot is the newest frame     -->  a header and the frame, RAW10
 *   cam_ring_manual()        <--  the exposure the reader asked    <--  write(HAKIOS_CAMERA_EXPOSURE)
 *   cam_ring_end()                no slot is given; waits until no reader holds one
 *
 * One phone has one back end, which calls hakios_camera_node_make() once. The Galaxy S9's and S9+'s are in
 * drivers/camera/exynos/. hakios_camera_lock covers the ring and the back end's own answers to a command; it is taken by
 * the caller where a function says "locked".
 */
#ifndef HAKIOS_CAMERA_CORE_H
#define HAKIOS_CAMERA_CORE_H

#include <stdbool.h>
#include <stdint.h>
#include <kern/locks.h>
#include <mach/vm_types.h>
#include <sys/hakios.camera.h>
#include "hakios.camera_frame.h"

#define CAM_RING_SLOTS          4u
#define CAM_LINE_PIXELS         4096u           /* the widest line the node packs */
#define CAM_IDLE_MS             2000u           /* a stream goes down this long after the last read */
#define CAM_MANUAL_MS           2000u           /* a reader's exposure holds this long after it was last asked */

/* a frame's facts, as its slot was filled */
struct cam_shot {
	uint64_t sequence, time;        /* the frame's number, from 1 and never twice; mach_absolute_time() at its end */
	uint32_t lines;                 /* the exposure it was taken with */
	uint32_t again, dgain;          /* its analog gain, in the sensor's steps, and its digital gain (0x100 is 1x) */
	uint32_t sensor;                /* the camera that took it, where a back end switches cameras in one run */
};

struct cam_ring {
	struct cam_shot shot[CAM_RING_SLOTS];
	uint64_t        newest;         /* the newest frame's number (0: none yet) */
	int32_t         newest_slot;    /* -1: no frame may be given */
	uint64_t        given;          /* the newest frame read */
	bool            running;        /* a stream is up */
	bool            failed;         /* the last one failed: EIO until the next open */
	volatile bool   open;           /* the node is open */
	uint64_t        last_read;      /* the time of the last read's start or wake (a reader waiting is a reader) */
	uint32_t        readers;        /* reads that are copying a slot out */
	/* the reader's exposure */
	bool            manual, manual_pending;
	uint32_t        manual_lines, manual_again;
	uint64_t        manual_until;
	/* where a read()'s time goes, and the reads refused because the hardware came round to the slot */
	uint64_t        t_copy, t_pack, t_out, reads;
	uint32_t        lapped;
};

extern struct cam_ring hakios_camera_ring;
extern lck_mtx_t hakios_camera_lock;

/* where a slot's pixels are, as cam_backend.look() says */
struct cam_pixels {
	vm_offset_t     base;           /* the slot's first line */
	uint32_t        line_bytes;     /* from one line to the next: two bytes a pixel, the value in the low ten bits */
	uint32_t        turn;           /* CAM_TURN_*: what the reader gets */
	bool            cached;         /* a cached mapping of memory the DMA writes past the caches */
	uint64_t        mark;           /* given back to still_good() */
};

struct cam_backend {
	const char *const *programs;            /* who may open the node under hakios_dev_strict=1, ended by NULL */
	bool (*over)(void);                     /* no stream will come any more in this run */
	/*
	 * A slot about to be read, locked. The header has its fixed fields and those of the shot; the back end sets width,
	 * height, bayer (the sensor's own order: the core turns it), black, line_ns, gain_unity, gain_max, frame_lines,
	 * frame_lines_min, frame_lines_max, margin, sensor and focus, and *px. The geometry stays until cam_ring_end() has
	 * seen the readers off.
	 */
	void (*look)(int32_t slot, struct hakios_camera_frame *f, struct cam_pixels *px);
	bool (*still_good)(uint64_t mark);      /* the frame may still be given after the copy, locked; NULL: always */
	void (*sensor)(uint32_t which);         /* HAKIOS_CAMERA_SENSOR, locked */
	void (*focus)(const struct hakios_camera_command *c);   /* HAKIOS_CAMERA_FOCUS, locked */
};

/* hakios.camera_node.c: the node's major number, or -1 if it could not be made */
int hakios_camera_node_make(const struct cam_backend *backend);

/* hakios.camera_ring.c, for the back end's thread */
bool cam_ring_wanted(void);                     /* a reader has the node open, has read lately, and no stream has failed */
void cam_ring_wait(bool (*wake)(void));         /* until wake() says so: asked at a read, and every 50 ms */
void cam_ring_begin(void);                      /* the stream is up */
void cam_ring_publish(int32_t slot, const struct cam_shot *shot);       /* locked: cam_ring_wake() once it is not */
void cam_ring_wake(void);
bool cam_ring_manual(uint32_t *lines, uint32_t *again); /* locked: an exposure asked for and not yet set */
bool cam_ring_manual_over(void);                /* true once, when the reader that set the exposure has gone quiet */
void cam_ring_end(void);                        /* locked: the slots are nobody's when it returns */
void cam_ring_fail(void);                       /* readers get EIO until the next open */

#endif /* HAKIOS_CAMERA_CORE_H */
