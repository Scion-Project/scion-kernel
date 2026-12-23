/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's display controller (VeriSilicon's DC9x00 in the Tensor G5, at 0x0EE00000) as the display core's
 * controller (hakios.disp_core.h). The panel is a command-mode one: it keeps its own copy of the picture and shows a new
 * one only when the controller sends it, and this controller sends a frame only when told. So the boot loader's splash
 * stays on the glass whatever is drawn into its buffer, until somebody starts frames: this does (docs/pixel10-bringup.md).
 *
 * What it does, at start, on a Pixel 10 (hakios.lga_board.h says whether this is one):
 *   1. maps the controller and reads who it is: the chip has to be the 0x9400 and output 0 in command mode, or nothing
 *      is ever written;
 *   2. reads the controller's SMMU's three control words (reads only, ever): with the SMMU off a layer's address is
 *      physical memory, with it on it is the SMMU's own and no other buffer can be shown;
 *   3. takes over the one layer the boot loader left on, as it is: nothing is written, so the panel never goes blank;
 *   4. registers with the display core, which from then on starts one frame every refresh of the panel (on its
 *      tearing-effect pulse where the controller reports it) and shows another buffer when the display service asks: one of
 *      its own, or a finished surface as it is (disp_scanout=, the core's; docs/pixel10-scanout.md).
 * Every register access is hakios.dc9x00.h's, through the two functions below; every store is on that header's list.
 *
 * The controller's interrupts are not used: on this SoC they reach the GIC through an interrupt aggregator this kernel
 * has no driver for, so what the controller reports is read from its status register at each look (and cleared), and its
 * interrupt enables are left as the boot loader left them.
 *
 * Boot arguments:
 *   lga_display=0   not started (the boot loader's picture stays, as before this driver)
 *   lga_kick=HZ     the plain way: a frame every 1/HZ s by a timer alone, the pulse not looked for (1-120)
 *   lga_fb_dump=1   what the boot loader left, said once (hakios.lga_dpu_report.c); alone it writes nothing but selectors
 *   lga_dpu=BASE    the controller elsewhere (a test with RAM there, on any machine)
 *
 * Built into the Pixel 10's kernel alone (CONFIG_HAKIOS_LGA_DPU). Written from Google's public driver's facts
 * (hakios.dc9x00_regs.h) and held by tools/dc9x00-test.sh against a model; NOT yet seen on a Pixel 10.
 */

#include <stdint.h>
#include <kern/startup.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.disp_core.h"
#include "hakios.lga_board.h"
#include "hakios.lga_dpu.h"
#include "hakios.lga_dpu_internal.h"

#define LGA_DPU_PA              0x0EE00000ULL           /* sswrp_dpu 0x0EC00000 + dc9x00@200000 */
#define LGA_DPU_SMMU_PA         0x0ED80000ULL
#define LGA_DPU_SMMU_SIZE       0x1000
#define LGA_KICK_HZ_MAX         120u
#define LGA_START_HZ            60u                     /* until the pulse is measured or the panel's driver says */

static vm_offset_t dpu;
static struct lga_dpu_smmu smmu;
static struct dc9x00_scanout scanout;
static bool took;                                       /* scanout is the boot loader's layer */
static bool show_refused;                               /* said once */

static uint32_t
reg_rd(void *ctx __unused, uint32_t offset)
{
	return *(volatile uint32_t *)(dpu + offset);
}

static void
reg_wr(void *ctx __unused, uint32_t offset, uint32_t value)
{
	*(volatile uint32_t *)(dpu + offset) = value;
	__asm__ volatile ("dsb sy" ::: "memory");
}

static const struct dc9x00 dc = { reg_rd, reg_wr, NULL };

static uint32_t
lga_frames(void *ctx __unused)
{
	return reg_rd(NULL, DC9X00_DSI0_FRAME_CNT);
}

static uint32_t
lga_events(void *ctx __unused)
{
	return dc9x00_events(&dc);
}

static void
lga_frame_start(void *ctx __unused)
{
	dc9x00_frame_start(&dc, took ? &scanout : NULL);
}

static int
lga_show(void *ctx __unused, uint64_t phys, uint32_t rowbytes)
{
	const char *why;

	if (!took) {
		why = "no layer was taken over";
	} else if (!smmu.read || smmu.state != DC9X00_SMMU_OFF) {
		why = "the controller reads memory through its SMMU, which this does not program";
	} else {
		why = dc9x00_show(&dc, &scanout, phys, rowbytes);
	}
	if (why != NULL && !show_refused) {
		show_refused = true;
		say("lga_dpu: buffer %llx (rows of %u) not shown: %s (said once)\n", phys, rowbytes, why);
	}
	return why == NULL ? 0 : -1;
}

/* somebody else's surface as it is (hakios_disp_scan)? iOS draws blue, green, red, alpha: the boot loader's layer has to too */
static const char *
lga_scannable(void *ctx __unused, uint64_t phys, uint32_t rowbytes)
{
	uint32_t red, green, blue, alpha;

	if (!took) {
		return "no layer was taken over";
	}
	if (!smmu.read) {
		return "the controller's SMMU was not read";
	}
	if (!lga_fb_layer_masks(&scanout.info, &red, &green, &blue, &alpha) || blue != 0xffu || green != 0xff00u || red != 0xff0000u) {
		return "the boot loader's layer has its colours in another order";
	}
	return dc9x00_scannable(&scanout, smmu.state, smmu.gbpa, phys, rowbytes);
}

bool
hakios_lga_dpu_frame(struct hakios_lga_frame *frame)
{
	uint32_t red, green, blue, alpha;

	if (!took || !smmu.read || smmu.state != DC9X00_SMMU_OFF || !lga_fb_layer_masks(&scanout.info, &red, &green, &blue, &alpha) ||
	    blue != 0xffu || green != 0xff00u) {
		return false;
	}
	*frame = (struct hakios_lga_frame){ scanout.info.address, scanout.info.width, scanout.info.height, scanout.info.stride_bytes };
	return true;
}

static const struct hakios_disp_ops lga_ops = {
	.name = "lga-dc9x00",
	.frames = lga_frames,
	.show = lga_show,
	.events = lga_events,
	.frame_start = lga_frame_start,
	.scannable = lga_scannable,
};

static void
smmu_read(void)
{
	vm_offset_t va = ml_io_map((vm_offset_t)LGA_DPU_SMMU_PA, LGA_DPU_SMMU_SIZE);

	if (va == 0) {
		return;
	}
	smmu.cr0 = *(volatile uint32_t *)(va + DC9X00_SMMU_CR0);
	smmu.cr0ack = *(volatile uint32_t *)(va + DC9X00_SMMU_CR0ACK);
	smmu.gbpa = *(volatile uint32_t *)(va + DC9X00_SMMU_GBPA);
	smmu.state = dc9x00_smmu_state(smmu.cr0, smmu.cr0ack);
	smmu.read = true;
}

__startup_func
static void
lga_dpu_init(void)
{
	uint32_t on = 1, kick = 0, dump = 0;
	uint64_t base = LGA_DPU_PA;
	bool elsewhere = PE_parse_boot_argn("lga_dpu", &base, sizeof(base));
	struct dc9x00_ident id;
	const char *why;

	PE_parse_boot_argn("lga_display", &on, sizeof(on));
	PE_parse_boot_argn("lga_kick", &kick, sizeof(kick));
	PE_parse_boot_argn("lga_fb_dump", &dump, sizeof(dump));
	if ((on == 0 && dump == 0) || (!elsewhere && !lga_board_is_phone())) {
		return;
	}
	dpu = ml_io_map((vm_offset_t)base, DC9X00_MMIO_SIZE);
	if (dpu == 0) {
		say("lga_dpu: no mapping of %llx: nothing started\n", base);
		return;
	}
	dc9x00_look(&dc, &id);
	say("lga_dpu: %llx: chip %x rev %x customer %x product %x; out0 start %x sw_config %x mode %x clk_en %x; frames %u; "
	    "interrupt enables %x (left)\n", base, id.chip, id.rev, id.customer, id.product, id.out0_start, id.out0_sw_config,
	    id.out0_mode, id.out0_clk_en, id.frames, id.intr_enable);
	if (!id.is_dc9x00) {
		say("lga_dpu: chip id is not the DC9x00's %x: no register writes\n", DC9X00_CHIP_ID_9400);
		return;
	}
	if (!elsewhere) {
		smmu_read();
	} else {
		smmu.read = true;       /* a test's memory has no SMMU in front of it */
		smmu.state = DC9X00_SMMU_OFF;
	}
	say("lga_dpu: its SMMU: %s cr0 %x cr0ack %x gbpa %x%s\n", smmu.read ? "read:" : "not read:", smmu.cr0, smmu.cr0ack, smmu.gbpa,
	    smmu.state == DC9X00_SMMU_OFF && (smmu.gbpa & DC9X00_SMMU_GBPA_ABORT) ? " (off, and refuses what passes it)" : "");
	if (dump != 0) {
		lga_dpu_report(&dc, &smmu);
	}
	if (on == 0) {
		return;
	}
	if (!id.command_mode) {
		say("lga_dpu: output 0 is not in command mode: nothing started\n");
		return;
	}
	why = dc9x00_takeover(&dc, &scanout);
	took = why == NULL;
	if (took) {
		say("lga_dpu: layer %u taken over as it is: %ux%u, rows of %u, at %llx (%s)\n", scanout.layer, scanout.info.width,
		    scanout.info.height, scanout.info.stride_bytes, scanout.info.address,
		    !smmu.read ? "SMMU not read: taken as its own address, no other buffer will be shown" :
		    smmu.state == DC9X00_SMMU_OFF ? "physical: the SMMU is off" : "the SMMU's address: no other buffer will be shown");
	} else {
		say("lga_dpu: no layer taken over (%s): frames are started with the layers as they are, no buffer will be shown\n", why);
	}
	if (kick > LGA_KICK_HZ_MAX) {
		kick = LGA_KICK_HZ_MAX;
	}
	(void)hakios_disp_register(&lga_ops, NULL, kick != 0 ? kick : LGA_START_HZ, kick != 0 ? HAKIOS_DISP_PLAIN : 0);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_dpu_init);
