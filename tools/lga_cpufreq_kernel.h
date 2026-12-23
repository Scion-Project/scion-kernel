// SPDX-License-Identifier: MIT-0
/*
 * What the Pixel 10's CPU speed driver uses of the kernel besides what tools/lga_thermal_kernel.h has, as
 * tools/lga_cpufreq_driver_test.c has it: tools/lga-cpufreq-test.sh puts this file in the place of every kernel header the driver
 * names, of its two register accesses and of the one function that is this processor's own code.
 */
#ifndef LGA_CPUFREQ_KERNEL_H
#define LGA_CPUFREQ_KERNEL_H

#include "lga_thermal_kernel.h"

typedef uintptr_t vm_offset_t;
typedef int integer_t;
typedef void (*thread_continue_t)(void *, wait_result_t);
vm_offset_t ml_io_map(vm_offset_t pa, size_t size);
uint32_t test_rd(uint32_t off);
void test_wr(uint32_t off, uint32_t v);
uint32_t core_mhz(int cpu);
bool ml_cpu_idle_time(int cpu, uint64_t *idle);
uint64_t mach_absolute_time(void);
void IOSleep(unsigned ms);
kern_return_t kernel_thread_start_priority(void (*run)(void *, wait_result_t), void *arg, int priority, thread_t *thread);

/* <sys/hakios.battery_shown.h>, the ios-27 tree's */
struct hakios_battery_shown { unsigned percent, mv; int ma; unsigned charge_mah, full_mah; int temperature_centi, external, charging, full; };
int hakios_battery_latest(struct hakios_battery_shown *shown);

typedef int DTEntry;
enum { kSuccess = 1 };
int SecureDTLookupEntry(void *from, const char *path, DTEntry *node);
int SecureDTGetProperty(DTEntry node, const char *name, void const **value, unsigned *size);

#endif /* LGA_CPUFREQ_KERNEL_H */
