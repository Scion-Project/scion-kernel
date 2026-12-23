/*
 * SPDX-License-Identifier: MIT-0
 * betp: how the Pixel 10's GNSS chip and its host exchange messages once CHPP is up. The chip offers a CHPP service of
 * its own; after it has been opened, a datagram each way holds one or more messages, each named by a message and a
 * sub-message number and a protocol word. What is in them is osp.h's.
 *
 * Sources: facts read from the phone's own programs in Google's factory image CP4A.261205.008.B3 (the service's UUID, its
 * commands, both layouts); docs/pixel10-gnss.md. Not run against the chip.
 */
#ifndef KEPLER_BETP_H
#define KEPLER_BETP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { CHPP_APP_HEADER = 6, CHPP_DISCOVERY = 0x0f, CHPP_FIRST_SERVICE = 0x10 };         /* handles */
enum { CHPP_CLIENT_REQUEST, CHPP_SERVICE_RESPONSE, CHPP_CLIENT_NOTICE, CHPP_SERVICE_NOTICE };   /* types */
enum { CHPP_UNSUPPORTED = 5 };                                                          /* an error */
enum { BETP_OPEN = 0, BETP_CLOSE = 1, BETP_TO_CHIP = 2, BETP_FROM_CHIP = 3 };           /* the service's commands */

struct chpp_app { uint8_t handle, type, transaction, error; uint16_t command; };

/* the six bytes every CHPP datagram starts with. false: too short */
bool chpp_app_read(const uint8_t *b, size_t n, struct chpp_app *a);
size_t chpp_app_write(uint8_t *b, const struct chpp_app *a);            /* CHPP_APP_HEADER */
/* a discovery's answer (after its header): the handle of the chip's service, or 0 */
uint8_t betp_handle(const uint8_t *services, size_t n);

struct betp_msg { uint8_t mid, sid; uint16_t protocol; const uint8_t *b; size_t n; };

/* a datagram for the chip with one message in it, header included. Its length, 0 when it does not fit */
size_t betp_write(uint8_t *b, size_t cap, uint8_t handle, const struct betp_msg *m);
/* the messages of a datagram from the chip (after its header), each given to take(). -1, and none given, when the
 * datagram is not one whole chain of messages; else how many */
int betp_read(const uint8_t *b, size_t n, void (*take)(void *ctx, const struct betp_msg *m), void *ctx);

#endif
