/* SPDX-License-Identifier: MIT-0 */
/*
 * XNU's own functions for a driver that looks after one core at a time. The iOS 27 tree's sys/hakios.xnu.h declares them for
 * drivers, the iOS 16.5 tree's does not yet (docs/CLEANUP-AUDIT-2026-12.md, step 12); when it does, this file can go, with
 * drivers/input/touch/hakios.poll_thread.h.
 */
#ifndef _HAKIOS_XNU_CORES_H_
#define _HAKIOS_XNU_CORES_H_

#include <stdbool.h>
#include <stdint.h>
#include <kern/thread.h>
#include <mach/mach_types.h>

bool ml_cpu_idle_time(int cpu_id, uint64_t *idle);
processor_t cpu_to_processor(int cpu);
processor_t thread_bind(processor_t processor);
wait_result_t thread_block(thread_continue_t continuation);

#endif /* _HAKIOS_XNU_CORES_H_ */
