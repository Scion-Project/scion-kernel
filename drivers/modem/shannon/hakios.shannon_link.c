// SPDX-License-Identifier: MIT-0
/*
 * hakios.shannon_link.c: the rings in the IPC memory: the ring table written, a frame sent, every ring read and its frames
 * handed to the part that owns the channel; the zero-copy data ring's slots offered and taken.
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

/* the table of rings the running CP reads when it is told PIF_INIT_DONE */
static void zc_offer(void);

void
write_rings(void)
{
	uint32_t desc = SBD_DESC + SBD_GLOBAL_BYTES;    /* the next free byte of the table's 62 KB */
	uint32_t buffers = SBD_BUFFERS;
	uint32_t counters;

	bzero(cp.ipc + SBD_DESC, SBD_BUFFERS - SBD_DESC);
	counters = desc;
	desc += 2 * 2 * 2 * NRINGS;                      /* u16 ul_rp[], ul_wp[], dl_rp[], dl_wp[] */
	ipc_wr32(SBD_DESC + 0, 1);                      /* version */
	ipc_wr32(SBD_DESC + 4, NRINGS);
	ipc_wr32(SBD_DESC + 8, counters);
	for (uint32_t i = 0; i < NRINGS; i++) {
		const struct ring_cfg *c = &ring_cfgs[i];

		for (uint32_t dir = 0; dir < 2; dir++) {
			struct ring *r = dir == 0 ? &cp.ul[i] : &cp.dl[i];
			uint32_t d = SBD_DESC + SBD_RB_DESC + (i * 2 + dir) * 20;

			r->len = dir == 0 ? c->ul_len : c->dl_len;
			r->size = dir == 0 ? c->ul_size : c->dl_size;
			r->buffers = buffers;
			buffers += (uint32_t)r->len * r->size;
			r->rp = counters + 2 * (NRINGS * (dir * 2 + 0) + i);
			r->wp = counters + 2 * (NRINGS * (dir * 2 + 1) + i);
			r->addr_v = desc;
			desc += 4u * r->len;
			r->size_v = desc;
			desc += 4u * r->len;
			for (uint32_t k = 0; k < r->len; k++) {
				ipc_wr32(r->addr_v + 4 * k, r->buffers + k * r->size);
			}
			/* the ring's descriptor: channel, 0, direction, signalling by interrupt, the message to send for it,
			 * length, number, buffer size, payload offset */
			ipc_wr16(d + 0, c->ch);
			ipc_wr16(d + 2, 0);
			ipc_wr16(d + 4, (uint16_t)dir);
			ipc_wr16(d + 6, 1);
			ipc_wr32(d + 8, MSG_VALID | MSG_DATA);
			ipc_wr16(d + 12, r->len);
			ipc_wr16(d + 14, (uint16_t)i);
			ipc_wr16(d + 16, r->size);
			ipc_wr16(d + 18, 0);
			/* the channel's entry: where its two descriptors and their offset arrays are */
			ipc_wr32(SBD_DESC + SBD_RB_CH + i * 16 + dir * 8 + 0, d);
			ipc_wr32(SBD_DESC + SBD_RB_CH + i * 16 + dir * 8 + 4, r->addr_v);
		}
	}
	__builtin_arm_dsb(0xf);
	cp.zc_alloc = cp.zc_pre = 0;
	zc_offer();                     /* (stage 7 only) */
	say("cp: the ring table written: %u channels, the table ends at %u of 65536, the buffers at %u of %u\n",
	    (uint32_t)NRINGS, desc, buffers, CP_IPC_BYTES);
}

/* ---- stage 4: the link ---- */

bool
ring_send(uint32_t i, const uint8_t *frame, uint32_t n, bool tell, uint32_t tag)
{
	struct ring *r = &cp.ul[i];
	uint16_t wp = ipc_rd16(r->wp), rp = ipc_rd16(r->rp);

	if (n > r->size || wp >= r->len || rp >= r->len || (uint16_t)((wp + 1) % r->len) == rp) {
		say("cp: no room to send on channel %u (write %u, read %u of %u)\n", ring_cfgs[i].ch, wp, rp, r->len);
		return false;
	}
	memcpy(cp.ipc + r->buffers + (uint32_t)wp * r->size, frame, n);
	ipc_wr32(r->size_v + 4u * wp, n | tag);         /* (a data ring: the packet's channel in the upper half) */
	__builtin_arm_dsb(0xf);
	ipc_wr16(r->wp, (uint16_t)((wp + 1) % r->len));
	__builtin_arm_dsb(0xf);
	if (tell) {
		send_msg(MSG_VALID | MSG_DATA);
	}
	return true;
}

/* ---- the data rings (stage 7) ---- */

/* every free slot of the zero-copy ring offered to the CP */
static void
zc_offer(void)
{
	struct ring *r = &cp.dl[RING_DATA];
	uint32_t n = 0;

	if (cp.stage < 7 || r->len < 2 || r->size != 8 || (uint32_t)r->len * ZMB_CELL > ZMB_BYTES || cp.zc_alloc >= r->len ||
	    cp.zc_pre >= r->len) {
		return;
	}
	while ((uint16_t)((cp.zc_alloc + 1u) % r->len) != cp.zc_pre) {
		uint64_t offset = zc_offset(cp.zc_alloc);

		memcpy(cp.ipc + r->buffers + (uint32_t)cp.zc_alloc * 8u, &offset, 8);
		cp.zc_alloc = (uint16_t)((cp.zc_alloc + 1u) % r->len);
		n++;
	}
	if (n != 0) {
		__builtin_arm_dsb(0xf);
		ipc_wr16(r->rp, cp.zc_alloc);
		__builtin_arm_dsb(0xf);
	}
}

/* what the CP put into the zero-copy slots */
static void
zc_receive(void)
{
	struct ring *r = &cp.dl[RING_DATA];
	uint16_t fill;
	uint32_t budget = 64;

	if (cp.stage < 7 || r->len < 2 || r->size != 8 || cp.zc_pre >= r->len) {
		return;
	}
	fill = ipc_rd16(r->wp);
	if (fill >= r->len) {
		cp.data_bad++;                  /* a counter of the CP's outside the ring */
		return;
	}
	while (cp.zc_pre != fill && budget-- != 0) {
		static uint8_t packet[DATA_MAX];
		uint32_t word, n;
		uint64_t offset = 0;

		if (cp.zc_pre == cp.zc_alloc) {
			cp.data_bad++;          /* a slot filled that was never offered */
			break;
		}
		word = ipc_rd32(r->size_v + 4u * cp.zc_pre);
		n = word & 0xffff;
		memcpy(&offset, cp.ipc + r->buffers + (uint32_t)cp.zc_pre * 8u, 8);
		if (offset != zc_offset(cp.zc_pre) || n == 0 || n > DATA_MAX) {
			cp.data_bad++;          /* the slot's offset is not the one given, or no packet's length */
		} else {
			memcpy(packet, cp.ipc + zc_offset(cp.zc_pre), n);
			data_received((uint8_t)(word >> 16), packet, n);
			bzero(packet, n);
		}
		cp.zc_pre = (uint16_t)((cp.zc_pre + 1u) % r->len);
	}
	zc_offer();
}

void
rings_receive(void)
{
	for (uint32_t i = 0; i < NRINGS; i++) {
		struct ring *r = &cp.dl[i];
		uint16_t wp, rp;

		if (i == RING_DATA) {
			zc_receive();
			continue;
		}
		if (r->size < 64) {
			continue;       /* the data ring of addresses: nothing can arrive, no buffers were given */
		}
		wp = ipc_rd16(r->wp);
		rp = ipc_rd16(r->rp);
		while (rp != wp && wp < r->len && rp < r->len) {
			static uint8_t frame[4096];
			uint32_t word = ipc_rd32(r->size_v + 4u * rp);
			uint32_t n = word & 0xffff;
			uint32_t hdr;

			if (n > r->size) {
				n = r->size;
			}
			if (i == RING_HIPRIO) {
				/* a data ring: the packet itself, no frame header; its channel is in the size word's upper half */
				memcpy(frame, cp.ipc + r->buffers + (uint32_t)rp * r->size, n);
				rp = (uint16_t)((rp + 1) % r->len);
				ipc_wr16(r->rp, rp);
				cp.frames[i]++;
				if (n == 0) {
					cp.data_bad++;
				} else {
					data_received((uint8_t)(word >> 16), frame, n);
				}
				bzero(frame, n);
				continue;
			}
			if (cp.more[i] != 0) {
				/* the rest of a frame longer than one buffer (a file request with data): counted, not looked
				 * into; on the file ring the bytes of the request it continues (rfs_continued) */
				if (i == RING_RFS && cp.rfs_more != 0) {
					uint32_t k = MIN(n, cp.more[i]);

					memcpy(frame, cp.ipc + r->buffers + (uint32_t)rp * r->size, k);
					rfs_continued(frame, k);
					bzero(frame, k);
				}
				cp.more[i] -= MIN(cp.more[i], n);
				rp = (uint16_t)((rp + 1) % r->len);
				ipc_wr16(r->rp, rp);
				continue;
			}
			memcpy(frame, cp.ipc + r->buffers + (uint32_t)rp * r->size, n);
			rp = (uint16_t)((rp + 1) % r->len);
			ipc_wr16(r->rp, rp);
			cp.frames[i]++;
			hdr = shannon_sipc_hdr_len(frame, n);
			if (n >= 6 && shannon_sipc_is_frame(frame)) {
				uint32_t total = shannon_sipc_total(frame, hdr);

				if (total > n) {
					cp.more[i] = total - n;
				}
			}
			if (n >= 5 && shannon_sipc_is_frame(frame) && hdr == 5) {
				/* a message cut into several frames ("multi frame": a fifth header byte, bit 7 "more to come"):
				 * the CP's file requests with data come so. Only the first frame is looked into; the others are
				 * data, counted and dropped (seen: taken for requests, their first bytes were printed) */
				bool rest = cp.multi[i];

				cp.multi[i] = (frame[4] & 0x80) != 0;
				if (rest && i == RING_RFS && cp.rfs_more != 0) {
					rfs_continued(frame + hdr, n - hdr);
				}
				if (rest) {
					cp.frames[i]--;
					cp.dropped[i]++;
					bzero(frame, n);
					continue;
				}
			}
			if (n < hdr || !shannon_sipc_is_frame(frame)) {
				say("cp: from the CP on ring %u (%s): %u bytes that are no frame\n", i, ring_cfgs[i].name, n);
			} else if (frame[1] == CH_FMT || frame[1] == 236) {
				fmt_received(frame + hdr, n - hdr);
			} else if (frame[1] == CH_RFS) {
				rfs_received(frame + hdr, n - hdr);
			} else {
				say("cp: from the CP on channel %u (%s): a frame of %u bytes (not looked into)\n", frame[1],
				    ring_cfgs[i].name, n);
			}
			bzero(frame, n);
		}
	}
}
