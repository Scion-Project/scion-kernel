// SPDX-License-Identifier: MIT-0
/*
 * hakios.shannon_sms.c: the CP's SMS group (0x04): the texts that come kept until telephonyd has read them and answered to the
 * network, a text of telephonyd's handed to the CP, the SIM's service centre asked for; and the sysctls telephonyd uses for it.
 * Part of the Galaxy S9's modem driver; hakios.shannon.c's head comment says what it does and why.
 *
 * The messages, as the phone's own RIL (G960FXXUHFVG4 libsec-ril.so, IpcProtocol41) reads and writes them, seen on an SM-G960F
 * on 26 December 2026:
 *   07 notification   the CP's SMS entity is ready. Answered once: every answer makes the CP notify again
 *   0a GET            the SIM's service centre: its length, its type, the digits (BCD), padded to 12 bytes
 *   01 EXEC           a text to send: format 2 (3GPP), more to follow 0/1, domain 2, the length, the service centre, the TPDU.
 *                     Without a service centre (00) the CP answers 0x8001
 *   01 notification   the CP's word on a text sent: format, cause (16 bits, 0: sent), the message reference
 *   02 notification   a text: msg_type 2 (3GPP), type, the SIM (16 bits), tpid, the length, the PDU, the service centre first
 *   06 EXEC           its delivery report: msg_type 2, cause (16 bits, 0: received), tpid, 0. Unanswered, the network sends
 *                     the text again. It goes once telephonyd says that it has the text: with nobody to read them (another
 *                     system, no telephonyd) no text is answered, and none is lost that way
 * A text is a person's number and words: only lengths and counts are logged, and only root reads it.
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

#define SMS_GROUP       0x04
#define SMS_BOX         8u              /* texts kept: a ninth takes the oldest one's place */
#define SMS_PDU         184u            /* the service centre (12 at most) and the TPDU (164 at most), with room */
#define SMS_BODY        200u            /* a text to send, with its four bytes of head */
#define SMS_SMSC_ASKS   5u              /* the service centre asked for so often at most ... */
#define SMS_SMSC_MS     10000u          /* ... and so far apart */
#define SMS_AGAIN_MS    1000u           /* after a message the ring did not take */
#define SMS_CLAIMED     UINT32_MAX      /* out_n while a writer copies its text in */

struct sms_kept {
	uint32_t seq;                   /* from 1, since the kernel started; 0: empty or being written */
	uint8_t tpid;
	bool cut;                       /* the frame carried less than the message said: not whole */
	bool answered;                  /* its delivery report has gone */
	uint16_t len;
	uint8_t pdu[SMS_PDU];
};

/* written by the modem's thread alone, but for `out`, which a sysctl fills while out_n is SMS_CLAIMED */
static struct {
	bool ready_want, ready_answered;
	uint64_t failed_ms;             /* when the ring last took no message, 0: it did */
	struct sms_kept box[SMS_BOX];
	uint32_t came, answered;
	uint32_t taken;                 /* the last text its reader says it has: written by the inbox sysctl */
	uint8_t out[SMS_BODY];
	uint32_t out_n;                 /* 0: nothing waits */
	uint32_t out_sent, out_noted;   /* handed to the CP; its words on them */
	uint8_t note[8];                /* the last word's first bytes: no number is in them */
	uint32_t note_n;
	bool smsc_want;
	uint32_t smsc_asks;
	uint64_t smsc_ms;
	uint8_t smsc[12];
	uint32_t smsc_n;                /* 0: not known yet */
} texts;

/* a text came: kept, its delivery report left to sms_tick(). One not answered yet that comes again is the same text */
static void
sms_came(const uint8_t *m, uint32_t k)
{
	uint32_t seq = texts.came + 1, have = k - 6, want = m[5];
	struct sms_kept *s = &texts.box[seq % SMS_BOX];

	for (uint32_t i = 0; i < SMS_BOX; i++) {
		struct sms_kept *b = &texts.box[i];

		if (b->seq != 0 && !b->answered && !b->cut && b->len == want && want <= have && memcmp(b->pdu, m + 6, want) == 0) {
			b->tpid = m[4];
			say("cp:   SMS IN: text %u came again before it was answered\n", b->seq);
			return;
		}
	}
	if (s->seq != 0 && !s->answered) {
		say("cp:   SMS IN: text %u is overwritten, not answered: the network has it still\n", s->seq);
	}
	__atomic_store_n(&s->seq, 0, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);        /* a reader sees it emptied before any of the new bytes */
	s->tpid = m[4];
	s->len = (uint16_t)(want < have ? want : have);
	if (s->len > sizeof(s->pdu)) {
		s->len = (uint16_t)sizeof(s->pdu);
	}
	s->cut = want > s->len;
	memcpy(s->pdu, m + 6, s->len);
	s->answered = false;
	texts.came = seq;
	__atomic_store_n(&s->seq, seq, __ATOMIC_RELEASE);
	say("cp:   SMS IN: text %u, %u bytes%s\n", seq, s->len, s->cut ? " (NOT whole)" : "");
}

/* one message of the group: m its k bytes after the header (fmt_received()) */
void
sms_received(uint8_t index, uint8_t type, const uint8_t *m, uint32_t k)
{
	if (index == 0x07 && type == 3) {
		if (!texts.ready_answered) {
			texts.ready_want = true;
		}
		if (texts.smsc_n == 0 && !texts.smsc_want) {
			texts.smsc_want = true;
			texts.smsc_asks = 0;
		}
	} else if (index == 0x0a && type == 2) {
		uint32_t l = k >= 1 ? m[0] : 0;

		if (l < 2 || l > sizeof(texts.smsc) - 1 || k < l + 1) {
			say("cp:   SMS: the answer about the service centre is no address (%u bytes)\n", k);
		} else if (texts.smsc_n == 0) {
			memcpy(texts.smsc, m, l + 1);
			__atomic_store_n(&texts.smsc_n, l + 1, __ATOMIC_RELEASE);
			texts.smsc_want = false;
			say("cp:   SMS: the SIM's service centre is known\n");
		}
	} else if (index == 0x01 && type == 3) {
		texts.note_n = k < sizeof(texts.note) ? k : (uint32_t)sizeof(texts.note);
		memcpy(texts.note, m, texts.note_n);
		__atomic_fetch_add(&texts.out_noted, 1, __ATOMIC_RELEASE);
		say("cp:   SMS OUT: the CP's word on a text sent (%u so far)\n", texts.out_noted);
	} else if (index == 0x02 && type == 3 && k >= 6) {
		if (m[0] == 2) {
			sms_came(m, k);
		} else {
			say("cp:   SMS IN: a message of type %u, not 3GPP's: not kept, not answered\n", m[0]);
		}
	}
}

static bool
sms_send(uint8_t index, uint8_t type, const uint8_t *data, uint32_t n)
{
	bool sent = fmt_send(SMS_GROUP, index, type, data, (uint16_t)n);

	texts.failed_ms = sent ? 0 : now_ms();
	return sent;
}

/* what waits to go to the CP, one message at a time; called from the modem's loop */
void
sms_tick(void)
{
	uint64_t now = now_ms();
	uint32_t n, taken = __atomic_load_n(&texts.taken, __ATOMIC_ACQUIRE);

	if (!cp.link || (texts.failed_ms != 0 && now - texts.failed_ms < SMS_AGAIN_MS)) {
		return;
	}
	if (texts.ready_want) {
		if (sms_send(0x07, 0x03, NULL, 0)) {
			texts.ready_want = false;
			texts.ready_answered = true;
		}
		return;
	}
	for (uint32_t i = 0; i < SMS_BOX; i++) {
		struct sms_kept *s = &texts.box[i];

		if (s->seq != 0 && s->seq <= taken && !s->answered) {
			const uint8_t report[5] = { 0x02, 0x00, 0x00, s->tpid, 0x00 };

			if (sms_send(0x06, 0x01, report, sizeof(report))) {
				s->answered = true;
				texts.answered++;
				say("cp:   SMS IN: text %u answered (%u so far)\n", s->seq, texts.answered);
			}
			return;
		}
	}
	if (texts.smsc_want && texts.ready_answered && (texts.smsc_asks == 0 || now - texts.smsc_ms > SMS_SMSC_MS)) {
		if (texts.smsc_asks == SMS_SMSC_ASKS) {
			texts.smsc_want = false;
			say("cp:   SMS: no service centre from the CP in %u asks: texts cannot be sent\n", SMS_SMSC_ASKS);
		} else {
			texts.smsc_asks++;
			texts.smsc_ms = now;
			(void)sms_send(0x0a, 0x02, NULL, 0);
		}
		return;
	}
	n = __atomic_load_n(&texts.out_n, __ATOMIC_ACQUIRE);
	if (n != 0 && n != SMS_CLAIMED) {
		/* not tried again if the ring does not take it: telephonyd tells its user that it was not sent, and a text that went
		 * out after that would go twice */
		bool sent = sms_send(0x01, 0x01, texts.out, n);

		if (sent) {
			texts.out_sent++;
		}
		say("cp:   SMS OUT: a text of %u bytes %s (%u so far)\n", n, sent ? "handed to the CP" : "NOT sent", texts.out_sent);
		bzero(texts.out, sizeof(texts.out));
		__atomic_store_n(&texts.out_n, 0, __ATOMIC_RELEASE);
	}
}

/* bytes as hex, for the sysctls' answers */
static void
sms_hex(char *s, size_t size, const uint8_t *p, uint32_t n)
{
	static const char digits[] = "0123456789abcdef";
	size_t off = 0;

	for (uint32_t i = 0; i < n && off + 3 <= size; i++) {
		s[off++] = digits[p[i] >> 4];
		s[off++] = digits[p[i] & 15];
	}
	s[off] = 0;
}

SYSCTL_DECL(_kern_hakios);

/*
 * The texts that came, one at a time: write the number of the last one had, read the oldest one after it as
 * "number cut length:hex", "" when there is none. The number written also says that the reader has the texts up to it, and only
 * then is the network answered for them. Root only by the handler's own check: without CTLFLAG_ANYBODY the kernel
 * asks that only of writes. A slot written while it is copied is seen by its number, and then nothing is given: the reader
 * asks again.
 */
static int
sms_inbox_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2, oidp)
	char s[2 * SMS_PDU + 40] = "";
	uint8_t pdu[SMS_PDU];
	uint32_t after = 0, best = 0, len, error;
	struct sms_kept *b = NULL;
	bool cut;

	if (!kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	if (req->newptr != USER_ADDR_NULL) {
		error = (uint32_t)SYSCTL_IN(req, &after, sizeof(after));
		if (error != 0) {
			return (int)error;
		}
		if (after <= __atomic_load_n(&texts.came, __ATOMIC_RELAXED) && after > __atomic_load_n(&texts.taken, __ATOMIC_RELAXED)) {
			__atomic_store_n(&texts.taken, after, __ATOMIC_RELEASE);
		}
	}
	for (uint32_t i = 0; i < SMS_BOX; i++) {
		uint32_t q = __atomic_load_n(&texts.box[i].seq, __ATOMIC_ACQUIRE);

		if (q > after && (best == 0 || q < best)) {
			best = q;
			b = &texts.box[i];
		}
	}
	if (b != NULL) {
		len = b->len > sizeof(pdu) ? (uint32_t)sizeof(pdu) : b->len;
		cut = b->cut;
		memcpy(pdu, b->pdu, len);
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		if (__atomic_load_n(&b->seq, __ATOMIC_RELAXED) == best) {
			int head = snprintf(s, sizeof(s), "%u %u %u:", best, cut ? 1u : 0u, len);

			sms_hex(s + head, sizeof(s) - (size_t)head, pdu, len);
		}
	}
	return SYSCTL_OUT(req, s, strlen(s) + 1);
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_sms_inbox, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    sms_inbox_sysctl, "A", "write the last text's number had, read the next: \"number cut length:hex\" (\"\": none)");

/*
 * A text to send: write the body of 04 01 EXEC (EBUSY while the last one waits), read "sent noted:hex": the texts handed to
 * the CP, its words on them, the last word's first bytes. Root only.
 */
static int
sms_send_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2, oidp)
	uint8_t b[SMS_BODY];
	char s[64];
	int head;

	if (!kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	if (req->newptr != USER_ADDR_NULL) {
		size_t n = req->newlen;
		uint32_t idle = 0;
		int error;

		if (n < 5 || n > sizeof(b)) {
			return EINVAL;
		}
		error = SYSCTL_IN(req, b, n);
		if (error != 0) {
			return error;
		}
		if (b[3] != n - 4) {
			return EINVAL;          /* the length byte says what follows it */
		}
		if (!__atomic_compare_exchange_n(&texts.out_n, &idle, SMS_CLAIMED, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
			return EBUSY;
		}
		memcpy(texts.out, b, n);
		__atomic_store_n(&texts.out_n, (uint32_t)n, __ATOMIC_RELEASE);
	}
	head = snprintf(s, sizeof(s), "%u %u:", texts.out_sent, __atomic_load_n(&texts.out_noted, __ATOMIC_ACQUIRE));
	sms_hex(s + head, sizeof(s) - (size_t)head, texts.note, texts.note_n);
	return SYSCTL_OUT(req, s, strlen(s) + 1);
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_sms_send, CTLTYPE_OPAQUE | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    sms_send_sysctl, "S", "write a 04 01 body to send a text; read \"sent noted:hex\" (the CP's last word)");

/* the SIM's service centre, hex, its length first; "" until the CP has given it. The operator's address, not a person's */
static int
sms_smsc_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2, oidp)
	char s[2 * sizeof(texts.smsc) + 1];

	sms_hex(s, sizeof(s), texts.smsc, __atomic_load_n(&texts.smsc_n, __ATOMIC_ACQUIRE));
	return SYSCTL_OUT(req, s, strlen(s) + 1);
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_smsc, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    sms_smsc_sysctl, "A", "the SIM's SMS service centre, hex, its length first (\"\": not known yet)");
