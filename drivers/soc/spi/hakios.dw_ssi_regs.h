/*
 * The registers of Synopsys's DesignWare synchronous serial interface (DW_apb_ssi) as an SPI master, in the variant
 * built for frames of up to 32 bits: the frame's size is then in bits 20:16 of CTRLR0. Only what hakios.dw_ssi.h
 * uses.
 *
 * Sources: the block's register map as its public documentation and every open driver for it give it. That the
 * Tensor G5's "google,spi" is this variant, with one native chip select and the devices' selects on pads, is a fact
 * read from Google's GPL-2.0 kernel module for it; none of its code is here.
 */
#ifndef _HAKIOS_DW_SSI_REGS_H_
#define _HAKIOS_DW_SSI_REGS_H_

#define DW_SSI_CTRLR0           0x00
#define   DW_SSI_FRF_MASK       (3u << 4)       /* 0: Motorola SPI */
#define   DW_SSI_SCPH           (1u << 6)
#define   DW_SSI_SCPOL          (1u << 7)
#define   DW_SSI_TMOD_MASK      (3u << 8)       /* 0: transmit and receive */
#define   DW_SSI_SRL            (1u << 11)      /* loopback */
#define   DW_SSI_DFS32(bits)    ((((bits) - 1u) & 0x1fu) << 16)
#define   DW_SSI_DFS32_MASK     (0x1fu << 16)
#define DW_SSI_SSIENR           0x08
#define DW_SSI_SER              0x10
#define DW_SSI_BAUDR            0x14
#define DW_SSI_TXFTLR           0x18
#define DW_SSI_RXFLR            0x24
#define DW_SSI_SR               0x28
#define   DW_SSI_SR_BUSY        (1u << 0)
#define DW_SSI_IMR              0x2c
#define DW_SSI_RISR             0x34
#define   DW_SSI_RISR_RXO       (1u << 3)       /* a received frame was lost: the receive FIFO was full */
#define DW_SSI_ICR              0x48            /* read: every interrupt cleared */
#define DW_SSI_VERSION          0x5c
#define DW_SSI_DR               0x60

#endif /* _HAKIOS_DW_SSI_REGS_H_ */
