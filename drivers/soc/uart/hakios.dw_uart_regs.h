/* SPDX-License-Identifier: MIT-0 */
/*
 * The registers of Synopsys's DesignWare serial port (DW_apb_uart, a 16550 with extras), each in a word of its own (the device
 * tree's reg-shift 2, reg-io-width 4). Only what hakios.dw_uart.h uses.
 *
 * Sources: the 16550's registers are public; the block's own (DLF, CPR) are in its public documentation and in every
 * open driver for it. That the Tensor G5's "goog,goog-dw-apb-uart" is this block is the phone's device tree.
 */
#ifndef _HAKIOS_DW_UART_REGS_H_
#define _HAKIOS_DW_UART_REGS_H_

#define DW_UART_DATA            0x00            /* read: what came; written: what goes. With LCR's DLAB, the divisor's low byte */
#define DW_UART_IER             0x04            /* the interrupts wanted. With DLAB, the divisor's high byte */
#define DW_UART_FCR             0x08            /* written only */
#define   DW_UART_FCR_ON        (1u << 0)
#define   DW_UART_FCR_CLEAR     (3u << 1)       /* both FIFOs emptied */
#define   DW_UART_FCR_RX_HALF   (2u << 6)       /* with automatic flow control: RTS goes up when the FIFO is half full */
#define DW_UART_LCR             0x0c            /* not taken while the port is busy: sending, or a byte unread */
#define   DW_UART_LCR_8N1       0x03u
#define   DW_UART_LCR_DLAB      (1u << 7)
#define DW_UART_MCR             0x10
#define   DW_UART_MCR_RTS       (1u << 1)       /* the other side may send */
#define   DW_UART_MCR_LOOP      (1u << 4)       /* its output fed to its own input, inside the block */
#define   DW_UART_MCR_AFCE      (1u << 5)       /* automatic RTS and CTS; reads 0 in a block built without it */
#define DW_UART_LSR             0x14
#define   DW_UART_LSR_DATA      (1u << 0)
#define   DW_UART_LSR_ERRORS    (0xfu << 1)     /* overrun, parity, framing, break; reading clears them */
#define   DW_UART_LSR_ROOM      (1u << 5)       /* the transmit FIFO is empty */
#define   DW_UART_LSR_IDLE      (1u << 6)       /* ... and the last bit has gone */
#define DW_UART_MSR             0x18
#define   DW_UART_MSR_CTS       (1u << 4)       /* the other side is ready */
#define DW_UART_SCRATCH         0x1c            /* does nothing; keeps a byte */
#define DW_UART_DLF             0xc0            /* the divisor's fraction, in as many bits as the block was built with */
#define DW_UART_CPR             0xf4            /* how the block was built; 0 if it was built without this register */
#define   DW_UART_CPR_FIFO(v)   (((v) >> 16 & 0xffu) * 16u)

#endif /* _HAKIOS_DW_UART_REGS_H_ */
