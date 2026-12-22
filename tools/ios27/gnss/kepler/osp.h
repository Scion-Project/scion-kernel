/*
 * SPDX-License-Identifier: MIT-0
 * osp: the few messages of the Pixel 10's GNSS chip this port uses. They are SiRF's One Socket Protocol (Samsung's GNSS
 * line comes from there), little-endian here. The chip works the position out itself; its navigation message (67,1) holds
 * it with its own estimate of the error. Nothing is filled in: a message that says it is no fix, or does not agree with
 * itself, gives none.
 *
 * Sources: the messages' numbers and the requests' layouts are facts read from the phone's own programs in Google's factory
 * image CP4A.261205.008.B3; the fields of 67,1 and 67,16 are described in gpsd's SiRF driver (BSD-2-Clause, NOTICE), and
 * the phone's program reads them at the same places. Not run against the chip.
 */
#ifndef KEPLER_OSP_H
#define KEPLER_OSP_H

#include "../gpsd_wire.h"
#include "betp.h"

enum { OSP_PROTOCOL = 2 };              /* the protocol word of everything here */
enum { OSP_NAV = 67, OSP_NAV_DATA = 1, OSP_NAV_SATS = 16 };
enum { OSP_AIDING = 101, OSP_QOS_REQ = 3, OSP_POS_REQ = 4 };
enum { OSP_REQUEST_MAX = 16 };

/* a session that gives positions every period_ms; 0: the session closed. The payload's length */
size_t osp_pos_req(uint8_t b[OSP_REQUEST_MAX], uint32_t period_ms);
/* no limit on error or time asked for, speed wanted; done: the last session has ended */
size_t osp_qos_req(uint8_t b[OSP_REQUEST_MAX], bool done);

enum osp_nav {
	OSP_FIX,
	OSP_NO_FIX,                     /* the chip says so: still searching */
	OSP_NOT_MEASURED,               /* dead reckoning, or a solution without the satellites for one: not given on */
	OSP_NONSENSE,                   /* too short, or it does not agree with itself */
};
/* a 67,1 as a fix for the location provider. Only OSP_FIX fills *f in; *used is always how many satellites it names */
enum osp_nav osp_nav_fix(const uint8_t *b, size_t n, uint64_t received_ns, struct gw_fix *f, unsigned *used);

/* a 67,16: how many satellites it lists and the best signal among them (dB-Hz). Where they are is not read */
struct osp_sats { unsigned listed; double best_cn0; bool first; };
bool osp_nav_sats(const uint8_t *b, size_t n, struct osp_sats *s);

#endif
