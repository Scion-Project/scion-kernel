/* SPDX-License-Identifier: MIT */
/*
 * What the driver says -- errors, refusals, lines for the log -- and the switches it reads from the environment.
 */
#ifndef MM_LOG_H
#define MM_LOG_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "mm_driver.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Diagnostics: 1 prints every submission, wait and job status on stderr (mmtest --verbose, MM_VERBOSE=1). */
extern int mm_verbose;
/* Where MM_VERBOSE's lines go: the file MM_LOG_FILE names (capped by MM_LOG_MAX_MB), else standard error. */
FILE *mm_verbose_out(void);
/* MM_LOG_FILE as it is now, opened: a back end's device does it */
void mm_log_open(void);
/* N10's experiment switches the command buffers read (src/encoder.c): MM_PASS_LIMIT, MM_HANG_REPORTS */
uint32_t mm_switch_pass_limit(void);
unsigned mm_switch_hang_reports(void);
/* After a pass's verbose lines: past MM_LOG_MAX_MB the file stops growing. */
void mm_verbose_check(void);
/* The tests: the switches read again from the environment (a device open reads them once a process). */
void mm_switches_reread(void);
const char *mm_last_error(void);
void mm_set_error(const char *fmt, ...);
/* Refusals: an error that starts MM_DRIVER ": not supported" also goes to the hook, with the ABI call that refused
 * (its name without the nmb_/mmd_ prefix, set by mm_set_call just before; NULL when the encoder refused below a call).
 * The frontend's dispatch (tools/ios27/metal/gen-native-dispatch.py) installs it; nothing else does. */
void mm_set_refusal_hook(void (*hook)(const char *call, const char *reason));
/* Lines the driver must say whether or not MM_VERBOSE is set (the report of a job the GPU did not finish, once a
 * process): to the hook, one line a call without its newline; standard error when none is installed. The frontend's
 * dispatch installs its console. */
void mm_set_log_hook(void (*hook)(const char *line));
void mm_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* An unsigned switch from the environment: `dflt` when unset, empty, not a number or over `max`. */
unsigned mm_env_uint(const char *name, unsigned dflt, unsigned max);
void mm_set_call(const char *call);
/* The refusal hook (mm_set_refusal_hook) for `call` with `reason` now, whatever the reason says: the watchdog's mark. */
void mm_refuse_now(const char *call, const char *reason);
/* MM_DEPTH=1 in the environment when the switches were last read (default off): depth and stencil attachments. The
 * tests turn it on with setenv and mm_switches_reread(). */
bool mm_switch_depth(void);
bool mm_switch_msaa(void); /* MM_MSAA=1: passes and pipelines of 4 samples, resolved at the store */
/* MM_VISIBLE=1: a library's visible functions ([[visible]], [[stitchable]]) are functions one can hold (type 5; no
 * pipeline is made of one), and a kernel may write and read textures of access::write and read_write -- what Core
 * Image's kernels are: a stitched kernel is one module whose entry calls the visible functions it was made of. */
bool mm_switch_visible(void);

#ifdef __cplusplus
}
#endif
#endif /* MM_LOG_H */
