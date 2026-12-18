// SPDX-License-Identifier: MIT-0
/*
 * hakios.shannon_rfs.c: the CP's file requests (channel 245): NV reads answered from the RAM copy, NV writes kept in RAM only,
 * file opens answered "not there" (cp_rfs=1); nothing is read from or written to any partition here.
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

/* cp_nv=2: an answer to the CP on the file channel: Samsung IPC's RFS header (length, command, id) and the body */
static bool
rfs_answer(uint8_t cmd, uint8_t id, const uint8_t *body, uint32_t n)
{
	uint8_t frame[2048];
	uint32_t len = 6 + n, frame_n;

	if (4 + len > sizeof(frame) || 4 + len > cp.ul[RING_RFS].size) {
		say("cp: an answer of %u bytes to file request command %#x does not fit one frame: not sent\n", len, cmd);
		return false;
	}
	frame_n = shannon_sipc_rfs_frame(frame, cmd, id, body, n);
	cp.rfs_answered++;
	return ring_send(RING_RFS, frame, frame_n, cp.link_acked, 0);
}

/* the answer to an NV read or write: confirm (1 done, 0 refused), offset, length; a read's data follows */
static void
rfs_nv_answer(uint8_t cmd, uint8_t id, bool ok, uint32_t offset, uint32_t length)
{
	static uint8_t body[2048];
	uint32_t n = 9;

	body[0] = ok ? 1 : 0;
	memcpy(body + 1, &offset, 4);
	memcpy(body + 5, &length, 4);
	if (cmd == 1 && ok) {
		memcpy(body + 9, cp.nv_ram + offset, length);
		n += length;
	}
	(void)rfs_answer(cmd, id, body, n);
	bzero(body, n);
}

/* more bytes of an NV write being received (cp_nv=2): into the RAM copy only */
static void
rfs_write_data(const uint8_t *d, uint32_t n)
{
	uint32_t take = MIN(n, cp.w_len - cp.w_got);

	memcpy(cp.nv_ram + cp.w_off + cp.w_got, d, take);
	cp.w_got += take;
	if (cp.w_got == cp.w_len) {
		cp.w_active = false;
		cp.nv_writes_kept++;
		rfs_nv_answer(2, cp.w_id, true, cp.w_off, cp.w_len);
		say("cp: NV write %u of the CP (offset %#x, %u bytes) kept in RAM only, answered\n", cp.nv_writes_kept, cp.w_off,
		    cp.w_len);
	}
}

/*
 * Bytes that continue a file request, however the link brings them: a frame of their own, the rest of a frame longer
 * than one buffer (rings_receive's cp.more[]), or the next frames of a multi-frame message. They are counted against
 * the request's own length and nothing else (cp.rfs_more: its first four bytes, which count its 6-byte header, as
 * Samsung's RFS header does); an NV write takes its data from them only. A write is accepted only when its data fit
 * its request (rfs_received), so it is complete when the request is; one that is not is refused when the request ends
 * and never takes the bytes of a later request.
 */
void
rfs_continued(const uint8_t *m, uint32_t n)
{
	uint32_t k = MIN(n, cp.rfs_more);

	if (cp.w_active && k != 0) {
		rfs_write_data(m, k);
	}
	cp.rfs_more -= k;
	if (cp.rfs_more == 0 && cp.w_active) {
		cp.w_active = false;
		rfs_nv_answer(2, cp.w_id, false, cp.w_off, cp.w_len);
		say("cp: NV write of the CP (offset %#x, %u bytes) ended after %u bytes: refused\n", cp.w_off, cp.w_len,
		    cp.w_got);
	}
}

/* a file request of the CP: logged; with cp_nv=2 an NV read or write is answered from the RAM copy, nothing else is */
void
rfs_received(const uint8_t *m, uint32_t n)
{
	uint32_t len = 0;
	uint8_t cmd, id;

	/* a file request is a stream: its first six bytes say how long it is, and a long one (an NV write with its
	 * data) goes on through the next frames with nothing to mark them. Those frames are data: counted, dropped,
	 * never looked into (seen twice: taken for requests, their first bytes were printed) */
	if (cp.rfs_more != 0) {
		rfs_continued(m, n);
		cp.dropped[3]++;
		return;
	}
	cp.rfs_requests++;
	if (n < 6) {
		say("cp: from the CP on channel 245: %u bytes, too short for a file request\n", n);
		return;
	}
	memcpy(&len, m, 4);
	cmd = m[4];
	id = m[5];
	if (len > n) {
		cp.rfs_more = len - n;
	}
	if ((cmd == 1 || cmd == 2) && n >= 14) {
		uint32_t offset, length;

		memcpy(&offset, m + 6, 4);
		memcpy(&length, m + 10, 4);
		if (cp.nv_ram != NULL) {
			bool fits = offset <= cp.nv_ram_size && length <= cp.nv_ram_size - offset;

			if (cmd == 1) {
				bool ok = fits && length <= 2048u - 4u - 6u - 9u;     /* one frame */

				rfs_nv_answer(1, id, ok, offset, ok ? length : 0);
				cp.nv_reads_answered += ok;
				say("cp: FILE REQUEST %u from the CP: an NV READ, offset %#x, %u bytes: %s\n", cp.rfs_requests, offset,
				    length, ok ? "answered from the RAM copy" : "refused (out of the NV data or too long for one frame)");
				return;
			}
			if (!fits || len < 14 || length > len - 14) {
				/* (its data must be in the NV data and in the request: 6 bytes of header, offset, length, data) */
				rfs_nv_answer(2, id, false, offset, length);
				say("cp: FILE REQUEST %u from the CP: an NV WRITE out of the NV data or longer than its request (offset "
				    "%#x, %u bytes, request %u): refused\n", cp.rfs_requests, offset, length, len);
				return;
			}
			say("cp: FILE REQUEST %u from the CP: an NV WRITE, offset %#x, %u bytes: into the RAM copy only\n",
			    cp.rfs_requests, offset, length);
			cp.w_active = true;
			cp.w_id = id;
			cp.w_off = offset;
			cp.w_len = length;
			cp.w_got = 0;
			rfs_write_data(m + 14, MIN(n - 14, length));
			return;
		}
		say("cp: FILE REQUEST %u from the CP (not answered): %s of the NV data, offset %#x, %u bytes (request %u, id %u)\n",
		    cp.rfs_requests, cmd == 1 ? "a READ" : "a WRITE (its data dropped, never kept)", offset, length, len, id);
		cp.writes_dropped += cmd == 2;
		return;
	}
	if (len > n) {
		/* longer than this buffer and not an NV read or write: its header only, no look for a name in data */
		say("cp: FILE REQUEST %u from the CP (not answered): command %#x, id %u, %u bytes in all (data dropped)\n",
		    cp.rfs_requests, cmd, id, len);
		return;
	}
	if (cmd == 0x11 && cp.rfs_open != 0 && cp.nv_ram != NULL) {
		/* cp_rfs=1: an OPEN FILE answered from RAM: the file is not there. The confirmation is the RFS header and two
		 * 32-bit words, the handle (-1) and errno (2, ENOENT): 14 bytes, as Samsung's file server sends it. Nothing is
		 * read or opened anywhere */
		static const int32_t none[2] = { -1, 2 };

		cp.rfs_opens++;
		(void)rfs_answer(0x11, id, (const uint8_t *)none, sizeof(none));
		say("cp: FILE REQUEST %u from the CP: OPEN FILE (id %u, %u bytes): answered \"not there\" (ENOENT), the %uth\n",
		    cp.rfs_requests, id, len, cp.rfs_opens);
	} else {
		say("cp: FILE REQUEST %u from the CP (not answered): command %#x, id %u, %u bytes in all\n", cp.rfs_requests, cmd,
		    id, len);
	}
	/* a path, if the request starts with one after a few words: printable text of 4 characters or more with a '/' or '.' */
	for (uint32_t i = 6; i + 4 < n && i < 64; i++) {
		uint32_t k = i;
		bool path = false;

		while (k < n && k - i < 63 && m[k] >= 0x20 && m[k] < 0x7f) {
			path = path || m[k] == '/' || m[k] == '.';
			k++;
		}
		if (k - i >= 4 && path && k < n && m[k] == 0) {
			print_text("it names", m + i, k - i + 1);
			break;
		}
	}
}
