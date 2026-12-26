// SPDX-License-Identifier: MIT-0
/*
 * hakios.shannon_data.c: the data stage (cp=6, cp=7): the context defined, activated, watched and deactivated; its packets
 * from the CP checked; one echo request and one DNS question of ours sent up.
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

/* a packet from the CP (a copy, n >= 1 bytes of it): checked, counted, never passed on; the answers to our two */
void
data_received(uint8_t ch, const uint8_t *p, uint32_t n)
{
	uint32_t ihl, total, version = p[0] >> 4;

	cp.data_packets++;
	cp.data_bytes += n;
	if (cp.data_packets <= 4) {
		say("cp: from the CP on data channel %u: a packet of %u bytes, IP version %u, protocol %u (addresses not logged)\n",
		    ch, n, version, version == 4 && n >= 20 ? p[9] : version == 6 && n >= 40 ? p[6] : 0);
	}
	if (version == 6 && n >= 40) {
		cp.data_v6++;
		return;
	}
	ihl = (p[0] & 0xfu) * 4u;
	if (version != 4 || n < 20 || ihl < 20 || ihl > n) {
		cp.data_bad++;
		return;
	}
	total = (uint32_t)p[2] << 8 | p[3];
	if (total < ihl || total > n || shannon_ip_sum(p, ihl, 0) != 0) {
		cp.data_bad++;
		return;
	}
	if (pdp.ifp != NULL && cp.have4 && memcmp(p + 16, cp.ip4, 4) == 0) {
		hakios_cell_pdp_input(&pdp, p, total);            /* cp_if=1: to the stack (and still looked at below, for stage 7's own) */
	}
	if (!cp.have4 || memcmp(p + 16, cp.ip4, 4) != 0 || (p[6] & 0x3f) != 0 || p[7] != 0) {
		cp.data_other++;                /* not to our address, or a fragment */
		return;
	}
	if (p[9] == 1 && total >= ihl + 8) {
		const uint8_t *c = p + ihl;

		if (shannon_ip_sum(c, total - ihl, 0) != 0) {
			cp.data_bad++;
		} else if (c[0] == 0 && c[1] == 0 && memcmp(p + 12, cp.ping4, 4) == 0 && c[4] == (PING_ID >> 8) &&
		    c[5] == (PING_ID & 0xff) && c[6] == 0 && c[7] == 1 && cp.ping_sent_ms != 0 && cp.ping_ms == 0) {
			cp.ping_ms = MAX(now_ms() - cp.ping_sent_ms, 1);
			say("cp: STAGE 7: THE ECHO REQUEST WAS ANSWERED after %llu ms (a reply of %u bytes, its checksums right)\n",
			    cp.ping_ms, total);
		} else {
			cp.data_other++;
		}
	} else if (p[9] == 17 && total >= ihl + 8 + 12) {
		const uint8_t *u = p + ihl;
		uint32_t ulen = (uint32_t)u[4] << 8 | u[5];
		uint32_t pseudo = ((uint32_t)p[12] << 8 | p[13]) + ((uint32_t)p[14] << 8 | p[15]) + ((uint32_t)p[16] << 8 | p[17]) +
		    ((uint32_t)p[18] << 8 | p[19]) + 17u + ulen;

		if (ulen < 8 + 12 || ulen > total - ihl || ((u[6] | u[7]) != 0 && shannon_ip_sum(u, ulen, pseudo) != 0)) {
			cp.data_bad++;
		} else if (u[0] == 0 && u[1] == 53 && ((uint32_t)u[2] << 8 | u[3]) == cp.dns_port && memcmp(p + 12, cp.dns4, 4) == 0 &&
		    ((uint32_t)u[8] << 8 | u[9]) == cp.dns_id && (u[10] & 0x80) != 0 && cp.dns_sent_ms != 0 && cp.dns_ms == 0) {
			cp.dns_ms = MAX(now_ms() - cp.dns_sent_ms, 1);
			cp.dns_rcode = u[11] & 0xfu;
			cp.dns_answers = (uint32_t)u[14] << 8 | u[15];
			say("cp: STAGE 7: THE DNS QUESTION WAS ANSWERED after %llu ms: response code %u, %u answer records (%u bytes, "
			    "its checksums right)\n", cp.dns_ms, cp.dns_rcode, cp.dns_answers, total);
		} else {
			cp.data_other++;
		}
	} else {
		cp.data_other++;
	}
}

/* one IPv4 packet of ours up through the data ring: the header made here, from the context's address */
static bool
data_send(uint8_t protocol, const uint8_t *to, const uint8_t *payload, uint32_t n)
{
	uint8_t packet[128];
	uint16_t sum;

	if (!cp.have4 || cp.data_step != 3 || n > sizeof(packet) - 20) {
		return false;
	}
	bzero(packet, 20);
	packet[0] = 0x45;
	packet[2] = (uint8_t)((20 + n) >> 8);
	packet[3] = (uint8_t)(20 + n);
	packet[4] = (uint8_t)(cp.dns_id >> 8);
	packet[5] = (uint8_t)(cp.dns_id + protocol);
	packet[6] = 0x40;               /* not to be fragmented */
	packet[8] = 64;
	packet[9] = protocol;
	memcpy(packet + 12, cp.ip4, 4);
	memcpy(packet + 16, to, 4);
	sum = shannon_ip_sum(packet, 20, 0);
	packet[10] = (uint8_t)(sum >> 8);
	packet[11] = (uint8_t)sum;
	memcpy(packet + 20, payload, n);
	if (!ring_send(RING_DATA, packet, 20 + n, true, (CH_PDP0 + DATA_CID - 1u) << 16)) {
		return false;
	}
	cp.data_up++;
	cp.data_up_bytes += 20 + n;
	return true;
}

static void
send_ping(void)
{
	uint8_t c[8 + 32];
	uint16_t sum;

	bzero(c, sizeof(c));
	c[0] = 8;                       /* echo request */
	c[4] = (uint8_t)(PING_ID >> 8);
	c[5] = (uint8_t)PING_ID;
	c[7] = 1;
	for (uint32_t i = 0; i < 32; i++) {
		c[8 + i] = (uint8_t)i;
	}
	sum = shannon_ip_sum(c, sizeof(c), 0);
	c[2] = (uint8_t)(sum >> 8);
	c[3] = (uint8_t)sum;
	cp.ping_sent_ms = now_ms();
	say("cp: STAGE 7: one echo request of %u bytes sent up (%s): %s\n", 20 + (uint32_t)sizeof(c), cp.ping_given ?
	    "to the builder's cp_ping address" : "to the context's first DNS server", data_send(1, cp.ping4, c, sizeof(c)) ?
	    "in the ring" : "NOT SENT");
}

static void
send_dns(void)
{
	static const uint8_t question[] = { 7, 'e', 'x', 'a', 'm', 'p', 'l', 'e', 3, 'c', 'o', 'm', 0, 0, 1, 0, 1 };
	uint8_t u[8 + 12 + sizeof(question)];
	uint32_t pseudo, ulen = sizeof(u);
	uint16_t sum;

	bzero(u, sizeof(u));
	u[0] = (uint8_t)(cp.dns_port >> 8);
	u[1] = (uint8_t)cp.dns_port;
	u[3] = 53;
	u[4] = (uint8_t)(ulen >> 8);
	u[5] = (uint8_t)ulen;
	u[8] = (uint8_t)(cp.dns_id >> 8);
	u[9] = (uint8_t)cp.dns_id;
	u[10] = 0x01;                   /* recursion wanted */
	u[13] = 1;                      /* one question */
	memcpy(u + 20, question, sizeof(question));
	pseudo = ((uint32_t)cp.ip4[0] << 8 | cp.ip4[1]) + ((uint32_t)cp.ip4[2] << 8 | cp.ip4[3]) + ((uint32_t)cp.dns4[0] << 8 |
	    cp.dns4[1]) + ((uint32_t)cp.dns4[2] << 8 | cp.dns4[3]) + 17u + ulen;
	sum = shannon_ip_sum(u, ulen, pseudo);
	if (sum == 0) {
		sum = 0xffff;
	}
	u[6] = (uint8_t)(sum >> 8);
	u[7] = (uint8_t)sum;
	cp.dns_sent_ms = now_ms();
	say("cp: STAGE 7: one DNS question of %u bytes (the A record of example.com) sent up to the context's first DNS "
	    "server: %s\n", 20 + ulen, data_send(17, cp.dns4, u, ulen) ? "in the ring" : "NOT SENT");
}

/* ---- stage 6: the data context ---- */


/* one step of the data stage, called while the phone is registered: NULL while it goes on, else why it is over */
/*
 * cp_iaa=2: the LTE attach profile (and cp_vdp's voice domain preference) set in low power mode, right before normal mode
 * is asked for, as Android's RIL sets the initial attach APN before the radio is on: the first attach then carries it.
 * With cp_iaa=1 the profile came after the registration, and the CP detached and attached again by itself 10 s later
 * (seen on every boot of 25.12: "10001 ms after the attach profile's answer"). Stage 6 then skips both waits.
 */
void
attach_profile_early(void)
{
	uint8_t d[200];

	if (shannon_iaa != 2 || cp.apn[0] == 0 || cp.iaa_sent) {
		return;
	}
	bzero(d, sizeof(d));
	if (shannon_vdp != 0) {
		uint8_t v[2] = { (uint8_t)(shannon_vdp & 0xff), (uint8_t)((shannon_vdp >> 8) & 0xff) };

		say("cp: STAGE 5: the voice domain preference %u %u (0x0A2D, cp_vdp) before normal mode\n", v[0], v[1]);
		(void)fmt_send(0x0a, 0x2d, 0x03, v, 2);
	}
	d[0] = 1;
	d[1] = 1;
	d[2] = 2;
	strlcpy((char *)d + 3, cp.apn, 101);
	d[192] = 2;
	say("cp: STAGE 5: the LTE attach profile (0x0D14, 194 bytes) before normal mode (cp_iaa=2): the first attach carries it\n");
	(void)fmt_send(0x0d, 0x14, 0x03, d, 194);
	cp.iaa_sent = true;     /* (stage 6 still waits for the packet service's attach, which is then at once) */
}

const char *
data_stage(void)
{
	uint64_t now = now_ms();
	uint8_t d[200];

	bzero(d, sizeof(d));
	switch (cp.data_step) {
	case 0:
		if (now - cp.registered_ms < 1000) {       /* (5 s before 25.12: nothing waited for) */
			return NULL;
		}
		if (shannon_gq == 1 && !cp.gq_sent) {
			/* cp_gq=1: what the CP holds, asked before anything is set: its contexts, its packet service state */
			cp.gq_sent = true;
			say("cp: STAGE 6: asking the CP for its contexts (GET 0x0D04) and its packet service state (GET 0x0D03)\n");
			(void)fmt_send(0x0d, 0x04, 0x02, d, 0);
			(void)fmt_send(0x0d, 0x03, 0x02, d, 0);
			cp.data_step = 7;
			cp.data_ms = now;
			return NULL;
		}
		if (shannon_iaa == 1 && !cp.iaa_sent) {
			/* cp_iaa=1: the LTE attach profile: mode 1, profile 1, IPv4, the APN, the roaming type IPv4 */
			d[0] = 1;
			d[1] = 1;
			d[2] = 2;
			strlcpy((char *)d + 3, cp.apn, 101);
			d[192] = 2;
			cp.iaa_sent = true;
			if (shannon_vdp != 0) {
				/* cp_vdp=N: the voice domain preference first (0x0A2D, SET, two bytes: the RIL's
				 * IpcTxSetDeviceCapa), so that the attach the profile sets off carries it */
				uint8_t v[2] = { (uint8_t)(shannon_vdp & 0xff), (uint8_t)((shannon_vdp >> 8) & 0xff) };

				say("cp: STAGE 6: the voice domain preference %u %u (0x0A2D, cp_vdp)\n", v[0], v[1]);
				(void)fmt_send(0x0a, 0x2d, 0x03, v, 2);
			}
			cp.data_result = -1;
			say("cp: STAGE 6: the LTE attach profile (0x0D14, 194 bytes) with the builder's access point name (cp_iaa=1)\n");
			if (!fmt_send(0x0d, 0x14, 0x03, d, 194)) {
				return "the attach profile could not be sent";
			}
			cp.data_seq = cp.mseq;
			cp.data_step = 9;
			cp.data_ms = now;
			return NULL;
		}
		if (shannon_iaa >= 1 && shannon_ps == 0 && !cp.psw_done) {
			/* cp_iaa=1 alone: the CP attaches again by itself with the profile (domain 1 to state 2 seen 25.12):
			 * waited for, up to 30 s, then its contexts asked for again */
			if (cp.ps_reg != 2 && cp.ps_reg != 6 && now - cp.data_ms < 30000) {
				return NULL;
			}
			cp.psw_done = true;
			say("cp: STAGE 6: the packet service's registration state %u, %llu ms after the attach profile's answer; "
			    "the contexts asked for again\n", cp.ps_reg, now - cp.data_ms);
			(void)fmt_send(0x0d, 0x04, 0x02, d, 0);
			(void)fmt_send(0x0d, 0x03, 0x02, d, 0);
			cp.data_step = 7;
			cp.data_ms = now;
			return NULL;
		}
		if (shannon_ps == 1 && shannon_iaa == 1 && !cp.det_sent) {
			/* the detach first, so the CP attaches again with the profile */
			cp.det_sent = true;
			cp.data_result = -1;
			say("cp: STAGE 6: asking for the packet service's detach (0x0D03: 00 00 00), to attach again\n");
			if (!fmt_send(0x0d, 0x03, 0x03, d, 3)) {
				return "the packet service detach could not be sent";
			}
			cp.data_seq = cp.mseq;
			cp.data_step = 9;
			cp.data_ms = now;
			return NULL;
		}
		if (shannon_ps == 1 && !cp.ps_sent) {
			/* cp_ps=1: the packet service attached first: attach 1, 0, 0 */
			d[0] = 1;
			cp.ps_sent = true;
			cp.data_result = -1;
			say("cp: STAGE 6: asking for the packet service's attach (0x0D03: 01 00 00, cp_ps=1)\n");
			if (!fmt_send(0x0d, 0x03, 0x03, d, 3)) {
				return "the packet service attach could not be sent";
			}
			cp.data_seq = cp.mseq;
			cp.data_step = 8;
			cp.data_ms = now;
			return NULL;
		}
		if (shannon_mds == 1 && !cp.mds_sent) {
			/* cp_mds=1: the mobile data setting first, as the S9's RIL sends it: data on, roaming off */
			d[0] = 1;
			d[1] = 0;
			cp.mds_sent = true;
			cp.data_result = -1;
			say("cp: STAGE 6: the mobile data setting (0x0D1D): data on, roaming off (cp_mds=1)\n");
			if (!fmt_send(0x0d, 0x1d, 0x03, d, 2)) {
				return "the mobile data setting could not be sent";
			}
			cp.data_seq = cp.mseq;
			cp.data_step = 6;
			cp.data_ms = now;
			return NULL;
		}
		/* the context defined: enable, the context's number, type 2, the access point's name in 124 bytes */
		d[0] = 1;
		d[1] = DATA_CID;
		d[2] = 2;
		strlcpy((char *)d + 3, cp.apn, 124);
		say("cp: STAGE 6: defining data context %u with the builder's access point name (%u characters)\n", DATA_CID,
		    (uint32_t)strlen(cp.apn));
		cp.data_result = -1;
		if (!fmt_send(0x0d, 0x01, 0x03, d, 127)) {
			return "the data context's definition could not be sent";
		}
		cp.data_seq = cp.mseq;
		cp.data_step = 1;
		cp.data_ms = now;
		return NULL;
	case 1:
		if (cp.data_result < 0) {
			return now - cp.data_ms > 10000 ? "no answer to the data context's definition in 10 s" : NULL;
		}
		if (cp.data_result != 0x8000) {
			say("cp: STAGE 6: THE CP REFUSED THE DEFINITION (result %#x): nothing else is tried\n", cp.data_result);
			return "the CP refused the data context's definition";
		}
		/*
		 * accepted: the context activated: enable, the context's number, no user name, no password. cp_act=1:
		 * libsamsung-ipc's layout (struct ipc_gprs_pdp_context, 103 bytes: 6 bytes, user name 32, password 32, 32, 1;
		 * ipc_gprs_pdp_context_setup() sets 1, 1, 0x13 and the last byte 1); cp_act=0: 101 bytes, enable and cid only.
		 * cp_act=2: the S9's own RIL (G960FXXUHFVG4 libsec-ril.so, IpcProtocol41::IpcTxSetPdpContext): 105 bytes:
		 * the action (1 activate, 0 deactivate), the cid, a 4-byte flags word (bit 0 a user name, bit 1 a password,
		 * bit 4 an authentication type), the user name 32, the password 32, 32 bytes, the authentication type, 2 bytes.
		 * No user name, no password, no authentication: 1, the cid, the rest 0.
		 */
		d[0] = 1;
		d[1] = DATA_CID;
		if (shannon_act_layout == 1) {
			d[2] = 0x13;
			d[102] = 1;
		}
		say("cp: STAGE 6: the definition is accepted; asking for the context's activation (cp_act=%u: %u bytes)\n",
		    shannon_act_layout, shannon_act_layout == 2 ? 105u : shannon_act_layout == 1 ? 103u : 101u);
		cp.data_result = -1;
		if (!fmt_send(0x0d, 0x04, 0x03, d, shannon_act_layout == 2 ? 105 : shannon_act_layout == 1 ? 103 : 101)) {
			return "the activation could not be sent";
		}
		cp.data_seq = cp.mseq;
		cp.data_step = 2;
		cp.data_ms = now;
		return NULL;
	case 9:
		/* the attach profile's or the detach's answer, then 3 s */
		if (cp.data_result < 0 && now - cp.data_ms < 10000) {
			return NULL;
		}
		if (cp.data_result != -2) {
			say("cp: STAGE 6: %s's result %#x%s\n", cp.det_sent ? "the detach" : "the attach profile",
			    cp.data_result < 0 ? 0u : (uint32_t)cp.data_result, cp.data_result < 0 ? " (no answer in 10 s)" : "");
			cp.data_result = -2;
			cp.data_ms = now;
		}
		if (now - cp.data_ms < 500) {           /* (3 s before 25.12) */
			return NULL;
		}
		cp.data_step = 0;
		return NULL;
	case 8:
		/* the attach's answer, then 5 s more for the CP's own note of the attach (GPRS 0x3 type 0x3, logged) */
		if (cp.data_result < 0 && now - cp.data_ms < 30000) {
			return NULL;
		}
		if (!cp.ps_said) {
			cp.ps_said = true;
			say("cp: STAGE 6: the packet service attach's result %#x%s after %llu ms\n",
			    cp.data_result < 0 ? 0u : (uint32_t)cp.data_result, cp.data_result < 0 ? " (no answer in 30 s)" : "",
			    now - cp.data_ms);
			if (cp.data_result >= 0 && cp.data_result != 0x8000) {
				return "the CP refused the packet service attach";
			}
			cp.data_ms = now;
		}
		if (now - cp.data_ms < 5000) {
			return NULL;
		}
		bzero(d, sizeof(d));
		(void)fmt_send(0x0d, 0x03, 0x02, d, 0);           /* the state again, logged with its answer */
		cp.data_step = 7;
		cp.data_ms = now;
		return NULL;
	case 7:
		if (now - cp.data_ms < 500) {           /* the GET answers come in milliseconds (3 s before 25.12) */
			return NULL;
		}
		cp.data_step = 0;
		return NULL;
	case 6:
		if (cp.data_result < 0 && now - cp.data_ms < 5000) {
			return NULL;
		}
		say("cp: STAGE 6: the mobile data setting's result %#x%s\n", cp.data_result < 0 ? 0u : (uint32_t)cp.data_result,
		    cp.data_result < 0 ? " (no answer in 5 s)" : "");
		cp.data_step = 0;
		bzero(d, sizeof(d));
		return NULL;
	case 2:
		if (cp.data_result < 0) {
			return now - cp.data_ms > 30000 ? "no answer to the activation in 30 s" : NULL;
		}
		if (cp.data_result != 0x8000) {
			say("cp: STAGE 6: THE CP REFUSED THE ACTIVATION (result %#x): nothing else is tried\n", cp.data_result);
			return "the CP refused the activation";
		}
		say("cp: STAGE 6: THE ACTIVATION IS ACCEPTED %llu ms after it was asked; watching it\n", now - cp.data_ms);
		cp.data_step = 3;
		cp.data_ms = now;
		return NULL;
	case 3:
		if (cp.if_on && cp.have4) {
			/* cp_if=1: the context stays; its packets go through pdp_ip0 until asked to stop */
			static uint64_t next_try, next_say;

			if (pdp.user_off) {
				/* switched off in Settings: the address and the route off pdp_ip0, so the stack uses Wi-Fi or nothing */
				if (pdp.addressed && now >= next_try) {
					next_try = now + 5000;
					hakios_cell_pdp_detach(&pdp);
				}
				hakios_cell_pdp_drain(&pdp);    /* (drops what still waited) */
				return NULL;
			}
			if ((pdp.ifp == NULL || !pdp.addressed || (cp.route_on && !pdp.routed && now - cp.data_ms < 60000)) &&
			    now - cp.data_ms >= 1000 && now >= next_try) {
				next_try = now + 5000;
				if (!hakios_cell_pdp_attach(&pdp, cp.ip4, cp.route_on != 0)) {
					cp.if_on = 0;
				}
			}
			hakios_cell_pdp_drain(&pdp);
			if (next_say == 0) {
				next_say = now + 60000;
			} else if (now >= next_say) {
				next_say = now + 60000;
				say("cp: pdp_ip0: up %llu packets (%llu bytes), down %llu (%llu bytes), dropped %llu up %llu down\n", pdp.out,
				    pdp.out_bytes, pdp.in, pdp.in_bytes, pdp.dropped_out, pdp.dropped_in);
			}
			return NULL;
		}
		if (cp.stage >= 7 && cp.have4) {
			/* stage 7: our two packets, 2 and 3 s after the activation; done 5 s after it at the earliest */
			if (cp.ping_sent_ms == 0 && now - cp.data_ms >= 2000) {
				send_ping();
			}
			if (cp.dns_sent_ms == 0 && now - cp.data_ms >= 3000) {
				send_dns();
			}
			if (now - cp.data_ms < 5000 || ((cp.ping_ms == 0 || cp.dns_ms == 0) && now - cp.data_ms < 12000)) {
				return NULL;
			}
		} else if (now - cp.data_ms < (cp.stage >= 7 ? 6000 : 20000)) {
			return NULL;
		}
		if (cp.stage >= 7 && !cp.have4) {
			say("cp: STAGE 7: no IPv4 address and DNS server were read from the CP's address configuration: no packet "
			    "is sent\n");
		}
		d[1] = DATA_CID;
		say("cp: STAGE 6: %llu s with the context (%u status notes, %u address configurations, %u packets of %u bytes "
		    "from the CP): asking for its deactivation\n", (now - cp.data_ms) / 1000, cp.data_notes, cp.data_configs,
		    cp.data_packets, cp.data_bytes);
		cp.data_result = -1;
		if (!fmt_send(0x0d, 0x04, 0x03, d, shannon_act_layout == 2 ? 105 : 101)) {
			return "the deactivation could not be sent";
		}
		cp.data_seq = cp.mseq;
		cp.data_step = 4;
		cp.data_ms = now;
		return NULL;
	case 4:
		if (cp.data_result < 0 && now - cp.data_ms < 5000) {
			return NULL;
		}
		if (cp.data_result < 0) {
			say("cp: STAGE 6: no answer to the deactivation in 5 s (low power mode ends the context anyway)\n");
		} else {
			say("cp: STAGE 6: the deactivation's result %#x\n", cp.data_result);
		}
		cp.data_step = 5;
		return "the data stage is over";
	default:
		return "the data stage is over";
	}
}
