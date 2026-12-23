/* SPDX-License-Identifier: MIT-0 */
/* sms_pdu.c: see sms_pdu.h */
#include <stddef.h>
#include <string.h>
#include "sms_pdu.h"

#define ESCAPE          0x1bu
#define NOT_A_CHARACTER 0xfffdu

/* 23.038, 6.2.1: the default alphabet */
static const uint16_t gsm[128] = {
	'@', 0xa3, '$', 0xa5, 0xe8, 0xe9, 0xf9, 0xec, 0xf2, 0xc7, '\n', 0xd8, 0xf8, '\r', 0xc5, 0xe5,
	0x394, '_', 0x3a6, 0x393, 0x39b, 0x3a9, 0x3a0, 0x3a8, 0x3a3, 0x398, 0x39e, ESCAPE, 0xc6, 0xe6, 0xdf, 0xc9,
	' ', '!', '"', '#', 0xa4, '%', '&', '\'', '(', ')', '*', '+', ',', '-', '.', '/',
	'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', ':', ';', '<', '=', '>', '?',
	0xa1, 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O',
	'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z', 0xc4, 0xd6, 0xd1, 0xdc, 0xa7,
	0xbf, 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o',
	'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z', 0xe4, 0xf6, 0xf1, 0xfc, 0xe0,
};

/* ... and 6.2.1.1, what follows the escape */
static const struct {
	uint8_t code;
	uint16_t is;
} more[] = { { 0x0a, '\f' }, { 0x14, '^' }, { 0x28, '{' }, { 0x29, '}' }, { 0x2f, '\\' }, { 0x3c, '[' }, { 0x3d, '~' }, { 0x3e, ']' },
	{ 0x40, '|' }, { 0x65, 0x20ac } };

/* ---- UTF-8 ---- */

static uint32_t
put_utf8(char *out, uint32_t at, uint32_t room, uint32_t c)
{
	uint32_t n = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;

	if (c == 0 || at + n >= room) {                 /* (a 0 would end the text for everybody after us) */
		return at;
	}
	if (n == 1) {
		out[at] = (char)c;
	} else {
		static const uint8_t first[] = { 0, 0, 0xc0, 0xe0, 0xf0 };

		out[at] = (char)(first[n] | c >> 6 * (n - 1));
		for (uint32_t i = 1; i < n; i++) {
			out[at + i] = (char)(0x80 | (c >> 6 * (n - 1 - i) & 0x3f));
		}
	}
	return at + n;
}

/* the next character; 0 at the end, 0xffffffff for what is not UTF-8 */
static uint32_t
next_utf8(const char **s)
{
	const uint8_t *p = (const uint8_t *)*s;
	static const uint32_t least[] = { 0, 0, 0x80, 0x800, 0x10000 };
	uint32_t n = p[0] < 0x80 ? 1 : (p[0] & 0xe0) == 0xc0 ? 2 : (p[0] & 0xf0) == 0xe0 ? 3 : (p[0] & 0xf8) == 0xf0 ? 4 : 0;
	uint32_t c = n == 1 ? p[0] : n == 2 ? p[0] & 0x1fu : n == 3 ? p[0] & 0x0fu : p[0] & 7u;

	if (n == 0) {
		return UINT32_MAX;
	}
	for (uint32_t i = 1; i < n; i++) {
		if ((p[i] & 0xc0) != 0x80) {
			return UINT32_MAX;
		}
		c = c << 6 | (p[i] & 0x3f);
	}
	if (c < least[n] || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) {
		return UINT32_MAX;
	}
	*s += c == 0 ? 0 : n;
	return c;
}

/* ---- the 7-bit alphabet ---- */

/* the code of a character, | 0x100 if the escape goes before it; -1: it has none */
static int
gsm_of(uint32_t c)
{
	for (int i = 0; i < 128; i++) {
		if (gsm[i] == c && i != (int)ESCAPE) {
			return i;
		}
	}
	for (size_t i = 0; i < sizeof(more) / sizeof(more[0]); i++) {
		if (more[i].is == c) {
			return more[i].code | 0x100;
		}
	}
	return -1;
}

static uint8_t
septet(const uint8_t *p, uint32_t i)
{
	uint32_t bit = i * 7, two = p[bit / 8];

	if (bit % 8 > 1) {
		two |= (uint32_t)p[bit / 8 + 1] << 8;
	}
	return two >> bit % 8 & 0x7f;
}

static void
put_septet(uint8_t *p, uint32_t i, uint8_t code)
{
	uint32_t bit = i * 7;

	p[bit / 8] |= (uint8_t)(code << bit % 8);
	if (bit % 8 > 1) {
		p[bit / 8 + 1] |= (uint8_t)(code >> (8 - bit % 8));
	}
}

static uint32_t
read_gsm(const uint8_t *p, uint32_t from, uint32_t to, char *out, uint32_t room)
{
	uint32_t at = 0;

	for (uint32_t i = from; i < to; i++) {
		uint8_t code = septet(p, i);
		uint32_t c = gsm[code];

		if (code == ESCAPE) {
			if (++i >= to) {
				break;
			}
			code = septet(p, i);
			c = code == ESCAPE ? ' ' : gsm[code];           /* (not known after an escape: as if there was none) */
			for (size_t k = 0; k < sizeof(more) / sizeof(more[0]); k++) {
				c = more[k].code == code ? more[k].is : c;
			}
		}
		at = put_utf8(out, at, room, c);
	}
	out[at] = 0;
	return at;
}

static uint32_t
read_ucs2(const uint8_t *p, uint32_t n, char *out, uint32_t room)
{
	uint32_t at = 0;

	for (uint32_t i = 0; i + 2 <= n; i += 2) {
		uint32_t c = (uint32_t)p[i] << 8 | p[i + 1];

		if (c >= 0xd800 && c < 0xdc00 && i + 4 <= n && (p[i + 2] & 0xfc) == 0xdc) {
			c = 0x10000 + ((c & 0x3ff) << 10) + ((uint32_t)(p[i + 2] & 3) << 8 | p[i + 3]);
			i += 2;
		} else if (c >= 0xd800 && c < 0xe000) {
			c = NOT_A_CHARACTER;
		}
		at = put_utf8(out, at, room, c);
	}
	out[at] = 0;
	return at;
}

/* ---- what comes ---- */

/* an address of a message: how many bytes it takes, 0 if it does not fit in what is there */
static uint32_t
read_address(const uint8_t *p, uint32_t n, char out[SMS_ADDRESS])
{
	static const char digit[] = "0123456789*#abc";
	uint32_t digits = n > 1 ? p[0] : 0, bytes = (digits + 1) / 2, at = 0;

	if (n < 2 || digits > 20 || n < 2 + bytes) {
		return 0;
	}
	if ((p[1] & 0x70) == 0x50) {                    /* a name */
		read_gsm(p + 2, 0, digits * 4 / 7, out, SMS_ADDRESS);
		return 2 + bytes;
	}
	if ((p[1] & 0x70) == 0x10 && digits != 0) {
		out[at++] = '+';
	}
	for (uint32_t i = 0; i < digits; i++) {
		uint8_t d = p[2 + i / 2] >> (i % 2 != 0 ? 4 : 0) & 15;

		if (d == 15) {
			break;
		}
		out[at++] = digit[d];
	}
	out[at] = 0;
	return 2 + bytes;
}

static int64_t
read_time(const uint8_t t[7])
{
	uint32_t v[6];
	int64_t days, y, m, zone;

	for (uint32_t i = 0; i < 6; i++) {
		v[i] = (t[i] & 15u) * 10 + (t[i] >> 4);
		if ((t[i] & 15) > 9 || t[i] >> 4 > 9) {
			return 0;
		}
	}
	if (v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > 31 || v[3] > 23 || v[4] > 59 || v[5] > 59) {
		return 0;
	}
	zone = (t[6] & 7) * 10 + (t[6] >> 4);           /* quarters of an hour; the bit 8 is the minus */
	/* days since 1970 of a day of the years 2000 to 2099, counted from March so that the leap day is a year's last */
	y = 2000 + v[0] - (v[1] <= 2);
	m = (v[1] + 9) % 12;
	days = 365 * y + y / 4 - y / 100 + y / 400 + (153 * m + 2) / 5 + v[2] - 1 - 719468;
	return days * 86400 + v[3] * 3600 + v[4] * 60 + v[5] - ((t[6] & 8) != 0 ? -zone : zone) * 900;
}

/* what stands before the text: is it one of several, is it for a program? false: it makes no sense */
static bool
read_head(const uint8_t *h, uint32_t n, struct sms_in *out)
{
	uint32_t at = 0;

	while (at + 2 <= n) {
		uint32_t length = h[at + 1];
		const uint8_t *v = h + at + 2;

		if (at + 2 + length > n) {
			return false;
		}
		if ((h[at] == 0 && length == 3) || (h[at] == 8 && length == 4)) {
			uint8_t parts = v[length - 2], part = v[length - 1];

			if (parts != 0 && part != 0 && part <= parts) {         /* (else: read as if it was whole, 9.2.3.24.1) */
				out->parts = parts;
				out->part = part;
				out->together = h[at] == 0 ? v[0] : (uint16_t)(v[0] << 8 | v[1]);
			}
		} else if (h[at] == 4 || h[at] == 5 || (h[at] >= 0x70 && h[at] <= 0x7f)) {
			out->kind = SMS_NOT_TEXT;                               /* (a port, or the card's own) */
		}
		at += 2 + length;
	}
	return true;
}

void
sms_read(const uint8_t *pdu, uint32_t n, struct sms_in *out)
{
	const uint8_t *p, *ud;
	uint32_t at, length, bytes, head = 0;
	uint8_t first, pid, dcs;
	enum { SEVEN, EIGHT, UCS2 } alphabet;

	memset(out, 0, sizeof(*out));
	out->parts = out->part = 1;
	if (n < 2 || pdu[0] > 12 || n < 2u + pdu[0]) {
		return;
	}
	p = pdu + 1 + pdu[0];
	n -= 1u + pdu[0];
	first = p[0];
	if ((first & 3) == 2) {                         /* a report */
		at = n > 2 ? read_address(p + 2, n - 2, out->from) : 0;
		if (at == 0 || n < 2 + at + 15) {
			return;
		}
		out->reference = p[1];
		out->time = read_time(p + 2 + at + 7);
		out->status = p[2 + at + 14];
		out->kind = SMS_A_REPORT;
		return;
	}
	if ((first & 3) != 0 || (at = read_address(p + 1, n - 1, out->from)) == 0 || n < 1 + at + 10) {
		return;
	}
	at += 1;
	pid = p[at];
	dcs = p[at + 1];
	out->time = read_time(p + at + 2);
	length = p[at + 9];
	ud = p + at + 10;
	n -= at + 10;
	if ((dcs & 0xc0) == 0 || (dcs & 0xc0) == 0x40) {
		alphabet = (dcs >> 2 & 3) == 1 ? EIGHT : (dcs >> 2 & 3) == 2 ? UCS2 : SEVEN;
		if ((dcs & 0x20) != 0) {
			alphabet = EIGHT;               /* (compressed: nobody sends it, nothing here can read it) */
		}
	} else {
		alphabet = (dcs & 0xf0) == 0xe0 ? UCS2 : (dcs & 0xf4) == 0xf4 ? EIGHT : SEVEN;
	}
	bytes = alphabet == SEVEN ? (length * 7 + 7) / 8 : length;
	if (bytes > n || bytes > 140) {
		return;
	}
	out->kind = pid == 0x40 ? SMS_SILENT : alphabet == EIGHT || pid >= 0x7c ? SMS_NOT_TEXT : SMS_A_TEXT;
	if ((first & 0x40) != 0) {
		if (bytes == 0 || (head = ud[0] + 1u) > bytes || !read_head(ud + 1, ud[0], out)) {
			out->kind = SMS_BROKEN;
			return;
		}
	}
	if (alphabet == SEVEN) {
		read_gsm(ud, (head * 8 + 6) / 7, length, out->text, SMS_TEXT);
	} else if (alphabet == UCS2) {
		read_ucs2(ud + head, bytes - head, out->text, SMS_TEXT);
	}
}

/* ---- what is sent ---- */

/* Where part `want` of the text begins and ends. True: that part is there. All of them are gone through: a character is never cut */
struct cut {
	const char *from, *to;
	bool ucs2;
	uint32_t parts;
};

static bool
cut_text(const char *text, uint32_t want, struct cut *cut)
{
	const char *s = text;
	uint32_t c, units = 0, used = 0, most;

	cut->ucs2 = false;
	cut->parts = 0;
	cut->from = cut->to = NULL;
	while ((c = next_utf8(&s)) != 0) {
		int code;

		if (c == UINT32_MAX) {
			return false;
		}
		code = gsm_of(c);
		cut->ucs2 = cut->ucs2 || code < 0;
		units += code >= 0x100 ? 2 : 1;
	}
	if (cut->ucs2) {
		units = 0;
		for (s = text; (c = next_utf8(&s)) != 0;) {
			units += c >= 0x10000 ? 2 : 1;
		}
	}
	if (units == 0) {
		return false;
	}
	most = cut->ucs2 ? (units <= 70 ? 70 : 67) : units <= 160 ? 160 : 153;
	cut->parts = 1;
	s = text;
	cut->from = want == 1 ? text : NULL;
	for (;;) {
		const char *before = s;
		uint32_t size;

		if ((c = next_utf8(&s)) == 0) {
			break;
		}
		size = cut->ucs2 ? (c >= 0x10000 ? 2 : 1) : gsm_of(c) >= 0x100 ? 2 : 1;
		if (used + size > most) {
			if (cut->parts == want) {
				cut->to = before;
			}
			cut->parts++;
			used = 0;
			if (cut->parts == want) {
				cut->from = before;
			}
		}
		used += size;
	}
	if (cut->parts == want) {
		cut->to = s;
	}
	return cut->parts <= SMS_PARTS && cut->to != NULL;
}

uint32_t
sms_parts(const char *text)
{
	struct cut cut;

	return cut_text(text, 1, &cut) ? cut.parts : 0;
}

uint32_t
sms_write(const char *number, const char *text, uint32_t part, uint8_t together, bool report, uint8_t out[SMS_TPDU])
{
	bool abroad = number[0] == '+';
	const char *digits = number + abroad;
	size_t n = strlen(digits);
	struct cut cut;
	uint32_t at = 0, head, units = 0, c;
	uint8_t *ud;

	if (n < 1 || n > 20 || strspn(digits, "0123456789") != n || !cut_text(text, part, &cut)) {
		return 0;
	}
	memset(out, 0, SMS_TPDU);
	head = cut.parts > 1 ? 6 : 0;
	out[at++] = (uint8_t)(0x01 | (head != 0 ? 0x40 : 0) | (report ? 0x20 : 0));
	out[at++] = 0;                                  /* (its number: the modem or the network gives it) */
	out[at++] = (uint8_t)n;
	out[at++] = abroad ? 0x91 : 0x81;
	for (size_t i = 0; i < n; i++) {
		out[at + i / 2] |= (uint8_t)((digits[i] - '0') << (i % 2 != 0 ? 4 : 0));
	}
	if (n % 2 != 0) {
		out[at + n / 2] |= 0xf0;
	}
	at += (uint32_t)(n + 1) / 2;
	out[at++] = 0;
	out[at++] = cut.ucs2 ? 8 : 0;
	ud = out + at + 1;
	if (head != 0) {
		const uint8_t h[6] = { 5, 0, 3, together, (uint8_t)cut.parts, (uint8_t)part };

		memcpy(ud, h, 6);
		units = cut.ucs2 ? 6 : 7;               /* (six bytes and one bit to the next seventh) */
	}
	for (const char *s = cut.from; s < cut.to;) {
		c = next_utf8(&s);
		if (cut.ucs2) {
			uint32_t two[2] = { c, 0 }, k = 1;

			if (c >= 0x10000) {
				two[0] = 0xd800 | (c - 0x10000) >> 10;
				two[1] = 0xdc00 | ((c - 0x10000) & 0x3ff);
				k = 2;
			}
			for (uint32_t i = 0; i < k; i++) {
				ud[units++] = (uint8_t)(two[i] >> 8);
				ud[units++] = (uint8_t)two[i];
			}
		} else {
			int code = gsm_of(c);

			if (code >= 0x100) {
				put_septet(ud, units++, ESCAPE);
			}
			put_septet(ud, units++, (uint8_t)(code & 0x7f));
		}
	}
	out[at] = (uint8_t)units;
	return at + 1 + (cut.ucs2 ? units : (units * 7 + 7) / 8);
}
