// SPDX-License-Identifier: MIT-0
/*
 * hakios.s5400_radio.c: the Pixel 10's modem as a telephone, as far as this kernel goes: the conversation (hakios.s5400_ril.h)
 * on its channel, the packets through their rings (hakios.pktproc.h) to and from pdp_ip0 (hakios.cell_pdp.h), and the state
 * for user space (hakios.cell_info.h).
 *
 *   s5400_radio=1      with s5400=8: the radio may be switched on. Without it the modem is told to keep it off, at every step
 *   s5400_sim=2        the second half's SIM, on a Pixel the eSIM (1, or nothing: the tray's)
 *   s5400_apn=NAME     a data context with this access point, at home only. Nothing: none is asked for
 *   s5400_kb=N         kilobytes both ways for this boot, 2048 without it: the owner pays for them
 *   s5400_route=1      a default route through it, if there is none
 *   s5400_user=1       with s5400=8: the telephone is a program's (scion-phoned, docs/pixel10-cellular.md), through /dev/scion-modem
 *                      (hakios.cell_dev.h). This then asks nothing but the version, says "radio off" without s5400_radio=1, and
 *                      follows the state from what it hears. s5400_apn is not used: the program asks for the context
 *
 * Texts and calls are not taken here, and NO EMERGENCY CALL can be made. Of what the modem says about the subscriber nothing is
 * kept and nothing is logged: states, numbers of states, the software's version.
 */
#include <kern/clock.h>
#include <net/kpi_interface.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/systm.h>
#include "hakios.cell_dev.h"
#include "hakios.cell_info.h"
#include "hakios.cell_pdp.h"
#include "hakios.pktproc.h"
#include "hakios.s5400_internal.h"
#include "hakios.s5400_ril.h"
#include "hakios.s5400_user.h"
#include "hakios.sipc_ctl.h"

#define BUDGET_KB               2048u
#define PACKETS_AT_ONCE         64u             /* per queue, before the messages are looked at again */
#define UP_QUEUE                1u              /* the first one is for bare acknowledgements: nothing here tells them apart */
#define ATTACH_AGAIN_MS         5000

static const struct pkt_layout down_layout = {
	.info = S5400_DOWN_INFO, .desc = S5400_DOWN_DESC, .desc_size = S5400_DOWN_DESC_SIZE, .buffers = S5400_DOWN_BUFFERS,
	.buffers_size = S5400_DOWN_BUFFERS_SIZE, .queues = S5400_DOWN_QUEUES,
	.stride = { S5400_DOWN_PACKET, S5400_DOWN_PACKET, S5400_DOWN_PACKET, S5400_DOWN_PACKET }, .largest = S5400_DOWN_PACKET,
	.cp_base = S5400_CP_BASE,
};
static const struct pkt_layout up_layout = {
	.info = S5400_UP_INFO, .desc = S5400_UP_DESC, .desc_size = S5400_UP_DESC_SIZE, .buffers = S5400_UP_BUFFERS,
	.buffers_size = S5400_UP_BUFFERS_SIZE, .queues = S5400_UP_QUEUES, .stride = { S5400_UP_ACK_PACKET, S5400_UP_PACKET },
	.largest = S5400_UP_PACKET, .cp_base = S5400_CP_BASE,
};
static struct pkt_ring down[PKT_QUEUES], up[PKT_QUEUES];
static bool has_down, has_up;
static struct s5400_ril ril;
static uint32_t sim, route, said;               /* said: `moves` when the state was last logged */
static uint64_t next_attach;
static uint8_t question[S5400_USER_MOST];
static bool kept;                               /* `question` has one that did not go out yet */
static uint32_t kept_length;

static bool send_packet(const uint8_t *packet, uint32_t n);
static struct cell_pdp pdp = { .who = "s5400", .budget_arg = "s5400_kb", .context = S5400_RIL_CONTEXT, .budget_kb = BUDGET_KB,
	.send = send_packet };

/* ---- packets ---- */

void
s5400_packets_down(void)
{
	has_down = pkt_down_init(s5400.packets, &down_layout, down);
	has_up = false;
	s5400_sync();
}

void
s5400_packets_up(void)
{
	has_up = pkt_up_init(s5400.packets, &up_layout, up);
	s5400_sync();
}

static bool
send_packet(const uint8_t *packet, uint32_t n)
{
	if (!s5400.online || !has_up || !pkt_up_send(&up[UP_QUEUE], S5400_CP_BASE, S5400_CH_IP + S5400_RIL_CONTEXT - 1, packet, n, s5400_sync)) {
		return false;
	}
	s5400_tell(SIPC_CTL_VALID | SIPC_CTL_RAW);
	return true;
}

bool
s5400_packets_take(void)
{
	static uint8_t packet[S5400_DOWN_PACKET];
	bool any = false;

	for (uint32_t i = 0; has_down && i < S5400_DOWN_QUEUES; i++) {
		uint32_t at, n;
		uint8_t channel;

		for (uint32_t k = 0; k < PACKETS_AT_ONCE && pkt_down_next(&down[i], &channel, &at, &n); k++) {
			any = true;
			if (n != 0 && ril.context && channel == S5400_CH_IP + S5400_RIL_CONTEXT - 1) {
				/* (copied first: what is looked at must not change under the look) */
				memcpy(packet, s5400.packets + at, n);
				if ((packet[0] >> 4) == 4) {
					hakios_cell_pdp_input(&pdp, packet, n);
				}
			}
			pkt_down_done(&down[i], S5400_CP_BASE, s5400_sync);
		}
	}
	return any;
}

/* ---- a program's ---- */

static bool
user_may(const uint8_t *m, uint32_t n)
{
	return s5400_user_may(m, n, ril.may_radio);
}

void
s5400_radio_device(void)
{
	uint32_t user = 0;

	PE_parse_boot_argn("s5400_user", &user, sizeof(user));
	ril.follows = s5400.plan.radio && user == 1 && hakios_cell_dev_make("s5400", user_may);
}

/* what the modem says, given on; that it starts, or starts over, is said as the device says it, in its place */
static void
give_on(const uint8_t *m, uint32_t n)
{
	uint32_t length = n < 8 ? 0 : (uint32_t)(m[4] | m[5] << 8), what = n < 8 ? 0 : (uint32_t)(m[2] | m[3] << 8);
	bool by_itself = length >= 8 && length <= n && m[0] == S5400_RIL_SAID;
	bool answer = length >= 12 && length <= n && m[0] == S5400_RIL_ANSWERED;

	if (by_itself && what == RIL_READY) {
		hakios_cell_dev_here(true);
	} else if (by_itself && (what == RIL_RESET || what == RIL_RESTART)) {
		hakios_cell_dev_here(false);
	} else if (by_itself || (answer && s5400_ril_word(m + 6) >= S5400_RIL_THEIRS)) {
		hakios_cell_dev_heard(m, length);
	}
}

/* ---- the conversation ---- */

void
s5400_radio_stop(void)
{
	s5400_ril_restart(&ril);
	if (ril.follows) {
		hakios_cell_dev_here(false);
	}
	bzero(question, sizeof(question));
	hakios_cell_pdp_detach(&pdp);
	kept = false;
	next_attach = 0;
}

void
s5400_radio_start(void)
{
	char apn[S5400_RIL_APN] = "";
	uint32_t allowed = 0;

	sim = 1;
	route = 0;
	PE_parse_boot_argn("s5400_radio", &allowed, sizeof(allowed));
	PE_parse_boot_argn("s5400_sim", &sim, sizeof(sim));
	PE_parse_boot_argn("s5400_route", &route, sizeof(route));
	PE_parse_boot_argn("s5400_kb", &pdp.budget_kb, sizeof(pdp.budget_kb));
	if (sim != 2) {
		sim = 1;
	}
	ril.may_radio = s5400.plan.radio && allowed == 1;
	if (ril.may_radio && !ril.follows && PE_parse_boot_arg_str("s5400_apn", apn, sizeof(apn))) {
		apn[sizeof(apn) - 1] = 0;
		memcpy(ril.apn, apn, sizeof(ril.apn));
	}
	s5400_radio_stop();
	say("s5400: the radio %s, the SIM of half %u%s\n", ril.may_radio ? "MAY TRANSMIT" : "stays off", sim,
	    ril.follows ? ", asked by a program" : ril.apn[0] != 0 ? ", a data context" : "");
}

uint8_t
s5400_radio_channel(void)
{
	return (uint8_t)(S5400_CH_IPC + sim - 1);
}

static void
say_state(void)
{
	static const char *const card[] = { "not known", "none", "not usable", "locked (no PIN is sent)", "ready" };
	static const char *const net[] = { "not registered", "at home", "searching", "refused", "not known", "roaming" };

	say("s5400: %s%s, radio %s, SIM %s, %s, technology %u, %d dBm, context %s; %u refused (last %x), %u without an answer, %u texts "
	    "left with the network\n", ril.ready ? "it talks, version " : "it does not talk yet", ril.version, ril.radio ? "ON" : "off",
	    card[ril.sim < 5 ? ril.sim : 0], ril.registered < 6 ? net[ril.registered] : "?", ril.tech, ril.dbm,
	    ril.context ? "UP" : "not up", ril.refused, ril.last_error, ril.silent, ril.texts);
}

void
s5400_radio_heard(const uint8_t *data, uint32_t n)
{
	bool was_ready = ril.ready;
	uint32_t before[7] = { ril.ready, ril.radio, ril.sim, ril.registered, ril.tech, ril.context, ril.refused };

	if (ril.follows) {
		give_on(data, n);
	}
	if (!s5400_ril_heard(&ril, data, n, s5400_ms())) {
		return;
	}
	if (ril.ready && !was_ready && !ril.may_radio) {
		ril.want |= S5400_WANT_RADIO_OFF;       /* (what the modem does by itself after its start is not left to it) */
	}
	if (before[0] != ril.ready || before[1] != ril.radio || before[2] != ril.sim || before[3] != ril.registered || before[4] != ril.tech ||
	    before[5] != ril.context || before[6] != ril.refused || (said == 0 && ril.version[0] != 0)) {
		said = ril.version[0] != 0;
		say_state();
	}
}

/* pdp_ip0 follows the context: its address on it when there is one, off when there is another or none */
static void
interface(uint64_t now)
{
	if (pdp.addressed && (!ril.context || memcmp(pdp.address, ril.ip4, 4) != 0)) {
		hakios_cell_pdp_detach(&pdp);
		next_attach = now;
	}
	if (ril.context && now >= next_attach && (!pdp.addressed || (route == 1 && !pdp.routed))) {
		next_attach = now + ATTACH_AGAIN_MS;
		(void)hakios_cell_pdp_attach(&pdp, ril.ip4, route == 1);
	}
	if (ril.context) {
		hakios_cell_pdp_drain(&pdp);
	}
}

bool
s5400_radio_says(uint64_t now)
{
	uint64_t out = pdp.out;

	if (!kept) {
		kept_length = s5400_ril_say(&ril, now, question);
		if (kept_length == 0 && ril.follows) {
			kept_length = hakios_cell_dev_next(question, sizeof(question));
		}
		kept = kept_length != 0;
	}
	if (kept && s5400_send(s5400_radio_channel(), question, kept_length)) {
		kept = false;
		bzero(question, sizeof(question));      /* (a program's may have a number, a text or a PIN in it) */
		interface(now);
		return true;
	}
	interface(now);
	return kept || pdp.out != out;
}

void
s5400_radio_view(struct cell_view *v)
{
	/* what S9's modem says for the same: scion-celld knows those (docs/cellular.md) */
	static const uint8_t card[] = { 0x00, 0x80, 0x81, 0x01, 0x82 };

	v->reg = ril.ready ? ril.registered + 1 : -1;
	v->tech = ril.ready ? ril.tech : -1;
	v->bars = -1;
	v->dbm = ril.dbm;
	memcpy(v->oper, ril.oper, sizeof(v->oper));
	v->sim = ril.ready ? card[ril.sim < 5 ? ril.sim : 0] : -1;
	v->phone = !ril.ready ? -1 : ril.radio ? 2 : 1;
	v->data = ril.context && pdp.addressed;
	v->used = pdp.in_bytes + pdp.out_bytes;
	v->budget = (uint64_t)pdp.budget_kb * 1024;
	v->gen = ril.moves;
	v->address = ril.context;
	memcpy(v->ip4, ril.ip4, 4);
	memcpy(v->dns4, ril.dns4[0], 4);
	memcpy(v->dns4b, ril.dns4[1], 4);
}
