/* SPDX-License-Identifier: MIT-0 */
/*
 * How a program asks the kernel for a PowerVR core: memory the GPU sees, pictures and compute jobs, and a word when they
 * are done. Both sides include this file. Plain C with no kernel headers (tools/pvr_user_test.c).
 *
 * A program opens the service PVR_USER_SERVICE and calls it with one of the numbers below and that number's structure,
 * in and out. Each connection has an address space of its own on the GPU: whatever address a job names, it can only
 * reach what the same connection has mapped. What a program could get wrong ends its job, and nobody else's.
 *
 * Nothing here has a bool, an enum or a pointer: what a program wrote is only numbers until the kernel looked at them.
 */
#ifndef _HAKIOS_PVR_USER_H_
#define _HAKIOS_PVR_USER_H_

#include <stdint.h>

#define PVR_USER_SERVICE        "HakiosPVR"
#define PVR_USER_VERSION        1u

enum pvr_user_call {
	PVR_USER_INFO = 1,              /* struct pvr_user_info */
	PVR_USER_MEMORY = 2,            /* struct pvr_user_memory: new memory, or the program's own pages */
	PVR_USER_SURFACE = 3,           /* struct pvr_user_surface: an IOSurface's memory */
	PVR_USER_FREE = 4,              /* struct pvr_user_handle. Memory a job still uses goes once that is through */
	PVR_USER_SYNC = 5,              /* struct pvr_user_sync */
	PVR_USER_SUBMIT = 6,            /* struct pvr_user_job */
	PVR_USER_WAIT = 7,              /* struct pvr_user_wait */
	PVR_USER_WRITTEN = 8,           /* struct pvr_user_written */
	PVR_USER_DRAWN = 9,             /* struct pvr_user_drawn */
	PVR_USER_CALLS
};

/* what the program has to know of the core and of the kernel's side. In: version */
struct pvr_user_info {
	uint32_t version;               /* PVR_USER_VERSION. Out: the kernel's; another one is refused */
	uint32_t page;                  /* bytes; memory comes in these */
	uint32_t core[4];               /* branch, version, configuration, revision: 71, 2, 2448, 1212 */
	uint32_t reserved[2];
	uint64_t memory_most;           /* bytes a connection can have */
};

/*
 * What memory is for, which says where its GPU address is. The core takes the addresses of everything but GENERAL as an
 * offset in 32 bits from where that kind starts (hakios.pvr_heap.h has the numbers).
 */
enum pvr_user_heap {
	PVR_USER_GENERAL,               /* buffers, images, states, and everything else a full address leads to */
	PVR_USER_PROGRAMS,              /* the small programs that start shaders (hakios.pvr_launch.h) */
	PVR_USER_SHADERS,
	PVR_USER_LISTS,                 /* of draws (hakios.pvr_vdm.h) */
	PVR_USER_RECORDS,               /* of fragment shaders (struct pvr_record); 16 MiB is all there is */
	PVR_USER_STATES,                /* of images and samplers: a handle is an offset in it, >> 4 */
	PVR_USER_HEAPS
};

#define PVR_USER_READ_ONLY      1u      /* for the GPU */
#define PVR_USER_CACHED         2u      /* the program's mapping is cached: PVR_USER_SYNC before and behind the GPU's use.
                                         * Without it writes go to memory, and reading is slow */
#define PVR_USER_OWN_PAGES      4u      /* `pages` are the program's own, whole pages; cached as they are */

/* new memory is zeros. It is mapped into the program with IOConnectMapMemory64(), its handle being the type */
struct pvr_user_memory {
	uint64_t size;                  /* rounded up to pages. Out: what it is */
	uint64_t pages;                 /* PVR_USER_OWN_PAGES: where, else 0 */
	uint32_t heap;                  /* enum pvr_user_heap; the program's own pages: GENERAL */
	uint32_t flags;
	uint32_t handle;                /* out */
	uint32_t reserved;
	uint64_t gpu;                   /* out: its address in jobs and shaders */
};

struct pvr_user_handle {
	uint32_t handle;
	uint32_t reserved;
};

/* an IOSurface's memory. Any there is, by its number: whoever may open the service sees them all, as with the display's */
struct pvr_user_surface {
	uint32_t surface;               /* its ID */
	uint32_t handle;                /* out, as all that follows */
	uint64_t size;
	uint64_t gpu;
	uint32_t offset, stride;        /* bytes: where the pixels start, and one row to the next */
	uint32_t width, height;
	uint32_t format;                /* four characters */
	uint32_t planes;
};

/* bytes of memory that is cached: what the program wrote sent to memory, and what the GPU wrote read from there again */
struct pvr_user_sync {
	uint32_t handle;
	uint32_t reserved;
	uint64_t offset, size;
};

/* -- jobs -- */

/*
 * Every job has a number: which queue it is in, and its place there. Jobs of one queue finish in order; two queues know
 * nothing of each other but what jobs wait for.
 */
enum pvr_user_queue { PVR_USER_PICTURES, PVR_USER_COMPUTE, PVR_USER_QUEUES };
#define PVR_USER_QUEUE_SHIFT    56u
#define PVR_USER_JOB(queue, n)  ((uint64_t)(queue) << PVR_USER_QUEUE_SHIFT | (uint64_t)(n))
#define PVR_USER_JOB_QUEUE(job) ((uint32_t)((job) >> PVR_USER_QUEUE_SHIFT))
#define PVR_USER_JOB_PLACE(job) ((job) & ((1ull << PVR_USER_QUEUE_SHIFT) - 1))

#define PVR_USER_WAITS          4u
#define PVR_USER_IMAGES         8u

/* what has to be through first. 0: nothing. A picture's vertices do not wait for the pictures before it unless told to */
struct pvr_user_waits {
	uint64_t job[PVR_USER_WAITS];
};

/* a shader the core starts for every tile: struct pvr_background's */
struct pvr_user_background {
	uint32_t launch, shared_code, shared_data, shared_data_words, shared_registers;
};

/* struct pvr_pass (hakios.pvr_pass.h) without what is the kernel's; pvr_user_pass_take() reads it */
#define PVR_USER_EVERYWHERE     1u
#define PVR_USER_DEPTH          2u      /* there is a depth image, */
#define PVR_USER_DEPTH_LOADS    4u
#define PVR_USER_DEPTH_STORES   8u
#define PVR_USER_STENCIL        0x10u   /* ... a stencil image */
#define PVR_USER_STENCIL_LOADS  0x20u
#define PVR_USER_STENCIL_STORES 0x40u
#define PVR_USER_PASS_ATOMICS   0x80u   /* a fragment shader changes memory with atomics (a vertex shader's do not count) */
#define PVR_USER_PASS_FLAGS     0xffu

/* struct pvr_stores */
struct pvr_user_stores {
	uint32_t program, images;
	uint32_t image[PVR_USER_IMAGES][6];
};

struct pvr_user_pass {
	uint32_t width, height;
	uint32_t samples_log2, pixel_words;
	uint64_t root;
	uint32_t vertex_shared;
	uint32_t flags;
	uint32_t vertex_scratch, fragment_scratch;
	struct pvr_user_stores end, spill;
	struct pvr_user_background background, again;
	uint32_t depth_kind, depth_clear, stencil_clear, depth_bytes;
	uint32_t depth_width, depth_height;     /* of the image's level; 0: the picture's */
	uint64_t depth, stencil;
};

/* a list for the unit that starts groups (hakios.pvr_cdm.h) */
struct pvr_user_grid {
	uint64_t list;
	uint32_t scratch;               /* pvr_scratch() of the largest shader in it, or 0 (hakios.pvr_scratch.h) */
	uint32_t flags;                 /* PVR_USER_GRID_ */
};
#define PVR_USER_GRID_ATOMICS   1u      /* a shader in it changes memory with atomics, groups' own memory too */
#define PVR_USER_GRID_WAITS     2u      /* ... has more than 128 instances a group, and they wait for each other */
#define PVR_USER_GRID_FLAGS     3u

struct pvr_user_job {
	uint32_t queue;                 /* enum pvr_user_queue: which of the two it is */
	uint32_t size;                  /* of this structure */
	struct pvr_user_waits vertices; /* a picture's first half; a compute job has only this one */
	struct pvr_user_waits pixels;   /* ... its second */
	union {
		struct pvr_user_pass pass;
		struct pvr_user_grid grid;
	};
	uint64_t number;                /* out */
};

enum pvr_user_state { PVR_USER_DONE, PVR_USER_NOT_YET, PVR_USER_FAILED };

struct pvr_user_wait {
	uint64_t job;
	uint64_t ns;                    /* at most; 0: only look */
	uint32_t state;                 /* out: enum pvr_user_state. A job that failed is over, and its picture is not whole */
	uint32_t reserved;
};

/* this job draws that surface, which is in the connection's memory (PVR_USER_SURFACE): the display does not show it before,
 * and PVR_USER_DRAWN says "not yet" */
struct pvr_user_written {
	uint64_t job;
	uint32_t surface;
	uint32_t reserved;
};

/*
 * Before a job that reads a surface another program draws: jobs of two connections know nothing of each other's
 * order. Those of the asking connection do not count: PVR_USER_SUBMIT is told what each of them comes
 * after.
 */
struct pvr_user_drawn {
	uint64_t ns;                    /* at most; 0: only look */
	uint32_t surface;
	uint32_t state;                 /* out: PVR_USER_DONE or PVR_USER_NOT_YET */
};

/*
 * A page the program can map and only read, so that it can see what is done without a call: the place of the last job of
 * each queue that is over, and how many jobs have failed so far. When that number is another than before, PVR_USER_WAIT
 * says which. `drawing`: how many surfaces jobs of other connections are drawing now; while there are none PVR_USER_DRAWN is
 * not needed. Whoever has a surface from another program heard of it after that program's PVR_USER_WRITTEN, and by then the
 * number counts it.
 */
#define PVR_USER_STATUS_TYPE    0x7fff0001u     /* IOConnectMapMemory64()'s type for it */
struct pvr_user_status {
	uint64_t over[PVR_USER_QUEUES];
	uint64_t failed;
	uint64_t drawing;
};

#endif /* _HAKIOS_PVR_USER_H_ */
