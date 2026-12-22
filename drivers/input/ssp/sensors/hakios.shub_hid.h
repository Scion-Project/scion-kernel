/*
 * The Galaxy S9's environment sensors as iOS's HID events: what the fork's SweetHIDSensors.cpp turns the sensor hub's
 * samples (sys/hakios.sensors.h, from drivers/input/ssp/) into, and when it sends them. The fork includes this file;
 * each sensor's rules are in its own header, which also says how the hub's bytes become the sample:
 *
 *   ambient light  hakios.ssp_light.h   0xFF00/0x04, type 12, lux
 *   proximity      hakios.ssp_prox.h    0xFF00/0x08, type 14, the Receiver bit of the detection mask
 *   compass        hakios.ssp_mag.h     0xFF00/0x0A, type 21, uT in 16.16
 *   barometer      hakios.ssp_baro.h    0x20/0x31, type 31, kPa in 16.16 (locationd's unit)
 *
 * One rule over all four: a reading the hub did not give, or gave out of the sensor's range, is NOT turned into an
 * event. Nothing is made up to fill a gap: no event before the first valid sample, none for an invalid one, and the
 * service's last event (what a client's copyEvent gets) is dropped when an invalid sample comes, so nobody reads a
 * stale value as if it were current.
 *
 * Plain C with no kernel in it and no floating point, so tools/shub_hid_test.c checks it on a computer against lines
 * the hub really logged (tools/shub-hid/recorded.txt). The iOS 27 tree takes these files into iokit/Kernel/arm/hid/
 * (profiles/ios-27.copy).
 *
 * SPDX-License-Identifier: MIT-0
 */
#ifndef HAKIOS_SHUB_HID_H
#define HAKIOS_SHUB_HID_H

#define SHUB_HID_PAGE_APPLE_VENDOR      0xFF00  /* light, proximity and compass */

#include "hakios.ssp_light.h"
#include "hakios.ssp_prox.h"
#include "hakios.ssp_mag.h"
#include "hakios.ssp_baro.h"

#endif /* HAKIOS_SHUB_HID_H */
