/* SPDX-License-Identifier: MIT-0 */
/*
 * What the USB-C port controller in Maxim's MAX77779 has beyond the standard's registers (../tcpci/hakios.tcpci_regs.h).
 * Only the registers this kernel reads or writes; the ones it must never write are named too, because the gate's test
 * holds them shut by name (hakios.max77779_tcpc_gate.h).
 *
 * Sources: the numbers and the bits are facts read from Google's GPL-2.0 port controller driver for the MAX77759 and the
 * MAX77779; none of its code is here. Not read from a chip yet.
 */
#ifndef _HAKIOS_MAX77779_TCPC_REGS_H_
#define _HAKIOS_MAX77779_TCPC_REGS_H_

#define MAX77779_TCPC_PRODUCT           0x79u   /* the low byte of PRODUCT_ID */

#define MAX77779_CC_STATUS1             0x84
#define MAX77779_CC_STATUS2             0x85
#define MAX77779_BC_STATUS1             0x87    /* the charger detection (USB Battery Charging 1.2), run by the chip */
#define   MAX77779_BC_TYPE(v)           ((v) & 0x3u)    /* 0 nothing, 1 SDP, 2 CDP, 3 DCP */
#define   MAX77779_BC_NO_CONTACT        (1u << 2)       /* its first step, are the data pins joined, timed out */
#define   MAX77779_BC_RUNNING           (1u << 6)
#define MAX77779_BC_STATUS2             0x88

/* read together, 0x8b to 0x94 */
#define MAX77779_VCON_CTRL              0x8b
#define MAX77779_CC_CTRL1               0x8c
#define   MAX77779_CC_DRY_WATCH         (1u << 7)       /* the chip connects only once the connector is dry */
#define MAX77779_CC_CTRL2               0x8d
#define   MAX77779_CC_MEASURING(v)      ((v) & 0x7u)    /* a measuring current on the CC lines; 0 is normal work */
#define MAX77779_CC_CTRL3               0x8e
#define MAX77779_BC_CTRL1               0x8f
#define   MAX77779_BC_DETECT            (1u << 0)
#define MAX77779_BC_CTRL2               0x90
#define MAX77779_ADC_CTRL1              0x91
#define MAX77779_EXTBST_CTRL            0x92    /* bit 0 puts 5 V on the connector */
#define MAX77779_USBSW_CTRL             0x93    /* the switch between the connector's D+/D- and the SoC */
#define   MAX77779_USBSW_JOINED         0x09u
#define   MAX77779_USBSW_APART          0x00u
#define MAX77779_SBUSW_CTRL             0x94    /* the other two pins (SBU): the secure chip's debug wires come out there */
#define MAX77779_CTRL_FIRST             MAX77779_VCON_CTRL
#define MAX77779_CTRL_BYTES             10u

#endif /* _HAKIOS_MAX77779_TCPC_REGS_H_ */
