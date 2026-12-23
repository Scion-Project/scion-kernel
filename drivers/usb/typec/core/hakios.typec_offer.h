/* SPDX-License-Identifier: MIT-0 */
/*
 * What is on a USB-C port, as the power source iOS reads wants it: a computer or a charger, and how much current it
 * offers. Two things say something about that: the pull-up on the CC line (hakios.typec_port.h) and the charger detection
 * on D+ and D- (USB Battery Charging 1.2), which most port controllers run by themselves. Plain C:
 * tools/typec-port-test.sh.
 *
 * It is what is offered, not what is taken: nothing here or in its callers sets a charger's limits.
 */
#ifndef _HAKIOS_TYPEC_OFFER_H_
#define _HAKIOS_TYPEC_OFFER_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.typec_port.h"

/* the charger detection's result. NOT_KNOWN: still running, never run, or its first step timed out (D+ and D- joined to
 * nothing it knows), when a port that looks like a computer's may be anything */
enum typec_bc12 { TYPEC_BC12_NOT_KNOWN, TYPEC_BC12_SDP, TYPEC_BC12_CDP, TYPEC_BC12_DCP };

/* Linux's POWER_SUPPLY_USB_TYPE_*, which struct hakios_battery_state's usb_type is made of */
#define TYPEC_USB_TYPE_UNKNOWN  0
#define TYPEC_USB_TYPE_SDP      1
#define TYPEC_USB_TYPE_DCP      2
#define TYPEC_USB_TYPE_CDP      3
#define TYPEC_USB_TYPE_C        5

struct typec_offer {
	int32_t usb_type;               /* TYPEC_USB_TYPE_* */
	int32_t ma, mv;                 /* mv: 0 when VBUS is not measured */
};

/* host: a computer has configured the USB link, which settles what the detection could not */
static inline struct typec_offer
typec_offer_of(const struct typec_plug *plug, enum typec_bc12 bc, bool host, uint32_t vbus_mv)
{
	struct typec_offer o = { TYPEC_USB_TYPE_UNKNOWN, (int32_t)typec_current_ma(plug->rp), (int32_t)vbus_mv };
	bool charging_port = bc == TYPEC_BC12_CDP || bc == TYPEC_BC12_DCP;

	if (charging_port && o.ma < 1500) {
		o.ma = 1500;                    /* BC 1.2's most for a charging port */
	}
	if (bc == TYPEC_BC12_CDP) {
		o.usb_type = TYPEC_USB_TYPE_CDP;
	} else if (host || bc == TYPEC_BC12_SDP) {
		o.usb_type = TYPEC_USB_TYPE_SDP;
	} else if (bc == TYPEC_BC12_DCP) {
		o.usb_type = TYPEC_USB_TYPE_DCP;
	} else if (plug->rp > TYPEC_CC_RP_DEFAULT) {
		o.usb_type = TYPEC_USB_TYPE_C;  /* a USB-C source, and no more is known of it */
	}
	return o;
}

/* what is on the phone's port now: false when nothing is, or nothing is known. The phone's own USB-C driver answers
 * (hakios.lga_usbc.c), or hakios.stubs.c */
bool hakios_typec_offer(struct typec_offer *offer);

#endif /* _HAKIOS_TYPEC_OFFER_H_ */
