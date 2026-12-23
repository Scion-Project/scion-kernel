/* SPDX-License-Identifier: MIT-0 */
/*
 * Every write this kernel may make to the MAX77779's USB-C port controller, in one list: a register and the values it
 * may be given. The bus asks here before a byte goes out (hakios_lga_spmi_typec_write()), and so does the chip's part
 * before it asks the bus, so that a mistake has to be made in this list to reach the chip. tools/lga-usbc-test.sh tries
 * every register with every value against it.
 *
 *   USBSW_CTRL          0x09                D+ and D- joined to the connector. Never apart: that would end a log on its way
 *   ROLE_CONTROL        0x0a                a sink on both lines: it takes power and cannot give any
 *   ALERT               any of bits 0, 1    the two alerts this kernel listens to, seen
 *   ALERT_MASK          0x0003 or 0         those two let through, or none
 *   POWER_STATUS_MASK   0x04                of the power's changes, VBUS coming and going
 *
 * What that leaves out, and why: POWER_CONTROL (VCONN: power into a cable), COMMAND and EXTBST_CTRL (VBUS out of the
 * phone, the port taken off the charger), the USB-PD transmit registers and RECEIVE_DETECT (asking for another voltage),
 * the CC and ADC controls (the wet-connector measurement), BC_CTRL (the charger detection), and SBUSW_CTRL (the pins the
 * secure chip's debug accessory uses).
 */
#ifndef _HAKIOS_MAX77779_TCPC_GATE_H_
#define _HAKIOS_MAX77779_TCPC_GATE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.max77779_tcpc_regs.h"
#include "hakios.tcpci_regs.h"

#define MAX77779_TCPC_ALERTS    (TCPCI_ALERT_CC | TCPCI_ALERT_POWER)

/* NULL when these n bytes may be written from reg on, else why not */
static inline const char *
max77779_tcpc_gate(uint16_t reg, const uint8_t *b, size_t n)
{
	bool ok = false;

	if (n == 1) {
		ok = (reg == MAX77779_USBSW_CTRL && b[0] == MAX77779_USBSW_JOINED) ||
		    (reg == TCPCI_ROLE_CONTROL && b[0] == TCPCI_ROLE_SINK) ||
		    (reg == TCPCI_POWER_STATUS_MASK && b[0] == TCPCI_PS_VBUS);
	} else if (n == 2) {
		uint32_t v = (uint32_t)b[0] | (uint32_t)b[1] << 8;
		ok = (reg == TCPCI_ALERT && v != 0 && (v & ~MAX77779_TCPC_ALERTS) == 0) ||
		    (reg == TCPCI_ALERT_MASK && (v == 0 || v == MAX77779_TCPC_ALERTS));
	}
	return ok ? NULL : "not one of the writes this kernel makes to the USB-C port controller";
}

#endif /* _HAKIOS_MAX77779_TCPC_GATE_H_ */
