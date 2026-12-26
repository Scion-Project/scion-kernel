/* SPDX-License-Identifier: MIT-0 */
/*
 * The number of the newest job hakios.mali.c has queued. Both halves of the driver count with it: hakios.mali.cpp reads it
 * under its own lock (gMaliLock), with which every client's job is numbered, to refuse a wait for a job that is not there yet.
 */
#ifndef HAKIOS_MALI_SEQ_H
#define HAKIOS_MALI_SEQ_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
extern uint64_t mali_queued_seq;
#ifdef __cplusplus
}
#endif

#endif /* HAKIOS_MALI_SEQ_H */
