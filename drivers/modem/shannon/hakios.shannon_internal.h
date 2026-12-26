/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.shannon_internal.h: what the files of the Galaxy S9's modem driver (drivers/modem/shannon/) share and nothing
 * else includes: the driver's state as one struct (cp; the one thread of hakios.shannon.c is its only writer but for
 * the sysctls that read it), its use of pdp_ip0 (pdp: hakios.cell_pdp.h), the IPC memory's accessors, and
 * the functions one file calls in another. hakios.shannon.c's head comment says what the driver does.
 *
 * Included after the kernel's headers (it names vm_offset_t and ifnet_t, and includes none of them).
 * Every symbol a file here gives another is linked as hakios_shannon_<name> (SHANNON_SYM), so that short names such as
 * rd() or cp stay short in the source and take no name of the kernel's: a new one gets SHANNON_SYM too.
 */
#ifndef HAKIOS_SHANNON_INTERNAL_H
#define HAKIOS_SHANNON_INTERNAL_H

#include "hakios.cell_pdp.h"
#include "hakios.shannon_hw.h"
#include "hakios.sipc_ctl.h"
#include "hakios.shannon_sipc.h"
#include "hakios.shannon_toc.h"
#include "hakios.shannon_inet.h"

#define SHANNON_SYM_STR2(x)     #x
#define SHANNON_SYM_STR(x)      SHANNON_SYM_STR2(x)
#define SHANNON_SYM(name)       __asm__(SHANNON_SYM_STR(__USER_LABEL_PREFIX__) "hakios_shannon_" #name)

extern uint32_t shannon_iaa SHANNON_SYM(iaa);  /* hakios.shannon.c: cp_iaa= (0 by default) */
extern uint32_t shannon_vdp SHANNON_SYM(vdp);  /* hakios.shannon.c: cp_vdp= (0: not sent; else 0x0A2D's two bytes, low first) */
extern uint32_t shannon_sms SHANNON_SYM(sms);  /* hakios.shannon.c: cp_sms= (0 by default: the group's bytes are not shown) */
void fmt_queue_drain(void) SHANNON_SYM(fmt_queue_drain);       /* hakios.shannon_fmt.c: the console's message sent */
extern uint32_t shannon_ps SHANNON_SYM(ps);  /* hakios.shannon.c: cp_ps= (0 by default) */
extern uint32_t shannon_gq SHANNON_SYM(gq);  /* hakios.shannon.c: cp_gq= (0 by default) */
extern uint32_t shannon_mds SHANNON_SYM(mds);  /* hakios.shannon.c: cp_mds= (0 by default) */
extern uint32_t shannon_act_layout SHANNON_SYM(act_layout);  /* hakios.shannon.c: cp_act= (0 by default) */
extern uint32_t shannon_data_cid SHANNON_SYM(data_cid);     /* hakios.shannon.c: cp_cid= (1 by default) */

#define DATA_CID                ((uint8_t)shannon_data_cid)    /* the one data context this driver ever defines */

struct ring {
	uint16_t len, size;
	uint32_t addr_v, size_v;        /* offsets of the arrays in the IPC memory */
	uint32_t buffers;               /* offset of the first buffer */
	uint32_t rp, wp;                /* offsets of the 16-bit counters */
};

struct shannon_state {
	uint32_t stage;                 /* cp=N */
	volatile uint32_t state;
	vm_offset_t pmu, mbox, cfg, gicd, mem;
	uint8_t *ipc;
	struct toc_entry toc[SHANNON_TOC_MAX];
	uint32_t ntoc;
	const struct toc_entry *boot, *main, *vss, *nv;
	bool mem_table;                 /* the image carries its memory table: the check gets the memory's address */
	bool started, up, link;
	bool nv_loaded;                 /* the phone's own NV data is in the CP's memory (not zeros) */
	bool stop;                      /* something seen that this driver stops the CP for */
	bool link_acked;                /* the CP has taken INIT_END: it no longer repeats PHONE_START */
	bool version_answered, bands_asked;
	/* stage 5 */
	int sim_status;                 /* the SIM's last status byte, -1 none yet */
	int reg_state;                  /* the last registration state reported, -1 none yet */
	bool normal_asked, back_asked;  /* "normal" was asked for; then "low power" again */
	uint64_t normal_ms, registered_ms, back_ms, sim_ms;
	uint32_t reg_changes, signals, writes_dropped;
	uint32_t sim_probe;             /* cp_sim=1 */
	bool sim_asked;
	/* stage 6 */
	char apn[64];                   /* cp_apn: letters, digits, '.' and '-' only */
	uint32_t data_step;             /* 0 not begun, 1 defined (asked), 2 activation asked, 3 active (watched), 4 deactivation asked, 5 over, 6 mobile data setting asked, 7 queries, 8 PS attach asked */
	uint64_t data_ms;
	int data_result;                /* the general response's result word to the request waited for, -1 none yet */
	uint8_t data_seq;               /* that request's sequence */
	uint32_t data_notes, data_configs, data_packets, data_bytes;
	/* stage 7: the context's addresses are here for the run only and are never logged */
	uint8_t ip4[4], dns4[4], ping4[4];
	bool have4, ping_given, mds_sent, gq_sent, ps_sent, ps_said, iaa_sent, det_sent, psw_done;
	uint8_t ps_reg;                 /* the last registration state of domain 1 (the packet service: seen 2 once the attach profile is set) */
	uint16_t zc_alloc, zc_pre;      /* the zero-copy ring: the next slot to offer, the next to take: ours, never read back */
	uint16_t dns_port, dns_id;
	uint64_t ping_sent_ms, ping_ms, dns_sent_ms, dns_ms;
	uint32_t data_up, data_up_bytes, data_bad, data_v6, data_other, dns_rcode, dns_answers;
	uint64_t init_end_ms, phone_start_ms;
	uint64_t lpm_sent_ms;           /* when "low power mode" was asked */
	int phone_state;                /* the CP's last "phone state" notification: 1 low power, 2 normal; -1 none yet */
	/* The CP's SMS group (0x04), read on this CP with the console's "cp tx" (26.12): it notifies 07 when its
	 * SMS entity is ready, a SET of nothing to it is answered result 0x8000, a GET of 08 answers one byte and of
	 * 0a twelve, and a notification of 02 of 37 bytes came twice with nothing asked of it. The other Shannon's
	 * RIL reading (devices/x1slte/carried/docs/devices/x1slte/cellular/download-plan.md:453) says 02 is a message:
	 * {msg_type, type, u16 sim_index, tpid, len} then the PDU, the SMSC first, and that 07 is to be answered ONCE
	 * (every answer makes the CP notify again). So 07 asks fmt_queue_drain() for the one answer (q_put's single
	 * slot is shared with the USB console's "cp", and the receive path must not take it). cp_sms=1 only stops the
	 * bytes from being shown on the console, where anyone with the cable sits: kern.hakios.cellular_sms keeps the
	 * last message either way, root only, because a message is a person's number and text. Nothing is decoded:
	 * the PDU decoder waits unused in userland/src/phone/sms_pdu.c, and telephonyd.m has no SMS answer at all
	 * (docs/STATUS.md's "Calls and SMS | missing"), so a message here is still not a notification to anyone. */
	bool sms_ready_want;                /* the CP's 07 came: the answer waits for fmt_queue_drain() */
	bool sms_ready_answered;            /* the answer has gone: a second one makes the CP notify again */
	uint32_t sms_seen;                  /* the group's messages seen since the CP came up */
	uint8_t sms_index, sms_type;        /* the last one's */
	uint32_t sms_len;                   /* its bytes, kept below */
	uint8_t sms_pdu[128];
	/* Texts that came (04 02 notifications of a 3GPP message, libsec-ril IpcProtocol41::IpcRxIncomingMsg: m[7]
	 * msg_type 2 (1 is its CDMA branch; 26.12: two 02s of 36 and 37 bytes went by a check of 1), m[8] type, m[9..10] the SIM index, m[11] tpid, m[12] the PDU's length, the PDU from m[13] with the
	 * service centre's address first). Each is kept here until userland (telephonyd) has read it by its number, and
	 * answered at once with a delivery report (04 06 EXEC {msg_type, u16 cause 0, tpid, 0}, IpcTxDeliveryReport):
	 * unanswered, the network sends it again (two 37-byte 02s came on 26.12 with nothing answered). A text is
	 * answered when it is in this box, not when a person has seen it: a box overrun loses the oldest one. */
	struct shannon_sms {
		volatile uint32_t seq;          /* 1.. since the CP came up (cp.sms_in at the time); 0: empty or being written */
		uint8_t tpid;
		bool cut;                       /* the frame carried less than the message said: the PDU is not whole */
		bool acked;                     /* its delivery report has gone */
		uint16_t len;                   /* the PDU's bytes kept */
		uint8_t pdu[184];               /* the service centre's address (12 at most) and the TPDU (164 at most) */
	} sms_box[8];
	uint32_t sms_in;                    /* texts taken in since the CP came up: the newest one's number */
	uint32_t sms_acks;                  /* delivery reports sent */
	/* A text to send, from telephonyd (kern.hakios.cellular_sms_send): the body of 04 01 EXEC as libsec-ril's
	 * IpcTxSendSms makes it, {format 2 = 3GPP, more 0/1, domain (ConvertDomainToIPC(0) = 2), length, SMSC, TPDU}.
	 * 26.12, console: with SMSC 00 the CP answered 0x8001; with the SIM's SMSC (GET 04 0a) 0x8000, then a 04 01
	 * notification of 5 bytes, and the text arrived. One waits at a time; the drain sends it. */
	uint8_t sms_out[200];
	volatile uint32_t sms_out_n;        /* 0: nothing waits */
	uint32_t sms_out_sent;              /* texts handed to the CP */
	uint32_t sms_out_noted;             /* 04 01 notifications (the CP's word on a text sent) */
	uint8_t sms_out_note[8];            /* the last one's first bytes */
	uint32_t sms_out_note_n;
	/* The SIM's service centre, which every text sent names (with none, 00, the CP answered 0x8001): GET 04 0a of
	 * nothing (libsec-ril IpcTxGetSmscAddress), its answer's bytes from m[7] are SmsCenter's (IpcRxSmsc): the
	 * address's length, its type, the BCD digits, padded to 12. Asked by the drain once the SMS entity is ready,
	 * every 10 s until it answers (5 times at most); kern.hakios.cellular_smsc gives it to telephonyd. It is the
	 * operator's, not a person's: its length is logged. */
	bool smsc_want;
	uint32_t smsc_tries;
	uint64_t smsc_ms;
	uint8_t smsc[12];
	volatile uint32_t smsc_n;           /* 0: not known yet */
	struct ring ul[NRINGS], dl[NRINGS];
	uint8_t mseq;
	uint32_t frames[NRINGS], rfs_requests, fmt_messages, phone_starts;
	uint32_t rev, ds, wait_s, delay_s, nv_file, vss_on;
	uint32_t more[NRINGS];          /* bytes still to come of a frame longer than one buffer */
	bool multi[NRINGS];             /* the frames now coming on a ring are the rest of a message already seen */
	uint32_t rfs_more;              /* bytes of a file request still to come in later frames */
	/* cp_nv=2: the NV data in RAM (kernel memory only; never written anywhere) and an NV write being received */
	uint8_t *nv_ram;
	uint32_t nv_ram_size;
	bool w_active;
	uint8_t w_id;
	uint32_t w_off, w_len, w_got;
	uint32_t rfs_answered, nv_writes_kept, nv_reads_answered;
	uint32_t if_on, route_on;       /* cp_if=1, cp_route=1 */
	uint32_t if_kb;                 /* cp_if_kb=N */
	uint32_t dropped[NRINGS];       /* such frames dropped */
	/* the modem's state for user space (kern.hakios.cp.info; kern.hakios.cp.addr for root): no identity in any of it */
	uint8_t dns4b[4];               /* the context's second DNS server (never logged) */
	int tech, bars, dbm;            /* the registration's technology, the icon's bars, the strength in dBm; -1/0 none yet */
	char oper[8];                   /* the serving network's operator code (country + network: the same for everyone on it) */
	uint32_t gen;                   /* bumped on every change of the above */
	uint32_t rfs_open, rfs_opens;   /* cp_rfs=1: the CP's file opens answered "not there" (from RAM: nothing is read) */
	uint64_t busy_ms;               /* the last time something came from the CP or waited to go to it */
	uint64_t lost_ms;               /* when a registration was lost (0: registered, or never was) */
	/* calls (hakios.shannon_fmt.c): the call list's first entry; the number is for the phone's own screen only, never logged */
	uint32_t call_state;            /* 0 none, 1 dialling, 2 alerting, 3 active, 4 incoming (ringing), 5 held/other */
	uint32_t call_gen;              /* bumped on every change of the above or of the number */
	char caller[48];                /* the other side's number as the call list gives it ("" unknown) */
	uint64_t dialed_ms;             /* when a dial was last asked (0 never) */
	uint64_t list_ms;               /* when the call list was last asked */
	bool list_want;                 /* a call notification came: the list to be asked */
};
void cell_dial(const char *number, int *error) SHANNON_SYM(cell_dial);        /* hakios.shannon_fmt.c: kern.hakios.cellular_dial */
void cell_hangup(int *error) SHANNON_SYM(cell_hangup);                          /* kern.hakios.cellular_hangup */
void cell_answer(int *error) SHANNON_SYM(cell_answer);                          /* kern.hakios.cellular_answer */
void cell_dtmf(int tone, int *error) SHANNON_SYM(cell_dtmf);                    /* kern.hakios.call_dtmf */
/* hakios.shannon_fmt.c: Settings' Network Selection (kern.hakios.cellular_net_*): the networks around (0x0804) and the choice (0x0802) */
void cell_net_scan(int *error) SHANNON_SYM(cell_net_scan);
void cell_net_select(const char *plmn, int *error) SHANNON_SYM(cell_net_select);
extern char cell_net_list[400] SHANNON_SYM(cell_net_list);     /* "plmn:status:rat " each; status 1 unknown 2 available 3 current 4 forbidden */
extern int cell_net_scan_state SHANNON_SYM(cell_net_scan_state); /* 0 never asked, 1 searching, 2 listed, 3 failed */
extern char cell_net_mode[8] SHANNON_SYM(cell_net_mode);       /* "auto" or the PLMN chosen */
extern int cell_net_select_result SHANNON_SYM(cell_net_select_result); /* the CP's answer to the last choice, -1 none yet */

extern struct shannon_state cp SHANNON_SYM(cp);
extern int cp_go SHANNON_SYM(cp_go);                   /* kern.hakios.cp.go */
extern int cp_state_out SHANNON_SYM(cp_state_out);     /* kern.hakios.cp.state */

static inline uint32_t
rd(vm_offset_t base, uint32_t off)
{
	return *(volatile uint32_t *)(base + off);
}

static inline void
wr(vm_offset_t base, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(base + off) = v;
}

static inline uint32_t
ipc_rd32(uint32_t off)
{
	return *(volatile uint32_t *)(void *)(cp.ipc + off);
}

static inline void
ipc_wr32(uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(void *)(cp.ipc + off) = v;
}

static inline uint16_t
ipc_rd16(uint32_t off)
{
	return *(volatile uint16_t *)(void *)(cp.ipc + off);
}

static inline void
ipc_wr16(uint32_t off, uint16_t v)
{
	*(volatile uint16_t *)(void *)(cp.ipc + off) = v;
}

/* the data rings (stage 7) */
#define DATA_MAX                2048u
#define PING_ID                 0x5339u

/* cp_if=1: the data context as pdp_ip0 */
extern struct cell_pdp pdp SHANNON_SYM(pdp);

/* hakios.shannon_ctl.c */
void set_state(uint32_t s) SHANNON_SYM(set_state);
uint64_t now_ms(void) SHANNON_SYM(now_ms);
uint64_t smc(uint64_t fid, uint64_t a1, uint64_t a2, uint64_t a3) SHANNON_SYM(smc);
const char *smc_error(uint32_t e) SHANNON_SYM(smc_error);
void send_msg(uint16_t value) SHANNON_SYM(send_msg);
bool memory_is_free(void) SHANNON_SYM(memory_is_free);
void look_pmu(const char *when) SHANNON_SYM(look_pmu);
void look_mbox(const char *when) SHANNON_SYM(look_mbox);
void look_mem(void) SHANNON_SYM(look_mem);
bool cp_power_first(void) SHANNON_SYM(cp_power_first);
void cp_stop(const char *why) SHANNON_SYM(cp_stop);

/* hakios.shannon_load.c */
bool read_toc(void) SHANNON_SYM(read_toc);
bool load_and_check(void) SHANNON_SYM(load_and_check);
bool load_pre_checked(void) SHANNON_SYM(load_pre_checked);

/* hakios.shannon_boot.c */
bool boot_ask(uint32_t question, uint32_t expected) SHANNON_SYM(boot_ask);

/* hakios.shannon_link.c */
void write_rings(void) SHANNON_SYM(write_rings);
bool ring_send(uint32_t i, const uint8_t *frame, uint32_t n, bool tell, uint32_t tag) SHANNON_SYM(ring_send);
void rings_receive(void) SHANNON_SYM(rings_receive);

/* hakios.shannon_fmt.c */
bool fmt_send(uint8_t group, uint8_t index, uint8_t type, const uint8_t *data, uint16_t n) SHANNON_SYM(fmt_send);
void ask_phone_state(int state) SHANNON_SYM(ask_phone_state);
void ask_bands(void) SHANNON_SYM(ask_bands);
void ask_version(void) SHANNON_SYM(ask_version);
void print_text(const char *what, const uint8_t *p, uint32_t n) SHANNON_SYM(print_text);
void fmt_received(const uint8_t *m, uint32_t n) SHANNON_SYM(fmt_received);

/* hakios.shannon_rfs.c */
void rfs_continued(const uint8_t *m, uint32_t n) SHANNON_SYM(rfs_continued);
void rfs_received(const uint8_t *m, uint32_t n) SHANNON_SYM(rfs_received);

/* hakios.shannon_sysctl.c */
struct cell_view;
void cell_view(struct cell_view *v) SHANNON_SYM(cell_view);

/* hakios.shannon_data.c */
void data_received(uint8_t ch, const uint8_t *p, uint32_t n) SHANNON_SYM(data_received);
const char *data_stage(void) SHANNON_SYM(data_stage);
void attach_profile_early(void) SHANNON_SYM(attach_profile_early);     /* cp_iaa=2: the profile before normal mode */

#endif /* HAKIOS_SHANNON_INTERNAL_H */
