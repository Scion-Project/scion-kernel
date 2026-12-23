/* SPDX-License-Identifier: MIT-0 */
/*
 * The few functions of the kernel that the Pixel 10's USB-C driver and its SPMI bus use, as tools/lga_usbc_test.c and
 * tools/lga_usbc_gate_test.c have them: tools/lga-usbc-test.sh puts this file in the place of every kernel header those
 * files name.
 */
#ifndef LGA_USBC_KERNEL_H
#define LGA_USBC_KERNEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef __unused
#define __unused __attribute__((unused))
#endif
#define __startup_func
#define STARTUP(a, b, f) void test_starts(void); void test_starts(void) { f(); }

int say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
bool PE_parse_boot_argn(const char *name, void *value, int size);

typedef int wait_result_t, kern_return_t;
typedef struct thread *thread_t;
typedef const void *event_t;
typedef uintptr_t vm_offset_t;
#define KERN_SUCCESS            0
#define KERN_FAILURE            5
#define NSEC_PER_MSEC           1000000ull
#define THREAD_UNINT            0
#define THREAD_CONTINUE_NULL    NULL

/* one mutex at a time, taken and given back by the same thread: the test counts a sleep with it held */
typedef struct { int held; } lck_mtx_t;
#define LCK_GRP_DECLARE(g, name) int g __unused
#define LCK_MTX_DECLARE(m, g) lck_mtx_t m
void lck_mtx_lock(lck_mtx_t *m);
void lck_mtx_unlock(lck_mtx_t *m);

#define os_atomic_load(p, m) (*(p))
#define os_atomic_store(p, v, m) ((void)(*(p) = (v)))
#define os_atomic_xchg(p, v, m) ({ __typeof__(*(p)) old_ = *(p); *(p) = (v); old_; })

kern_return_t kernel_thread_start(void (*run)(void *, wait_result_t), void *arg, thread_t *thread);
void thread_set_thread_name(thread_t t, const char *name);
void thread_deallocate(thread_t t);
thread_t current_thread(void);
void thread_terminate(thread_t t);
void assert_wait_timeout(event_t e, int how, uint32_t n, uint64_t unit);
void thread_wakeup(event_t e);
void thread_block(void *continuation);
void IOSleep(unsigned ms);
void delay(int us);
uint64_t mach_absolute_time(void);
void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns);
vm_offset_t ml_io_map(vm_offset_t pa, vm_offset_t size);

#endif /* LGA_USBC_KERNEL_H */
