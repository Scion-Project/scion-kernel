/* SPDX-License-Identifier: MIT-0 */
#pragma once
#include <stdint.h>
/* a line to the console */
void say(const char *format, ...) __attribute__((format(printf, 1, 2)));
/* "SOAK M" lines of one process (regions.c) */
void regions(int pid, unsigned page_kb);
/* "SOAK F" lines of one process, and what PROC_PIDLISTFDS fills (openfiles.c) */
struct open_file {
	int32_t fd;
	uint32_t type;
};
void open_files(int pid, const struct open_file *files, int count);
/* libproc's, which the iPhoneOS SDK does not declare */
int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int buffersize);
