// SPDX-License-Identifier: MIT-0
/*
 * hakios.s5400_start.c: the Pixel 10's modem from "off" to "ready for messages", and back to "off":
 *
 *   power_on    the block of facts it is handed; its lines off, then on
 *   rom         200 ms later its ROM is on the PCIe link (one lane, generation 1); it fetches the first piece of its boot
 *               loader, that piece the second one; the link goes down, the boot loader asks for it with its line, it comes back
 *               at full speed
 *   download    everything else of modem.bin, the radio's configuration and the phone's NV files, over the shared memory's
 *               queue; each piece is answered
 *   ready       the main image says that it runs, gets its packet buffers, says that it is ready, is told that we are
 *
 * The ROM and the boot loader check what they are given themselves: the image is Google's, signed, and goes to them as it is.
 * Android asks its secure world for nothing on this way, and neither does this. The order and the waits are Google's published
 * kernel module's (GPL, read as facts), the download a separate reader's page on the phone's own boot program
 * (docs/pixel10-modem.md). Not run on a phone.
 */
#include <kern/kalloc.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/systm.h>
#include "hakios.s5400_internal.h"

static void
boot_words(void)
{
	static const uint8_t words[] = { S5400_BI_STAGE, S5400_BI_SUBSTAGE, S5400_BI_FLAG, S5400_BI_OTP, S5400_BI_LOOPS, S5400_BI_RECEIVED, S5400_BI_SIZE };

	for (size_t i = 0; i < sizeof(words); i++) {
		sipc_mem_wr32(s5400.bootinfo, words[i], 0);
	}
}

static void
say_boot_words(void)
{
	const uint8_t *w = s5400.bootinfo;

	say("s5400: its boot words: stage %x/%x, error %x, flag %x, fuses %x, rung %u, received %x of %x; its lines: wake %u, active %u\n",
	    sipc_mem_rd32(w, S5400_BI_STAGE), sipc_mem_rd32(w, S5400_BI_SUBSTAGE), sipc_mem_rd32(w, S5400_BI_ERROR), sipc_mem_rd32(w, S5400_BI_FLAG),
	    sipc_mem_rd32(w, S5400_BI_OTP), sipc_mem_rd32(w, S5400_BI_LOOPS), sipc_mem_rd32(w, S5400_BI_RECEIVED), sipc_mem_rd32(w, S5400_BI_SIZE),
	    s5400_line_is(S5400_CP_WAKES_AP), s5400_line_is(S5400_CP_ACTIVE));
}

const char *
s5400_power_on(void)
{
	const struct s5400_files *f = &s5400.files;
	const char *why = s5400_handover(&f->board, f->modem_flag, f->row.rfid, f->row.hwinfo, &f->opaque, s5400.shared + S5400_HANDOVER);

	if (why != NULL) {
		return why;
	}
	boot_words();
	s5400_link_down();
	if ((why = s5400_lines_do(s5400_lines_before, S5400_BEFORE_STEPS)) != NULL) {
		return why;
	}
	sipc_mem_wr32(s5400.shared, S5400_TO_CP, 0);
	sipc_mem_wr32(s5400.shared, S5400_TO_AP, 0);
	s5400_sync();
	if ((why = s5400_lines_do(s5400_lines_off, S5400_OFF_STEPS)) != NULL || (why = s5400_lines_do(s5400_lines_on, S5400_ON_STEPS)) != NULL) {
		return why;
	}
	s5400.starts++;
	say("s5400: THE MODEM HAS POWER (start %u of this run)\n", s5400.starts);
	return NULL;
}

/* one piece of the boot loader, for whoever runs there now, and its word that it has it: exactly `stage` */
static const char *
piece(uint32_t from, uint32_t size, uint32_t stage)
{
	const char *why;
	uint32_t polls;

	memcpy(s5400.shared + S5400_BOOT_IMAGE, s5400.files.boot + from, size);
	sipc_mem_wr32(s5400.bootinfo, S5400_BI_IMAGE_LOW, (uint32_t)(S5400_SHARED + S5400_BOOT_IMAGE));
	sipc_mem_wr32(s5400.bootinfo, S5400_BI_IMAGE_HIGH, 0);
	sipc_mem_wr32(s5400.bootinfo, S5400_BI_IMAGE_SIZE, size);
	if ((why = s5400_ring(S5400_BELL_MESSAGE)) != NULL) {
		return why;
	}
	for (polls = 0; sipc_mem_rd32(s5400.bootinfo, S5400_BI_STAGE) != stage; polls++) {
		if (polls == S5400_STAGE_POLLS) {
			say_boot_words();
			return stage == S5400_STAGE_FIRST ? "its ROM did not take the first piece of the boot loader" :
			       "its boot loader's first piece did not take the second";
		}
		s5400_wait(S5400_STAGE_POLL_MS);
	}
	say("s5400: its boot stage is %x after %u ms\n", stage, polls * S5400_STAGE_POLL_MS);
	return NULL;
}

const char *
s5400_rom(void)
{
	const uint32_t rest = s5400.files.image.boot_size - S5400_FIRST_PIECE;
	const char *why;
	uint32_t polls;

	s5400_queues();
	sipc_mem_wr32(s5400.shared, SIPC_MEM_MAGIC, S5400_MAGIC_BOOT);
	s5400_wait(S5400_ROM_MS);
	if ((why = s5400_link_up(1)) != NULL || (why = piece(0, S5400_FIRST_PIECE, S5400_STAGE_FIRST)) != NULL ||
	    (why = piece(S5400_FIRST_PIECE, rest, S5400_STAGE_BOTH)) != NULL) {
		return why;
	}
	sipc_mem_wr32(s5400.bootinfo, S5400_BI_STAGE, 0);
	/* the boot loader starts its side of the link anew: ours goes, and comes back when it asks */
	s5400_wait(S5400_IDLE_MS);
	if ((why = s5400_line(S5400_AP_WAKES_CP, false)) != NULL) {
		return why;
	}
	s5400_wait(S5400_WAKE_MS);
	s5400_link_down();
	for (polls = 0; !s5400_line_is(S5400_CP_WAKES_AP); polls++) {
		if (polls == S5400_WAKE_POLLS) {
			say_boot_words();
			return "its boot loader does not ask for the link again";
		}
		s5400_wait(S5400_STAGE_POLL_MS);
	}
	if ((why = s5400_line(S5400_AP_WAKES_CP, true)) != NULL) {
		return why;
	}
	s5400_wait(S5400_WAKE_MS);
	if ((why = s5400_link_up(0)) != NULL || (why = s5400_ring(S5400_BELL_LINK)) != NULL) {
		return why;
	}
	return s5400_ring(S5400_BELL_MESSAGE);
}

/* ---- the download ---- */

/* something said, and the answer it has to have */
static const char *
asked(const uint8_t *data, uint32_t n, uint32_t want)
{
	uint64_t until = s5400_ms() + S5400_ANSWER_MS;
	const char *why;
	uint32_t word = 0, length;
	bool any;

	while (!s5400_send_boot(data, n)) {
		if (s5400_ms() >= until) {
			return "it does not take the download";
		}
		s5400_wait(1);
	}
	for (;;) {
		if ((why = s5400_receive(&any)) != NULL) {
			return why;
		}
		if ((length = s5400_boot_answer(&word)) != 0) {
			break;
		}
		if (s5400_ms() >= until) {
			say("s5400: no answer to %02x%02x\n", data[1], data[0]);
			return "it does not answer in the download";
		}
		s5400_wait(1);
	}
	if (length != 4 || word != want) {
		say("s5400: %02x%02x was answered with %x\n", data[1], data[0], word);
		return "it refuses a part of the download";
	}
	return NULL;
}

/* data: one word more, with n = 8 */
static const char *
asked_word(enum s5400_say what, uint32_t part, uint32_t more, uint32_t n)
{
	uint32_t words[2] = { s5400_word(what, part), more };

	return asked((const uint8_t *)words, n, s5400_answer(what, part));
}

/* the bytes of a part from `at`, wherever they are from */
static const char *
part_bytes(const struct s5400_part *p, uint32_t at, uint8_t *data, uint32_t n)
{
	const uint8_t *file = NULL;
	uint32_t size = p->size;

	switch (p->from) {
	case S5400_FROM_IMAGE:
		return s5400_image_bytes(p->at + at, data, n);
	case S5400_FROM_ZEROS:
		bzero(data, n);
		return NULL;
	case S5400_FROM_RF:
		file = s5400.files.rf;
		break;
	default:
		file = s5400_nv(p->from == S5400_FROM_NV ? 0 : 1, &size);
		break;
	}
	if (file == NULL || size != p->size) {
		return "a part of the download is not there";
	}
	memcpy(data, file + at, n);
	return NULL;
}

const char *
s5400_download(void)
{
	uint8_t *message = kalloc_data(S5400_DATA_HEAD + S5400_CHUNK, Z_WAITOK);
	uint64_t began = s5400_ms();
	const char *why = message == NULL ? "no memory" : NULL;

	for (uint32_t n = 1; why == NULL && n <= s5400.files.image.last; n++) {
		struct s5400_part p;

		if ((why = s5400_image_part(&s5400.files.image, n, &p)) == NULL) {
			why = asked_word(S5400_SAY_BEGIN, n, 0, 4);
		}
		for (uint32_t at = 0; why == NULL && at < p.size;) {
			uint32_t count = p.size - at < S5400_CHUNK ? p.size - at : S5400_CHUNK;

			s5400_data_head(message, n, p.size, at, count);
			if ((why = part_bytes(&p, at, message + S5400_DATA_HEAD, count)) == NULL) {
				why = asked(message, S5400_DATA_HEAD + count, s5400_answer(S5400_SAY_DATA, n));
			}
			at += count;
		}
		if (why == NULL && p.sum) {
			why = asked_word(S5400_SAY_SUM, n, p.crc, 8);
		}
		if (why == NULL) {
			why = asked_word(S5400_SAY_END, n, 0, 4);
		}
		if (why != NULL) {
			say("s5400: the download stopped at part %u of %u\n", n, s5400.files.image.last);
		}
	}
	if (why == NULL && (why = asked_word(S5400_SAY_ALL, 0, 0, 4)) == NULL) {
		say("s5400: the download is over: %u parts in %llu ms\n", s5400.files.image.last, s5400_ms() - began);
	}
	if (message != NULL) {
		bzero(message, S5400_DATA_HEAD + S5400_CHUNK);  /* (the phone's NV went through it) */
		kfree_data(message, S5400_DATA_HEAD + S5400_CHUNK);
	}
	return why;
}

const char *
s5400_ready(void)
{
	uint64_t began = s5400_ms();
	const char *why;
	bool any;

	while (!s5400.online) {
		if ((why = s5400_receive(&any)) != NULL) {
			return why;
		}
		if (s5400_ms() - began >= S5400_READY_MS) {
			say_boot_words();
			return "its main image does not say that it is ready";
		}
		s5400_wait(1);
	}
	say("s5400: READY FOR MESSAGES %llu ms after the download\n", s5400_ms() - began);
	return NULL;
}

void
s5400_off(void)
{
	s5400.online = false;
	for (uint32_t waited = 0; s5400.lines && s5400.starts != 0 && !s5400_line_is(S5400_CP_ACTIVE) && waited < S5400_CP_OFF_MS;
	    waited += S5400_STAGE_POLL_MS) {
		s5400_wait(S5400_STAGE_POLL_MS);
	}
	s5400_link_down();
	if (s5400.lines) {
		(void)s5400_lines_do(s5400_lines_off, S5400_OFF_STEPS);
		say("s5400: the modem is off\n");
	}
	if (s5400.shared != NULL) {
		bzero(s5400.shared + S5400_HANDOVER, S5400_HANDOVER_SIZE);
	}
}
