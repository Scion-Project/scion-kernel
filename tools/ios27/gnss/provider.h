/*
 * SPDX-License-Identifier: MIT-0
 * provider.h: what a GNSS receiver gets from scion-gnssd, which stands between it and locationd (scion-gnssd.c has the
 * daemon's; receiver-test.sh its own). Every function may be called from the receiver's thread.
 */
#ifndef PROVIDER_H
#define PROVIDER_H

#include "gpsd_wire.h"

#include <stdbool.h>
#include <stdint.h>

enum provider_rx { RX_OFF, RX_STARTING, RX_SEARCHING, RX_FAILED };

bool provider_wants(void);                      /* locationd wants positions (or -a) */
bool provider_leaving(void);                    /* the daemon is to end once the receiver is not in its bring-up */
enum provider_rx provider_rx(void);
const char *provider_rx_name(void);
void provider_note_rx(enum provider_rx rx);     /* kept, nobody told */
void provider_set_rx(enum provider_rx rx);      /* kept, and locationd told: a status, and what it asked for is done */
void provider_fix(const struct gw_fix *f);      /* to locationd, if it wants fixes at the moment */
uint64_t provider_now_ns(void);                 /* mach continuous time */
void provider_sleep(unsigned ms);
void provider_say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   /* the log: never a position in it */

#endif
