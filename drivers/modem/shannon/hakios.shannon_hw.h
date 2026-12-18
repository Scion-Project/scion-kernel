/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.shannon_hw.h: the Galaxy S9's modem as the AP's registers see it - where the CP's memory, the PMU, the mailbox
 * and AP2CP_CFG are, the PMU's and the mailbox's words and bits, this phone's use of the mailbox's shared words, the
 * message word's bits and commands, and the secure monitor's call numbers. Numbers only: no code, no state, no
 * includes. What each one is, and where it comes from (the phone's device tree and Samsung's kernel, read as data), is in
 * hakios.shannon.c's head comment. Every part of the driver may include it. The registers it names are touched through
 * rd() and wr() (hakios.shannon_internal.h) by hakios.shannon_ctl.c, hakios.shannon_boot.c and hakios.shannon.c's start
 * and watch loop, and by no other file.
 */
#ifndef HAKIOS_SHANNON_HW_H
#define HAKIOS_SHANNON_HW_H

/* ---- addresses ---- */

#define CP_MEM_PA               0xF0000000ULL   /* the device tree's "modem_if" */
#define CP_MEM_BYTES            0x09200000ULL
#define CP_IPC_OFFSET           0x08000000u     /* the device tree's; the image's table is checked against it */
#define CP_IPC_BYTES            0x00500000u
#define CP_PMU_PA               0x14060000UL
#define CP_PMU_BYTES            0x4000
#define CP_MBOX_PA              0x14170000UL
#define CP_CFG_PA               0x14820000UL    /* AP2CP_CFG */
#define CP_GICD_PA              0x10100000UL    /* the interrupt controller: one "pending" word read, nothing else */

#define PMU_CP_CTRL_NS          0x0030          /* through the SMC */
#define PMU_CP_CTRL_S           0x0034          /* through the SMC */
#define PMU_CP_STAT             0x0038
#define PMU_CENTRAL_SEQ_CP_CFG  0x0280
#define PMU_CENTRAL_SEQ_CP_STAT 0x0284
#define PMU_RESET_SEQ_STAT      0x0504
#define PMU_CP_PWR_FIRST        0x1320          /* RESET_AHEAD, CLEANY_BUS, LOGIC_RESET, TCXO_GATE, DISABLE_ISO, RESET_ISO, DUMP_PC */
#define PMU_CLEANY_BUS_CP_CFG   0x3920
#define PMU_CLEANY_BUS_CP_STAT  0x3924

#define NS_PWRON                (1u << 1)
#define NS_RESET_SET            (1u << 2)
#define NS_DUMP_PC_NO_PG        (1u << 17)
#define S_START                 (1u << 3)

#define MBOX_MCUCTLR            0x00
#define MBOX_INTGR0             0x08
#define MBOX_INTCR0             0x0c
#define MBOX_INTMR0             0x10
#define MBOX_INTSR0             0x14
#define MBOX_INTMSR0            0x18
#define MBOX_INTGR1             0x1c
#define MBOX_INTCR1             0x20
#define MBOX_INTMR1             0x24
#define MBOX_INTSR1             0x28
#define MBOX_ISSR(n)            (0x80 + 4 * (n))
#define MBOX_WORDS              64

/* this phone's use of the mailbox (the device tree's mif_pdata) */
#define WORD_AP_MSG             0
#define WORD_CP_MSG             1
#define WORD_AP_STATE           2
#define WORD_CP_STATE           3
#define INT_AP_MSG              0
#define INT_AP_WAKEUP           1
#define IRQ_CP_MSG              0
#define AP_STATE_STATUS(v)      (((v) & 0xfu) << 1)
#define AP_STATE_PDA_ACTIVE     (1u << 5)
#define AP_STATE_REV(v)         (((v) & 0xffu) << 6)
#define AP_STATE_DS(v)          (((v) & 0x3u) << 14)
#define CP_STATE_STATUS(w)      (((w) >> 1) & 0xfu)
#define CP_STATE_ACTIVE(w)      (((w) >> 5) & 1u)

#define MSG_VALID               0x80
#define MSG_CMD                 0x40
#define MSG_DATA                0x01
#define CMD_INIT_START          0x01
#define CMD_INIT_END            0x02
#define CMD_CRASH_RESET         0x07
#define CMD_PHONE_START         0x08
#define CMD_CRASH_EXIT          0x09
#define CMD_PIF_INIT_DONE       0x0d

#define SMC_CP                  0x82000700u
#define SMC_CP_READ             3
#define SMC_CP_WRITE            4
#define SMC_CP_REG_S            0
#define SMC_CP_REG_NS           1
#define SMC_SSS_CLK             0x82001011u

#endif /* HAKIOS_SHANNON_HW_H */
