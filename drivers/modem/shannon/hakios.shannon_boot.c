// SPDX-License-Identifier: MIT-0
/*
 * hakios.shannon_boot.c: the CP's boot loader's handshake on the old raw queue (stage 3).
 * Part of the Galaxy S9's modem driver; hakios.shannon.c's head comment says what it does and why.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/hakios.input.h>
#include <sys/hakios.log.h>
#include <sys/hakios.physmap.h>
#include <sys/kauth.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/hakios.xnu.h>
#include <net/kpi_interface.h>
#include "hakios.shannon_internal.h"

/* ---- stage 3: started ---- */

/* a boot loader frame on the old raw queue */
static bool
boot_send(uint32_t word)
{
	uint8_t frame[8];
	uint32_t head = ipc_rd32(IPC_RAW_TX_HEAD), tail = ipc_rd32(IPC_RAW_TX_TAIL);

	if (head >= IPC_RAW_TX_BYTES || tail >= IPC_RAW_TX_BYTES) {
		say("cp: the boot queue's pointers are out of range (%u, %u)\n", head, tail);
		return false;
	}
	shannon_sipc_boot_frame(frame, word);
	for (uint32_t i = 0; i < sizeof(frame); i++) {
		cp.ipc[IPC_RAW_TX_BUF + (head + i) % IPC_RAW_TX_BYTES] = frame[i];
	}
	__builtin_arm_dsb(0xf);
	ipc_wr32(IPC_RAW_TX_HEAD, (head + sizeof(frame)) % IPC_RAW_TX_BYTES);
	return true;
}

static bool
boot_receive(uint32_t *word, uint32_t ms)
{
	uint64_t until = now_ms() + ms;

	do {
		uint32_t head = ipc_rd32(IPC_RAW_RX_HEAD), tail = ipc_rd32(IPC_RAW_RX_TAIL);
		uint32_t have;

		if (head < IPC_RAW_RX_BYTES && tail < IPC_RAW_RX_BYTES &&
		    (have = (head + IPC_RAW_RX_BYTES - tail) % IPC_RAW_RX_BYTES) >= 8) {
			uint8_t frame[8];

			for (uint32_t i = 0; i < 8; i++) {
				frame[i] = cp.ipc[IPC_RAW_RX_BUF + (tail + i) % IPC_RAW_RX_BYTES];
			}
			/* everything that was there is taken: the boot loader says one thing at a time */
			ipc_wr32(IPC_RAW_RX_TAIL, head);
			memcpy(word, frame + 4, 4);
			if (!shannon_sipc_is_boot_frame(frame)) {
				say("cp: the boot queue held %u bytes that are no boot frame: %02x %02x %02x %02x %02x %02x %02x %02x\n",
				    have, frame[0], frame[1], frame[2], frame[3], frame[4], frame[5], frame[6], frame[7]);
				return false;
			}
			return true;
		}
		IOSleep(1);
	} while (now_ms() < until);
	return false;
}

bool
boot_ask(uint32_t question, uint32_t expected)
{
	uint32_t answer = 0;
	uint64_t t0 = now_ms();

	if (!boot_send(question)) {
		return false;
	}
	if (!boot_receive(&answer, 5000)) {
		say("cp: the boot loader was asked %#x and said nothing in 5 s (queue to it: head %u tail %u; from it: head %u "
		    "tail %u; mailbox status %#x, word 1 %#x, CP's state word %#x)\n", question, ipc_rd32(IPC_RAW_TX_HEAD),
		    ipc_rd32(IPC_RAW_TX_TAIL), ipc_rd32(IPC_RAW_RX_HEAD), ipc_rd32(IPC_RAW_RX_TAIL), rd(cp.mbox, MBOX_INTSR0),
		    rd(cp.mbox, MBOX_ISSR(WORD_CP_MSG)), rd(cp.mbox, MBOX_ISSR(WORD_CP_STATE)));
		return false;
	}
	say("cp: the boot loader was asked %#x and answered %#x after %llu ms (%s)\n", question, answer, now_ms() - t0,
	    answer == expected ? "as Android's daemon expects" : "NOT the expected answer");
	return answer == expected;
}
