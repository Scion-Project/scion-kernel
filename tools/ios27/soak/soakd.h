/* SPDX-License-Identifier: MIT-0 */
#pragma once
/* a line to the console */
void say(const char *format, ...) __attribute__((format(printf, 1, 2)));
/* "SOAK M" lines of one process (regions.c) */
void regions(int pid, unsigned page_kb);
/* libproc's, which the iPhoneOS SDK does not declare */
int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int buffersize);
