/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.s5400_internal.h: what the files of the Pixel 10's modem driver share. hakios.s5400.c has the steps and the thread,
 * _hw.c the lines, the memory and the PCIe link, _files.c what the phone has for its modem, _start.c the way from the lines to
 * "ready for messages", _link.c the queues, the control words and the link's sleep, _radio.c the telephony and the data
 * context, _gnss.c the GPS chip's firmware.
 *
 * Everything runs on the driver's one thread, so nothing here is locked; user space reads through hakios.s5400.c's cell view.
 * A function that can fail returns NULL when it is done, else why not, as a sentence for the log.
 */
#ifndef HAKIOS_S5400_INTERNAL_H
#define HAKIOS_S5400_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.modem_store.h"
#include "hakios.s5400_board.h"
#include "hakios.s5400_image.h"
#include "hakios.s5400_map.h"
#include "hakios.s5400_plan.h"
#include "hakios.s5400_row.h"
#include "hakios.sit.h"

struct cell_view;

struct s5400_files {
	struct s5400_board board;               /* which radio parts this phone has */
	struct s5400_opaque opaque;             /* POINTERS to the phone's own fields in the boot loader's tree: never read here */
	uint32_t modem_flag;
	struct s5400_row row;
	struct s5400_image image;
	const uint8_t *boot;                    /* BOOT, whole */
	const uint8_t *rf;                      /* the radio configuration, unpacked: the table's size */
	uint8_t *nv[2];                         /* the phone's two NV files as read; after that nothing writes them */
	uint32_t nv_size[2];
	const uint8_t *gnss, *phy;
	uint32_t gnss_size, phy_size;           /* 0: not there */
};

struct s5400 {
	uint32_t step;                          /* s5400= */
	struct s5400_plan plan;
	uint32_t state;                         /* how far it is; 100 and above: over */
	uint8_t *shared, *packets, *bootinfo;   /* the three pieces of memory, mapped */
	struct s5400_files files;
	bool lines, link;                       /* the lines may be driven; the link is up */
	bool online;                            /* "ready for messages" and answered */
	uint32_t starts, crashes;
};
extern struct s5400 s5400;

uint64_t s5400_ms(void);
void s5400_wait(uint32_t ms);                   /* asleep */

/* ---- hakios.s5400_hw.c ---- */
const char *s5400_memory(void);                 /* the three pieces are nobody else's, and mapped */
void s5400_look(void);                          /* the CPM's words and the modem's lines, read */
const char *s5400_lines_take(void);             /* the subsystems its lines are in powered, the lines plain pads */
const char *s5400_lines_do(const struct s5400_line_step *steps, size_t count);
const char *s5400_line(enum s5400_line line, bool high);
bool s5400_line_is(enum s5400_line line);
const char *s5400_link_up(uint8_t speed);       /* 0: as fast as the port goes. Its doorbell can be rung, and it may write memory */
void s5400_link_down(void);
const char *s5400_ring(uint32_t bell);
void s5400_sync(void);                          /* what was written before is seen before what is written after */

/* ---- hakios.s5400_files.c ---- */
const char *s5400_files_read(void);
const char *s5400_image_bytes(uint32_t at, uint8_t *data, uint32_t n);  /* of modem.bin */

/* ---- hakios.s5400_start.c ---- */
const char *s5400_power_on(void);               /* the hand-over block, the words cleared, the lines */
const char *s5400_rom(void);                    /* both pieces of its boot loader, and the link at its full speed */
const char *s5400_download(void);               /* the rest of the image and the NV files */
const char *s5400_ready(void);                  /* until it is online */
void s5400_off(void);                           /* the link, then the lines; the hand-over block wiped. Any time, any state */

/* ---- hakios.s5400_link.c ---- */
void s5400_queues(void);                        /* the shared words as a start wants them */
const char *s5400_link_make(void);              /* memory for its messages and its files; once, after s5400_files_read() */
const uint8_t *s5400_nv(uint32_t which, uint32_t *size);        /* an NV file as the modem has left it: for its next start */
bool s5400_send(uint8_t channel, const uint8_t *data, uint32_t n);
bool s5400_send_boot(const uint8_t *data, uint32_t n);          /* the download's: one frame, no doorbell */
const char *s5400_receive(bool *any);           /* everything the modem has said until now, given to who it is for */
const char *s5400_awake(bool wants);            /* the link's sleep, when it may (s5400_sleep=1) */
uint32_t s5400_boot_answer(uint32_t *word);     /* the boot channel's last message: its length, 0 for none; taken */
void s5400_tell(uint32_t word);                 /* the control word (hakios.sipc_ctl.h) and its doorbell */
void s5400_link_say(void);                      /* counts for the log */

/* ---- hakios.s5400_radio.c ---- */
void s5400_radio_device(void);                  /* /dev/scion-modem, if it is asked for: once, before the first start */
void s5400_radio_start(void);                   /* what the boot arguments allow it; the conversation anew */
void s5400_radio_stop(void);                    /* the modem is gone: nothing is registered, no context, pdp_ip0 without an address */
uint8_t s5400_radio_channel(void);              /* of the SIM's half this phone uses (s5400_sim=) */
void s5400_radio_heard(const uint8_t *data, uint32_t n);
bool s5400_radio_says(uint64_t now);            /* the next question, or packets, sent; true: something was */
void s5400_packets_down(void);                  /* INIT_START: the modem gets its buffers */
void s5400_packets_up(void);                    /* PHONE_START */
bool s5400_packets_take(void);                  /* what came down; true: something */
void s5400_radio_view(struct cell_view *view);

/* ---- hakios.s5400_gnss.c ---- */
void s5400_gnss_start(void);
void s5400_gnss_answered(const uint8_t *data, uint32_t n);
void s5400_gnss_goes_on(uint64_t now);          /* a question sent, or waited for no longer */

#endif /* HAKIOS_S5400_INTERNAL_H */
