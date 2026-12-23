/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.cell_dev.h: /dev/scion-modem, a modem's telephony conversation for one program of user space (scion-phoned:
 * docs/pixel10-cellular.md), for whichever modem's driver makes it (hakios.cell_dev.c). For root, one opener at a time.
 *   read    one whole message of the modem's, or the mark that says whether there is a modem (hakios.cell_talk.h); EMSGSIZE with
 *           nothing lost when it does not fit
 *   write   one whole question. EPERM: the driver does not let that one through. ENOTCONN: there is no modem now. EAGAIN: too much
 *           is waiting for it
 *   poll, select    readable: something waits; always writable
 * What goes through it is never logged.
 */
#ifndef HAKIOS_CELL_DEV_H
#define HAKIOS_CELL_DEV_H

#include <stdbool.h>
#include <stdint.h>

/* The node, once. may() is asked for every message a program writes, before the modem's driver sees it. False: not made */
bool hakios_cell_dev_make(const char *who, bool (*may)(const uint8_t *m, uint32_t n));
/* the rest is for the driver's thread; without a node nothing happens */
void hakios_cell_dev_here(bool here);                           /* the modem began to talk, again too; or it is gone */
void hakios_cell_dev_heard(const uint8_t *m, uint32_t n);       /* copied */
uint32_t hakios_cell_dev_next(uint8_t *out, uint32_t most);     /* the oldest question, taken; 0: none */

#endif /* HAKIOS_CELL_DEV_H */
