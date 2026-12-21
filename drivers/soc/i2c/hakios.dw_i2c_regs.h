/*
 * The registers of Synopsys's DesignWare I2C block (DW_apb_i2c) as a master. Only what hakios.dw_i2c.h uses.
 *
 * Sources: the block's register map as its public documentation and every open driver for it give it. That the
 * Tensor G5's "google,i2c" is this block with nothing of its own in the registers is a fact read from Google's
 * GPL-2.0 kernel module for it; none of its code is here.
 */
#ifndef _HAKIOS_DW_I2C_REGS_H_
#define _HAKIOS_DW_I2C_REGS_H_

#define DW_I2C_CON              0x00
#define   DW_I2C_CON_MASTER     (1u << 0)
#define   DW_I2C_CON_STANDARD   (1u << 1)       /* bits 2:1: 1 up to 100 kHz, 2 up to 400 kHz */
#define   DW_I2C_CON_FAST       (2u << 1)
#define   DW_I2C_CON_RESTART    (1u << 5)       /* a repeated start may be sent */
#define   DW_I2C_CON_NO_SLAVE   (1u << 6)
#define DW_I2C_TAR              0x04            /* the address messages go to; only written while disabled */
#define DW_I2C_DATA_CMD         0x10
#define   DW_I2C_CMD_READ       (1u << 8)
#define   DW_I2C_CMD_STOP       (1u << 9)       /* a stop after this byte */
#define   DW_I2C_CMD_RESTART    (1u << 10)      /* a repeated start before this byte */
#define DW_I2C_SS_SCL_HCNT      0x14
#define DW_I2C_SS_SCL_LCNT      0x18
#define DW_I2C_FS_SCL_HCNT      0x1c
#define DW_I2C_FS_SCL_LCNT      0x20
#define DW_I2C_INTR_MASK        0x30
#define DW_I2C_RAW_INTR_STAT    0x34
#define   DW_I2C_INTR_RX_OVER   (1u << 1)
#define   DW_I2C_INTR_TX_ABRT   (1u << 6)
#define   DW_I2C_INTR_STOP_DET  (1u << 9)
#define DW_I2C_CLR_INTR         0x40            /* read: every interrupt cleared, and the abort's source */
#define DW_I2C_ENABLE           0x6c
#define DW_I2C_STATUS           0x70
#define   DW_I2C_STATUS_MASTER  (1u << 5)       /* the master is in the middle of something */
#define DW_I2C_TXFLR            0x74
#define DW_I2C_RXFLR            0x78
#define DW_I2C_SDA_HOLD         0x7c            /* 15:0: how long data is held after the clock falls, in clocks */
#define DW_I2C_TX_ABRT_SOURCE   0x80
#define   DW_I2C_ABRT_NO_ADDR   (1u << 0)       /* nobody acknowledged the address */
#define   DW_I2C_ABRT_NO_DATA   (1u << 3)       /* the device did not acknowledge a byte */
#define   DW_I2C_ABRT_LOST      (1u << 12)      /* another master had the bus */
#define DW_I2C_ENABLE_STATUS    0x9c            /* bit 0: the block is really on */
#define DW_I2C_FS_SPKLEN        0xa0            /* the spike filter's length, in clocks; part of the clock's high time */
#define DW_I2C_COMP_PARAM_1     0xf4            /* 15:8 the receive FIFO's depth - 1, 23:16 the transmit FIFO's */
#define DW_I2C_COMP_TYPE        0xfc
#define   DW_I2C_COMP_TYPE_IS   0x44570140u     /* "DW" and the block's number */

#endif /* _HAKIOS_DW_I2C_REGS_H_ */
