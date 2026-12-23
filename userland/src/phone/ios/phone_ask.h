/* SPDX-License-Identifier: MIT-0 */
/*
 * phone_ask.h: what scion-phoned tells the user in words, and the question for the SIM's PIN, as windows over whatever is on the
 * screen. They wait for the user, so they have a thread of their own; a PIN goes from it to the daemon's thread through
 * phone_ask_pin(), after a byte into the pipe given at the start.
 */
#ifndef SCION_PHONE_ASK_H
#define SCION_PHONE_ASK_H

#include <stdbool.h>
#include "../phone_service.h"

bool phone_ask_start(int bell);
void phone_ask(enum phone_notice what, int tries);
/* the PIN that was typed, once; false: none */
bool phone_ask_pin(char out[16]);
void phone_ask_log(const char *line);           /* the daemon's log */

#endif /* SCION_PHONE_ASK_H */
