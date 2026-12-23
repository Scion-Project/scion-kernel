// SPDX-License-Identifier: MIT-0
/*
 * The few functions of the kernel that the Pixel 10's modem driver uses, as tools/modem/s5400/phone.c has them:
 * tools/modem/s5400-test.sh puts this file in the place of every kernel header the driver names. A thread runs at once; time
 * goes by only while somebody waits.
 */
#ifndef S5400_KERNEL_H
#define S5400_KERNEL_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zlib.h>

#ifndef __unused
#define __unused __attribute__((unused))
#endif
#define __startup_func
#define STARTUP(a, b, f) void test_starts(void); void test_starts(void) { f(); }

int say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
bool PE_parse_boot_argn(const char *name, void *value, int size);
bool PE_parse_boot_arg_str(const char *name, char *value, int size);

typedef int wait_result_t, kern_return_t;
typedef struct thread *thread_t;
typedef void *thread_call_t, *thread_call_param_t;
typedef uintptr_t vm_offset_t;
typedef size_t vm_size_t;
typedef uint32_t ppnum_t, clock_nsec_t;
typedef int boolean_t;
typedef uint64_t clock_sec_t;
typedef void *ifnet_t;
#define KERN_SUCCESS    0
#define NSEC_PER_MSEC   1000000ull
#define NSEC_PER_SEC    1000000000ull
#define PAGE_SIZE       16384ull
#define PAGE_MASK       (PAGE_SIZE - 1)
#define PAGE_SHIFT      14
#define Z_WAITOK        0
#define Z_ZERO          1
#define snprintf(to, cap, ...) ((void)(snprintf)(to, cap, __VA_ARGS__))
#define __builtin_arm_dsb(x) __sync_synchronize()

void *kalloc_data(vm_size_t size, int flags);
void kfree_data(void *at, vm_size_t size);

static inline void nothing(__unused thread_t t) {}
#define current_thread() NULL
#define thread_terminate nothing
#define thread_deallocate nothing
#define thread_set_thread_name(t, name) nothing(t)

static inline kern_return_t
kernel_thread_start(void (*run)(void *, wait_result_t), void *arg, thread_t *thread)
{
	*thread = NULL;
	run(arg, 0);
	return KERN_SUCCESS;
}

thread_call_t thread_call_allocate(void (*f)(thread_call_param_t, thread_call_param_t), void *arg);
void thread_call_enter_delayed(thread_call_t call, uint64_t deadline);
void clock_interval_to_deadline(uint32_t n, uint64_t unit, uint64_t *deadline);
void clock_get_system_nanotime(clock_sec_t *s, clock_nsec_t *ns);
void delay_for_interval(uint32_t n, uint64_t unit);
vm_offset_t ml_io_map(uint64_t pa, uint64_t size);
uint32_t ml_io_read32(uintptr_t va);
void ml_io_write32(uintptr_t va, uint32_t v);
uint64_t kvtophys(vm_offset_t va);
boolean_t pmap_valid_page(ppnum_t page);
vm_offset_t hakios_physmap_wc(uint64_t pa, uint64_t bytes);
bool lga_board_is_phone(void);

#endif /* S5400_KERNEL_H */
