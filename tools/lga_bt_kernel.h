// SPDX-License-Identifier: MIT-0
/*
 * The few functions of the kernel that the Pixel 10's Bluetooth and the shared half use, as tools/lga_bt_test.c has them:
 * tools/lga-bt-test.sh puts this file in the place of every kernel header those files name. A thread runs at once, to its end.
 */
#ifndef LGA_BT_KERNEL_H
#define LGA_BT_KERNEL_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifndef __unused
#define __unused __attribute__((unused))
#endif
#define __startup_func
#define STARTUP(a, b, f) void test_starts(void); void test_starts(void) { f(); }

int say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
bool PE_parse_boot_argn(const char *name, void *value, int size);

typedef int32_t SInt32;
typedef int wait_result_t, kern_return_t;
typedef struct thread *thread_t;
typedef void *thread_call_t, *thread_call_param_t;
typedef uintptr_t vm_offset_t;
#define KERN_SUCCESS    0
#define NSEC_PER_MSEC   1000000ull
#define NSEC_PER_SEC    1000000000ull
#define snprintf(to, cap, ...) ((void)(snprintf)(to, cap, __VA_ARGS__))
#define strlcpy(to, from, cap) snprintf(to, cap, "%s", from)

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

static inline bool
OSCompareAndSwap(uint32_t was, uint32_t is, volatile SInt32 *at)
{
	if ((uint32_t)*at != was) {
		return false;
	}
	*at = (SInt32)is;
	return true;
}

thread_call_t thread_call_allocate(void (*f)(thread_call_param_t, thread_call_param_t), void *arg);
void thread_call_enter_delayed(thread_call_t call, uint64_t deadline);
void clock_interval_to_deadline(uint32_t n, uint64_t unit, uint64_t *deadline);
uint64_t mach_absolute_time(void);
void delay(int us);
void delay_for_interval(uint32_t n, uint64_t unit);
vm_offset_t ml_io_map(uint64_t pa, uint64_t size);
uint32_t ml_io_read32(uintptr_t va);
void ml_io_write32(uintptr_t va, uint32_t v);
bool lga_board_is_phone(void);
bool hakios_sta_present(void);

#endif /* LGA_BT_KERNEL_H */
