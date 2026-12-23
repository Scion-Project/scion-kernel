// SPDX-License-Identifier: MIT-0
/*
 * The few functions of the kernel that the Pixel 10's touch driver uses, for tools/lga_touch_test.c: tools/lga-touch-test.sh puts
 * this file in the place of every kernel header its files name. The clock is made up, and the phone's other sides move while it
 * is waited (test_tick).
 */
#ifndef LGA_TOUCH_KERNEL_H
#define LGA_TOUCH_KERNEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef __unused
#define __unused __attribute__((unused))
#endif
#define __startup_func
extern void (*test_init)(void);
#define STARTUP(a, b, f) __attribute__((constructor)) static void at_boot_##f(void) { test_init = f; }

typedef int wait_result_t, kern_return_t, integer_t;
typedef void *thread_t, *thread_call_param_t;
typedef void (*thread_continue_t)(void *, wait_result_t);
typedef void (*test_call_t)(thread_call_param_t, thread_call_param_t);
typedef test_call_t *thread_call_t;
#define KERN_SUCCESS            0
#define NSEC_PER_USEC           1000ull
#define NSEC_PER_MSEC           1000000ull

int say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
bool PE_parse_boot_argn(const char *name, void *value, int size);

extern test_call_t test_call;
static inline thread_call_t thread_call_allocate(test_call_t f, __unused void *arg) { test_call = f; return &test_call; }
#define thread_call_enter_delayed(c, d) ((void)(d))
#define current_thread()                NULL
#define thread_deallocate(t)            ((void)(t))
void thread_terminate(void *t) __attribute__((noreturn));

extern uint64_t test_now;                       /* in ns */
void test_tick(uint64_t ns);
#define mach_absolute_time()            test_now
#define delay_for_interval(n, unit)     test_tick((n) * (unit))
static inline void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t; }
static inline void clock_interval_to_deadline(uint32_t n, uint64_t unit, uint64_t *d) { *d = test_now + n * unit; }

#define os_atomic_store(p, v, o)        __atomic_store_n(p, v, __ATOMIC_SEQ_CST)
#define os_atomic_xchg(p, v, o)         __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST)

#define SYSCTL_DECL(x)                  extern int test_no_sysctl
#define SYSCTL_UINT(...)                extern int test_no_sysctl

enum { HAKIOS_TOUCH_DOWN = 1, HAKIOS_TOUCH_MOVE, HAKIOS_TOUCH_UP };
void hakios_touch_post(uint32_t type, uint32_t finger, uint16_t x, uint16_t y);

#endif /* LGA_TOUCH_KERNEL_H */
