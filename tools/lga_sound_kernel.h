// SPDX-License-Identifier: MIT-0
/*
 * The few functions of the kernel that the Pixel 10's sound driver uses, for tools/lga_sound_test.c: tools/lga-sound-test.sh puts
 * this file in the place of every kernel header its files name. What they do is in tools/lga_sound_model.h, on a made-up clock.
 */
#ifndef LGA_SOUND_KERNEL_H
#define LGA_SOUND_KERNEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#ifndef __unused
#define __unused __attribute__((unused))
#endif
#define __startup_func
void test_at_boot(void (*f)(void));
#define STARTUP(a, b, f) __attribute__((constructor)) static void at_boot_##f(void) { test_at_boot(f); }

typedef int wait_result_t, kern_return_t;
typedef void *thread_t, *thread_call_param_t;
#define KERN_SUCCESS            0
#define NSEC_PER_USEC           1000ull
#define NSEC_PER_MSEC           1000000ull

int say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
bool PE_parse_boot_argn(const char *name, void *value, int size);
bool lga_board_is_phone(void);

struct test_call { void (*f)(thread_call_param_t, thread_call_param_t); uint64_t deadline; };
typedef struct test_call *thread_call_t;
static inline thread_call_t
thread_call_allocate(void (*f)(thread_call_param_t, thread_call_param_t), __unused void *arg)
{
	static struct test_call calls[8];
	static unsigned n;

	calls[n].f = f;
	return &calls[n++];
}
void thread_call_enter_delayed(thread_call_t which, uint64_t deadline);
kern_return_t kernel_thread_start(void (*run)(void *, wait_result_t), void *arg, thread_t *thread);
static inline void test_nothing(__unused thread_t t) {}
#define current_thread()                NULL
#define thread_terminate                test_nothing
#define thread_deallocate               test_nothing
#define thread_set_thread_name(t, n)    test_nothing(t)

typedef const void *event_t;
#define THREAD_UNINT            0
#define THREAD_CONTINUE_NULL    0
void assert_wait_timeout(event_t event, int how, uint32_t n, uint64_t unit);
void thread_wakeup(event_t event);
void thread_block(int continuation);

uint64_t mach_absolute_time(void);
void delay_for_interval(uint32_t n, uint64_t unit);
static inline void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t; }
static inline void clock_interval_to_deadline(uint32_t n, uint64_t unit, uint64_t *d) { *d = mach_absolute_time() + n * unit; }

#define os_atomic_load(p, o)            __atomic_load_n(p, __ATOMIC_SEQ_CST)
#define os_atomic_store(p, v, o)        __atomic_store_n(p, v, __ATOMIC_SEQ_CST)

/* bsd/sys/hakios.audio.h's half for the guard, which is in the fork of XNU and not here */
struct hakios_guard_report {
	uint32_t limited_frames, peak_in, peak_out;
	uint64_t least_gain;
};
void hakios_guard_configure(bool hpf, uint32_t gain);
void hakios_guard_tone(uint32_t hpf_hz, uint32_t bass_db);
void hakios_guard_attenuation(uint32_t below);
void hakios_guard_monitor(uint32_t below);
void hakios_guard_process(int16_t *frames, uint32_t count);
void hakios_guard_take_report(struct hakios_guard_report *report);
int hakios_guard_decibels(uint64_t ratio);
bool hakios_audio_input_create(const char *source);
bool hakios_audio_input_wanted(void);
void hakios_audio_input_begin(void);
void hakios_audio_input_put(const int16_t *samples, uint32_t count);
void hakios_audio_input_have(uint32_t mics, uint32_t channels);
uint32_t hakios_audio_input_select(void);

#endif /* LGA_SOUND_KERNEL_H */
