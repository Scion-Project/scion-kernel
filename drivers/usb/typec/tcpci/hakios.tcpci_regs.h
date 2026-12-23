/* SPDX-License-Identifier: MIT-0 */
/*
 * The registers every USB Type-C port controller with the standard interface has (USB-IF, "Universal Serial Bus Type-C
 * Port Controller Interface Specification", revision 2.0): the ones hakios.tcpci.h reads. Two bytes long means the low
 * byte first. The numbers are the specification's; a chip's own registers (0x80 and up) are in the chip's folder.
 */
#ifndef _HAKIOS_TCPCI_REGS_H_
#define _HAKIOS_TCPCI_REGS_H_

#define TCPCI_VENDOR_ID                 0x00    /* two bytes */
#define TCPCI_PRODUCT_ID                0x02    /* two bytes */
#define TCPCI_DEVICE_ID                 0x04    /* two bytes: the chip's revision */
#define TCPCI_ALERT                     0x10    /* two bytes; a bit written 1 is cleared */
#define   TCPCI_ALERT_CC                (1u << 0)
#define   TCPCI_ALERT_POWER             (1u << 1)
#define TCPCI_ALERT_MASK                0x12    /* two bytes; 1 lets a bit of ALERT pull the interrupt line */
#define TCPCI_POWER_STATUS_MASK         0x14    /* 1 lets a bit of POWER_STATUS set ALERT_POWER; 0xff after a reset */
#define   TCPCI_POWER_STATUS_MASK_RESET 0xffu
#define TCPCI_TCPC_CONTROL              0x19
#define   TCPCI_CONTROL_PLUG_CC2        (1u << 0)       /* the side the controller talks on */
#define TCPCI_ROLE_CONTROL              0x1a
#define   TCPCI_ROLE_CC1(v)             ((v) & 0x3u)
#define   TCPCI_ROLE_CC2(v)             (((v) >> 2) & 0x3u)
#define   TCPCI_ROLE_RD                 2u
#define   TCPCI_ROLE_OPEN               3u
#define   TCPCI_ROLE_DRP                (1u << 6)       /* the chip changes between giving and taking by itself */
#define   TCPCI_ROLE_SINK               0x0au           /* Rd on both lines, no changing: a sink, which cannot give */
#define TCPCI_FAULT_CONTROL             0x1b
#define TCPCI_POWER_CONTROL             0x1c
#define   TCPCI_POWER_VCONN             (1u << 0)
#define   TCPCI_POWER_NO_VBUS_MONITOR   (1u << 6)       /* VBUS_VOLTAGE is not kept up to date */
#define TCPCI_CC_STATUS                 0x1d
#define   TCPCI_CC1(v)                  ((v) & 0x3u)
#define   TCPCI_CC2(v)                  (((v) >> 2) & 0x3u)
#define   TCPCI_CC_AS_SINK              (1u << 4)       /* the chip shows Rd: the two states are a source's currents */
#define   TCPCI_CC_LOOKING              (1u << 5)       /* the chip changes roles until a partner shows: the two states mean nothing yet */
#define TCPCI_POWER_STATUS              0x1e
#define   TCPCI_PS_SINKING              (1u << 0)
#define   TCPCI_PS_VCONN                (1u << 1)
#define   TCPCI_PS_VBUS                 (1u << 2)
#define   TCPCI_PS_VBUS_KNOWN           (1u << 3)       /* the detection TCPCI_PS_VBUS comes from is on */
#define   TCPCI_PS_SOURCING             (1u << 4)
#define   TCPCI_PS_NOT_READY            (1u << 6)       /* the chip is still starting */
#define   TCPCI_PS_DEBUG                (1u << 7)       /* a debug accessory, found by the chip */
#define TCPCI_FAULT_STATUS              0x1f
#define TCPCI_EXTENDED_STATUS           0x20
#define TCPCI_ALERT_EXTENDED            0x21
#define TCPCI_COMMAND                   0x23
#define TCPCI_RECEIVE_DETECT            0x2f    /* which USB-PD messages the chip takes, and answers "received" to */
#define TCPCI_VBUS_VOLTAGE              0x70    /* two bytes: 9:0 the measurement, 11:10 its scale, 25 mV a count */

/* TCPC_CONTROL to ALERT_EXTENDED: one look at the port is one read of these nine bytes */
#define TCPCI_LOOK_FIRST                TCPCI_TCPC_CONTROL
#define TCPCI_LOOK_BYTES                9u

#endif /* _HAKIOS_TCPCI_REGS_H_ */
