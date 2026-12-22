#define HAKIOS_SOC_FIXED
/*
 * hakios.ssp_fw.c: the hub's firmware: the ROM's version, and the patch (fw/bcm_sensorhub_a1.bin) written through
 * the ROM and started, with shub_peek's memory reader added to it.
 * Part of the sensor hub's driver; hakios.ssp.c's head comment says what it does and why.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/hakios.exynos_acpm.h>
#include <sys/hakios.exynos_spi.h>
#include <sys/hakios.input.h>
#include <sys/hakios.sensors.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/vnode.h>          /* IO_NDELAY */
#include <sys/fcntl.h>
#include <miscfs/devfs/devfs.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.dev_strict.h"
#include "hakios.exynos_gpio.h"
#include "hakios.ssp_internal.h"

static bool
version_seen(void)
{
	return hubver.seen;
}

bool
ask_version(const char *who)
{
	static const uint8_t req[2] = { SHUB_RPC_VERSION_REQ, 0 };

	hubver.seen = false;
	for (int t = 0; t < VERSION_TRIES; t++) {
		if (!send_reliable(req, sizeof(req))) {
			say("shub: %s: the version request not acknowledged (try %d)\n", who, t + 1);
		}
		pump(VERSION_MS, version_seen);
		if (hubver.seen) {
			say("shub: %s: ASIC %08x, ROM %08x, patch level %08x\n", who, hubver.asic, hubver.rom, hubver.patch);
			return true;
		}
	}
	say("shub: %s: no version\n", who);
	return false;
}

/*
 * Each write record goes as RPC 0x05 [u32 address][u16 n][data] in a reliable packet, acknowledged (RELIABLE_ACK)
 * before the next. Then RPC 0x2E [u32 PatchAddress] as a plain packet, 40 ms, autobaud and sync again, and the version
 * request again: it now returns the application's.
 */
/*
 * shub_peek=1: a memory reader added to the hub's firmware as it is sent, for the GNSS bring-up (docs/gnss.md), which
 * needs the chip's ROM: the firmware's RPC interfaces for the GNSS engine are decoded by ROM code. SSP command 0xEC
 * (SH_MSG2SSP_GLASS_TYPE, which nothing here sends) is pointed at 22 bytes of our own Thumb code, put over that
 * command's own log text (printed only by the handler it no longer reaches):
 *     push {r4, lr}; mov r3, r1; ldr.w r1, [r0, #5]; ldrh.w r2, [r0, #1]; mov r0, r3; bl memcpy; movs r0, #1; pop {r4, pc}
 * so an SSP READ of 0xEC with data = an address and length = n answers with the hub's n bytes there. The handler
 * table's entry is { u32 0xEC, u32 handler } at 0x0082681c (the hub's SSP dispatcher at 0x008263f2 calls
 * handler(msg, buffer, ...); msg is [cmd][u16 length][u16 options][u32 data]); memcpy is the firmware's veneer at
 * 0x008062dc. Applied only if the bytes it replaces are exactly the expected ones (this build of bcm_sensorhub_a1).
 */
struct hub_fix {
	uint32_t addr;
	uint16_t n;
	const uint8_t *was, *now;
};
static const char peek_code_was[] = "[SSP] %s (%d) SH_MSG2S";        /* 22 bytes and its NUL, not compared */
static const uint8_t peek_code_now[22] = {
	0x10, 0xb5, 0x0b, 0x46, 0xd0, 0xf8, 0x05, 0x10, 0xb0, 0xf8, 0x01, 0x20, 0x18, 0x46, 0xdf, 0xf7, 0x7b, 0xfe,
	0x01, 0x20, 0x10, 0xbd
};
static const uint8_t peek_entry_was[4] = { 0xa1, 0x5e, 0x82, 0x00 };   /* 0x00825ea1, the AP-write handler */
static const uint8_t peek_entry_now[4] = { 0xd5, 0x65, 0x82, 0x00 };   /* 0x008265d4 | 1 (Thumb) */
static const struct hub_fix peek_fixes[] = {
	{ 0x008265d4, sizeof(peek_code_now), (const uint8_t *)peek_code_was, peek_code_now },
	{ 0x00826820, sizeof(peek_entry_now), peek_entry_was, peek_entry_now },
};
uint32_t peek;                          /* shub_peek= */

/*
 * For one patch record [addr, addr + n) of `data`: count the bytes of the fixes it holds that match `was`, and if `out`
 * (a copy of the record) is given, put `now` there.
 */
static uint32_t
hub_fixes(uint32_t addr, const uint8_t *data, uint16_t n, uint8_t *out)
{
	uint32_t matched = 0;

	for (unsigned f = 0; f < sizeof(peek_fixes) / sizeof(peek_fixes[0]); f++) {
		const struct hub_fix *x = &peek_fixes[f];

		for (uint16_t i = 0; i < x->n; i++) {
			uint32_t a = x->addr + i;

			if (a < addr || a >= addr + n) {
				continue;
			}
			if (data[a - addr] == x->was[i]) {
				matched++;
			}
			if (out != NULL) {
				out[a - addr] = x->now[i];
			}
		}
	}
	return matched;
}

bool
load_patch(void)
{
	const uint8_t *data, *patch = NULL;
	uint64_t size = 0;
	struct shub_patch_info info;
	size_t at = 0;
	uint32_t addr, sent = 0;
	uint16_t n;
	uint8_t pay[SHUB_TL_MAX];
	uint64_t t0 = now_ns();

	for (int tries = 0; tries < 20 && patch == NULL; tries++) {
		patch = hakios_image_file("fw", PATCH_FILE, &size, NULL);
		if (patch == NULL) {
			sleep_ms(500);
		}
	}
	if (patch == NULL) {
		say("shub: 4: no fw/%s came with the kernel (devices/starlte/firmware/sensorhub/; the small image's fw/, "
		    "or the device tree's /scion-firmware on the ios-27 tree)\n", PATCH_FILE);
		return false;
	}
	if (!shub_patch_check(patch, (size_t)size, &info)) {
		say("shub: 4: fw/%s (%llu bytes) is not a patch of writes only\n", PATCH_FILE, size);
		return false;
	}
	say("shub: 4: fw/%s: %u writes, %u bytes, %08x-%08x; sending\n", PATCH_FILE, info.records, info.bytes, info.lo,
	    info.hi);
	if (peek) {
		uint32_t matched = 0, want = 0;

		for (unsigned f = 0; f < sizeof(peek_fixes) / sizeof(peek_fixes[0]); f++) {
			want += peek_fixes[f].n;
		}
		while (shub_patch_next(patch, (size_t)size, &at, &addr, &data, &n) == 1) {
			matched += hub_fixes(addr, data, n, NULL);
		}
		at = 0;
		if (matched != want) {
			peek = 0;
		}
		say("shub: 4: shub_peek: the memory reader (SSP 0xEC) %s (%u of %u bytes as expected)\n",
		    peek ? "added" : "NOT added: another build of the firmware", matched, want);
	}
	state = "loading";
	while (shub_patch_next(patch, (size_t)size, &at, &addr, &data, &n) == 1) {
		uint8_t body[4 + 2 + SHUB_PATCH_MAX_RECORD];
		size_t k;

		shub_put32(body, addr);
		body[4] = (uint8_t)n;
		body[5] = (uint8_t)(n >> 8);
		memcpy(body + 6, data, n);
		if (peek) {
			(void)hub_fixes(addr, data, n, body + 6);
		}
		k = shub_rpc_put(pay, SHUB_RPC_WRITE_MEM, body, (uint16_t)(6 + n));
		if (!send_reliable(pay, (uint16_t)k)) {
			say("shub: 4: write %u of %u (%08x, %u bytes) not acknowledged; stopping\n", sent + 1, info.records, addr,
			    n);
			return false;
		}
		sent++;
		if (sent % 100 == 0) {
			say("shub: 4: %u of %u written\n", sent, info.records);
		}
	}
	say("shub: 4: all %u written in %llu ms; starting it at %08x\n", sent, (now_ns() - t0) / NSEC_PER_MSEC, PATCH_ENTRY);
	{
		uint8_t entry[4];

		shub_put32(entry, PATCH_ENTRY);
		at = shub_rpc_put(pay, SHUB_RPC_START_APP, entry, 4);
		(void)send_packet(0, pay, (uint16_t)at, false);
	}
	sleep_ms(START_MS);
	memset(&tl, 0, sizeof(tl));
	memset(&tlrx, 0, sizeof(tlrx));
	if (!autobaud_and_sync("4 (the application)")) {
		return false;
	}
	return ask_version("4 (the application)");
}
