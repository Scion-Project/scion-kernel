/* SPDX-License-Identifier: MIT-0 */
/*
 * Cirrus Logic's CS35L43, a mono speaker amplifier with a boost converter and a DSP, on SPI: the registers
 * hakios.cs35l43.h uses. All are 32 bits wide, at byte addresses in steps of four.
 *
 * Sources: register addresses, fields, and the meaning of their values are facts read from Cirrus's GPL-2.0 driver for
 * the chip as Google ships it (private/google-modules/amplifiers, cs35l43); none of its code is here. There is no
 * public data sheet. The two IDs below are not from there: the driver prints the ID and compares it with nothing. They
 * are how Cirrus numbers the chip's relatives in Linux (0x35a40 the CS35L41, 0x35a450 the CS35L45), so both spellings
 * are taken, and which one it is, is a question for the phone.
 */
#ifndef _HAKIOS_CS35L43_REGS_H_
#define _HAKIOS_CS35L43_REGS_H_

#define CS35L43_DEVID           0x0000
#define   CS35L43_ID_SHORT      0x35a43u
#define   CS35L43_ID_LONG       0x35a430u
#define CS35L43_REVID           0x0004
#define CS35L43_GLOBAL_EN       0x2014          /* bit 0: the chip on; its clock is made from the port's */
#define CS35L43_BLOCK_EN        0x2018
#define   CS35L43_BLOCK_AMP     (1u << 0)
#define   CS35L43_BLOCK_BOOST   (3u << 4)       /* 0 off, 2 on */
#define   CS35L43_BLOCK_WATCH   0x3700u         /* 13 current, 12 voltage, 10 temperature, 9 boost, 8 battery: measured */
#define CS35L43_BLOCK_EN2       0x201c          /* the battery's and the boost's brown-out guards, class H and others */
#define CS35L43_REFCLK          0x2c04          /* the PLL's clock */
#define   CS35L43_REFCLK_BCLK   0u              /* 2:0 its source: the port's bit clock */
#define   CS35L43_REFCLK_SEL    7u
#define   CS35L43_REFCLK_ON     (1u << 4)
#define   CS35L43_REFCLK_HZ     (0x3fu << 5)    /* a code for its frequency */
#define   CS35L43_REFCLK_HZ_SHIFT 5
#define   CS35L43_REFCLK_OPEN   (1u << 11)      /* the loop open: while the two above change */
#define CS35L43_SAMPLE_RATE     0x2c0c
#define   CS35L43_RATE_MASK     0x1fu
#define   CS35L43_RATE_48K      3u
#define CS35L43_FS_MON          0x2d10          /* two windows, 11:0 and 23:12, that depend on the bit clock */
#define CS35L43_BOOST_PEAK      0x3808          /* 6:0 the inductor's peak current: 0x10 is 1600 mA, 50 mA a step */
#define   CS35L43_PEAK_MASK     0x7fu
#define   CS35L43_PEAK_1600MA   0x10u
#define CS35L43_PORT_EN         0x4800
#define   CS35L43_PORT_RX1      (1u << 16)
#define   CS35L43_PORT_RX       (7u << 16)
#define   CS35L43_PORT_TX       0xfu
#define CS35L43_PORT_FORMAT     0x4808
#define   CS35L43_PORT_WIDTHS   0xffff0000u     /* bits a slot: 31:24 in, 23:16 out */
#define   CS35L43_PORT_KIND     (7u << 8)       /* 0 DSP A, 2 I2S */
#define   CS35L43_PORT_CLOCKS   0x77u           /* inverted (6, 2), forced (5, 1), made by the chip (4, 0) */
#define CS35L43_PORT_RX_SLOTS   0x4820          /* 5:0 the first receive channel's slot */
#define   CS35L43_SLOT_MASK     0x3fu
#define CS35L43_PORT_RX_BITS    0x4840          /* 5:0 bits a sample */
#define   CS35L43_BITS_MASK     0x3fu
#define CS35L43_DAC_SOURCE      0x4c00
#define   CS35L43_SOURCE_MASK   0x3fu
#define   CS35L43_SOURCE_RX1    0x08u
#define CS35L43_AMP_CTRL        0x6000
#define   CS35L43_AMP_HPF       (1u << 15)      /* the high-pass filter in front of the converter: no DC to the speaker */
#define   CS35L43_AMP_INVERT    (1u << 14)
#define   CS35L43_AMP_VOL       (0x7ffu << 3)   /* two's complement, an eighth of a dB a step */
#define   CS35L43_AMP_VOL_SHIFT 3
#define   CS35L43_AMP_RAMP      7u
#define CS35L43_AMP_GAIN        0x6c04
#define   CS35L43_GAIN_ZC       (1u << 10)      /* the gain changes at a zero crossing */
#define   CS35L43_GAIN_MASK     (0x1fu << 5)    /* 1 dB a step, 0 to 20 */
#define   CS35L43_GAIN_SHIFT    5
#define CS35L43_ERRATUM         0x7404          /* Cirrus's one published correction: this value, after every reset */
#define   CS35L43_ERRATUM_VALUE 0x11330000u
#define CS35L43_DC_WATCH        0x7424          /* the watchdog that mutes when the samples are DC */
#define   CS35L43_DC_WATCH_ON   (1u << 0)
#define   CS35L43_DC_WATCH_LEVEL (0x3fu << 1)
#define   CS35L43_DC_WATCH_1    (1u << 1)

/* events, kept until a one is written to them */
#define CS35L43_EVENT1          0x10010
#define   CS35L43_EV_DC         (1u << 28)
#define   CS35L43_EV_AMP_SHORT  (1u << 27)
#define   CS35L43_EV_TOO_HOT    (1u << 26)
#define   CS35L43_EV_HOT        (1u << 24)
#define   CS35L43_EV_BOOST_SHORT (1u << 22)
#define   CS35L43_EV_BOOST_LOW  (1u << 21)
#define   CS35L43_EV_BOOST_HIGH (1u << 20)
#define   CS35L43_EV_DOWN       (1u << 16)      /* the power-down has finished */
#define   CS35L43_EV_FAULTS     (CS35L43_EV_DC | CS35L43_EV_AMP_SHORT | CS35L43_EV_TOO_HOT | CS35L43_EV_HOT | \
				 CS35L43_EV_BOOST_SHORT | CS35L43_EV_BOOST_LOW | CS35L43_EV_BOOST_HIGH)
#define CS35L43_EVENT2          0x10014
#define   CS35L43_EV_NO_CLOCK   (1u << 8)       /* the PLL's clock went away */
#define   CS35L43_EV_UNLOCKED   (1u << 3)
#define   CS35L43_EV_LOCKED     (1u << 0)       /* the PLL has the port's bit clock */
#define CS35L43_EVENT3          0x10018
#define   CS35L43_EV_OTP        (1u << 18)      /* the chip's own trim did not load */

#endif /* _HAKIOS_CS35L43_REGS_H_ */
