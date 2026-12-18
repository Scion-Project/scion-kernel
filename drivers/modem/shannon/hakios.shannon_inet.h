/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.shannon_inet.h: the small pieces of Internet and operator text the Galaxy S9's modem driver reads and makes.
 * Plain C over bytes: no kernel, no state; included by the driver and by its host tests
 * (tools/modem/shannon-codec-test.sh).
 *   - the Internet checksum (RFC 1071), begun from a partial sum (a UDP pseudo-header's);
 *   - an IPv4 address written A.B.C.D (cp_ping=): four numbers of at most three digits and at most 255;
 *   - an access point name (cp_apn=): letters, digits, '.' and '-' only;
 *   - the operator code in the CP's "serving network" message: the first run of 5 or 6 digits (the country's and the
 *     network's numbers, the same for everyone on that network).
 * Owns nothing at run time. Must not: log, allocate, keep anything.
 */
#ifndef HAKIOS_SHANNON_INET_H
#define HAKIOS_SHANNON_INET_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* the Internet checksum over n bytes, begun with sum */
static inline uint16_t
shannon_ip_sum(const uint8_t *p, uint32_t n, uint32_t sum)
{
	for (uint32_t i = 0; i + 1 < n; i += 2) {
		sum += (uint32_t)p[i] << 8 | p[i + 1];
	}
	if (n & 1) {
		sum += (uint32_t)p[n - 1] << 8;
	}
	while (sum >> 16) {
		sum = (sum & 0xffff) + (sum >> 16);
	}
	return (uint16_t)~sum;
}

/* "A.B.C.D" (text ended within text_bytes) into a[4]: true for four numbers of at most 255. The numbers are written into
 * a as they are read, also when the text turns out not to be an address. (good: the text was given at all) */
static inline bool
shannon_ipv4_parse(char *text, uint32_t text_bytes, bool good, uint8_t a[4])
{
	uint32_t part = 0, value = 0, digits = 0;

	text[text_bytes - 1] = 0;
	for (uint32_t i = 0; good; i++) {
		char c = text[i];

		if (c >= '0' && c <= '9') {
			value = value * 10 + (uint32_t)(c - '0');
			good = ++digits <= 3 && value <= 255;
		} else if (((c == '.' && part < 3) || (c == 0 && part == 3)) && digits != 0) {
			a[part++] = (uint8_t)value;
			value = digits = 0;
			if (c == 0) {
				break;
			}
		} else {
			good = false;
		}
	}
	return good && part == 4;
}

/* an address this driver will send to: not 0.x, not loopback, not multicast or above */
static inline bool
shannon_ipv4_host(const uint8_t a[4])
{
	return a[0] != 0 && a[0] != 127 && a[0] < 224;
}

/* an access point name: letters, digits, '.' and '-' only (an empty one is one) */
static inline bool
shannon_apn_valid(const char *apn)
{
	for (uint32_t i = 0; apn[i] != 0; i++) {
		char c = apn[i];

		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-')) {
			return false;
		}
	}
	return true;
}

/* the first run of 5 or 6 digits in m[from..n) into code[8], ended; its length, 0 for none */
static inline uint32_t
shannon_operator_code(const uint8_t *m, uint32_t from, uint32_t n, char code[8])
{
	uint32_t k = 0;

	for (uint32_t i = from; i < n && k == 0; i++) {
		uint32_t d = 0;

		while (i + d < n && d < 6 && m[i + d] >= '0' && m[i + d] <= '9') {
			d++;
		}
		if (d >= 5) {
			memcpy(code, m + i, d);
			k = d;
		}
	}
	code[k] = 0;
	return k;
}

#endif /* HAKIOS_SHANNON_INET_H */
