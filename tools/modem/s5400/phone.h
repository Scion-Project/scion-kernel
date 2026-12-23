// SPDX-License-Identifier: MIT-0
/*
 * The made-up Pixel 10 of tools/modem/s5400-test.sh: phone.c is the kernel's other parts (pads, power, port, storage, the boot
 * loader's tree) and the time, modem.c the modem behind them, driver.c what is asked of the driver.
 */
#ifndef S5400_PHONE_H
#define S5400_PHONE_H

#include "kernel.h"
#include "check.h"
#include "hakios.lga_gpio.h"
#include "hakios.s5400_board.h"

/* what one run is made of; everything else is a phone as it should be */
struct setting {
	const char *name;
	const char *args;                       /* the boot arguments: "a=1 b=2 " */
	uint32_t ms;                            /* a run that stays is ended after this long */
	/* what is wrong with the phone */
	bool not_phone, no_id, no_id2, zero_id, no_signature, no_hwid, open_efs, no_nv, no_storage, memory_used, no_vendor, no_kepler, smmu, bad_row;
	bool other_owner;                       /* the same phone with another's fields and files */
	/* ... and with the modem */
	bool no_msi, other_chip, deaf_rom, no_wake, refuses, never_ready, no_capability, mute, wild, wild_rings, bell_dead;
	uint32_t crash_at, crash_every;         /* ms after it is online; 0 never */
	uint8_t crash_by;                       /* 0 its line, 1 its word */
	uint8_t card;                           /* 0 ready, 1 none, 2 locked */
	bool sleeps;                            /* it lets go of its line while nothing happens */
	bool gps_refuses, gps_runs, gps_silent;
	bool context_ends;                      /* ten seconds in, once; the next one has another address */
	uint32_t program_at, program_ends;      /* a program opens /dev/scion-modem at this ms, and closes it; 0 never */
	uint32_t program_sleeps;                /* it opens it and does not read for this long */
	bool chatters;                          /* the modem says how strong the signal is every 10 ms */
	bool packet_asleep;                     /* the stack's packet comes while the link sleeps, not before */
};
extern struct setting set;

/* phone.c */
extern uint64_t now_ms;
extern uint8_t *shared, *packets, *bootinfo;
extern bool link_up;
extern uint8_t link_speed;
extern bool mastering, message_interrupts;
extern uint32_t reads_of_storage, drives, powers, link_ups, link_downs;
extern char logged[1 << 18];
extern const uint8_t *tree_id[2], *tree_signature;
bool level(enum lga_gpio_bank bank, uint32_t pad);
void set_level(enum lga_gpio_bank bank, uint32_t pad, bool high);
void phone_make(void);
bool phone_runs(void);                          /* the driver, from its start to its end or to set.ms; true: it ended by itself */
bool said(const char *text);
uint32_t times_said(const char *text);
void wrong(const char *what);                   /* something no driver may do */
extern uint32_t wrongs;
extern uint8_t file_modem[], file_rf[], file_nv[2][0x80000], file_kepler[];
extern uint32_t size_modem, size_rf, size_kepler;

/* pdp_ip0, as phone.c has it */
extern bool interface_up;
extern uint8_t interface_address[4], came[2048];
extern uint32_t came_length, came_count;
void stack_sends(const uint8_t *packet, uint32_t n);

/* program.c */
struct program_seen {
	uint32_t marks[2];                      /* the modem gone, there */
	uint32_t heard, rings, waits;
	int radio_error;                        /* of its "radio on" */
	bool here, refused, no_modem_said;
};
extern struct program_seen program;
void program_runs(void);                        /* a millisecond of its life */
bool program_has_node(void);

/* modem.c */
struct modem_seen {
	uint32_t starts, downloads, onlines, frames, oem, texts;
	bool block_right;                       /* the hand-over block had the phone's own fields, unchanged, when it got power */
	bool image_right;                       /* every part of the last download was the phone's own byte for byte */
	uint8_t nv_start[2][16];                /* the NV files' first bytes, as the last download had them */
	bool radio_on, radio_off_asked, radio_on_asked;
	bool nv_read_right, nv_written, protected_refused, protected_written, other_file, stranger_refused;
	bool gps_image_right, gps_runs;
	uint32_t gps_loads;
	uint32_t up_packets;
	bool up_right, attach_asked, context_asked;
	uint32_t programs_radio, dialled, others;       /* from a program: "radio on"; a call; questions of the driver's but two */
	char apn[101];
	uint32_t channel;                       /* the telephony's */
	uint32_t slept;
	uint64_t last_online;
};
extern struct modem_seen seen;
void modem_runs(void);                          /* a millisecond of its life */
void modem_rung(uint32_t word);
void modem_link(bool up);

#endif /* S5400_PHONE_H */
