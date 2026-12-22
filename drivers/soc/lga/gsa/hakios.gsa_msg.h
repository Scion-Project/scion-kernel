/* SPDX-License-Identifier: MIT-0 */
/*
 * The messages this kernel exchanges with the Tensor G5's security processor (the GSA) about the flash's encryption
 * keys, in plain C with no kernel headers, so that tools/lga_gsa_test.c checks them on a computer
 * (tools/lga-gsa-test.sh). Nothing in here touches hardware or keeps state.
 *
 *   ONLY THREE COMMANDS EXIST HERE: a long-term key made (70), a long-term key wrapped for this boot (71), a wrapped
 *   key put into a slot or the slot emptied (73). The GSA takes many more -- firmware loading, debug unlocking, memory
 *   protection, a secret derived from a key (72) -- and gsa_message_error(), asked of the finished message just before
 *   it goes into the mailbox, refuses every one of them. Of the slots it lets through one: GSA_SLOT. No clear key
 *   passes in either direction: what goes in and out is wrapped by the GSA, and useless without it.
 *
 *   a message     16 words: the command, the number of arguments (5), then the buffer's address (low, high), its size,
 *                 the bytes in it that are data, an option (73: the slot; else 0); the rest 0
 *   the answer    the command with bit 31 set, an error, the number of values (1), the bytes left in the buffer
 *   the buffer    4096 bytes below 2^36, the GSA's only way to the data; it reads and writes it behind an SMMUv3
 *
 * Sources, read for the facts, no code taken (GPL-2.0, GrapheneOS/kernel_pixel, branch 17-qpr2-muzel,
 * private/google-modules/soc/gs): drivers/soc/google/gsa/gsa_mbox.h (the numbers, the errors, the layouts), gsa_mbox.c
 * (the message and the answer), gsa_core.c (the buffer), include/linux/gsa/gsa_kdn.h (the slots). Not yet run against a
 * GSA: that it takes 70 and 71 from this side at all is not known.
 */
#ifndef _HAKIOS_GSA_MSG_H_
#define _HAKIOS_GSA_MSG_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GSA_MSG_WORDS           16
#define GSA_ARGS                5
#define GSA_BUFFER              4096u
#define GSA_ADDRESS_BITS        36

#define GSA_CMD_KEY_MAKE        70u
#define GSA_CMD_KEY_WRAP        71u
#define GSA_CMD_SLOT_SET        73u             /* no data: the slot emptied */
#define GSA_ANSWER              (1u << 31)

/*
 * The one slot this kernel uses: the last of those Google's driver uses, never one of the others. The slots are 16;
 * one has to stay without a key for the engine's self-test, and 15 is the one Google's driver never fills.
 */
#define GSA_SLOT                14u

enum { GSA_W_CMD, GSA_W_ARGC, GSA_W_ADDR_LO, GSA_W_ADDR_HI, GSA_W_SIZE, GSA_W_LENGTH, GSA_W_OPTION, GSA_W_REST };
enum { GSA_A_CMD, GSA_A_ERROR, GSA_A_ARGC, GSA_A_LENGTH };

/* NULL when a finished message may go into the mailbox, else why not. `buffer`: the physical address of the one there is. */
static inline const char *
gsa_message_error(const uint32_t m[GSA_MSG_WORDS], uint64_t buffer)
{
	uint32_t length = m[GSA_W_LENGTH];

	if (m[GSA_W_CMD] != GSA_CMD_KEY_MAKE && m[GSA_W_CMD] != GSA_CMD_KEY_WRAP && m[GSA_W_CMD] != GSA_CMD_SLOT_SET) {
		return "a command this kernel never sends to the security processor";
	}
	if (m[GSA_W_ARGC] != GSA_ARGS) {
		return "not five arguments";
	}
	if (buffer == 0 || buffer % GSA_BUFFER != 0 || (buffer >> GSA_ADDRESS_BITS) != 0) {
		return "no buffer the security processor can reach";
	}
	if (((uint64_t)m[GSA_W_ADDR_HI] << 32 | m[GSA_W_ADDR_LO]) != buffer) {
		return "an address that is not the buffer's";
	}
	for (int i = GSA_W_REST; i < GSA_MSG_WORDS; i++) {
		if (m[i] != 0) {
			return "more words than the arguments";
		}
	}
	if (m[GSA_W_CMD] == GSA_CMD_SLOT_SET) {
		if (m[GSA_W_OPTION] != GSA_SLOT) {
			return "a key slot that is not this kernel's";
		}
		return length > GSA_BUFFER || m[GSA_W_SIZE] != length ? "a key longer than the buffer" : NULL;
	}
	if (m[GSA_W_OPTION] != 0 || m[GSA_W_SIZE] != GSA_BUFFER) {
		return "an option or a size this command does not have";
	}
	if (m[GSA_W_CMD] == GSA_CMD_KEY_MAKE) {
		return length != 0 ? "data for a key not made yet" : NULL;
	}
	return length == 0 || length > GSA_BUFFER ? "no key to wrap, or one longer than the buffer" : NULL;
}

/* the message; what gsa_message_error() says of it is asked by whoever sends it */
static inline void
gsa_message(uint32_t m[GSA_MSG_WORDS], uint32_t command, uint64_t buffer, uint32_t length)
{
	for (int i = GSA_W_REST; i < GSA_MSG_WORDS; i++) {
		m[i] = 0;
	}
	m[GSA_W_CMD] = command;
	m[GSA_W_ARGC] = GSA_ARGS;
	m[GSA_W_ADDR_LO] = (uint32_t)buffer;
	m[GSA_W_ADDR_HI] = (uint32_t)(buffer >> 32);
	m[GSA_W_SIZE] = command == GSA_CMD_SLOT_SET ? length : GSA_BUFFER;
	m[GSA_W_LENGTH] = length;
	m[GSA_W_OPTION] = command == GSA_CMD_SLOT_SET ? GSA_SLOT : 0;
}

/* what the GSA says is wrong; NULL: nothing */
static inline const char *
gsa_error_name(uint32_t error)
{
	switch (error) {
	case 0: return NULL;
	case 1: return "the security processor: invalid arguments";
	case 2: return "the security processor: authentication failed";
	case 3: return "the security processor: busy";
	case 4: return "the security processor: already running";
	case 5: return "the security processor: out of resources";
	case 6: return "the security processor: bad handle";
	case 128: return "the security processor: a generic error";
	case 129: return "the security processor: an internal error";
	case 130: return "the security processor: timed out";
	case 131: return "the security processor: bad state";
	default: return "the security processor: an error without a name";
	}
}

/* an answer to `command`: NULL and the bytes in the buffer, else why it is not one. Not trusted because it arrived. */
static inline const char *
gsa_answer_error(const uint32_t a[GSA_MSG_WORDS], uint32_t command, uint32_t *length)
{
	*length = 0;
	if (a[GSA_A_CMD] != (command | GSA_ANSWER)) {
		return "an answer to something else";
	}
	if (a[GSA_A_ERROR] != 0) {
		return gsa_error_name(a[GSA_A_ERROR]);
	}
	if (a[GSA_A_ARGC] != 1) {
		return "an answer without its length";
	}
	if (command == GSA_CMD_SLOT_SET) {
		return a[GSA_A_LENGTH] != 0 ? "data where none was asked for" : NULL;
	}
	if (a[GSA_A_LENGTH] == 0 || a[GSA_A_LENGTH] > GSA_BUFFER) {
		return "a key of no length, or longer than the buffer";
	}
	*length = a[GSA_A_LENGTH];
	return NULL;
}

/*
 * Whether the SMMU in front of the GSA lets a physical address through untouched (SMMUv3: CR0's SMMUEN clear, and
 * GBPA's ABORT clear). NULL when it does, else why the buffer cannot be used. This kernel changes nothing in it.
 */
#define GSA_SMMU_CR0            0x20
#define GSA_SMMU_GBPA           0x44

static inline const char *
gsa_smmu_error(uint32_t cr0, uint32_t gbpa)
{
	if (cr0 & 1) {
		return "the SMMU in front of it translates";
	}
	return gbpa & (1u << 20) ? "the SMMU in front of it stops everything" : NULL;
}

#endif /* _HAKIOS_GSA_MSG_H_ */
