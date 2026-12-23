/* SPDX-License-Identifier: MIT-0 */
/*
 * The few functions of the kernel that the Pixel 10's sensor driver uses, as tools/lga_sensors_test.c has them: tools/lga-sensors-test.sh
 * puts this file in the place of every kernel header those files name. A thread runs at once, to its end.
 */
#ifndef LGA_SENSORS_KERNEL_H
#define LGA_SENSORS_KERNEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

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
#define KERN_SUCCESS    0
#define NSEC_PER_USEC   1000ull
#define NSEC_PER_MSEC   1000000ull

static inline void nothing(__unused thread_t t) {}
#define current_thread() NULL
#define thread_terminate nothing
#define thread_deallocate nothing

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
uint64_t mach_absolute_time(void);
static inline void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t; }
void delay_for_interval(uint32_t n, uint64_t unit);
/* sys/hakios.sensors.h of a tree whose HID services say how often iOS wants samples (-DHAKIOS_SENSOR_HID_RATES) */
void hakios_sensors_hid_rates(void (*wants)(uint32_t type, uint32_t period_ms));

#endif /* LGA_SENSORS_KERNEL_H */
