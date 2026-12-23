#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_buffer.c: the camera's 32 MB (the ring, the still, the picture) and the WDMA writing it: the
 * buffer mapped and checked, the DMA started, stopped, aborted and logged, the frame wait. One file of the Galaxy S9's
 * camera driver: hakios.exynos_camera.c says what the driver does, hakios.exynos_camera_internal.h what each file
 * owns.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.exynos_hsi2c.h>
#include <sys/hakios.input.h>
#include <kern/locks.h>
#include <miscfs/devfs/devfs.h>
#include <sys/conf.h>
#include <sys/hakios.camera.h>
#include <sys/hakios.exynos9810_mem.h>
#include <sys/hakios.physmap.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/fcntl.h>
#include <sys/sysctl.h>
#include <sys/vnode.h>
#include <kern/kalloc.h>
#include <vm/vm_kern.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.xnu.h>
#include "hakios.dev_strict.h"
#include "hakios.exynos_camera_switch.h"
#include "hakios.exynos_gpio.h"
#include "hakios.exynos_camera_hw.h"
#include "hakios.exynos_camera_math.h"
#ifndef HAKIOS_DEVICE_IS_STAR2LTE

#include "hakios.exynos_camera_internal.h"
#define DMA_FCNTSEQ_STAT        0x054
#define VCMN_CRC_RESULT         0x0C
#define DMA_ERROR               (1u << 12)
#define DMA_ABORT_DONE          (1u << 16)
#define CANARY                  0xA5
#define REAR_SLOT_BYTES         0x5D1000u       /* the rear camera's slot (rear_side()), the larger of the two */
#define MEM_FLOOR               EXYNOS9810_MEM_DPU_SCAN_END     /* the display's scan-out buffers end here */
#define MEM_CEILING             EXYNOS9810_MEM_CAMERA_END       /* the camera's range ends here */

extern boolean_t pmap_valid_page(ppnum_t pn);

/* ---- stopping things (also on the way out: no sleeping, bounded) ---- */

bool others_watched;             /* the other CSISs' DMA interrupt masks are this run's (step 4) */

void
dma_stop(void)
{
	if (wdma == 0 || !domain_up) {
		return;
	}
	if (dma_on) {
		wr(wdma, DMA_CTRL, rd(wdma, DMA_CTRL) & ~(DMA_ON | DMA_UPDT_PTR_EN));
		dma_on = false;
	}
	if (pattern_on) {
		wr(cdma, TP_ENABLE, rd(cdma, TP_ENABLE) & ~TP_ON);
		pattern_on = false;
	}
}

/* the WDMA seen idle: its active state off, or its domain gone */
bool
dma_quiet(void)
{
	if (!domain_up) {
		return true;
	}
	return wait_for(wdma, DMA_ACT_CTRL, DMA_ON, 0, 100000, false);
}

/* the WDMA's frame in flight dropped, as the BSP's DMA cancel does it (DMA_ABORT_REQ, then the request taken back) */
void
dma_abort(void)
{
	if (!domain_up) {
		return;
	}
	wr(wdma, VCMN + VCMN_INT_SRC, DMA_ABORT_DONE);
	wr(wdma, VCMN + VCMN_CMN_CTRL, rd(wdma, VCMN + VCMN_CMN_CTRL) | 1u);
	(void)wait_for(wdma, VCMN + VCMN_INT_SRC, DMA_ABORT_DONE, DMA_ABORT_DONE, 10000, false);
	wr(wdma, VCMN + VCMN_CMN_CTRL, rd(wdma, VCMN + VCMN_CMN_CTRL) & ~1u);
	wr(wdma, VCMN + VCMN_INT_SRC, DMA_ABORT_DONE);
}

/* ---- step 4: the PHY, the link set up, the WDMA, the test pattern ---- */

bool
buffer_get(void)
{
	if (buffer != 0) {
		return !buffer_busy;
	}
	if (MEM_PA < MEM_FLOOR || MEM_PA + MEM_BYTES > MEM_CEILING || MEM_PA + MEM_BYTES > 0x100000000ULL) {
		say("exynos_camera: the frame's memory %#llx + %u is not in the gap %#llx - %#llx: not used\n", MEM_PA, MEM_BYTES,
		    MEM_FLOOR, MEM_CEILING);
		return false;
	}
	/*
	 * ... and none of it may be memory the VM manages: where a loader's device tree hands the kernel more of the lower
	 * bank (the ios-27 tree's extra RAM), a range that reached into the camera's would be written over by the DMA
	 */
	for (uint64_t pa = MEM_PA; pa < MEM_PA + MEM_BYTES; pa += PAGE_SIZE) {
		if (pmap_valid_page((ppnum_t)(pa >> PAGE_SHIFT))) {
			say("exynos_camera: the frame's memory: %#llx is the VM's RAM (the loader gave the kernel the camera's range "
			    "%#llx-%#llx): no DMA in this run\n", pa, MEM_PA, MEM_PA + MEM_BYTES - 1);
			buffer_busy = true;
			return false;
		}
	}
	if ((uint64_t)FRAME_W * 2 * FRAME_H > SLOT_BYTES || (uint64_t)RGB_OFF >= MEM_BYTES) {
		say("exynos_camera: the frame's memory: a ring of %u slots of %u bytes and a still do not fit %u bytes\n", CAM_RING_SLOTS,
		    SLOT_BYTES, MEM_BYTES);
		return false;
	}
	buffer = hakios_physmap_wc(MEM_PA, MEM_BYTES);
	if (buffer == 0) {
		say("exynos_camera: the frame's memory (%u bytes at %#llx, physical) cannot be mapped\n", MEM_BYTES, MEM_PA);
		return false;
	}
	buffer_pa = MEM_PA;
	if (cam_cached) {
		/* (with cam_switch=1 the ring of the larger frame, the rear camera's: either camera's frames are read through it) */
		buffer_cached = hakios_physmap_cached(MEM_PA, (uint64_t)CAM_RING_SLOTS * (cam_switch ? REAR_SLOT_BYTES : SLOT_BYTES));
		say("exynos_camera: cam_s9_cached=1: the ring mapped a second time, cached, for read() (at %#lx)%s\n",
		    (unsigned long)buffer_cached, buffer_cached ? "" : ": NOT mapped, read() uses the uncached mapping");
	}
	say("exynos_camera: the buffer: %u bytes at %#llx (physical, outside XNU's RAM, below 4 GB; mapped write-combined "
	    "at %#lx)\n", BUF_BYTES, buffer_pa, (unsigned long)buffer);
	return true;
}

void
buffer_fill(void)
{
	memset((void *)buffer, CANARY, CAM_RING_SLOTS * SLOT_BYTES);
	cache_flush(buffer, CAM_RING_SLOTS * SLOT_BYTES);
	frame = buffer;
}

/* What the DMA wrote: how much, how far, a checksum, the first bytes. Returns the bytes up to the last one changed. */
uint32_t
buffer_report(const char *step)
{
	const uint8_t *b = (const uint8_t *)frame;
	uint32_t changed = 0, last = 0, sum = 0, fnv = 2166136261u;

	cache_flush(frame, BUF_BYTES);
	/* eight bytes a read: the mapping is not cached, and a byte a read over 4 MB is slow */
	for (uint32_t i = 0; i < BUF_BYTES; i += 8) {
		uint64_t w = *(const volatile uint64_t *)(frame + i);

		if (w == 0xA5A5A5A5A5A5A5A5ULL) {
			continue;
		}
		for (uint32_t k = 0; k < 8; k++) {
			if (((w >> (8 * k)) & 0xff) != CANARY) {
				changed++;
				last = i + k + 1;
			}
		}
	}
	for (uint32_t i = 0; i < last; i += 8) {
		uint64_t w = *(const volatile uint64_t *)(frame + i);

		for (uint32_t k = 0; k < 8 && i + k < last; k++) {
			uint8_t c = (uint8_t)(w >> (8 * k));

			sum += c;
			fnv = (fnv ^ c) * 16777619u;
		}
	}
	frame_last = last;
	say("exynos_camera: %s: the buffer: %u bytes changed, the last at %u (%u a line over %u lines); sum %#x, FNV-1a "
	    "%#x\n", step, changed, last, last / FRAME_H, FRAME_H, sum, fnv);
	say("exynos_camera: %s: its first bytes: %02x %02x %02x %02x %02x %02x %02x %02x  %02x %02x %02x %02x %02x %02x %02x "
	    "%02x; at %u: %02x %02x %02x %02x %02x %02x %02x %02x\n", step, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
	    b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15], LINE_BYTES, b[LINE_BYTES], b[LINE_BYTES + 1],
	    b[LINE_BYTES + 2], b[LINE_BYTES + 3], b[LINE_BYTES + 4], b[LINE_BYTES + 5], b[LINE_BYTES + 6], b[LINE_BYTES + 7]);
	return last;
}

/* the buffer to all eight frame pointers and the output on (csi_hw_s_dma_addr, csi_hw_s_output_dma) */
void
dma_start(void)
{
	wr(wdma, DMA_CTRL, rd(wdma, DMA_CTRL) & ~DMA_FRAMEPTR_MASK);
	for (uint32_t i = 0; i < 8; i++) {
		wr(wdma, DMA_ADDR(i), (uint32_t)buffer_pa);
	}
	wr(wdma, VCMN + VCMN_INT_SRC, rd(wdma, VCMN + VCMN_INT_SRC));
	dma_on = true;
	wr(wdma, DMA_CTRL, rd(wdma, DMA_CTRL) | DMA_ON | DMA_UPDT_PTR_EN);
}

/* the DMA common as csi_hw_s_dma_common leaves it (found values kept, put back on the way down) */
void
dma_common(void)
{
	if (!cdma_mine) {
		cdma_found[0] = rd(cdma, CDMA_ARB_PRI);
		cdma_found[1] = rd(cdma, CDMA_CTRL);
		cdma_found[2] = rd(cdma, CDMA_SRAM_SPLIT);
		cdma_found[3] = rd(cdma, CDMA_MATRIX);
		cdma_mine = true;
	}
	wr(cdma, CDMA_ARB_PRI, (cdma_found[0] & ~0xfu) | (1u << 2) | 2u);
	wr(cdma, CDMA_CTRL, cdma_found[1] | (1u << 1));
	wr(cdma, CDMA_SRAM_SPLIT, (cdma_found[2] & ~0x03ff03ffu) | (0x140u << 16) | 0x140u);
	wr(cdma, CDMA_MATRIX, cdma_found[3] & ~0x1fu);
}

/* the link's and the WDMA's state as last read (camshot's failure line gives it) */
struct snap snap;

void
snap_take(void)
{
	if (!domain_up || csis == 0 || wdma == 0) {
		return;
	}
	snap.src0 = rd(csis, CSIS_INT_SRC0);
	snap.src1 = rd(csis, CSIS_INT_SRC1);
	snap.frm = rd(csis, CSIS_FRM_CNT_CH0);
	snap.phy = rd(csis, CSIS_PHY_STATUS);
	snap.ctrl = rd(wdma, DMA_CTRL);
	snap.act = rd(wdma, DMA_ACT_CTRL);
	snap.fcnt = rd(wdma, DMA_FCNTSEQ_STAT);
	snap.isrc = rd(wdma, VCMN + VCMN_INT_SRC);
	snap.err = rd(wdma, VCMN + VCMN_ERR_CODE);
	snap.taken = true;
}

void
dma_log(const char *step)
{
	snap_take();
	say("exynos_camera: %s: WDMA CTRL %#x, ACT_CTRL %#x, FCNTSEQ_STAT %#x; its common: INT_SRC %#x (frame start [7:4], "
	    "end [11:8], error 12, abort done 16), ERR_CODE %#x, CRC %#x, CMN_CTRL %#x; the pattern %#x\n", step,
	    rd(wdma, DMA_CTRL), rd(wdma, DMA_ACT_CTRL), rd(wdma, DMA_FCNTSEQ_STAT), rd(wdma, VCMN + VCMN_INT_SRC),
	    rd(wdma, VCMN + VCMN_ERR_CODE), rd(wdma, VCMN + VCMN_CRC_RESULT), rd(wdma, VCMN + VCMN_CMN_CTRL),
	    rd(cdma, TP_ENABLE));
	if (cam_probe) {
		say("exynos_camera: %s: the others' INT_SRC (VC0 ACT_CTRL): CSIS0 %#x (%#x), CSIS2 %#x (%#x), CSIS3 %#x (%#x)\n",
		    step, rd(other_cmn[0], 0x400 + VCMN_INT_SRC), rd(other_cmn[0], DMA_ACT_CTRL),
		    rd(other_cmn[1], 0x400 + VCMN_INT_SRC), rd(other_cmn[1], DMA_ACT_CTRL),
		    rd(other_cmn[2], 0x400 + VCMN_INT_SRC), rd(other_cmn[2], DMA_ACT_CTRL));
	}
	say("exynos_camera: %s: CSIS1 INT_SRC0 %#x (frame start [27:24], end [23:20], SOT [19:16], lost FS [15:12], lost FE "
	    "[11:8], overflow 4, wrong config 3, ECC 2, CRC 1, ID 0), INT_SRC1 %#x (V/H size mismatch [15:12]/[11:8]), "
	    "FRM_CNT_CH0 %u, PHY_STATUS %#x\n", step, rd(csis, CSIS_INT_SRC0), rd(csis, CSIS_INT_SRC1),
	    rd(csis, CSIS_FRM_CNT_CH0), rd(csis, CSIS_PHY_STATUS));
}

/* the other three CSISs' DMA interrupts unmasked for the pattern's while (so a frame that goes there shows), and back */
static uint32_t other_mask_found[3];

void
others_watch(bool on)
{
	if (!cam_probe) {
		return;         /* the other CSISs are not touched unless cam_s9_probe=1 */
	}
	for (uint32_t i = 0; i < 3; i++) {
		if (on) {
			other_mask_found[i] = rd(other_cmn[i], 0x400 + VCMN_INT_MASK);
			wr(other_cmn[i], 0x400 + VCMN_INT_MASK, VCMN_IRQ_MASK);
			wr(other_cmn[i], 0x400 + VCMN_INT_SRC, rd(other_cmn[i], 0x400 + VCMN_INT_SRC));
		} else if (others_watched && domain_up) {
			wr(other_cmn[i], 0x400 + VCMN_INT_MASK, other_mask_found[i]);
		}
	}
	others_watched = on;
}

/* the mean of a 64 x 64 patch in the middle, read as RAW10 in 16 bits (the WDMA's) at the stride given */
void
patch_mean(uint32_t stride)
{
	const uint8_t *b = (const uint8_t *)frame;
	uint64_t sum = 0;
	uint32_t lo = 1023, hi = 0, n = 0, over = 0;

	if (stride < LINE_BYTES || (uint64_t)stride * FRAME_H > BUF_BYTES) {
		say("exynos_camera: 5: a stride of %u does not hold the frame: no patch\n", stride);
		return;
	}
	for (uint32_t y = FRAME_H / 2 - 32; y < FRAME_H / 2 + 32; y++) {
		const uint8_t *line = b + (uint64_t)y * stride;

		for (uint32_t x = FRAME_W / 2 - 32; x < FRAME_W / 2 + 32; x++) {
			uint32_t w = (uint32_t)line[2 * x] | ((uint32_t)line[2 * x + 1] << 8);
			uint32_t p = w & 0x3ff;

			over += w > 0x3ff;
			sum += p;
			lo = p < lo ? p : lo;
			hi = p > hi ? p : hi;
			n++;
		}
	}
	say("exynos_camera: 5: THE PATCH (64 x 64 in the middle, 16-bit RAW10 at a stride of %u): mean %llu.%02llu of 1023 "
	    "(about 64 is black), %u to %u; %u samples above 10 bits (the fill's 0xA5A5, or not RAW10 in 16 bits)\n", stride,
	    sum / n, (sum % n) * 100 / n, lo, hi, over);
}

/*
 * The next frame end of VC0's WDMA, waited for (until `until'): the ring's slot it went to, or -1. Polled every
 * `poll_us' (0: 20 us spinning). The WDMA's active frame pointer (ACT_CTRL [4:2]) is read at the frame's end: a
 * frame start seen after it (the next frame's, its bit still set) means the pointer has moved on, and the frame done
 * is the one before. A frame start alone is taken as it comes. The first four frames after the ring was filled are
 * also checked against the fill (the last line of each slot): the slot that changed is the truth, and the pointer's
 * offset from it (slot_fix) is kept for the frames after.
 */
static uint32_t
slot_written(void)
{
	uint32_t mask = 0;

	for (uint32_t i = 0; i < CAM_RING_SLOTS; i++) {
		uint64_t w = *(const volatile uint64_t *)(buffer + (uint64_t)i * SLOT_BYTES + (uint64_t)FRAME_H * LINE_BYTES - 8);

		mask |= w != 0xA5A5A5A5A5A5A5A5ULL ? 1u << i : 0;
	}
	return mask;
}

int
frame_wait(uint64_t until, uint32_t poll_us)
{
	while (mach_absolute_time() < until) {
		uint32_t src = rd(wdma, VCMN + VCMN_INT_SRC), ptr, src2, slot, fresh;

		if (src & DMA_ERROR) {
			wr(wdma, VCMN + VCMN_INT_SRC, DMA_ERROR);
			dma_errors++;
		}
		if ((src & (DMA_FRM_START0 | DMA_FRM_END0)) == DMA_FRM_START0) {
			wr(wdma, VCMN + VCMN_INT_SRC, DMA_FRM_START0);
			src = rd(wdma, VCMN + VCMN_INT_SRC);
		}
		if (src & DMA_FRM_END0) {
			ptr = (rd(wdma, DMA_ACT_CTRL) >> 2) & 7;
			src2 = rd(wdma, VCMN + VCMN_INT_SRC);
			if (src2 & DMA_FRM_START0) {
				ptr = (ptr + 7) & 7;
			}
			wr(wdma, VCMN + VCMN_INT_SRC, DMA_FRM_END0 | (src2 & DMA_FRM_START0));
			slot = (ptr + slot_fix) % CAM_RING_SLOTS;
			if (ring_checks < CAM_RING_SLOTS) {
				fresh = slot_written() & ~ring_written;
				ring_written |= fresh;
				ring_checks++;
				if (fresh != 0 && (fresh & (fresh - 1)) == 0) {
					uint32_t truth = (uint32_t)__builtin_ctz(fresh);

					if (truth != slot) {
						slot_fix = (slot_fix + truth + CAM_RING_SLOTS - slot) % CAM_RING_SLOTS;
					}
					say("exynos_camera: the ring: frame end %u, frame pointer %u (INT_SRC %#x then %#x): slot %u by the "
					    "pointer, slot %u by the fill (the pointer's offset now %u)\n", ring_checks, ptr, src, src2, slot,
					    truth, slot_fix);
					slot = truth;
				} else {
					say("exynos_camera: the ring: frame end %u, frame pointer %u (INT_SRC %#x then %#x): slot %u; the "
					    "fill shows slots %#x new\n", ring_checks, ptr, src, src2, slot, fresh);
				}
			}
			return (int)slot;
		}
		if (poll_us == 0) {
			spin_us(20);
		} else {
			delay_for_interval(poll_us, NSEC_PER_USEC);
		}
	}
	return -1;
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
