/* SPDX-License-Identifier: MIT-0 */
/*
 * The registers of Cirrus Logic's CS40L27 (the CS40L26 family: a boosted class-D amplifier for a linear resonant
 * actuator with a DSP that has a program and 39 waves in ROM) that this kernel reads or writes. Registers are 32 bits,
 * at 32-bit addresses; over I2C both go high byte first: four bytes of address, then four of value.
 *
 * Source of every number: Google's kernel driver for the chip (kernel/google-modules/amplifiers, cs40l26/cs40l26.h,
 * cs40l26.c and cs40l26-tables.c, branch android-gs-caimito-6.1-android16, android.googlesource.com; GPL-2.0), read
 * for the facts; no code or comment is from it. Cirrus publishes no register list for the part.
 */
#ifndef HAKIOS_CS40L27_REGS_H
#define HAKIOS_CS40L27_REGS_H

#include <stdint.h>

#define CS40L27_ADDR            0x43u           /* its I2C address on the Pixel 10 */

#define CS40L27_DEVID           0x00000000u     /* bits 23:0 */
#define   CS40L27_DEVID_L27A    0x40A270u
#define CS40L27_REVID           0x00000004u     /* bits 7:0 */

#define CS40L27_REFCLK_INPUT    0x00002C04u
#define   CS40L27_PLL_OPEN      (1u << 11)      /* the PLL free-running; closed, a wave can lock the DSP up */

#define CS40L27_VBST_CTL_1      0x00003800u     /* the boost's ceiling: 2.5 V and 50 mV a step, bits 7:0 */
#define CS40L27_VBST_CTL_2      0x00003804u
#define   CS40L27_VBST_LIMIT    (1u << 2)       /* the ceiling in force */
#define CS40L27_BST_IPK         0x00003808u     /* the boost coil's peak current: 800 mA and 50 mA a step */
#define CS40L27_BST_DCM         0x0000381Cu
#define   CS40L27_BST_DCM_ON    (1u << 0)

#define CS40L27_DAC_MSM         0x00007404u
#define   CS40L27_OFF_IS_HIZ    (1u << 28)      /* the output floats while the amplifier is off */

#define CS40L27_EINT_1          0x00010010u     /* what happened, kept until a 1 is written to its bit */
#define   CS40L27_BST_OVP       (1u << 20)      /* the boost over its voltage */
#define   CS40L27_BST_UVP       (1u << 21)      /* ... under it */
#define   CS40L27_BST_SHORT     (1u << 22)      /* ... shorted */
#define   CS40L27_BST_IPK_FLAG  (1u << 23)      /* the coil's current at its limit: the limit at work, not a fault */
#define   CS40L27_TEMP_ERR      (1u << 26)      /* too hot */
#define   CS40L27_AMP_ERR       (1u << 27)      /* the output shorted */
#define   CS40L27_DC_WD         (1u << 28)      /* a steady voltage across the motor */
#define   CS40L27_FAULTS        (CS40L27_BST_OVP | CS40L27_BST_UVP | CS40L27_BST_SHORT | CS40L27_TEMP_ERR | \
	CS40L27_AMP_ERR | CS40L27_DC_WD)

/* the DSP's mailbox: a command written, 0 read back once it is taken */
#define CS40L27_MBOX            0x00013020u
#define   CS40L27_CMD_STAY      0x02000003u     /* wake, and do not hibernate */
#define   CS40L27_CMD_SLEEP     0x02000004u     /* may hibernate when idle: its registers are then lost */
#define   CS40L27_CMD_STOP      0x05000000u     /* whatever plays */
#define   CS40L27_CMD_ROM_WAVE  0x01800000u     /* + the number of a ROM wave */
#define   CS40L27_ROM_WAVES     39u
/* and what is never sent: 0x07xxxxxx measures and tunes the motor (calibration), 0x03xxxxxx and 0x0Dxxxxxx load waves
 * into the chip's RAM */

/* what the DSP says of itself, by the revision of its ROM */
struct cs40l27_rom {
	uint8_t revision;
	uint32_t power_state;                   /* CS40L27_PS_* */
	uint32_t stay_lock;                     /* bit 1: CMD_STAY is in force */
	uint32_t program_state;                 /* CS40L27_RUNNING once the ROM's program runs */
	uint32_t pin_press, pin_release;        /* the wave its trigger pin starts, down and up */
};
#define   CS40L27_PS_HIBERNATE  0u
#define   CS40L27_PS_STANDBY    2u
#define   CS40L27_PS_ACTIVE     3u
#define   CS40L27_STAY_LOCKED   (1u << 1)
#define   CS40L27_RUNNING       2u
#define   CS40L27_NO_WAVE       0x1FFu          /* the pin starts nothing */

static const struct cs40l27_rom cs40l27_roms[] = {
	{ 0xA1, 0x02800370u, 0x02800380u, 0x02800FA8u, 0x02806FC4u, 0x02806FC8u },
	{ 0xB0, 0x02800370u, 0x02800380u, 0x02800FA8u, 0x02806FC4u, 0x02806FC8u },
	{ 0xB1, 0x02800370u, 0x02800380u, 0x02800FA8u, 0x02806FC4u, 0x02806FC8u },
	{ 0xB2, 0x02801F98u, 0x02801FA8u, 0x02806AF8u, 0x02806FB0u, 0x02806FB4u },
};
#define CS40L27_NROMS   (sizeof(cs40l27_roms) / sizeof(cs40l27_roms[0]))

#endif /* HAKIOS_CS40L27_REGS_H */
