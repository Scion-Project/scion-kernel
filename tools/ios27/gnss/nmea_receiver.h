/*
 * SPDX-License-Identifier: MIT-0
 * nmea_receiver: the NMEA of a receiver that speaks it, sentence by sentence: counted for the log (gnss_report.h), and
 * each closed epoch with a fix (nmea_fix.h) given to the provider.
 */
#ifndef NMEA_RECEIVER_H
#define NMEA_RECEIVER_H

#include "gnss_report.h"
#include "nmea_fix.h"

struct nmea_receiver { struct gr_state rep; struct nf_state nf; };

void nr_reset(struct nmea_receiver *n);
void nr_sentence(struct nmea_receiver *n, const char *s);

#endif
