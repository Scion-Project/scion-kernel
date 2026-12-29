#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_tee_keymaster.c: tee_probe=4, one test of Samsung's keymaster. Part of hakios.exynos_tee.c,
 * whose head describes all of it; what the parts share is in hakios.exynos_tee_priv.h.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/OSByteOrder.h>
#include <libkern/crypto/sha2.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <stdarg.h>
#include <sys/hakios.input.h>
#include <sys/param.h>
#include <sys/random.h>
#include <sys/fcntl.h>
#include <sys/mount.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/vnode.h>
#include <sys/hakios.exynos9810_mem.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.physmap.h>
#include <sys/hakios.xnu.h>
#include "hakios.exynos_tee_priv.h"

#define KM_BUFFER               0x9008u                 /* the helper's shared_mem_get_size */
#define KM_DER_MAX              (KM_BUFFER - 8)
#define KM_BLOB_MAX             4096u
#define KM_TEST_BLOB            "/private/var/hakios-tee-km-test.blob"
#define KM_CMD_GENERATE         2
#define KM_CMD_BEGIN            8
#define KM_CMD_UPDATE           9
#define KM_CMD_FINISH           10
#define KM_CMD_CONFIGURE        15
#define TAG_PURPOSE             0x20000001u
#define TAG_ALGORITHM           0x10000002u
#define TAG_KEY_SIZE            0x30000003u
#define TAG_DIGEST              0x20000005u
#define TAG_MIN_MAC_LENGTH      0x30000008u
#define TAG_NO_AUTH_REQUIRED    0x700001F7u
#define TAG_CREATION_DATETIME   0x600002BDu
#define TAG_OS_VERSION          0x300002C1u
#define TAG_OS_PATCHLEVEL       0x300002C2u
#define TAG_MAC_LENGTH          0x300003EBu
#define KM_ALGORITHM_HMAC       128
#define KM_DIGEST_SHA256        4
#define KM_PURPOSE_SIGN         2
/* The phone's firmware values, G960FXXUHFVG4: Android 10, July 2022 */
#define KM_OS_VERSION           100000
#define KM_OS_PATCHLEVEL        202207

uint64_t tee_table_in[PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));

uint64_t tee_table_out[PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));

static uint8_t km_in[KM_BUFFER] __attribute__((aligned(4096)));

static uint8_t km_out[KM_BUFFER] __attribute__((aligned(4096)));

struct der {
	uint8_t *p;
	uint32_t n;
	bool bad;
};

static void
der_raw(struct der *d, const void *data, uint32_t length)
{
	if (d->bad || length > KM_DER_MAX - d->n) {
		d->bad = true;
		return;
	}
	memmove(d->p + d->n, data, length);
	d->n += length;
}

/* What has been written since `start` becomes the contents of a `tag`. */
static void
der_wrap(struct der *d, uint32_t start, uint8_t tag)
{
	uint8_t header[5];
	uint32_t length = d->n - start, h = 0;

	if (d->bad) {
		return;
	}
	header[h++] = tag;
	if (length < 0x80) {
		header[h++] = (uint8_t)length;
	} else if (length < 0x100) {
		header[h++] = 0x81;
		header[h++] = (uint8_t)length;
	} else {
		header[h++] = 0x82;
		header[h++] = (uint8_t)(length >> 8);
		header[h++] = (uint8_t)length;
	}
	if (h > KM_DER_MAX - d->n) {
		d->bad = true;
		return;
	}
	memmove(d->p + start + h, d->p + start, length);
	memcpy(d->p + start, header, h);
	d->n += h;
}

static void
der_integer(struct der *d, uint64_t value)
{
	uint8_t bytes[9];
	int first = 0;

	bytes[0] = 0;
	for (int i = 0; i < 8; i++) {
		bytes[8 - i] = (uint8_t)(value >> (8 * i));
	}
	while (first < 8 && bytes[first] == 0 && (bytes[first + 1] & 0x80) == 0) {
		first++;
	}
	uint32_t start = d->n;
	der_raw(d, bytes + first, (uint32_t)(9 - first));
	der_wrap(d, start, 0x02);
}

static void
der_explicit_integer(struct der *d, uint8_t number, uint64_t value)
{
	uint32_t start = d->n;

	der_integer(d, value);
	der_wrap(d, start, 0xA0 | number);
}

static void
der_explicit_octets(struct der *d, uint8_t number, const uint8_t *data, uint32_t length)
{
	uint32_t start = d->n, inner;

	inner = d->n;
	der_raw(d, data, length);
	der_wrap(d, inner, 0x04);
	der_wrap(d, start, 0xA0 | number);
}

static void
der_param(struct der *d, uint32_t tag, uint64_t value)
{
	uint32_t start = d->n;

	der_integer(d, tag);
	der_explicit_integer(d, 0, value);
	der_wrap(d, start, 0x30);
}

#include "hakios.exynos_tee_der.h"

struct km_answer {
	int64_t err;
	bool has_long0;
	uint64_t long0;
	const uint8_t *bin0;
	uint32_t bin0_length;
	const uint8_t *bin1;
	uint32_t bin1_length;
};

/* Parses the answer by context tag. Log lines in field [5] are printed. */
static bool
km_parse(uint32_t length, struct km_answer *a)
{
	const uint8_t *base = km_out + 8;
	uint32_t at = 0, seq, seq_length, end, i = 0;
	uint8_t tag;

	bzero(a, sizeof(*a));
	a->err = -1000;
	if (!der_next(base, length, &at, &tag, &seq, &seq_length) || tag != 0x30) {
		tee_say("tee_probe: keymaster: the answer is not a SEQUENCE\n");
		return false;
	}
	at = seq;
	end = seq + seq_length;
	while (at < end) {
		uint32_t c, l, inner, c2, l2;
		uint8_t t2;

		if (!der_next(base, end, &at, &tag, &c, &l)) {
			tee_say("tee_probe: keymaster: the answer stops at %u of %u\n", at, end);
			return false;
		}
		if (tag == 0x02) {
			if (i == 3) {
				a->err = der_read_integer(base, c, l);
			}
			i++;
			continue;
		}
		if (tag == 0x85 || tag == 0xA5) {
			/* the log: octet strings */
			inner = c;
			while (inner < c + l && der_next(base, c + l, &inner, &t2, &c2, &l2)) {
				if (t2 == 0x04) {
					tee_say("tee_probe: keymaster's log: %.*s\n", (int)MIN(l2, 200u), (const char *)base + c2);
				}
			}
			continue;
		}
		inner = c;
		if (!der_next(base, c + l, &inner, &t2, &c2, &l2)) {
			continue;
		}
		if (tag == 0xA1 && t2 == 0x02) {
			a->has_long0 = true;
			a->long0 = (uint64_t)der_read_integer(base, c2, l2);
		} else if (tag == 0xA2 && t2 == 0x04) {
			a->bin0 = base + c2;
			a->bin0_length = l2;
		} else if (tag == 0xA3 && t2 == 0x04) {
			a->bin1 = base + c2;
			a->bin1_length = l2;
		}
	}
	return true;
}

/* One request: the DER is in km_in + 8, its length d->n. False: no answer at all. a->err: the TA's answer. */
static bool
km_call(uint32_t session, const char *name, const struct der *d, struct km_answer *a)
{
	uint64_t answer[4], out_length;
	uint32_t payload = 0;

	if (d->bad) {
		tee_say("tee_probe: keymaster %s: the request does not fit\n", name);
		return false;
	}
	*(volatile uint64_t *)(void *)km_in = d->n;
	*(volatile uint64_t *)(void *)km_out = 0;
	tee_time_now();
	__asm__ volatile ("dsb sy" ::: "memory");
	if (!tee_notify(session, 0) || !tee_call(name, MC_SMC_N_SIQ, 0, 0, 0, answer, NULL) || answer[1] != 0 ||
	    !tee_wait_notification(session, &payload)) {
		tee_say("tee_probe: keymaster %s: no answer\n", name);
		return false;
	}
	if (payload != 0) {
		tee_say("tee_probe: keymaster %s: the TA has exited, code %#x\n", name, payload);
		return false;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	out_length = *(volatile uint64_t *)(void *)km_out;
	if (out_length == 0 || out_length > KM_DER_MAX) {
		tee_say("tee_probe: keymaster %s: the answer's length is %llu\n", name, out_length);
		return false;
	}
	if (!km_parse((uint32_t)out_length, a)) {
		return false;
	}
	tee_say("tee_probe: keymaster %s: err %lld, %llu bytes back; long0 %s, bin0 %u bytes, bin1 %u bytes\n", name, a->err, out_length,
	    a->has_long0 ? "yes" : "no", a->bin0_length, a->bin1_length);
	return true;
}

static uint32_t
km_request(struct der *d, uint32_t cmd)
{
	d->p = km_in + 8;
	d->n = 0;
	d->bad = false;
	der_integer(d, 2);
	der_integer(d, 20);
	der_integer(d, cmd);
	der_integer(d, 1);
	return 0;
}

static void
km_finish_request(struct der *d, uint32_t start)
{
	der_wrap(d, start, 0x30);
}

static bool
km_map(uint32_t session, uint8_t *buffer, uint64_t *table, uint32_t *secure)
{
	uint32_t result = 0;
	uint64_t pa = tee_wsm_table(table, buffer, KM_BUFFER, PTE_RW);

	if (pa == 0) {
		tee_say("tee_probe: keymaster's buffer's table will not do\n");
		return false;
	}
	tee_message_clear();
	/* { id, session 4, type 8, offset 12, table 16, length 24 } */
	tee_put32(MCI_MESSAGE + 4, session);
	tee_put32(MCI_MESSAGE + 8, WSM_L2);
	tee_put64(MCI_MESSAGE + 16, pa);
	tee_put32(MCI_MESSAGE + 24, KM_BUFFER);
	if (!tee_mcp_command("MAP", MCP_MAP, &result) || result != 0) {
		return false;
	}
	*secure = tee_get32(MCI_MESSAGE + 8);
	tee_say("tee_probe: keymaster's buffer mapped at secure %#x\n", *secure);
	return true;
}

/* One HMAC of the fixed test value under the blob; the 32 bytes logged. */
static bool
km_hmac(uint32_t session, const uint8_t *blob, uint32_t blob_length, uint8_t mac[32])
{
	static const uint8_t test_value[32] = "HakiOS TEE keymaster test value";
	struct der d;
	struct km_answer a;
	uint32_t start, mark, inner;
	uint64_t handle;

	start = km_request(&d, KM_CMD_BEGIN);
	der_explicit_integer(&d, 0, KM_PURPOSE_SIGN);
	der_explicit_octets(&d, 4, blob, blob_length);
	mark = d.n;
	inner = d.n;
	der_param(&d, TAG_DIGEST, KM_DIGEST_SHA256);
	der_param(&d, TAG_MAC_LENGTH, 256);
	der_wrap(&d, inner, 0x31);
	der_wrap(&d, mark, 0xA8);
	km_finish_request(&d, start);
	if (!km_call(session, "begin", &d, &a) || a.err != 0 || !a.has_long0) {
		return false;
	}
	handle = a.long0;

	start = km_request(&d, KM_CMD_UPDATE);
	der_explicit_integer(&d, 1, handle);
	der_explicit_octets(&d, 2, test_value, sizeof(test_value));
	km_finish_request(&d, start);
	if (!km_call(session, "update", &d, &a) || a.err != 0) {
		return false;
	}

	start = km_request(&d, KM_CMD_FINISH);
	der_explicit_integer(&d, 1, handle);
	km_finish_request(&d, start);
	if (!km_call(session, "finish", &d, &a) || a.err != 0) {
		return false;
	}
	if (a.bin0_length == 32) {
		memcpy(mac, a.bin0, 32);
	} else if (a.bin1_length == 32) {
		memcpy(mac, a.bin1, 32);
	} else {
		tee_say("tee_probe: keymaster's finish: no 32 bytes back\n");
		return false;
	}
	return true;
}

/* Runs with the secure OS initialised, on core 0. */
void
tee_keymaster_test(void)
{
	static uint8_t blob[KM_BLOB_MAX];
	struct der d;
	struct km_answer a;
	uint8_t *ta = NULL;
	uint32_t ta_length = 0, session, in_secure = 0, out_secure = 0, start, mark, inner, blob_length = 0;
	uint8_t first[32], second[32];
	int error;

	session = tee_session_open(TA_KEYMASTER, 0, &ta, &ta_length);
	if (session == 0) {
		return;
	}
	if (!km_map(session, km_in, tee_table_in, &in_secure) || !km_map(session, km_out, tee_table_out, &out_secure)) {
		goto close;
	}
	bzero(tee_tci[0], 16);
	((volatile uint32_t *)(void *)tee_tci[0])[0] = in_secure;
	((volatile uint32_t *)(void *)tee_tci[0])[1] = out_secure;

	start = km_request(&d, KM_CMD_CONFIGURE);
	mark = d.n;
	inner = d.n;
	der_param(&d, TAG_OS_VERSION, KM_OS_VERSION);
	der_param(&d, TAG_OS_PATCHLEVEL, KM_OS_PATCHLEVEL);
	der_wrap(&d, inner, 0x31);
	der_wrap(&d, mark, 0xA8);
	km_finish_request(&d, start);
	if (!km_call(session, "configure", &d, &a)) {
		goto close;
	}

	error = tee_blob_file(KM_TEST_BLOB, UIO_READ, blob, KM_BLOB_MAX, &blob_length);
	if (error == 0 && blob_length != 0) {
		tee_say("tee_probe: keymaster: reusing %s, %u bytes, from an earlier boot\n", KM_TEST_BLOB, blob_length);
	} else {
		clock_sec_t seconds;
		clock_nsec_t nanos;

		tee_say("tee_probe: keymaster: no blob on /private/var (%d): generating one\n", error);
		clock_get_calendar_nanotime(&seconds, &nanos);
		start = km_request(&d, KM_CMD_GENERATE);
		mark = d.n;
		inner = d.n;
		der_param(&d, TAG_ALGORITHM, KM_ALGORITHM_HMAC);
		der_param(&d, TAG_KEY_SIZE, 256);
		der_param(&d, TAG_PURPOSE, KM_PURPOSE_SIGN);
		der_param(&d, TAG_DIGEST, KM_DIGEST_SHA256);
		der_param(&d, TAG_MIN_MAC_LENGTH, 256);
		der_param(&d, TAG_NO_AUTH_REQUIRED, 1);
		der_param(&d, TAG_CREATION_DATETIME, (uint64_t)seconds * 1000);
		der_wrap(&d, inner, 0x31);
		der_wrap(&d, mark, 0xA8);
		km_finish_request(&d, start);
		if (!km_call(session, "generate", &d, &a) || a.err != 0) {
			goto close;
		}
		{
			const uint8_t *out = a.bin1_length != 0 ? a.bin1 : a.bin0;
			uint32_t out_length = a.bin1_length != 0 ? a.bin1_length : a.bin0_length;

			if (out == NULL || out_length == 0 || out_length > KM_BLOB_MAX) {
				tee_say("tee_probe: keymaster's generate: no blob back (%u bytes)\n", out_length);
				goto close;
			}
			memcpy(blob, out, out_length);
			blob_length = out_length;
		}
		error = tee_blob_file(KM_TEST_BLOB, UIO_WRITE, blob, KM_BLOB_MAX, &blob_length);
		tee_say("tee_probe: keymaster: a blob of %u bytes, written to %s: %d\n", blob_length, KM_TEST_BLOB, error);
	}
	if (!km_hmac(session, blob, blob_length, first) || !km_hmac(session, blob, blob_length, second)) {
		goto close;
	}
	tee_say("tee_probe: keymaster's HMAC of the test value: %016llx%016llx%016llx%016llx (again: %s)\n",
	    OSSwapBigToHostInt64(*(uint64_t *)(void *)first), OSSwapBigToHostInt64(*(uint64_t *)(void *)(first + 8)),
	    OSSwapBigToHostInt64(*(uint64_t *)(void *)(first + 16)), OSSwapBigToHostInt64(*(uint64_t *)(void *)(first + 24)),
	    memcmp(first, second, 32) == 0 ? "the same" : "DIFFERENT");
close:
	tee_session_close(session, ta, ta_length);
}
