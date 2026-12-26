// SPDX-License-Identifier: MIT-0
/*
 * The few functions of the kernel that the Pixel 10's temperature driver and the shared provider use, as
 * tools/lga_thermal_driver_test.c has them: tools/lga-thermal-test.sh puts this file in the place of every kernel header those
 * files name.
 */
#ifndef LGA_THERMAL_KERNEL_H
#define LGA_THERMAL_KERNEL_H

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
#undef __DECONST
#define __DECONST(t, v) ((t)(uintptr_t)(v))

int say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
bool PE_parse_boot_argn(const char *name, void *value, int size);

#define snprintf(to, cap, ...) test_print(to, cap, __VA_ARGS__)
void test_print(char *to, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));   /* a text cut short is a failure */
#define strlcpy test_copy
#define strlcat test_append
void test_copy(char *to, const char *from, size_t cap);
void test_append(char *to, const char *from, size_t cap);

typedef int wait_result_t, kern_return_t;
typedef void (*thread_continue_t)(void *, wait_result_t);
typedef struct thread *thread_t;
typedef void *thread_call_t, *thread_call_param_t;
#define KERN_SUCCESS    0
#define NSEC_PER_MSEC   1000000ull
kern_return_t kernel_thread_start(void (*run)(void *, wait_result_t), void *arg, thread_t *thread);
static inline void nothing(__unused thread_t t) {}
#define current_thread() NULL
#define thread_terminate nothing
#define thread_deallocate nothing
thread_call_t thread_call_allocate(void (*f)(thread_call_param_t, thread_call_param_t), void *arg);
void thread_call_enter_delayed(thread_call_t call, uint64_t deadline);
void clock_interval_to_deadline(uint32_t n, uint64_t unit, uint64_t *deadline);

typedef struct { unsigned cpu_id; uint32_t phys_id; } ml_topology_cpu_t;
typedef struct { unsigned num_cpus; ml_topology_cpu_t *cpus, *boot_cpu; } ml_topology_info_t;
const ml_topology_info_t *ml_get_topology_info(void);

/* <mach/processor.h>, <mach/processor_info.h>: a core's ticks; <kern/clock.h>'s time, a nanosecond a unit here */
typedef struct processor *processor_t;
typedef void *host_t;
typedef int *processor_info_t;
typedef unsigned mach_msg_type_number_t;
enum { CPU_STATE_USER, CPU_STATE_SYSTEM, CPU_STATE_IDLE, CPU_STATE_NICE, CPU_STATE_MAX };
enum { PROCESSOR_BASIC_INFO = 1, PROCESSOR_CPU_LOAD_INFO };
typedef struct { int cpu_type, cpu_subtype, running, slot_num, is_master; } processor_basic_info_data_t;
typedef struct { unsigned cpu_ticks[CPU_STATE_MAX]; } processor_cpu_load_info_data_t;
#define PROCESSOR_BASIC_INFO_COUNT      (sizeof(processor_basic_info_data_t) / sizeof(int))
#define PROCESSOR_CPU_LOAD_INFO_COUNT   (sizeof(processor_cpu_load_info_data_t) / sizeof(int))
processor_t cpu_to_processor(int cpu);
kern_return_t processor_info(processor_t p, int flavor, host_t *host, processor_info_t info, mach_msg_type_number_t *count);
void clock_get_uptime(uint64_t *now);
static inline void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t; }
void sched_perfcontrol_update_recommended_cores(uint32_t mask);
#define RB_HALT         0x08
#define kPEHaltCPU      0
#define kPERestartCPU   1
int reboot_kernel(int how, char *message);
extern int (*PE_halt_restart)(unsigned int type);

struct sysctl_req;
#define SYSCTL_DECL(x)  struct sysctl_req
#define SYSCTL_HANDLER_ARGS (void *oidp, void *arg1, int arg2, struct sysctl_req *req)
#define SYSCTL_PROC(parent, nbr, name, access, ptr, arg, handler, fmt, about) \
	int test_ask_##name(void); int test_ask_##name(void) { return handler(NULL, ptr, arg, NULL); } struct sysctl_req
int sysctl_handle_int(void *oidp, void *arg1, int arg2, struct sysctl_req *req);
int sysctl_handle_string(void *oidp, char *arg1, int arg2, struct sysctl_req *req);

#endif /* LGA_THERMAL_KERNEL_H */
