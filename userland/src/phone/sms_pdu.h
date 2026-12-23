/* SPDX-License-Identifier: MIT-0 */
/*
 * sms_pdu.h: a text message between the form it has on the air and UTF-8: what comes (SMS-DELIVER), delivery reports
 * (SMS-STATUS-REPORT), and what is sent (SMS-SUBMIT), in parts if it is long. The same for every modem.
 * Sources: 3GPP TS 23.040 (the messages; 9.2.3.24.1 and .8 the parts of a long one), 23.038 (the alphabets).
 * Host test: tools/phone-test.sh.
 */
#ifndef SCION_SMS_PDU_H
#define SCION_SMS_PDU_H

#include <stdbool.h>
#include <stdint.h>

#define SMS_TPDU                164u            /* the longest one that is made */
#define SMS_PARTS               20u             /* what is sent goes in so many at most */
#define SMS_ADDRESS             48u
#define SMS_TEXT                564u            /* one part in UTF-8: 160 characters of up to 3 bytes, with room */

enum sms_kind {
	SMS_BROKEN,
	SMS_A_TEXT,
	SMS_A_REPORT,                           /* of a text this phone sent */
	SMS_SILENT,                             /* "type 0" and kin: taken, never shown (23.040, 9.2.3.9) */
	SMS_NOT_TEXT,                           /* data for a program: MMS notifications, visual voice mail, the card's */
};

struct sms_in {
	enum sms_kind kind;
	char from[SMS_ADDRESS];                 /* a number, or a name in UTF-8; of a report: whom the text went to */
	int64_t time;                           /* the service centre's, seconds since 1970, 0 not known */
	char text[SMS_TEXT];
	uint8_t parts, part;                    /* 1, 1: whole. `part` counts from 1 */
	uint16_t together;                      /* the same in all parts of one text from one sender */
	uint8_t reference, status;              /* a report's; status below 0x20: it arrived; 0x20 to 0x3f: still trying */
};

/* pdu: the service centre's address first, as modems hand it over */
void sms_read(const uint8_t *pdu, uint32_t n, struct sms_in *out);

/* how many parts a text goes in; 0: it cannot be sent (empty, no UTF-8, too long) */
uint32_t sms_parts(const char *text);

/* part `part` (from 1) of it for `number`: '+' and digits. How long it is, 0: not possible */
uint32_t sms_write(const char *number, const char *text, uint32_t part, uint8_t together, bool report, uint8_t out[SMS_TPDU]);

#endif /* SCION_SMS_PDU_H */
