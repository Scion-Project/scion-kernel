/* SPDX-License-Identifier: MIT-0 */
/*
 * A thread with a priority of its own, for a driver that polls. XNU has the function (osfmk/kern/thread.c) and declares
 * it for itself only. The iOS 27 tree's sys/hakios.xnu.h declares it for drivers, the iOS 16.5 tree's does not yet; when
 * it does, this file can go.
 */
#ifndef _HAKIOS_POLL_THREAD_H_
#define _HAKIOS_POLL_THREAD_H_

#include <kern/thread.h>
#include <mach/mach_types.h>

/* runs `continuation` in a new kernel thread; the caller has a reference on *new_thread to let go */
kern_return_t kernel_thread_start_priority(thread_continue_t continuation, void *parameter, integer_t priority,
    thread_t *new_thread);

#endif /* _HAKIOS_POLL_THREAD_H_ */
