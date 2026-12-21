/*
 * Trusty for this kernel's other drivers: a channel to one of its services, a message there, the answer back. The
 * link itself is hakios.trusty.c's; trusty=2 has to be on the command line for any of this to do anything.
 * Each returns NULL for done, or why not. Any thread may call; calls are taken one at a time.
 */
#ifndef _HAKIOS_TRUSTY_H_
#define _HAKIOS_TRUSTY_H_

#include <stdint.h>

struct trusty_chan;

/* A channel to a named port. A service that refuses or does not answer is not a stop: other ports still open. */
const char *hakios_trusty_open(const char *port, struct trusty_chan **chan);
const char *hakios_trusty_send(struct trusty_chan *chan, const void *data, uint32_t len);
/* The next message on the channel, waited for at most ms. */
const char *hakios_trusty_recv(struct trusty_chan *chan, void *out, uint32_t cap, uint32_t *len, uint32_t ms);

#endif
