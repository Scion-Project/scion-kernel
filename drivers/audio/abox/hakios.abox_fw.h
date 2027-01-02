/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.abox_fw.h: ABOX's own firmware (Samsung's "calliope"), booted with abox_fw=1 before the modem starts. Included by
 * hakios.exynos_abox.c (after its blocks, rd/wr/peek/poke and the ring's area), not built alone. A call's audio on top of
 * it is hakios.abox_call_audio.h.
 *
 * Why: the voice of a call runs on ABOX's CPU (VSS, the voice processor, whose code the modem's image brings: the
 * Shannon driver copies it to the modem's shared memory at 0xF7900000). On Android, ABOX's driver boots calliope and,
 * when the modem comes online, sends it IPC_SYSTEM ABOX_START_VSS (abox.c abox_modem_notifier). Bypass mode keeps
 * ABOX's CPU off, so nothing starts VSS and the modem dies (CRASH_EXIT) as soon as a call's voice path opens.
 *
 * What is done, in Samsung's order (lineage-17.1 universal9810: abox.c abox_enable(), abox_download_firmware(),
 * abox_cpu_power/enable(), __abox_process_ipc(), the probe's iommu_map()s; abox_gic.c; abox_vss.c;
 * drivers/iommu/exynos-iommu*.h):
 *   1  ABOX's CPU off (if on), the three images in place: calliope_sram.bin in ABOX's SRAM (the rest zeroed),
 *      calliope_dram.bin in 18 MB of abox_rmem, calliope_iva.bin in 512 KB; VSS's magic word (+0x600000, the DT's
 *      magic_offset) zeroed as abox_vss.c's probe does.
 *   2  ABOX's SysMMU given a page table of 1 MB sections (lv1 entry = PA >> 4 | 2) and switched on (CTRL 5):
 *        0x80000000  DRAM image (18 MB)            0x90000000  IVA image (1 MB)
 *        0xA0000000  VSS, the modem's (7 MB)       0xD0000000  a dump area, the rest of abox_rmem (16 MB)
 *        0x10000000  itself (CHIPID, as abox.c)    the first 4 MB of abox_rmem and the bypass ring: themselves, so
 *                                                  that RDMA0/WDMA1 programmed by the AP still reach them
 *      Below 0x80000000 ABOX's CPU sees its SRAM, not the SysMMU (abox_addr_to_kernel_addr()).
 *   3  SYSREG_AUD MISC_CON 1; ABOX's GIC: GICC PRIMASK 0xFF, GICD CTRL 3, priorities 0x10, GICC CTRL 3 (the 9810's GIC
 *      is not the secure one: is_secure_gic() is only the 8895's, so no SMC).
 *   4  ABOX's CPU powered (CONFIGURATION bit 0) and released (OPTION bit 28); STATUS bit 0 awaited.
 *   5  A thread polls ABOX's messages (SRAM +0x30300, its ack word +0x305fc set to 0 once read; the AP has no
 *      handler for ABOX's GIC line here). IPC_SYSTEM BOOT_DONE (3) -> ABOX_RESUME, then ABOX_START_VSS (0xA0).
 * A message to ABOX: 764 bytes at SRAM +0x30000, its ack word +0x302fc set to 1, SGI (ipcid & 0xF) to ABOX's CPU through
 * GICD_SGIR (+0xF00), ack awaited back to 0.
 *
 * Not done (yet): the CPU's gear (its clock stays as the AP left it), the mixer's rates and formats restored after
 * boot (abox_restore_data()), the extra binaries (dsm.bin ...), L2 cache control. The images are linked into the
 * kernel (.incbin below) only when its builder took them off their own phone (tools/starlte-abox-firmware.sh); they are
 * Samsung's, not in this repository, and not to be passed on inside a kernel.
 */

#define FW_SRAM_PA              ((uint32_t)EXYNOS_ABOX_SRAM_PA)        /* abox@: "sram", 0x31000 */
#define FW_SRAM_SIZE            0x31000u
#define FW_GICD_PA              ((uint32_t)EXYNOS_ABOX_GICD_PA)        /* abox_gic@: gicd */
#define FW_GICC_PA              (FW_GICD_PA + 0x1000u)                 /* gicc */
#define FW_IPC_TX               0x30000u        /* the DT's ipc_tx_offset ... */
#define FW_IPC_RX               0x30300u        /* ipc_rx_offset */
#define FW_IPC_TX_ACK           0x302fcu        /* ipc_tx_ack_offset */
#define FW_IPC_RX_ACK           0x305fcu        /* ipc_rx_ack_offset */
#define FW_MSG_BYTES            764u            /* sizeof(ABOX_IPC_MSG): ipcid, task_id, a 756-byte union */
#define FW_DRAM_PA              (ABOX_RMEM_PA + 0x400000u)      /* 0xFB600000: after the ring and the recording's */
#define FW_DRAM_SIZE            (18u << 20)                     /* DRAM_FIRMWARE_SIZE */
#define FW_IVA_PA               (FW_DRAM_PA + FW_DRAM_SIZE)     /* 0xFC800000 */
#define FW_IVA_SIZE             0x80000u                        /* IVA_FIRMWARE_SIZE (a 1 MB section mapped) */
#define FW_PT_PA                (FW_IVA_PA + 0x100000u)         /* 0xFC900000: the lv1 table, 16 KB */
#define FW_PT_BYTES             0x4000u
#define FW_DUMP_PA              (FW_PT_PA + 0x100000u)          /* 0xFCA00000 to abox_rmem's end */
#define FW_DUMP_SIZE            (ABOX_RMEM_PA + ABOX_RMEM_SIZE - FW_DUMP_PA)
#define FW_VSS_PA               0xF7900000u     /* VSS, the modem's: modem_if (0xF0000000, the Shannon driver's CP_MEM_PA) +
                                                 * cp_size 0x7900000, where the Shannon driver copies RADIO's VSS entry;
                                                 * NOT the node name shmem@F6E00000 + cp_size (0xFE700000: cppre25-26) */
#define FW_VSS_SIZE             0x700000u
#define FW_VSS_MAGIC            0x600000u       /* abox_vss@0 magic_offset */
#define FW_CALL_BUF_PA          (ABOX_RMEM_PA + ABOX_RMEM_SIZE - 0x200000u)     /* abox_rmem's last 2 MB: RDMA4's, WDMA2's */
#define FW_IOVA_RDMA4           0x91400000u     /* IOVA_RDMA_BUFFER(4) */
#define FW_IOVA_WDMA2           0x92200000u     /* IOVA_WDMA_BUFFER(2) */
#define FW_VPARAM_PA            0xF9000000u     /* VSS's parameters: the modem image's memory table "VPA" at 0x9000000, 2 MB
                                                 * (shm_get_vparam_base(): after ZMC); abox.c maps it at IOVA_VSS_PARAMETER */
#define FW_VPARAM_SIZE          0x200000u
#define FW_IOVA_VPARAM          0xA1000000u     /* IOVA_VSS_PARAMETER: VSS's Audio_ABOX_CH_Create reads it (0xA100000C faulted) */
#define FW_SYSREG_MISC_CON      0x032Cu         /* ABOX_SYSREG_MISC_CON */
#define FW_IOVA_DRAM            0x80000000u
#define FW_IOVA_IVA             0x90000000u
#define FW_IOVA_VSS             0xA0000000u
#define FW_IOVA_DUMP            0xD0000000u
#define FW_MMU_CTRL_ENABLE      0x5u            /* CTRL_ENABLE */
#define FW_MMU_CTRL_BLOCK       0x7u            /* CTRL_BLOCK */
#define FW_MMU_CFG_MASK         0x301F1F8Cu
#define FW_MMU_FLUSH            0x010u
#define FW_MMU_INT_STATUS       0x060u
#define FW_MMU_INT_CLEAR        0x064u
#define FW_MMU_FAULT_ADDR       0x070u
#define FW_MMU_FAULT_INFO       0x078u
#define FW_ABOX_CPU_PC          0x2C3Cu         /* ABOX_CPU_PC, in ABOX's SFR */

_Static_assert(FW_DUMP_PA + 0x100000u <= ABOX_RMEM_PA + ABOX_RMEM_SIZE, "abox fw: abox_rmem too small");

/* the images: only in a kernel whose builder has them (tools/starlte-abox-firmware.sh writes this header: FW_DIR) */
#if __has_include("hakios.abox_fw_images.h")
#include "hakios.abox_fw_images.h"
#define FW_IMAGES 1
#define FW_INCBIN(name, file)                                                                   \
	__asm__(".section __TEXT,__const\n.p2align 4\n.globl _" #name "\n_" #name ":\n"           \
	    ".incbin \"" file "\"\n.globl _" #name "_end\n_" #name "_end:\n.text\n")
FW_INCBIN(hk_calliope_sram, FW_DIR "calliope_sram.bin");
FW_INCBIN(hk_calliope_dram, FW_DIR "calliope_dram.bin");
FW_INCBIN(hk_calliope_iva, FW_DIR "calliope_iva.bin");
extern const uint8_t hk_calliope_sram[], hk_calliope_sram_end[];
extern const uint8_t hk_calliope_dram[], hk_calliope_dram_end[];
extern const uint8_t hk_calliope_iva[], hk_calliope_iva_end[];

/* the DT's ext_bin@N (area 1: the DRAM image, at these offsets), abox_download_extra_firmware(); dsm.bin and
 * dsm_tune.bin (the speaker's protection, ext_bin@0 and @6) not taken off the phone yet */
FW_INCBIN(hk_ext_ap_audio, FW_DIR "AP_AUDIO_SLSI.bin");
FW_INCBIN(hk_ext_bargein, FW_DIR "APBargeIn_AUDIO_SLSI.bin");
FW_INCBIN(hk_ext_booster, FW_DIR "SoundBoosterParam.bin");
FW_INCBIN(hk_ext_apdv, FW_DIR "APDV_AUDIO_SLSI.bin");
FW_INCBIN(hk_ext_bibf, FW_DIR "APBiBF_AUDIO_SLSI.bin");
extern const uint8_t hk_ext_ap_audio[], hk_ext_ap_audio_end[], hk_ext_bargein[], hk_ext_bargein_end[];
extern const uint8_t hk_ext_booster[], hk_ext_booster_end[], hk_ext_apdv[], hk_ext_apdv_end[];
extern const uint8_t hk_ext_bibf[], hk_ext_bibf_end[];
#else
#define FW_IMAGES 0
static const uint8_t hk_calliope_sram[1];
#define hk_calliope_sram_end hk_calliope_sram
static const uint8_t hk_calliope_dram[1];
#define hk_calliope_dram_end hk_calliope_dram
static const uint8_t hk_calliope_iva[1];
#define hk_calliope_iva_end hk_calliope_iva
static const uint8_t hk_ext_ap_audio[1];
#define hk_ext_ap_audio_end hk_ext_ap_audio
static const uint8_t hk_ext_bargein[1];
#define hk_ext_bargein_end hk_ext_bargein
static const uint8_t hk_ext_booster[1];
#define hk_ext_booster_end hk_ext_booster
static const uint8_t hk_ext_apdv[1];
#define hk_ext_apdv_end hk_ext_apdv
static const uint8_t hk_ext_bibf[1];
#define hk_ext_bibf_end hk_ext_bibf
#endif
static const struct {
	const char *name;
	uint32_t offset;
	const uint8_t *from, *end;
} fw_ext[] = {
	{ "AP_AUDIO_SLSI.bin", 0x7e0000, hk_ext_ap_audio, hk_ext_ap_audio_end },
	{ "APBargeIn_AUDIO_SLSI.bin", 0x7dc000, hk_ext_bargein, hk_ext_bargein_end },
	{ "SoundBoosterParam.bin", 0x4fc000, hk_ext_booster, hk_ext_booster_end },
	{ "APDV_AUDIO_SLSI.bin", 0x4d0000, hk_ext_apdv, hk_ext_apdv_end },
	{ "APBiBF_AUDIO_SLSI.bin", 0x7df000, hk_ext_bibf, hk_ext_bibf_end },
};

static struct block fwsram = { "ABOX_SRAM", FW_SRAM_PA, FW_SRAM_SIZE, 0 };
static struct block gicd = { "ABOX_GICD", FW_GICD_PA, 0x1000, 0 };
static struct block gicc = { "ABOX_GICC", FW_GICC_PA, 0x1000, 0 };
static vm_offset_t fw_dram, fw_iva, fw_pt, fw_dump, fw_vss_magic, fw_vss_head;
static vm_offset_t fw_call_buf;           /* abox_rmem's last 2 MB: RDMA4's and WDMA2's buffers */
static volatile uint32_t fw_version, fw_msgs, fw_faults;
static bool fw_poller_on;
enum { FW_OFF = 0, FW_BOOTING, FW_READY, FW_VSS };

static void fw_call_poll(void);         /* hakios.abox_call_audio.h: what a call wants done, in the poller */

static const char *
fw_state_name(void)
{
	return fw_state == FW_OFF ? "off" : fw_state == FW_BOOTING ? "booting" : fw_state == FW_READY ? "ready (BOOT_DONE)" :
	       "VSS started";
}

static bool
fw_map(void)
{
	struct block *all[] = { &fwsram, &gicd, &gicc };

	for (unsigned i = 0; i < 3; i++) {
		if (all[i]->va == 0 && (all[i]->va = ml_io_map(all[i]->pa, all[i]->size)) == 0) {
			say("abox: fw: cannot map %s at %#x\n", all[i]->name, all[i]->pa);
			return false;
		}
	}
	if (fw_dram == 0) {
		fw_dram = ml_io_map_unmappable(FW_DRAM_PA, FW_DRAM_SIZE, VM_WIMG_WCOMB);
		fw_iva = ml_io_map_unmappable(FW_IVA_PA, 0x100000u, VM_WIMG_WCOMB);
		fw_pt = ml_io_map_unmappable(FW_PT_PA, FW_PT_BYTES, VM_WIMG_WCOMB);
		fw_dump = ml_io_map_unmappable(FW_DUMP_PA, PAGE_SIZE, VM_WIMG_WCOMB);
		fw_vss_magic = ml_io_map_unmappable(FW_VSS_PA + FW_VSS_MAGIC, PAGE_SIZE, VM_WIMG_WCOMB);
		fw_vss_head = ml_io_map_unmappable(FW_VSS_PA, PAGE_SIZE, VM_WIMG_WCOMB);
	}
	if (fw_dram == 0 || fw_iva == 0 || fw_pt == 0 || fw_dump == 0 || fw_vss_magic == 0) {
		say("abox: fw: abox_rmem or VSS could not be mapped\n");
		return false;
	}
	return true;
}

/* an image copied in, the rest of its area zeroed: 32-bit stores (SRAM takes no wider), then read back */
static bool
fw_load(const char *name, vm_offset_t to, const uint8_t *from, const uint8_t *end, uint32_t area)
{
	uint32_t bytes = (uint32_t)(end - from), bad = 0;

	if (bytes > area) {
		say("abox: fw: %s is %u bytes, its area %u\n", name, bytes, area);
		return false;
	}
	for (uint32_t o = 0; o < area; o += 4) {
		uint32_t v = 0;

		if (o < bytes) {
			memcpy(&v, from + o, bytes - o >= 4 ? 4 : bytes - o);
		}
		*(volatile uint32_t *)(to + o) = v;
	}
	__builtin_arm_dsb(0xf);
	for (uint32_t o = 0; o + 4 <= bytes; o += 4) {
		uint32_t v;

		memcpy(&v, from + o, 4);
		bad += *(volatile uint32_t *)(to + o) != v;
	}
	say("abox: fw: %s: %u bytes in, %u-byte area, %u words read back wrong\n", name, bytes, area, bad);
	return bad == 0;
}

static void
fw_sections(uint32_t iova, uint64_t pa, uint32_t bytes)
{
	for (uint32_t o = 0; o < bytes; o += 0x100000u) {
		((volatile uint32_t *)fw_pt)[(iova + o) >> 20] = (uint32_t)((pa + o) >> 4) | 2u;
	}
}

/* the bypass ring (iOS's sound, RDMA0 programmed by the AP) mapped to itself, if it is not on one of calliope's addresses */
static bool
fw_map_ring_into_table(void)
{
	uint64_t first, last;
	bool clash = false;

	if (area_pa == 0 || fw_pt == 0) {
		return false;
	}
	first = area_pa & ~0xFFFFFull;
	last = (area_pa + AREA_BYTES - 1) & ~0xFFFFFull;
	for (uint64_t s = first; s <= last; s += 0x100000u) {
		uint32_t e = ((volatile uint32_t *)fw_pt)[s >> 20];

		clash |= e != 0 && e != ((uint32_t)(s >> 4) | 2u);
	}
	if (clash) {
		say("abox: fw: the bypass ring at %#llx falls on one of calliope's addresses: not mapped (no iOS sound)\n", area_pa);
		return false;
	}
	fw_sections((uint32_t)first, first, (uint32_t)(last - first) + 0x100000u);
	return true;
}

/* a stream starts while calliope runs: the ring (perhaps had only now) into the table, the TLB flushed */
static void
fw_map_ring(void)
{
	if (fw_map_ring_into_table()) {
		__builtin_arm_dsb(0xf);
		wr(&mmu, FW_MMU_FLUSH, 1);
	}
}

static void
fw_mmu_on(void)
{
	uint32_t cfg;

	for (uint32_t i = 0; i < FW_PT_BYTES / 4; i++) {
		((volatile uint32_t *)fw_pt)[i] = 0;
	}
	fw_sections(FW_IOVA_DRAM, FW_DRAM_PA, FW_DRAM_SIZE);
	fw_sections(FW_IOVA_IVA, FW_IVA_PA, 0x100000u);
	fw_sections(FW_IOVA_VSS, FW_VSS_PA, FW_VSS_SIZE);
	fw_sections(FW_IOVA_VPARAM, FW_VPARAM_PA, FW_VPARAM_SIZE);
	fw_sections(FW_IOVA_DUMP, FW_DUMP_PA, (uint32_t)FW_DUMP_SIZE - 0x200000u);  /* (its last 2 MB the call's) */
	fw_sections(FW_IOVA_RDMA4, FW_CALL_BUF_PA, 0x100000u);
	fw_sections(FW_IOVA_WDMA2, FW_CALL_BUF_PA + 0x100000u, 0x100000u);
	{
		vm_offset_t b = fw_call_buf != 0 ? fw_call_buf : ml_io_map_unmappable(FW_CALL_BUF_PA, 0x200000u, VM_WIMG_WCOMB);

		fw_call_buf = b;

		if (b != 0) {
			for (uint32_t i = 0; i < 0x200000u / 8; i++) {
				((volatile uint64_t *)b)[i] = 0;
			}
		}
	}
	fw_sections(0x10000000u, 0x10000000u, 0x100000u);
	fw_sections(ABOX_RMEM_PA, ABOX_RMEM_PA, 0x400000u);
	fw_map_ring_into_table();
	__builtin_arm_dsb(0xf);
	step = 2;
	(void)poke(&mmu, "MMU_CTRL (block)", MMU_CTRL, FW_MMU_CTRL_BLOCK);
	cfg = (rd(&mmu, MMU_CFG) & ~FW_MMU_CFG_MASK) | (1u << 11) | (0xFu << 7);    /* QOS override, qos 0xF (the DT's) */
	(void)poke(&mmu, "MMU_CFG", MMU_CFG, cfg);
	(void)poke(&mmu, "MMU_PT_BASE", MMU_PT_BASE, FW_PT_PA >> 12);
	wr(&mmu, FW_MMU_FLUSH, 1);
	wr(&mmu, FW_MMU_INT_CLEAR, 0xFFFFFFFFu);
	(void)poke(&mmu, "MMU_CTRL (enable)", MMU_CTRL, FW_MMU_CTRL_ENABLE);
}

/* ABOX_IPC_MSG: ipcid, task_id, then the union: its msgtype and four words (an IPC_PCMTASK_MSG: msgtype, channel_id,
 * then its params) */
static int
fw_send_task(uint32_t ipcid, uint32_t task, uint32_t msgtype, uint32_t p1, uint32_t p2, uint32_t p3, uint32_t p4)
{
	uint32_t words[FW_MSG_BYTES / 4] = { 0 };
	uint64_t took;

	words[0] = ipcid;
	words[1] = task;
	words[2] = msgtype;
	words[3] = p1;
	words[4] = p2;
	words[5] = p3;
	words[6] = p4;
	for (uint32_t i = 0; i < FW_MSG_BYTES / 4; i++) {
		*(volatile uint32_t *)(fwsram.va + FW_IPC_TX + 4 * i) = words[i];
	}
	wr(&fwsram, FW_IPC_TX_ACK, 1);
	wr(&gicd, 0xF00, (1u << 16) | (ipcid & 0xFu));         /* GICD_SGIR: CPU 0 of ABOX's */
	if (!wait_bits(&fwsram, FW_IPC_TX_ACK, 0xFFFFFFFFu, 0, 1000000, &took)) {
		say("abox: fw: message %u/%#x to ABOX not taken in 1 s (ack word %#x)\n", ipcid, msgtype, rd(&fwsram, FW_IPC_TX_ACK));
		wr(&fwsram, FW_IPC_TX_ACK, 0);
		return ETIMEDOUT;
	}
	say("abox: fw: message %u/%#x (%#x %#x %#x %#x) taken by ABOX in %llu us\n", ipcid, msgtype, p1, p2, p3, p4, took);
	return 0;
}

static int
fw_send(uint32_t ipcid, uint32_t msgtype, uint32_t p1, uint32_t p2, uint32_t p3)
{
	return fw_send_task(ipcid, 0, msgtype, p1, p2, p3, 0);
}

/*
 * ABOX's CPU gear. calliope asks (IPC_SYSTEM ABOX_CHANGE_GEAR 4: param1 the gear, param2 the asker's id, e.g. VSS's
 * vhm_Abox_Absolute_Lock 0xABC0ABC0, ABOX_CPU_GEAR_ABSOLUTE) and Android answers by moving the AUD DVFS domain to the
 * lowest gear asked (pm_qos_aud: 1180000 800000 590000 394000 kHz for gears 1-4, nothing from 5 on) and telling it
 * (ABOX_CHANGED_GEAR 9: the clock in Hz, the time in s and ns: abox_notify_cpu_gear()); VSS waits for that. Here the
 * CPU's own divider DIV_CLK_AUD_PLL (CMU_AUD +0x1820, from PLL_AUD's 1179.648 MHz, the CPU alone takes it) is set: 1
 * (590 MHz) at most, as 590, 394 and 295 MHz have the same voltage in ACPM's AUD table (581250 uV) and 800 MHz and up
 * do not; 3 (295 MHz, the boot's) when nobody asks.
 */
#define FW_CMU_DIV_AUD_PLL      0x1820u
#define FW_GEAR_REQS            8
static struct {
	uint32_t id, gear;
} fw_gears[FW_GEAR_REQS];

static bool fw_gear_high;     /* the APM was asked for the AUD domain's top level */

static uint32_t
fw_cpu_hz(void)
{
	return 1179648000u / ((rd(&cmu, FW_CMU_DIV_AUD_PLL) & 0x7u) + 1);
}

static void
fw_gear(uint32_t gear, uint32_t id)
{
	uint32_t lowest = 12, div;
	unsigned i, free_at = FW_GEAR_REQS;
	uint64_t ns;

	for (i = 0; i < FW_GEAR_REQS; i++) {
		if (fw_gears[i].id == id) {
			break;
		}
		if (fw_gears[i].id == 0 && free_at == FW_GEAR_REQS) {
			free_at = i;
		}
	}
	if (i == FW_GEAR_REQS) {
		i = free_at;
	}
	if (i < FW_GEAR_REQS) {
		fw_gears[i].id = id;
		fw_gears[i].gear = gear;
	}
	for (i = 0; i < FW_GEAR_REQS; i++) {
		if (fw_gears[i].id != 0 && fw_gears[i].gear < lowest) {
			lowest = fw_gears[i].gear;
		}
	}
	div = lowest <= 3 ? 1 : lowest == 4 ? 2 : 3;
	/*
	 * Gears 1 and 2 (VSS's ABOX_CPU_GEAR_CALL_VSS 0xCA11 asks gear 1 for the whole call): 1180 MHz, which needs the AUD
	 * rail's higher voltage (712500 uV in ACPM's table): asked of the APM, which applies the voltage with the rate. The
	 * divider is then read: 0 means the APM made it, and only then is 1180 MHz kept; else 590 MHz as before. Leaving
	 * gear 1, the APM is asked for 295000 (the boot's level) before the divider goes back.
	 */
	if (lowest <= 2) {
		uint32_t pll0 = rd(&cmu, 0x0120);
		int error = hakios_acpm_dvfs_set(ACPM_DVFS_AUD, 1180000);
		uint32_t now = rd(&cmu, FW_CMU_DIV_AUD_PLL) & 0x7u;

		say("abox: fw: gear %u: ACPM AUD DVFS 1180000 kHz (error %d): DIV_CLK_AUD_PLL %u, PLL_CON0 %#x -> %#x\n", lowest,
		    error, now, pll0, rd(&cmu, 0x0120));
		fw_gear_high = error == 0;
		if (error == 0 && now == 0) {
			div = 0;
		}
	} else if (fw_gear_high) {
		fw_gear_high = false;
		(void)poke_bits(&cmu, "DIV_CLK_AUD_PLL (ABOX's CPU)", FW_CMU_DIV_AUD_PLL, 0x7u, div);
		say("abox: fw: ACPM AUD DVFS back to 295000 kHz (error %d)\n", hakios_acpm_dvfs_set(ACPM_DVFS_AUD, 295000));
	}
	(void)poke_bits(&cmu, "DIV_CLK_AUD_PLL (ABOX's CPU)", FW_CMU_DIV_AUD_PLL, 0x7u, div);
	ns = mach_absolute_time();
	absolutetime_to_nanoseconds(ns, &ns);
	say("abox: fw: gear %u asked by %#x: the lowest asked %u, ABOX's CPU at %u Hz\n", gear, id, lowest, fw_cpu_hz());
	(void)fw_send(1, 9 /* ABOX_CHANGED_GEAR */, fw_cpu_hz(), (uint32_t)(ns / 1000000000u), (uint32_t)(ns % 1000000000u));
}

static volatile uint32_t fw_gear_asked, fw_gear_id;
static volatile bool fw_gear_pending, fw_gear_tell;

/* one message from ABOX */
static void
fw_received(const uint32_t *m)
{
	uint32_t ipcid = m[0], type = m[2];
	bool say_it = fw_msgs < 60 || fw_msgs % 200 == 0;

	fw_msgs++;
	if (ipcid == 1 /* IPC_SYSTEM */) {
		switch (type) {
		case 3:         /* ABOX_BOOT_DONE: param3 the version, 4 characters */
			fw_version = m[5];
			say("abox: fw: BOOT_DONE: calliope is ready (version %c%c%c%c)\n", (char)(m[5] >> 24), (char)(m[5] >> 16),
			    (char)(m[5] >> 8), (char)m[5]);
			fw_state = FW_READY;
			fw_gear_tell = true;    /* (abox_boot_done_work_func: the gear asked, so calliope is told its clock) */
			return;
		case 4:         /* ABOX_CHANGE_GEAR: the gear, the asker */
			say("abox: fw: calliope asks for gear %u (%#x)\n", m[3], m[4]);
			fw_gear_asked = m[3];
			fw_gear_id = m[4];
			fw_gear_pending = true;
			return;
		case 0x10:      /* ABOX_REPORT_LOG */
			say("abox: fw: calliope's log buffer: %u bytes at %#x\n", m[3], m[4]);
			return;
		case 0xFA:      /* ABOX_REPORT_FAULT */
			fw_faults++;
			say("abox: fw: calliope REPORTS A FAULT: %#x %#x %#x\n", m[3], m[4], m[5]);
			return;
		default:
			break;
		}
	}
	if (say_it) {
		say("abox: fw: from ABOX: ipcid %u type %#x (%#x %#x %#x)\n", ipcid, type, m[3], m[4], m[5]);
	}
}

static void
fw_poll(__unused void *arg, __unused wait_result_t wr_)
{
	for (;;) {
		if (fwsram.va != 0 && rd(&fwsram, FW_IPC_RX_ACK) != 0) {
			uint32_t m[FW_MSG_BYTES / 4];

			for (uint32_t i = 0; i < FW_MSG_BYTES / 4; i++) {
				m[i] = *(volatile uint32_t *)(fwsram.va + FW_IPC_RX + 4 * i);
			}
			wr(&fwsram, FW_IPC_RX_ACK, 0);
			fw_received(m);
		}
		if (gicc.va != 0) {
			uint32_t iar = rd(&gicc, 0x00C);            /* GICC_IAR: ABOX's lines to the AP, acknowledged */
			uint32_t id = iar & 0x3FF;

			if (id < 1021) {
				wr(&gicc, 0x010, iar);              /* EOI */
				if (id < 16) {
					wr(&gicc, 0x1000, iar);     /* DIR */
				}
			}
		}
		fw_call_poll();
		if (fw_gear_pending) {
			fw_gear_pending = false;
			fw_gear(fw_gear_asked, fw_gear_id);
		}
		if (fw_gear_tell && fw_state >= FW_READY) {
			uint64_t ns = mach_absolute_time();

			fw_gear_tell = false;
			absolutetime_to_nanoseconds(ns, &ns);
			(void)fw_send(1, 9 /* ABOX_CHANGED_GEAR */, fw_cpu_hz(), (uint32_t)(ns / 1000000000u), (uint32_t)(ns % 1000000000u));
		}
		if (fw_state == FW_READY && fw_vss_wanted) {
			fw_vss_wanted = false;
			(void)fw_send(1, 2 /* ABOX_RESUME */, 0, 0, 0);
			if (fw_send(1, 0xA0 /* ABOX_START_VSS */, 0, 0, 0) == 0) {
				fw_state = FW_VSS;
				say("abox: fw: ABOX_START_VSS sent: VSS runs on ABOX's CPU now\n");
			}
		}
		delay(2000);
	}
}

static void
fw_status(void)
{
	say("abox: fw: %s; CPU CONFIGURATION %#x STATUS %#x OPTION %#x; PC %#x; MMU CTRL %#x INT %#x FAULT %#x (%#x); "
	    "tx ack %#x rx ack %#x; %u messages from ABOX, %u faults; VSS magic %#x\n", fw_state_name(), rd(&pmu, PMU_ABOX_CPU_CONFIG),
	    rd(&pmu, PMU_ABOX_CPU_STATUS), rd(&pmu, PMU_ABOX_CPU_OPTION), rd(&abox, FW_ABOX_CPU_PC), rd(&mmu, MMU_CTRL),
	    rd(&mmu, FW_MMU_INT_STATUS), rd(&mmu, FW_MMU_FAULT_ADDR), rd(&mmu, FW_MMU_FAULT_INFO),
	    fwsram.va ? rd(&fwsram, FW_IPC_TX_ACK) : 0, fwsram.va ? rd(&fwsram, FW_IPC_RX_ACK) : 0, fw_msgs, fw_faults,
	    fw_vss_magic != 0 ? *(volatile uint32_t *)fw_vss_magic : 0);
}

static void
fw_cpu_off(void)
{
	(void)poke_bits(&pmu, "ABOX_CPU_OPTION (ENABLE_CPU off)", PMU_ABOX_CPU_OPTION, PMU_ABOX_CPU_ENABLE, 0);
	(void)poke_bits(&pmu, "ABOX_CPU_CONFIGURATION (power off)", PMU_ABOX_CPU_CONFIG, 1, 0);
}

/* abox_fw=1: the whole boot, before the modem starts; the poller sends RESUME and START_VSS once BOOT_DONE comes */
static void
fw_boot(void)
{
	uint64_t took;

	if ((rd(&pmu, PMU_AUD_STATUS) & 0xF) != 0xF) {
		say("abox: fw: the AUD domain is off (no sound started yet?): not now\n");
		return;
	}
	if (!FW_IMAGES) {
		say("abox: fw: this kernel was built without ABOX's firmware (tools/starlte-abox-firmware.sh): no calls\n");
		return;
	}
	if (!fw_map()) {
		return;
	}
	say("abox: fw: 1: ABOX's CPU off, the images in\n");
	fw_cpu_off();
	fw_state = FW_BOOTING;
	fw_vss_wanted = true;
	fw_msgs = fw_faults = 0;
	if (!fw_load("calliope_sram.bin", fwsram.va, hk_calliope_sram, hk_calliope_sram_end, FW_SRAM_SIZE) ||
	    !fw_load("calliope_dram.bin", fw_dram, hk_calliope_dram, hk_calliope_dram_end, FW_DRAM_SIZE) ||
	    !fw_load("calliope_iva.bin", fw_iva, hk_calliope_iva, hk_calliope_iva_end, FW_IVA_SIZE)) {
		fw_state = FW_OFF;
		return;
	}
	for (unsigned i = 0; i < sizeof(fw_ext) / sizeof(fw_ext[0]); i++) {
		uint32_t bytes = (uint32_t)(fw_ext[i].end - fw_ext[i].from);

		/* (copied over the DRAM image's zeroes, not zeroing round them: their own size only) */
		if (fw_ext[i].offset + bytes > FW_DRAM_SIZE || !fw_load(fw_ext[i].name, fw_dram + fw_ext[i].offset, fw_ext[i].from,
		    fw_ext[i].end, (bytes + 3) & ~3u)) {
			say("abox: fw: %s not put in\n", fw_ext[i].name);
		}
	}
	/* abox_vss.c zeroes it at probe, before the modem runs (the modem writes 0xFACEBA98 there once VSS's code is in,
	 * and VSS, polling, then shakes hands): a warm restart leaves the last run's */
	say("abox: fw: VSS's magic word (%#x) reads %#x: zeroed; VSS's first word %#x\n", FW_VSS_PA + FW_VSS_MAGIC,
	    *(volatile uint32_t *)fw_vss_magic,
	    fw_vss_head != 0 ? *(volatile uint32_t *)fw_vss_head : 0);
	*(volatile uint32_t *)fw_vss_magic = 0;
	__builtin_arm_dsb(0xf);
	say("abox: fw: 2: the SysMMU's table at %#x, on\n", FW_PT_PA);
	fw_mmu_on();
	say("abox: fw: 3: MISC_CON, ABOX's GIC\n");
	(void)poke(&sysreg, "MISC_CON", FW_SYSREG_MISC_CON, 1);
	wr(&gicc, 0x004, 0xFF);                 /* GICC_PMR */
	wr(&gicd, 0x000, 0x3);                  /* GICD_CTLR */
	for (uint32_t i = 0; i < 40; i++) {
		wr(&gicd, 0x400 + 4 * i, 0x10101010u);
	}
	wr(&gicc, 0x000, 0x3);                  /* GICC_CTLR */
	wr(&fwsram, FW_IPC_TX_ACK, 0);
	wr(&fwsram, FW_IPC_RX_ACK, 0);
	if (!fw_poller_on) {
		thread_t t;

		if (kernel_thread_start(fw_poll, NULL, &t) == KERN_SUCCESS) {
			thread_deallocate(t);
			fw_poller_on = true;
		}
	}
	say("abox: fw: 4: ABOX's CPU powered and released\n");
	(void)poke_bits(&pmu, "ABOX_CPU_CONFIGURATION (power on)", PMU_ABOX_CPU_CONFIG, 1, 1);
	(void)poke_bits(&pmu, "ABOX_CPU_OPTION (ENABLE_CPU)", PMU_ABOX_CPU_OPTION, PMU_ABOX_CPU_ENABLE, PMU_ABOX_CPU_ENABLE);
	if (!wait_bits(&pmu, PMU_ABOX_CPU_STATUS, 1, 1, 100000, &took)) {
		say("abox: fw: ABOX's CPU did not come up in 100 ms\n");
	}
	for (int i = 0; i < 300 && fw_state == FW_BOOTING; i++) {
		delay(10000);
	}
	fw_status();
	if (fw_state == FW_BOOTING) {
		say("abox: fw: no BOOT_DONE in 3 s\n");
	}
}
