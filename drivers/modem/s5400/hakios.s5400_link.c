// SPDX-License-Identifier: MIT-0
/*
 * hakios.s5400_link.c: what the Pixel 10's modem and this kernel say to one another once the link is there: two pairs of byte
 * queues in the shared memory (control messages; everything else but packets), a control word each way with a doorbell, the
 * commands of its start in them, its files, and when the link sleeps. Frames are hakios.sit.h's, the files' conversation
 * hakios.s5400_rfs.h's, sleep hakios.s5400_wake.h's; telephony and packets are hakios.s5400_radio.c's.
 *
 * Everything is looked at, nothing interrupts. The control word is cleared when it is read: a second one like the first is seen
 * then. What the modem writes is never trusted: a queue that makes no sense is emptied, a message that is too long dropped.
 *
 * What it says on a channel nobody here knows is counted and dropped. The maker's own channels are among them; Android has a
 * program there that hands the modem the operators' files, and a Pixel 10a's modem passed no data without it
 * (docs/pixel10-modem.md, "What is likely to stop data").
 *
 *   s5400_sleep=1   the link goes down while the modem's line is low, as on Android. Off: it stays up. A Pixel 10a hung twice
 *                   in the middle of this with other people's code (docs/pixel10-modem.md)
 */
#include <kern/kalloc.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/systm.h>
#include "hakios.s5400_internal.h"
#include "hakios.s5400_rfs.h"
#include "hakios.s5400_wake.h"
#include "hakios.sipc_ctl.h"

#define IPC_MOST                0x10000u        /* a telephony message put together */
#define GNSS_MOST               256u
#define REPEATS_ANSWERED        4u              /* "ready" said again after it was answered: from the fifth on told again, */
#define REPEATS_MOST            9u              /* ... past the ninth it is a modem that does not hear */

enum { FMT_TX, FMT_RX, RAW_TX, RAW_RX, QUEUES };
static struct sipc_q queue[QUEUES];
static struct sit_tx tx;
static uint8_t *frame, *scratch;                /* SIT_FRAME_MOST each */
static struct sit_join ipc, rfs_in, gnss_in, boot_in;
static struct s5400_rfs rfs;
static uint8_t rfs_out[S5400_RFS_MESSAGE];
static uint32_t boot_length;                    /* of the boot channel's last message */
static uint32_t repeats;
static struct s5400_wake wake;
static uint32_t missed_bell;                    /* control words not told yet: the link was down */
static struct {
	uint32_t in, out, lost, unknown, no_room;
} count;

/* ---- the words ---- */

/* the shared memory's first words and queues, empty; ready for the other side to use */
static void
empty_queues(void)
{
	uint8_t *m = s5400.shared;

	sipc_mem_wr32(m, SIPC_MEM_MAGIC, 0);
	sipc_mem_wr32(m, SIPC_MEM_ACCESS, 0);
	for (uint32_t at = SIPC_MEM_FMT_TX_HEAD; at <= SIPC_MEM_RAW_RX_TAIL; at += 4) {
		sipc_mem_wr32(m, at, 0);
	}
	s5400_sync();
	sipc_mem_wr32(m, SIPC_MEM_MAGIC, SIPC_MAGIC_IPC);
	sipc_mem_wr32(m, SIPC_MEM_ACCESS, 1);
	s5400_sync();
}

void
s5400_queues(void)
{
	uint8_t *m = s5400.shared;

	queue[FMT_TX] = (struct sipc_q){ m, SIPC_MEM_FMT_TX_HEAD, SIPC_MEM_FMT_TX_TAIL, S5400_FMT_TX, S5400_FMT_SIZE };
	queue[FMT_RX] = (struct sipc_q){ m, SIPC_MEM_FMT_RX_HEAD, SIPC_MEM_FMT_RX_TAIL, S5400_FMT_RX, S5400_FMT_SIZE };
	queue[RAW_TX] = (struct sipc_q){ m, SIPC_MEM_RAW_TX_HEAD, SIPC_MEM_RAW_TX_TAIL, S5400_RAW_TX, S5400_RAW_TX_SIZE };
	queue[RAW_RX] = (struct sipc_q){ m, SIPC_MEM_RAW_RX_HEAD, SIPC_MEM_RAW_RX_TAIL, S5400_RAW_RX, S5400_RAW_RX_SIZE };
	sipc_mem_wr32(m, S5400_AT_RADIOINFO, S5400_RADIOINFO);
	sipc_mem_wr32(m, S5400_AT_CAPABILITY, S5400_AP_CAPABILITY(0));
	for (uint32_t i = 0; i < S5400_CAPABILITIES; i++) {
		sipc_mem_wr32(m, S5400_AP_CAPABILITY(i), 0);
		sipc_mem_wr32(m, S5400_CP_CAPABILITY(i), 0);
	}
	sipc_mem_wr32(m, S5400_STATUS_TO_AP, 0);
	sipc_mem_wr32(m, S5400_STATUS_TO_CP, 1u << S5400_ST_SIMS_AT);   /* two SIMs, less one */
	empty_queues();
	memset(&tx, 0, sizeof(tx));
	ipc.open = ipc.skip = rfs_in.open = rfs_in.skip = gnss_in.open = gnss_in.skip = false;
	boot_length = repeats = missed_bell = 0;
	wake = (struct s5400_wake){ .up = true };
	s5400_rfs_restart(&rfs);
}

/* the control word and its doorbell; kept back while the link sleeps */
void
s5400_tell(uint32_t word)
{
	sipc_mem_wr32(s5400.shared, S5400_TO_CP, word);
	if (!s5400.link) {
		missed_bell |= 1;
		return;
	}
	const char *why = s5400_ring(S5400_BELL_MESSAGE);

	if (why != NULL) {
		say("s5400: %s\n", why);
	}
}

/* ---- out ---- */

bool
s5400_send(uint8_t channel, const uint8_t *data, uint32_t n)
{
	bool fmt = s5400_channel_is_fmt(channel);

	if (!s5400.online || !sit_send(&tx, &queue[fmt ? FMT_TX : RAW_TX], channel, data, n, false, scratch, s5400_sync)) {
		count.no_room++;
		return false;
	}
	count.out++;
	s5400_tell(SIPC_CTL_VALID | (fmt ? SIPC_CTL_FMT : SIPC_CTL_RAW));
	return true;
}

/* (the boot loader looks at the queue by itself) */
bool
s5400_send_boot(const uint8_t *data, uint32_t n)
{
	bool sent = sit_send(&tx, &queue[RAW_TX], S5400_CH_BOOT, data, n, true, scratch, s5400_sync);

	s5400_sync();
	return sent;
}

uint32_t
s5400_boot_answer(uint32_t *word)
{
	uint32_t n = boot_length;

	memcpy(word, boot_in.data, sizeof(*word));
	boot_length = 0;
	return n;
}

/* ---- its files ---- */

static bool
make(struct sit_join *j, uint32_t most)
{
	*j = (struct sit_join){ .data = kalloc_data(most, Z_WAITOK | Z_ZERO), .most = most };
	return j->data != NULL;
}

/* memory for the queues' messages and for its files: the phone's own two as copies, and room for a few of its own making */
const char *
s5400_link_make(void)
{
	bool made = make(&ipc, IPC_MOST) && make(&rfs_in, S5400_RFS_MESSAGE) && make(&gnss_in, GNSS_MOST) && make(&boot_in, 64);

	frame = kalloc_data(SIT_FRAME_MOST, Z_WAITOK);
	scratch = kalloc_data(SIT_FRAME_MOST, Z_WAITOK);
	made = made && frame != NULL && scratch != NULL;
	for (uint32_t i = 0; made && i < S5400_RFS_FILES; i++) {
		struct s5400_rfs_file *f = &rfs.file[i];
		const uint8_t *base = i < 2 ? s5400.files.nv[i] : NULL;
		uint32_t size = i < 2 ? s5400.files.nv_size[i] : 0, most = i < 2 ? size : S5400_RFS_OTHER;

		f->coming = kalloc_data(most, Z_WAITOK | Z_ZERO);
		made = f->coming != NULL && modem_store_open(&f->store, base, size, kalloc_data(most, Z_WAITOK), most, i == 1);
	}
	return made ? NULL : "no memory";
}

const uint8_t *
s5400_nv(uint32_t which, uint32_t *size)
{
	*size = rfs.file[which].store.size;
	return rfs.file[which].store.now;
}

/* ---- in ---- */

static void
heard(const struct sit_head *h, const uint8_t *data)
{
	count.in++;
	if (h->channel == S5400_CH_BOOT) {
		if (sit_joined(&boot_in, h, data)) {
			boot_length = boot_in.length;
		}
	} else if (h->channel == S5400_CH_IPC || h->channel == S5400_CH_IPC + 1) {
		/* (two conversations, one put-together: only the one that is ours is given to it) */
		if (h->channel == s5400_radio_channel() && sit_joined(&ipc, h, data)) {
			s5400_radio_heard(ipc.data, ipc.length);
			bzero(ipc.data, ipc.length);    /* (some of it is the subscriber's) */
		}
	} else if (h->channel == S5400_CH_RFS) {
		if (sit_joined(&rfs_in, h, data)) {
			uint32_t n = s5400_rfs_message(&rfs, rfs_in.data, rfs_in.length, rfs_out);

			if (n != 0) {
				(void)s5400_send(S5400_CH_RFS, rfs_out, n);
			}
		}
	} else if (h->channel == S5400_CH_GNSS) {
		if (sit_joined(&gnss_in, h, data)) {
			s5400_gnss_answered(gnss_in.data, gnss_in.length);
		}
	} else {
		count.unknown++;
	}
}

static bool
take(uint32_t q)
{
	struct sit_head h;
	bool any = false;

	for (;;) {
		enum sit_got got = sit_take(&queue[q], frame, &h);

		if (got == SIT_FRAME_READ) {
			heard(&h, frame + SIT_HEAD);
			any = true;
			continue;
		}
		count.lost += got == SIT_LOST;
		return any;
	}
}

/* its main image says that it is ready, for the first time or again */
static const char *
phone_start(void)
{
	if (s5400.online) {
		if (++repeats > REPEATS_MOST) {
			return "it says without end that it is ready";
		}
		if (repeats > REPEATS_ANSWERED) {
			s5400_tell(SIPC_CTL_VALID | SIPC_CTL_COMMAND | (repeats - REPEATS_ANSWERED));
		}
		return NULL;
	}
	for (uint32_t i = 0; i < S5400_CAPABILITIES; i++) {
		uint32_t ours = sipc_mem_rd32(s5400.shared, S5400_AP_CAPABILITY(i)), its = sipc_mem_rd32(s5400.shared, S5400_CP_CAPABILITY(i));

		say("s5400: capabilities %u: ours %x, the modem's %x\n", i, ours, its);
		if ((ours & ~its) != 0) {
			return "it cannot do what this kernel relies on";
		}
	}
	empty_queues();
	s5400_packets_up();
	s5400.online = true;
	s5400_tell(SIPC_CTL_VALID | SIPC_CTL_COMMAND | SIPC_CMD_INIT_END);
	return NULL;
}

static const char *
command(uint32_t number)
{
	switch (number) {
	case SIPC_CMD_INIT_START:
		say("s5400: its main image runs\n");
		s5400_packets_down();
		sipc_mem_wr32(s5400.shared, S5400_AP_CAPABILITY(0), S5400_CAN_PACKETS_UP);
		sipc_mem_wr32(s5400.shared, S5400_AP_CAPABILITY(1), 0);
		s5400_tell(SIPC_CTL_VALID | SIPC_CTL_COMMAND | SIPC_CMD_PIF_INIT_DONE);
		return NULL;
	case SIPC_CMD_PHONE_START:
		return phone_start();
	case SIPC_CMD_CRASH_RESET:
		return "it asks to be started again";
	case SIPC_CMD_CRASH_EXIT:
		return "it has crashed";
	default:
		say("s5400: it says %x, which nothing here knows\n", number);
		return NULL;
	}
}

/* a reason: the modem is gone, and has to be started from the beginning */
const char *
s5400_receive(bool *any)
{
	uint32_t word = sipc_mem_rd32(s5400.shared, S5400_TO_AP);
	const char *why = NULL;

	*any = word != 0;
	if (word != 0) {
		sipc_mem_wr32(s5400.shared, S5400_TO_AP, 0);
	}
	if ((word & (SIPC_CTL_VALID | SIPC_CTL_COMMAND)) == (SIPC_CTL_VALID | SIPC_CTL_COMMAND)) {
		why = command(word & SIPC_CTL_NUMBER);
	}
	if (why != NULL) {
		return why;
	}
	if (s5400.online && !s5400_line_is(S5400_CP_ACTIVE)) {
		return "its \"I run\" line is low";
	}
	*any |= take(FMT_RX);
	*any |= take(RAW_RX);
	if (s5400.online) {
		*any |= s5400_packets_take();
	}
	return NULL;
}

/* ---- the link's sleep ---- */

static bool
unread(const struct sipc_q *q)
{
	uint32_t head, tail;

	return sipc_q_words(q, &head, &tail) && head != tail;
}

const char *
s5400_awake(bool wants)
{
	static uint32_t may = 2;
	const char *why = NULL;

	if (may == 2) {
		may = 0;
		PE_parse_boot_argn("s5400_sleep", &may, sizeof(may));
	}
	if (may != 1) {
		return NULL;
	}
	wants = wants || missed_bell != 0 || unread(&queue[FMT_TX]) || unread(&queue[RAW_TX]);
	switch (s5400_wake_next(&wake, s5400_ms(), s5400_line_is(S5400_CP_WAKES_AP), wants)) {
	case S5400_STAY:
		break;
	case S5400_ASK:
		why = s5400_line(S5400_AP_WAKES_CP, true);
		break;
	case S5400_LINK_UP:
		if ((why = s5400_line(S5400_AP_WAKES_CP, true)) == NULL) {
			s5400_wait(S5400_WAKE_MS);
			why = s5400_link_up(0);
		}
		if (why == NULL) {
			why = s5400_ring(S5400_BELL_LINK);
		}
		if (why == NULL && missed_bell != 0) {
			missed_bell = 0;
			why = s5400_ring(S5400_BELL_MESSAGE);
		}
		break;
	case S5400_LINK_DOWN:
		if ((why = s5400_line(S5400_AP_WAKES_CP, false)) == NULL) {
			s5400_wait(S5400_WAKE_MS);
			s5400_link_down();
		}
		break;
	case S5400_DEAF:
		why = "it does not answer the line that wakes it";
		break;
	}
	return why;
}

void
s5400_link_say(void)
{
	say("s5400: messages: %u in, %u out, %u for nobody here, %u without room, %u queues emptied; its files: %u requests, %u refused, "
	    "%u+%u writes kept in memory\n", count.in, count.out, count.unknown, count.no_room, count.lost, rfs.asked, rfs.refused,
	    rfs.file[0].store.writes, rfs.file[1].store.writes);
}
