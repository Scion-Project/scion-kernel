/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/modem/shannon_codec_test.c: the Galaxy S9 modem driver's three codecs on a computer, under the address and
 * undefined-behaviour sanitizers (tools/modem/shannon-codec-test.sh builds it, then builds it again against each of
 * a list of deliberately wrong copies of the headers, every one of which must fail):
 *   drivers/modem/shannon/hakios.shannon_sipc.h   the shared memory's layout, the rings, SIPC5 frames
 *   drivers/modem/shannon/hakios.shannon_toc.h    RADIO's table of contents, the image's memory table, CRC-32
 *   drivers/modem/shannon/hakios.shannon_inet.h   the Internet checksum, A.B.C.D, access point names, operator codes
 * The expected bytes are written out by hand from the formats the headers describe, not computed by the code under test.
 * usage: shannon_codec_test
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hakios.shannon_sipc.h"
#include "hakios.shannon_toc.h"
#include "hakios.shannon_inet.h"

static unsigned checks, failed;

#define CHECK(cond) do {                                                                \
	checks++;                                                                       \
	if (!(cond)) {                                                                  \
		failed++;                                                               \
		if (failed <= 40) {                                                     \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                       \
	}                                                                               \
} while (0)

static void
put32(uint8_t *p, uint32_t v)
{
	memcpy(p, &v, 4);
}

/* ---- sipc ---- */

static void
test_sipc_header(void)
{
	static const uint8_t f4[] = { 0xf8, 235, 0x10, 0x00, 0xaa, 0xbb };
	static const uint8_t f6[] = { 0xfa, 245, 0x34, 0x12, 0x01, 0x00 };
	static const uint8_t f5[] = { 0xfb, 245, 0x08, 0x00, 0x80 };
	static const uint8_t f6top[] = { 0xfa, 245, 0x00, 0x01, 0x02, 0x80 };
	static const uint8_t junk[] = { 0x7a, 1, 2, 3 };

	CHECK(shannon_sipc_hdr_len(f4, sizeof(f4)) == 4);
	CHECK(shannon_sipc_hdr_len(f6, sizeof(f6)) == 6);
	CHECK(shannon_sipc_hdr_len(f5, sizeof(f5)) == 5);
	CHECK(shannon_sipc_hdr_len(f6, 0) == 4);                /* nothing read of an empty frame */
	CHECK(shannon_sipc_is_frame(f4) && shannon_sipc_is_frame(f6) && shannon_sipc_is_frame(f5));
	CHECK(!shannon_sipc_is_frame(junk));
	CHECK(shannon_sipc_total(f4, 4) == 0x0010);
	CHECK(shannon_sipc_total(f6, 6) == 0x00011234);
	CHECK(shannon_sipc_total(f6, 4) == 0x1234);             /* a 4-byte header reads 16 bits only */
	CHECK(shannon_sipc_total(f6top, 6) == 0x80020100u);
}

static void
test_sipc_frames(void)
{
	static const uint8_t data[2] = { 0x01, 0x00 };
	/* low power mode: 0xF8, channel 235, length 4+9=13, message length 9, sequence 7, 0, group 1, number 7, type 1, data */
	static const uint8_t want_fmt[13] = { 0xf8, 235, 13, 0, 9, 0, 7, 0, 0x01, 0x07, 0x01, 0x01, 0x00 };
	/* an RFS answer: 0xF8, channel 245, 4+6+3, length 9 in 32 bits, command 2, id 0x44, body */
	static const uint8_t body[3] = { 1, 2, 3 };
	static const uint8_t want_rfs[13] = { 0xf8, 245, 13, 0, 9, 0, 0, 0, 0x02, 0x44, 1, 2, 3 };
	static const uint8_t want_boot[8] = { 0xfc, 215, 8, 0, 0x0d, 0x90, 0x00, 0x00 };
	uint8_t frame[64];
	uint8_t big[4 + 7 + 150], apn[150];

	memset(frame, 0xee, sizeof(frame));
	CHECK(shannon_sipc_fmt_frame(frame, 7, 0x01, 0x07, 0x01, data, 2) == 13);
	CHECK(memcmp(frame, want_fmt, 13) == 0);
	CHECK(frame[13] == 0xee);                               /* nothing written past it */
	CHECK(shannon_sipc_fmt_frame(frame, 255, 0x0a, 0x01, 0x02, NULL, 0) == 11);
	CHECK(frame[2] == 11 && frame[4] == 7 && frame[6] == 255 && frame[8] == 0x0a && frame[10] == 0x02);
	memset(big, 0, sizeof(big));
	memset(apn, 'a', sizeof(apn));
	CHECK(shannon_sipc_fmt_frame(big, 1, 0x0d, 0x01, 0x03, apn, 150) == 161);
	CHECK(big[2] == 161 && big[3] == 0 && big[4] == 157 && big[5] == 0 && big[11] == 'a' && big[160] == 'a');

	memset(frame, 0xee, sizeof(frame));
	CHECK(shannon_sipc_rfs_frame(frame, 0x02, 0x44, body, 3) == 13);
	CHECK(memcmp(frame, want_rfs, 13) == 0);
	CHECK(frame[13] == 0xee);
	CHECK(shannon_sipc_rfs_frame(frame, 0x11, 9, NULL, 0) == 10 && frame[4] == 6 && frame[8] == 0x11 && frame[9] == 9);

	shannon_sipc_boot_frame(frame, 0x0000900d);
	CHECK(memcmp(frame, want_boot, 8) == 0);
	CHECK(shannon_sipc_is_boot_frame(frame));
	frame[1] = 235;
	CHECK(!shannon_sipc_is_boot_frame(frame));
	frame[1] = 215;
	frame[0] = 0x7c;
	CHECK(!shannon_sipc_is_boot_frame(frame));
}

static void
test_sipc_layout(void)
{
	uint32_t buffers = SBD_BUFFERS, table = SBD_DESC + SBD_GLOBAL_BYTES + 2 * 2 * 2 * (uint32_t)NRINGS;

	CHECK(NRINGS == 9);
	CHECK(ring_cfgs[RING_RFS].ch == CH_RFS && strcmp(ring_cfgs[RING_RFS].name, "rfs0") == 0);
	CHECK(ring_cfgs[1].ch == CH_FMT);                       /* fmt_send's ring */
	CHECK(ring_cfgs[RING_HIPRIO].ch == CH_PDP0 && ring_cfgs[RING_HIPRIO].dl_size >= 64);
	CHECK(ring_cfgs[RING_DATA].ch == 11 && ring_cfgs[RING_DATA].dl_size == 8);  /* the zero-copy ring holds addresses */
	for (uint32_t i = 0; i < NRINGS; i++) {
		buffers += (uint32_t)ring_cfgs[i].ul_len * ring_cfgs[i].ul_size + (uint32_t)ring_cfgs[i].dl_len * ring_cfgs[i].dl_size;
		table += 8u * ring_cfgs[i].ul_len + 8u * ring_cfgs[i].dl_len;
		CHECK(ring_cfgs[i].ul_len >= 2 && ring_cfgs[i].dl_len >= 2);
	}
	CHECK(table <= SBD_BUFFERS);                            /* the table and its arrays stay in the first 64 KB */
	CHECK(buffers <= CP_IPC_BYTES);                         /* the buffers inside the IPC memory */
	CHECK(SBD_GLOBAL_BYTES == 12 + 32 * 16 + 32 * 2 * 20);
	CHECK(IPC_RAW_TX_BUF + IPC_RAW_TX_BYTES <= IPC_RAW_RX_BUF && IPC_RAW_RX_BUF + IPC_RAW_RX_BYTES <= CP_IPC_BYTES);
	CHECK(zc_offset(0) == CP_IPC_BYTES + 64);
	CHECK(zc_offset(1) - zc_offset(0) == 4096);
	CHECK((uint32_t)ring_cfgs[RING_DATA].dl_len * ZMB_CELL <= ZMB_BYTES);
	CHECK(MAGIC_BOOT == 0x424f4f54u);                       /* "BOOT" */
}

/* ---- toc ---- */

static void
entry(uint8_t *head, uint32_t i, const char *name, uint32_t offset, uint32_t address, uint32_t size)
{
	memset(head + 32 * i, 0, 32);
	memcpy(head + 32 * i, name, strlen(name) < 12 ? strlen(name) : 12);
	put32(head + 32 * i + 12, offset);
	put32(head + 32 * i + 16, address);
	put32(head + 32 * i + 20, size);
	put32(head + 32 * i + 24, 0x12345678u);
	put32(head + 32 * i + 28, i);
}

static void
test_toc(void)
{
	static uint8_t head[4096];
	struct toc_entry toc[SHANNON_TOC_MAX];
	const struct toc_entry *boot, *mainx;
	uint32_t n, t, a, s;
	const uint64_t size = 64u << 20;

	CHECK(shannon_crc32((const uint8_t *)"123456789", 9) == 0xcbf43926u);
	CHECK(shannon_crc32((const uint8_t *)"", 0) == 0);
	CHECK(shannon_crc32((const uint8_t *)"a", 1) == 0xe8b7be43u);

	memset(head, 0, sizeof(head));
	entry(head, 0, "TOC", 0, 0, 0x200);
	entry(head, 1, "BOOT", 0x200, 0x40000000u, 0x8000);
	entry(head, 2, "MAIN", 0x10000, 0x40010000u, 0x400000);
	entry(head, 3, "NV", 0, 0x44900000u, 0x100000);
	entry(head, 4, "OFFSETXXXXXXYY", 0, 0, 0);              /* a name of 12 bytes, unended */
	n = shannon_toc_parse(head, toc, SHANNON_TOC_MAX);
	CHECK(n == 5);
	CHECK(strcmp(toc[4].name, "OFFSETXXXXX") == 0);         /* ended in its last byte */
	CHECK(toc[1].offset == 0x200 && toc[1].address == 0x40000000u && toc[1].size == 0x8000 && toc[1].crc == 0x12345678u);
	boot = shannon_toc_find(toc, n, "BOOT");
	mainx = shannon_toc_find(toc, n, "MAIN");
	CHECK(boot == &toc[1] && mainx == &toc[2]);
	CHECK(shannon_toc_find(toc, n, "VSS") == NULL);
	CHECK(shannon_toc_find(toc, n, "BOO") == NULL);
	CHECK(shannon_toc_usable(toc, n, boot, mainx, size));
	CHECK(!shannon_toc_usable(toc, n, boot, NULL, size));
	CHECK(!shannon_toc_usable(toc, n, boot, mainx, 0x10000 + 0x400000 - 1));   /* MAIN past the partition */
	toc[1].size = 0x10000;                                  /* BOOT exactly up to MAIN: still loadable */
	CHECK(shannon_toc_usable(toc, n, boot, mainx, size));
	toc[1].size = 0x10001;                                  /* BOOT into MAIN */
	CHECK(!shannon_toc_usable(toc, n, boot, mainx, size));
	toc[1].size = 0x8000;
	toc[1].address = 0x40000004u;
	CHECK(!shannon_toc_usable(toc, n, boot, mainx, size));
	toc[1].address = 0x40000000u;
	toc[2].size = CP_IPC_OFFSET - 0x10000 + 1;              /* MAIN into the IPC memory */
	CHECK(!shannon_toc_usable(toc, n, boot, mainx, (uint64_t)1 << 32));
	toc[2].size = 0x400000;
	memcpy(toc[0].name, "TOD", 4);
	CHECK(!shannon_toc_usable(toc, n, boot, mainx, size));
	CHECK(!shannon_toc_usable(toc, 0, boot, mainx, size));

	memset(head, 0, sizeof(head));
	CHECK(shannon_toc_parse(head, toc, SHANNON_TOC_MAX) == 0);
	for (uint32_t i = 0; i < SHANNON_TOC_MAX; i++) {
		entry(head, i, "X", i, i, i);
	}
	CHECK(shannon_toc_parse(head, toc, SHANNON_TOC_MAX) == SHANNON_TOC_MAX);

	/* the memory table, 0xA0 into BOOT at 0x200: "MEM1", sizes, count 2, (tag, offset, size) */
	memset(head, 0, sizeof(head));
	put32(head + 0x2a0, 0x4d454d31u);
	put32(head + 0x2a0 + 12, 2);
	put32(head + 0x2a0 + 16, 0x00435020u);                  /* " CP" */
	put32(head + 0x2a0 + 20, 0);
	put32(head + 0x2a0 + 24, 0x7900000u);
	put32(head + 0x2a0 + 28, 0x00495043u);                  /* "IPC" */
	put32(head + 0x2a0 + 32, CP_IPC_OFFSET);
	put32(head + 0x2a0 + 36, CP_IPC_BYTES);
	CHECK(shannon_toc_memtable(head, sizeof(head), 0x200) == 2);
	shannon_toc_memtable_entry(head, 0x200, 1, &t, &a, &s);
	CHECK(t == 0x00495043u && a == CP_IPC_OFFSET && s == CP_IPC_BYTES);
	CHECK(!shannon_toc_memtable_ipc_moved(t, a, s));
	CHECK(shannon_toc_memtable_ipc_moved(t, a + 0x1000, s));
	CHECK(shannon_toc_memtable_ipc_moved(t, a, s - 1));
	CHECK(!shannon_toc_memtable_ipc_moved(0x00435020u, 1, 2));
	put32(head + 0x2a0 + 12, 5);
	CHECK(shannon_toc_memtable(head, sizeof(head), 0x200) == 5);
	put32(head + 0x2a0 + 12, 6);
	CHECK(shannon_toc_memtable(head, sizeof(head), 0x200) == 0);
	put32(head + 0x2a0 + 12, 0);
	CHECK(shannon_toc_memtable(head, sizeof(head), 0x200) == 0);
	put32(head + 0x2a0 + 12, 2);
	put32(head + 0x2a0, 0x4d454e31u);                       /* "MEN1" */
	CHECK(shannon_toc_memtable(head, sizeof(head), 0x200) == 0);
	CHECK(shannon_toc_memtable(head, sizeof(head), 4096 - 0xa0) == 0);        /* not inside the block read */
}

/* ---- inet ---- */

static void
test_inet(void)
{
	/* RFC 1071's example words 0001 f203 f4f5 f6f7: sum 0xddf2, checksum 0x220d */
	static const uint8_t words[8] = { 0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7 };
	/* an IPv4 header with its checksum (0xb861) in place */
	static const uint8_t ip[20] = { 0x45, 0, 0, 0x73, 0, 0, 0x40, 0, 0x40, 0x11, 0xb8, 0x61, 0xc0, 0xa8, 0, 1, 0xc0, 0xa8,
		0, 0xc7 };
	static const uint8_t odd[3] = { 0x12, 0x34, 0x56 };
	static const uint8_t net[] = { 0x01, 'a', '2', '6', '2', '0', '1', 'x', '3', '1', '0', '2', '6', '0', '9', '9' };
	char text[20], code[8];
	uint8_t a[4];

	CHECK(shannon_ip_sum(words, 8, 0) == 0x220d);
	CHECK(shannon_ip_sum(ip, 20, 0) == 0);
	CHECK(shannon_ip_sum(odd, 3, 0) == (uint16_t)~(0x1234 + 0x5600));
	CHECK(shannon_ip_sum(words, 0, 0x1234) == (uint16_t)~0x1234);
	CHECK(shannon_ip_sum(words, 0, 0xffffffffu) == 0);      /* folded twice: 0x1fffe, then 0xffff */

	strcpy(text, "8.8.4.4");
	CHECK(shannon_ipv4_parse(text, sizeof(text), true, a) && a[0] == 8 && a[1] == 8 && a[2] == 4 && a[3] == 4);
	strcpy(text, "255.0.10.199");
	CHECK(shannon_ipv4_parse(text, sizeof(text), true, a) && a[0] == 255 && a[3] == 199);
	strcpy(text, "256.1.1.1");
	CHECK(!shannon_ipv4_parse(text, sizeof(text), true, a));
	strcpy(text, "1.2.3");
	CHECK(!shannon_ipv4_parse(text, sizeof(text), true, a));
	strcpy(text, "1.2.3.4.5");
	CHECK(!shannon_ipv4_parse(text, sizeof(text), true, a));
	strcpy(text, "1..3.4");
	CHECK(!shannon_ipv4_parse(text, sizeof(text), true, a));
	strcpy(text, "0001.2.3.4");
	CHECK(!shannon_ipv4_parse(text, sizeof(text), true, a));
	strcpy(text, "1.2.3.4");
	CHECK(!shannon_ipv4_parse(text, sizeof(text), false, a));          /* not given */
	memset(text, '1', sizeof(text));                         /* no end in it: ended at its last byte */
	CHECK(!shannon_ipv4_parse(text, sizeof(text), true, a));
	a[0] = 8;
	CHECK(shannon_ipv4_host(a));
	a[0] = 0;
	CHECK(!shannon_ipv4_host(a));
	a[0] = 127;
	CHECK(!shannon_ipv4_host(a));
	a[0] = 224;
	CHECK(!shannon_ipv4_host(a));
	a[0] = 223;
	CHECK(shannon_ipv4_host(a));

	CHECK(shannon_apn_valid("internet"));
	CHECK(shannon_apn_valid("live.vodafone.com"));
	CHECK(shannon_apn_valid("three-ie.3ireland"));
	CHECK(shannon_apn_valid(""));
	CHECK(!shannon_apn_valid("a b"));
	CHECK(!shannon_apn_valid("x_y"));
	CHECK(!shannon_apn_valid("apn;reboot"));

	CHECK(shannon_operator_code(net, 1, sizeof(net), code) == 5 && strcmp(code, "26201") == 0);
	CHECK(shannon_operator_code(net, 7, sizeof(net), code) == 6 && strcmp(code, "310260") == 0);
	CHECK(shannon_operator_code(net, 1, 7, code) == 5);
	CHECK(shannon_operator_code(net, 1, 6, code) == 0 && code[0] == 0);         /* 4 digits are not a code */
	CHECK(shannon_operator_code(net, 0, 0, code) == 0 && code[0] == 0);
}

int
main(void)
{
	test_sipc_header();
	test_sipc_frames();
	test_sipc_layout();
	test_toc();
	test_inet();
	printf("shannon_codec_test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
