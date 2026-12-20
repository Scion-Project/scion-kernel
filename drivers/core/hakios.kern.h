/* SPDX-License-Identifier: MIT-0 */
/*
 * The iOS 16.5 fork's kernel symbols the Exynos power drivers use that have no header a driver may include there:
 * osfmk/arm64/pmap (the kernel's alias of RAM), osfmk/arm64/machine_routines.c (the halt, the stacks said at a stalled
 * shutdown) and osfmk/arm/cpu_common.c (the cores sleep_cores= takes off, a bit per cpu number, set by GenericARMPE.cpp).
 */
#ifndef HAKIOS_KERN_H
#define HAKIOS_KERN_H

#include <stdint.h>
#include <mach/mach_types.h>

vm_offset_t phystokv(uint64_t pa);
boolean_t pmap_valid_address(uint64_t addr);
void halt_all_cpus(boolean_t reboot) __attribute__((noreturn));
void hakios_thread_say_stack(thread_t thread, int (*say_as)(const char *, ...));
void hakios_threads_say_blocked(thread_t except, int (*say_as)(const char *, ...));
extern uint32_t hakios_cpu_exit_mask;

#endif
