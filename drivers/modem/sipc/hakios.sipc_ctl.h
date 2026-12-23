/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.sipc_ctl.h: the one word an AP and a Samsung modem say short things to each other with (the Galaxy S9's in its
 * mailbox, the Pixel 10's in the shared memory with a doorbell beside it). Bit 7 says that there is something in it; with
 * bit 6 the six bits below are a command, without it they say which queues have something. Numbers only: no code, no state.
 * The facts are from Samsung's and Google's published kernels, read as data; nothing copied.
 */
#ifndef HAKIOS_SIPC_CTL_H
#define HAKIOS_SIPC_CTL_H

#define SIPC_CTL_VALID          0x80
#define SIPC_CTL_COMMAND        0x40
#define SIPC_CTL_NUMBER         0x3f            /* the command's */

/* without SIPC_CTL_COMMAND */
#define SIPC_CTL_RAW            0x01            /* something in the queue of everything else; the S9's rings: in any */
#define SIPC_CTL_FMT            0x02            /* something in the control messages' queue */

/* with it */
#define SIPC_CMD_INIT_START     0x01            /* the modem's main image runs */
#define SIPC_CMD_INIT_END       0x02            /* the AP is ready for messages */
#define SIPC_CMD_CRASH_RESET    0x07
#define SIPC_CMD_PHONE_START    0x08            /* the modem is ready for messages */
#define SIPC_CMD_CRASH_EXIT     0x09
#define SIPC_CMD_PIF_INIT_DONE  0x0d            /* the AP has laid out the shared memory */

#endif /* HAKIOS_SIPC_CTL_H */
