/*
 * The registers of SmartDV's SPMI master (the block behind "smartdv,spmi" in a device tree; the Tensor G5 has one
 * for its power chips). Only what hakios.smartdv_spmi.h uses: one command at a time, polled, and of the bus's
 * commands only the two extended reads. The one that writes to a device is named in hakios.smartdv_spmi_write.h alone.
 *
 * Sources: the offsets, the fields and the two opcodes are facts read from Google's GPL-2.0 kernel module for the
 * block; none of its code is here. The prescaler's and the read latency's fields overlap as that module gives them
 * (bits 23:14 and 29:22): hakios.smartdv_spmi.h refuses a prescaler that would reach the latency's bits.
 */
#ifndef _HAKIOS_SMARTDV_SPMI_REGS_H_
#define _HAKIOS_SMARTDV_SPMI_REGS_H_

#define SDV_SPMI_CONTROL                0x00
#define   SDV_SPMI_MASTER_EN            (1u << 0)       /* set for the length of one command */
#define   SDV_SPMI_ARB_EN               (1u << 1)       /* the bus asked for before a command: other masters on it */
#define   SDV_SPMI_MASTER_ID(x)         (((x) & 0x3u) << 2)
#define   SDV_SPMI_VERSION(x)           (((x) & 0x3u) << 4)
#define   SDV_SPMI_ARB_RETRIES(x)       (((x) & 0xffu) << 6)
#define   SDV_SPMI_PRESCALER(x)         (((x) & 0xffu) << 14)
#define   SDV_SPMI_RD_LATENCY(x)        (((x) & 0xffu) << 22)
#define   SDV_SPMI_SSC_DELAY(x)         (((x) & 0x3u) << 30)
#define SDV_SPMI_IRQ_ENABLE             0x04
#define SDV_SPMI_IRQ_STATUS             0x08            /* written back to clear */
#define   SDV_SPMI_IRQ_DONE             (1u << 0)
#define   SDV_SPMI_IRQ_ABORT            (1u << 2)
#define   SDV_SPMI_IRQ_READ_PARITY      (1u << 3)
#define   SDV_SPMI_IRQ_NO_RESPONSE      (1u << 4)
#define   SDV_SPMI_IRQ_NACK             (1u << 5)
#define   SDV_SPMI_IRQ_BUS_TIMEOUT      (1u << 6)
#define   SDV_SPMI_IRQ_CMD_PARITY       (1u << 7)
#define   SDV_SPMI_IRQ_ADDR_PARITY      (1u << 8)
#define   SDV_SPMI_IRQ_WRITE_PARITY     (1u << 9)
#define   SDV_SPMI_IRQ_ERRORS           (SDV_SPMI_IRQ_ABORT | SDV_SPMI_IRQ_READ_PARITY | SDV_SPMI_IRQ_NO_RESPONSE | \
	                                 SDV_SPMI_IRQ_NACK | SDV_SPMI_IRQ_BUS_TIMEOUT | SDV_SPMI_IRQ_CMD_PARITY | \
	                                 SDV_SPMI_IRQ_ADDR_PARITY | SDV_SPMI_IRQ_WRITE_PARITY)
#define SDV_SPMI_REQ_COMMAND            0x10
#define   SDV_SPMI_CMD_NEW              (1u << 0)
#define   SDV_SPMI_CMD_PRIMARY_ARB      (1u << 1)
#define   SDV_SPMI_CMD_OPCODE(x)        (((x) & 0x1fu) << 2)
#define   SDV_SPMI_CMD_DEVICE(x)        (((x) & 0xfu) << 7)
#define   SDV_SPMI_CMD_COUNT(n)         ((((n) - 1u) & 0xfu) << 11)
#define   SDV_SPMI_CMD_ADDRESS(x)       (((x) & 0xffffu) << 15)
#define SDV_SPMI_REQ_DATA0              0x14            /* four words: a command's bytes, the first in bits 7:0 */
#define SDV_SPMI_REQ_DATA_WORDS         4
#define SDV_SPMI_REQ_RD_STATUS          0x24

/* the bus's commands as the block numbers them: the two that read */
#define SDV_SPMI_OP_EXT_READ            3u      /* an 8-bit address, 1 to 16 bytes */
#define SDV_SPMI_OP_EXT_READ_LONG       5u      /* a 16-bit address, 1 to 8 bytes */

#endif /* _HAKIOS_SMARTDV_SPMI_REGS_H_ */
