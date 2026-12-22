/*
 * SPDX-License-Identifier: MIT-0
 * receiver.h: a GNSS receiver as scion-gnssd drives it. One thread owns it: receiver_step() is one turn of that thread's
 * loop, the same for every phone (on when locationd wants positions, off when it does not, again after a failure); what
 * differs from chip to chip is behind struct receiver.
 */
#ifndef RECEIVER_H
#define RECEIVER_H

#include <stdbool.h>

struct receiver_options {
	const char *esw_dir;            /* -f: the S9's engine software */
	double checkpoint_s;            /* -c: the S9's search restarted when nothing is tracked for so long */
	bool multi;                     /* -m: the S9 with more than GPS */
};

struct receiver {
	const char *node;               /* its device: there on a phone that has it */
	void (*options)(const struct receiver_options *o);
	const char *(*start)(void);     /* opened, brought up as far as it is not yet, searching. NULL, or the step that failed */
	void (*stop)(void);             /* the search ended; the device stays open */
	int (*poll)(double seconds);    /* what the chip says taken for so long; -1 when the device failed */
	void (*close)(void);            /* also when it was never opened */
	bool (*opened)(void);
	void (*searching)(double passed);       /* after each poll of a search; NULL: nothing to look after */
	void (*report)(const char *state);      /* a line of counts for the log */
	void (*tally)(unsigned *epochs, unsigned *fixes);
};

extern const struct receiver receiver_s9, receiver_kepler;

/* the loop's own memory between two turns */
struct receiver_loop { const struct receiver *r; double retry_s, since_report_s; };

/* one turn. false: the daemon is leaving, and the receiver is off and closed */
bool receiver_step(struct receiver_loop *l);

/* -T: no receiver. Made-up fixes at a point in the open sea, once a second; a loop of its own. Returns when leaving */
void receiver_made_up(void);

#endif
