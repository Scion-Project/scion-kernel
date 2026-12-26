/*
 * hakios.abox_fw.h: ABOX's own firmware (Samsung's "calliope"), booted from the console: "abox fw". Included by
 * hakios.exynos_abox.c (after its blocks, rd/wr/peek/poke and the ring's area), not built alone.
 *
 * Why: the voice of a call runs on ABOX's CPU (VSS, the voice processor, whose code the modem's image brings: the
 * Shannon driver copies it to the modem's shared memory at 0xF7900000). On Android, ABOX's driver boots calliope and,
 * when the modem comes online, sends it IPC_SYSTEM ABOX_START_VSS (abox.c abox_modem_notifier). Bypass mode keeps
 * ABOX's CPU off, so nothing starts VSS and the modem dies (CRASH_EXIT) as soon as a call's voice path opens.
 *
 * What "abox fw" does, in Samsung's order (lineage-17.1 universal9810: abox.c abox_enable(), abox_download_firmware(),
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
static const uint8_t name[1];
#define name_end name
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
static volatile uint32_t fw_call_wanted;        /* 1: a call began, 2: it ended (from the Shannon driver) */

/*
 * The Shannon driver: a call began (1) or ended (0). Android's audio HAL sets ABOX's "Sound Type" and "Audio Mode"
 * (abox.c abox_sound_type_put_ipc(), abox_audio_mode_put_ipc(): IPC_SYSTEM ABOX_SET_TYPE 0x60 and ABOX_SET_MODE 0x50)
 * when a call starts; without them VSS takes no part and the modem dies once the voice opens. Only a flag here: the
 * poller sends them (the Shannon driver's thread must not wait on ABOX).
 */
void hakios_abox_call(int on);
void
hakios_abox_call(int on)
{
	if (fw_state >= 2 /* FW_READY, below */) {
		fw_call_wanted = on ? 1 : 2;
	}
}

enum { FW_OFF = 0, FW_BOOTING, FW_READY, FW_VSS };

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
			say("abox> fw: cannot map %s at %#x\n", all[i]->name, all[i]->pa);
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
		say("abox> fw: abox_rmem or VSS could not be mapped\n");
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
		say("abox> fw: %s is %u bytes, its area %u\n", name, bytes, area);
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
	say("abox> fw: %s: %u bytes in, %u-byte area, %u words read back wrong\n", name, bytes, area, bad);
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
		say("abox> fw: the bypass ring at %#llx falls on one of calliope's addresses: not mapped (no iOS sound)\n", area_pa);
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
		say("abox> fw: message %u/%#x to ABOX not taken in 1 s (ack word %#x)\n", ipcid, msgtype, rd(&fwsram, FW_IPC_TX_ACK));
		wr(&fwsram, FW_IPC_TX_ACK, 0);
		return ETIMEDOUT;
	}
	say("abox> fw: message %u/%#x (%#x %#x %#x %#x) taken by ABOX in %llu us\n", ipcid, msgtype, p1, p2, p3, p4, took);
	return 0;
}

static int
fw_send(uint32_t ipcid, uint32_t msgtype, uint32_t p1, uint32_t p2, uint32_t p3)
{
	return fw_send_task(ipcid, 0, msgtype, p1, p2, p3, 0);
}

/*
 * A call's voice, as Android makes it. The audio HAL (mixer_paths.xml "incall_nb-handset" and "-mic") routes
 * SIFS0 -> UAIF1 (the amplifiers; "One Stop Mode" Receiver), UAIF0 (the codec's AIF1: the microphones) -> NSRC1 ->
 * SIFM1 -> WDMA2, and opens its "baseband" PCMs (pcmdai baseband_link 4, baseband_capture_link 10): RDMA4 and WDMA2, the
 * DT's type = "call" DMAs. Those PCMs carry no data from the AP; abox_rdma.c/abox_wdma.c only tell calliope (IPC_PCMPLAYBACK
 * 2 / IPC_PCMCAPTURE 3, channel 4 / 2: PCM_PLTDAI_OPEN 11, PCM_SET_BUFFER 20 at IOVA_RDMA_BUFFER(4) / IOVA_WDMA_BUFFER(2),
 * PCM_PLTDAI_HW_PARAMS 14, _PREPARE 16, _TRIGGER 17 with 1), and VSS then moves the modem's voice through them. For a
 * call they also raise ABOX's CPU gear to its highest (pm_qos_aud 1180000 kHz: ACPM's AUD DVFS here), and the mixer's
 * rate and format are calliope's from abox_restore_data() (IPC_ABOX_CONFIG 0xA: SET_MIXER_SAMPLE_RATE 1, _FORMAT 0x10).
 */
#define FW_CALL_PERIOD          1920u           /* 480 frames of 2 x 16 bits: 10 ms at 48 kHz */
#define FW_CALL_PERIODS         4u
#define FW_SPUS_CHAIN4_MASK     (0xFu << 16)    /* SPUS_CTRL0 chain 4: ASRC [16], OUT [18:17], IN [19] */
#define FW_SPUS_CHAIN4_SIFS0    ((1u << 16) | (1u << 17))       /* ASRC on, out to SIFS0 (mixer_paths: SPUS ASRC4 On, OUT4 SIFS0) */
#define FW_NSRC1_MASK           (0xFu << 4)     /* ROUTE_CTRL1 NSRC1 [7:4] */
#define FW_NSRC1_UAIF0          (8u << 4)
#define FW_SPUM_SIFM1_MASK      ((1u << 8) | (1u << 11))        /* SPUM_CTRL0 NSRC1's ASRC [8], OUT [11] (0: WDMA) */
#define FW_SPUM_SIFM1_ASRC      (1u << 8)       /* mixer_paths.xml's defaults: "ABOX SPUM ASRC2" On (NSRC1's; ASRC0 is RSRC0's) */
#define FW_SBANK_SPUS_RDMA4     (ABOX_SPUS_SBANK_RDMA(4))
#define FW_SBANK_SPUM_NSRC1     (ABOX_SPUM_SBANK_NSRC0 + 4u)
static uint32_t fw_was_route0, fw_was_route1, fw_was_spus0, fw_was_spum0, fw_was_route2, fw_was_spum1;
extern void hakios_max98512_receiver(int on) __attribute__((weak));
#define FW_ROUTE_CTRL2          0x0048u         /* RSRC0 [3:0]: 1 SIFS0 (the echo canceller's reference, "route-sifs0-to-rsrc0") */
#define FW_SPUM_CTRL1           0x0304u         /* RECP_SRC_VALID [1:0]: bit 0 PIFS0 ("route-rsrc0-to-wdma0": RECP PIFS0 1) */
static bool fw_call_on;
static uint32_t fw_call_dvfs;         /* abox_call_dvfs=KHZ (0: AUD DVFS left alone) */

static void
fw_pcm(uint32_t ipcid, uint32_t ch, uint32_t msgtype, uint32_t a, uint32_t b, uint32_t c)
{
	(void)fw_send_task(ipcid, ch, msgtype, ch, a, b, c);
}

/*
 * The call's volume: iOS's (sys/hakios.audio.h, what the volume keys set, as for its own sound) as RDMA4's VOL_FACTOR
 * (0x800000 unity), the downlink's DMA; at most 48 dB down, so that a call is never inaudible. Looked at by the poller.
 */
#define FW_RDMA4_VOL            (0x1000u + 0x100u * 4 + RDMA_VOL_FACTOR)
#define FW_CALL_BELOW_MOST      (48u * 8)
static uint32_t fw_vol_generation = ~0u;
static volatile int fw_call_pct = -1, fw_call_pct_done = -1;      /* kern.hakios.call_volume: SpringBoard's keys */

void hakios_abox_call_volume(int pct);
void
hakios_abox_call_volume(int pct)
{
	fw_call_pct = pct;
}

/* the volume keys during a call (hakios.exynos_keys.c): steps of 1/16, as iOS's HUD shows them */
void hakios_abox_call_key(int up);
void
hakios_abox_call_key(int up)
{
	int pct;

	if (!call_audio) {
		return;
	}
	pct = fw_call_pct >= 0 ? fw_call_pct : 75;
	pct += up ? 8 : -8;    /* 12.5 steps over 48 dB: about 4 dB a press */
	pct = pct > 100 ? 100 : pct < 0 ? 0 : pct;
	fw_call_pct = pct;
}

static void
fw_call_volume(bool force)
{
	uint32_t below = 0, generation = 0, factor;
	bool muted = false;

	if (fw_call_pct >= 0) {
		/* the keys' volume, 100 the loudest, 0 the quietest (48 dB down): linear in dB between */
		if (!force && fw_call_pct == fw_call_pct_done) {
			return;
		}
		fw_call_pct_done = fw_call_pct;
		below = (uint32_t)(100 - fw_call_pct) * FW_CALL_BELOW_MOST / 100;
		generation = 1000 + (uint32_t)fw_call_pct;
	} else if (!hakios_audio_volume(&below, &muted, &generation) || (!force && generation == fw_vol_generation)) {
		return;
	}
	fw_vol_generation = generation;
	if (below > FW_CALL_BELOW_MOST) {
		below = FW_CALL_BELOW_MOST;
	}
	factor = sound_below_gain(below) << 7;
	if (factor > RDMA_VOL_MASK) {
		factor = RDMA_VOL_MASK;
	}
	(void)poke_bits(&abox, "RDMA4_VOL_FACTOR (the call's volume)", FW_RDMA4_VOL, RDMA_VOL_MASK, factor);
	say("abox> fw: call: the volume %u.%03u dB down (iOS's, gen %u): RDMA4 VOL_FACTOR %#x\n", below / 8, below % 8 * 125,
	    generation, factor);
}

/* during a call, every 3 s: which DMAs calliope runs, UAIF0 (the microphones), and the peaks in the call's buffers */
static uint64_t fw_diag_at;

static uint32_t
fw_peak(vm_offset_t at, uint32_t bytes)
{
	uint32_t peak = 0;

	for (uint32_t i = 0; i < bytes / 2; i++) {
		int32_t v = ((volatile int16_t *)at)[i];

		v = v < 0 ? -v : v;
		peak = (uint32_t)v > peak ? (uint32_t)v : peak;
	}
	return peak;
}

/* a DMA's buffer in ABOX's SRAM (calliope puts the call's there): the peak of its first 0x780 bytes */
static uint32_t
fw_sram_peak(uint32_t pa)
{
	if (fwsram.va == 0 || pa < FW_SRAM_PA || pa + 0x780u > FW_SRAM_PA + FW_SRAM_SIZE) {
		return 0;
	}
	return fw_peak(fwsram.va + (pa - FW_SRAM_PA), 0x780u);
}

static void
fw_call_diag(void)
{
	uint64_t now = mach_absolute_time(), ns;
	char line[400];
	int n = 0;

	absolutetime_to_nanoseconds(now - fw_diag_at, &ns);
	if (fw_diag_at != 0 && ns < 3000000000ull) {
		return;
	}
	fw_diag_at = now;
	for (uint32_t i = 0; i < 8 && n < (int)sizeof(line) - 40; i++) {
		uint32_t c = rd(&abox, 0x1000 + 0x100 * i);

		if (c & 1) {
			n += snprintf(line + n, sizeof(line) - n, " RDMA%u %#x/%#x", i, c, rd(&abox, 0x1000 + 0x100 * i + RDMA_STATUS));
		}
	}
	for (uint32_t i = 0; i < 5 && n < (int)sizeof(line) - 40; i++) {
		uint32_t c = rd(&abox, ABOX_WDMA(i));

		if (c & 1) {
			n += snprintf(line + n, sizeof(line) - n, " WDMA%u %#x/%#x", i, c, rd(&abox, ABOX_WDMA(i) + RDMA_STATUS));
		}
	}
	say("abox> fw: call diag: on:%s; UAIF0 %#x/%#x UAIF1 %#x; RDMA4 VOL %#x BUF %#x; WDMA2 BUF %#x; ROUTE %#x %#x SPUS %#x SPUM %#x; "
	    "peaks: RDMA4's buffer (the voice heard) %u, WDMA2's (the microphones) %u (of 32768)\n", line, rd(&abox, ABOX_UAIF_CTRL0(0)), rd(&abox, ABOX_UAIF_STATUS(0)),
	    rd(&abox, ABOX_UAIF_STATUS(1)), rd(&abox, FW_RDMA4_VOL), rd(&abox, 0x1000 + 0x100 * 4 + RDMA_BUF_STR),
	    rd(&abox, ABOX_WDMA(2) + RDMA_BUF_STR), rd(&abox, ABOX_ROUTE_CTRL0), rd(&abox, ABOX_ROUTE_CTRL1),
	    rd(&abox, ABOX_SPUS_CTRL0), rd(&abox, ABOX_SPUM_CTRL0),
	    fw_sram_peak(rd(&abox, 0x1000 + 0x100 * 4 + RDMA_BUF_STR)), fw_sram_peak(rd(&abox, ABOX_WDMA(2) + RDMA_BUF_STR)));
}

static void
fw_call_audio(bool on)
{
	if (on == fw_call_on || fwsram.va == 0) {
		return;
	}
	if (on) {
		uint32_t khz = 0;

		fw_call_on = true;
		PE_parse_boot_argn("abox_call_dvfs", &fw_call_dvfs, sizeof(fw_call_dvfs));
		if (fw_call_dvfs != 0) {
			int error = hakios_acpm_dvfs_set(ACPM_DVFS_AUD, fw_call_dvfs);

			(void)hakios_acpm_dvfs_get(ACPM_DVFS_AUD, &khz);
			say("abox> fw: call: AUD DVFS to %u kHz (error %d): reads %u kHz\n", fw_call_dvfs, error, khz);
		}
		fw_was_route0 = rd(&abox, ABOX_ROUTE_CTRL0);
		fw_was_route1 = rd(&abox, ABOX_ROUTE_CTRL1);
		fw_was_spus0 = rd(&abox, ABOX_SPUS_CTRL0);
		fw_was_spum0 = rd(&abox, ABOX_SPUM_CTRL0);
		fw_was_route2 = rd(&abox, FW_ROUTE_CTRL2);
		fw_was_spum1 = rd(&abox, FW_SPUM_CTRL1);
		if (hakios_max98512_receiver != NULL) {
			hakios_max98512_receiver(1);
		}
		say("abox> fw: call: the route (incall_nb-handset): RDMA4 -> SPUS 4 -> SIFS0 -> UAIF1, UAIF0 -> NSRC1 -> WDMA2\n");
		(void)poke_bits(&abox, "SPUS_CTRL0 (chain 4: ASRC, SIFS0)", ABOX_SPUS_CTRL0, FW_SPUS_CHAIN4_MASK, FW_SPUS_CHAIN4_SIFS0);
		/*
		 * iOS's own sounds in the call (the keypad's tones, alerts): RDMA0's chain 0 into the mixer too, beside the voice,
		 * as Android mixes them; out of the call it goes straight to SIFS1, which UAIF1 no longer takes. (The mixer's way
		 * stalled RDMA0 once, with calliope not running: now it runs. abox_call_mix=0 leaves chain 0 alone.)
		 */
		{
			uint32_t mix = 1;

			PE_parse_boot_argn("abox_call_mix", &mix, sizeof(mix));
			if (mix) {
				(void)poke_bits(&abox, "SPUS_CTRL0 (chain 0: RDMA0 into the mixer, SIFS0)", ABOX_SPUS_CTRL0, SPUS_CHAIN_MASK,
				    SPUS_OUT_SIFS0);
			}
		}
		(void)poke_bits(&abox, "SPUS_CTRL1 (MIXP_FORMAT)", ABOX_SPUS_CTRL1, SPUS_MIXP_FORMAT_MASK,
		    ABOX_FORMAT(HAKIOS_ABOX_SLOT_BITS, HAKIOS_ABOX_CHANNELS));
		(void)poke_bits(&abox, "ROUTE_CTRL0 (UAIF1 SPK from SIFS0)", ABOX_ROUTE_CTRL0, 0xFu << ROUTE_SPK_SHIFT,
		    ROUTE_SIFS0 << ROUTE_SPK_SHIFT);
		(void)poke_bits(&abox, "ROUTE_CTRL1 (NSRC1 from UAIF0)", ABOX_ROUTE_CTRL1, FW_NSRC1_MASK, FW_NSRC1_UAIF0);
		(void)poke_bits(&abox, "SPUM_CTRL0 (NSRC1: ASRC on, out to WDMA)", ABOX_SPUM_CTRL0, FW_SPUM_SIFM1_MASK, FW_SPUM_SIFM1_ASRC);
		(void)poke_bits(&abox, "ROUTE_CTRL2 (RSRC0 from SIFS0: the echo reference)", FW_ROUTE_CTRL2, 0xFu, 1u);
		(void)poke_bits(&abox, "SPUM_CTRL1 (RECP PIFS0)", FW_SPUM_CTRL1, 1u, 1u);
		(void)poke_bits(&abox, "SPUS_CTRL2 (MIXP_FLUSH)", ABOX_SPUS_CTRL2, 1, 1);
		/* the microphones: UAIF0 the master taking them, the codec's AIF1 sending (as "abox rec" and /dev/hakios-mic) */
		if (uaif0_on) {
			say("abox> fw: call: UAIF0 runs already (iOS's microphone): shared\n");
		} else if (uaif0_prepare()) {
			hakios_cs47l93_capture(live_word(hakios_audio_input_select()));
			(void)poke_bits(&abox, "UAIF0_CTRL0 (MIC_ENABLE)", ABOX_UAIF_CTRL0(0), UAIF_MIC_ENABLE, UAIF_MIC_ENABLE);
		}
		(void)fw_send(0xA /* IPC_ABOX_CONFIG */, 1 /* SET_MIXER_SAMPLE_RATE */, 48000, 0, 0);
		(void)fw_send(0xA, 0x10 /* SET_MIXER_FORMAT */, 16, 2, 0);
		(void)fw_send(0xA, 4 /* SET_RECP_SAMPLE_RATE */, 48000, 0, 0);
		(void)fw_send(0xA, 0x13 /* SET_RECP_FORMAT */, 16, 2, 0);
		/* the HAL's order: the playback (RDMA4) then the capture (WDMA2); each open, buffer, params, prepare, start */
		fw_pcm(2, 4, 11, 0, 0, 0);
		fw_pcm(2, 4, 20, FW_IOVA_RDMA4, FW_CALL_PERIOD, FW_CALL_PERIODS);
		fw_pcm(2, 4, 14, 48000, 16, 2);
		fw_pcm(2, 4, 16, 0, 0, 0);
		fw_pcm(3, 2, 11, 0, 0, 0);
		fw_pcm(3, 2, 20, FW_IOVA_WDMA2, FW_CALL_PERIOD, FW_CALL_PERIODS);
		fw_pcm(3, 2, 14, 48000, 16, 2);
		fw_pcm(3, 2, 16, 0, 0, 0);
		fw_pcm(2, 4, 17, 1, 0, 0);
		fw_pcm(3, 2, 17, 1, 0, 0);
		call_audio = true;
		delay(200000);
		fw_call_volume(true);
		say("abox> fw: call: 200 ms on: RDMA4 CTRL0 %#x STATUS %#x, WDMA2 CTRL0 %#x STATUS %#x, SBANK RDMA4 %#x NSRC1 %#x, "
		    "UAIF0 STATUS %#x, UAIF1 STATUS %#x, ROUTE_CTRL0 %#x, SPUS_CTRL0 %#x\n",
		    rd(&abox, 0x1000 + 0x100 * 4), rd(&abox, 0x1000 + 0x100 * 4 + RDMA_STATUS),
		    rd(&abox, ABOX_WDMA(2)), rd(&abox, ABOX_WDMA(2) + RDMA_STATUS),
		    rd(&abox, FW_SBANK_SPUS_RDMA4), rd(&abox, FW_SBANK_SPUM_NSRC1),
		    rd(&abox, ABOX_UAIF_STATUS(0)), rd(&abox, ABOX_UAIF_STATUS(1)), rd(&abox, ABOX_ROUTE_CTRL0), rd(&abox, ABOX_SPUS_CTRL0));
	} else {
		fw_call_on = false;
		call_audio = false;
		fw_pcm(2, 4, 17, 0, 0, 0);
		fw_pcm(3, 2, 17, 0, 0, 0);
		fw_pcm(2, 4, 15, 0, 0, 0);
		fw_pcm(3, 2, 15, 0, 0, 0);
		fw_pcm(2, 4, 12, 0, 0, 0);
		fw_pcm(3, 2, 12, 0, 0, 0);
		if (!uaif0_on) {
			(void)poke_bits(&abox, "UAIF0_CTRL0 (MIC_ENABLE off)", ABOX_UAIF_CTRL0(0), UAIF_MIC_ENABLE, 0);
			hakios_cs47l93_capture(0);
		}
		(void)poke(&abox, "ROUTE_CTRL0 (as before the call)", ABOX_ROUTE_CTRL0, fw_was_route0);
		(void)poke(&abox, "ROUTE_CTRL1 (as before)", ABOX_ROUTE_CTRL1, fw_was_route1);
		(void)poke(&abox, "SPUS_CTRL0 (as before)", ABOX_SPUS_CTRL0, fw_was_spus0);
		(void)poke(&abox, "SPUM_CTRL0 (as before)", ABOX_SPUM_CTRL0, fw_was_spum0);
		(void)poke(&abox, "ROUTE_CTRL2 (as before)", FW_ROUTE_CTRL2, fw_was_route2);
		(void)poke(&abox, "SPUM_CTRL1 (as before)", FW_SPUM_CTRL1, fw_was_spum1);
		if (hakios_max98512_receiver != NULL) {
			hakios_max98512_receiver(0);
		}
		say("abox> fw: call: ended, the route as before (AUD DVFS left)\n");
	}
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

		say("abox> fw: gear %u: ACPM AUD DVFS 1180000 kHz (error %d): DIV_CLK_AUD_PLL %u, PLL_CON0 %#x -> %#x\n", lowest,
		    error, now, pll0, rd(&cmu, 0x0120));
		fw_gear_high = error == 0;
		if (error == 0 && now == 0) {
			div = 0;
		}
	} else if (fw_gear_high) {
		fw_gear_high = false;
		(void)poke_bits(&cmu, "DIV_CLK_AUD_PLL (ABOX's CPU)", FW_CMU_DIV_AUD_PLL, 0x7u, div);
		say("abox> fw: ACPM AUD DVFS back to 295000 kHz (error %d)\n", hakios_acpm_dvfs_set(ACPM_DVFS_AUD, 295000));
	}
	(void)poke_bits(&cmu, "DIV_CLK_AUD_PLL (ABOX's CPU)", FW_CMU_DIV_AUD_PLL, 0x7u, div);
	ns = mach_absolute_time();
	absolutetime_to_nanoseconds(ns, &ns);
	say("abox> fw: gear %u asked by %#x: the lowest asked %u, ABOX's CPU at %u Hz\n", gear, id, lowest, fw_cpu_hz());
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
			say("abox> fw: BOOT_DONE: calliope is ready (version %c%c%c%c)\n", (char)(m[5] >> 24), (char)(m[5] >> 16),
			    (char)(m[5] >> 8), (char)m[5]);
			fw_state = FW_READY;
			fw_gear_tell = true;    /* (abox_boot_done_work_func: the gear asked, so calliope is told its clock) */
			return;
		case 4:         /* ABOX_CHANGE_GEAR: the gear, the asker */
			say("abox> fw: calliope asks for gear %u (%#x)\n", m[3], m[4]);
			fw_gear_asked = m[3];
			fw_gear_id = m[4];
			fw_gear_pending = true;
			return;
		case 0x10:      /* ABOX_REPORT_LOG */
			say("abox> fw: calliope's log buffer: %u bytes at %#x\n", m[3], m[4]);
			return;
		case 0xFA:      /* ABOX_REPORT_FAULT */
			fw_faults++;
			say("abox> fw: calliope REPORTS A FAULT: %#x %#x %#x\n", m[3], m[4], m[5]);
			return;
		default:
			break;
		}
	}
	if (say_it) {
		say("abox> fw: from ABOX: ipcid %u type %#x (%#x %#x %#x)\n", ipcid, type, m[3], m[4], m[5]);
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
		if (fw_call_on && call_audio) {
			fw_call_volume(false);
			fw_call_diag();
		}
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
				say("abox> fw: ABOX_START_VSS sent: VSS runs on ABOX's CPU now\n");
			}
		}
		if (fw_call_wanted != 0 && fw_state >= FW_READY) {
			uint32_t on = fw_call_wanted == 1;

			fw_call_wanted = 0;
			if (on) {
				(void)fw_send(1, 0x60 /* ABOX_SET_TYPE */, 0 /* SOUND_TYPE_VOICE: the earpiece */, 0, 0);
				(void)fw_send(1, 0x50 /* ABOX_SET_MODE */, 2 /* MODE_IN_CALL */, 0, 0);
				fw_call_audio(true);
			} else {
				fw_call_audio(false);
				(void)fw_send(1, 0x50 /* ABOX_SET_MODE */, 0 /* MODE_NORMAL */, 0, 0);
			}
			say("abox> fw: the call %s: calliope told (mode %s)\n", on ? "began" : "ended", on ? "IN_CALL" : "NORMAL");
		}
		delay(2000);
	}
}

static void
fw_status(void)
{
	say("abox> fw: %s; CPU CONFIGURATION %#x STATUS %#x OPTION %#x; PC %#x; MMU CTRL %#x INT %#x FAULT %#x (%#x); "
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

/* "abox fw": the whole boot; the poller sends RESUME and START_VSS once BOOT_DONE comes */
static void
fw_boot(bool at_boot)
{
	uint64_t took;

	if ((rd(&pmu, PMU_AUD_STATUS) & 0xF) != 0xF) {
		say("abox> fw: the AUD domain is off (no sound started yet?): not now\n");
		return;
	}
	if (!fw_map()) {
		return;
	}
	if (!FW_IMAGES) {
		say("abox> fw: this kernel was built without ABOX's firmware (tools/starlte-abox-firmware.sh): no call audio\n");
		return;
	}
	say("abox> fw: 1: ABOX's CPU off, the images in\n");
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
			say("abox> fw: %s not put in\n", fw_ext[i].name);
		}
	}
	/* abox_vss.c zeroes it at probe, before the modem runs (the modem writes 0xFACEBA98 there once VSS's code is in,
	 * and VSS, polling, then shakes hands); at boot here too: a warm restart leaves the last run's. From the console
	 * the modem runs already: read only */
	say("abox> fw: VSS's magic word (%#x) reads %#x%s; VSS's first word %#x\n", FW_VSS_PA + FW_VSS_MAGIC,
	    *(volatile uint32_t *)fw_vss_magic, at_boot ? ": zeroed (the modem has not started)" : "",
	    fw_vss_head != 0 ? *(volatile uint32_t *)fw_vss_head : 0);
	if (at_boot) {
		*(volatile uint32_t *)fw_vss_magic = 0;
		__builtin_arm_dsb(0xf);
	}
	say("abox> fw: 2: the SysMMU's table at %#x, on\n", FW_PT_PA);
	fw_mmu_on();
	say("abox> fw: 3: MISC_CON, ABOX's GIC\n");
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
	say("abox> fw: 4: ABOX's CPU powered and released\n");
	(void)poke_bits(&pmu, "ABOX_CPU_CONFIGURATION (power on)", PMU_ABOX_CPU_CONFIG, 1, 1);
	(void)poke_bits(&pmu, "ABOX_CPU_OPTION (ENABLE_CPU)", PMU_ABOX_CPU_OPTION, PMU_ABOX_CPU_ENABLE, PMU_ABOX_CPU_ENABLE);
	if (!wait_bits(&pmu, PMU_ABOX_CPU_STATUS, 1, 1, 100000, &took)) {
		say("abox> fw: ABOX's CPU did not come up in 100 ms\n");
	}
	for (int i = 0; i < 300 && fw_state == FW_BOOTING; i++) {
		delay(10000);
	}
	fw_status();
	if (fw_state == FW_BOOTING) {
		say("abox> fw: no BOOT_DONE in 3 s\n");
	}
}

/*
 * calliope's own text: ABOX_REPORT_LOG gave 0x80B00000 (the DRAM image + 0xB00000); its runs of printable characters
 * said, from `from` bytes in, at most `bytes` (a ring: the order may wrap)
 */
static void
fw_log(uint32_t from, uint32_t bytes)
{
	char line[161];
	uint32_t n = 0, said = 0;

	if (fw_dram == 0 || from >= 0x100000u) {
		say("abox> fw: no log (calliope not booted from here)\n");
		return;
	}
	if (bytes > 0x100000u - from) {
		bytes = 0x100000u - from;
	}
	for (uint32_t o = 0; o < bytes && said < 400; o++) {
		char c = *(volatile char *)(fw_dram + 0xB00000u + from + o);

		if (c >= 0x20 && c < 0x7f && n < sizeof(line) - 1) {
			line[n++] = c;
			continue;
		}
		if (n >= 6) {
			line[n] = 0;
			say("abox> log %#x: %s\n", from + o - n, line);
			said++;
		}
		n = 0;
	}
	say("abox> fw: log read from %#x, %u bytes, %u lines\n", from, bytes, said);
}

static void
fw_console(char *p)
{
	char *what = word(&p);

	if (*what == 0) {
		fw_boot(false);
	} else if (strcmp(what, "st") == 0) {
		fw_status();
	} else if (strcmp(what, "log") == 0) {
		uint32_t from = 0, bytes = 0x8000;

		(void)number(word(&p), &from);
		(void)number(word(&p), &bytes);
		fw_log(from, bytes);
	} else if (strcmp(what, "mode") == 0 || strcmp(what, "type") == 0) {
		uint32_t v = 0;

		if (!number(word(&p), &v)) {
			say("abox> abox fw mode N (0 normal, 2 in call) | type N (0 voice, 1 speaker, 2 headset)\n");
			return;
		}
		(void)fw_send(1, what[0] == 'm' ? 0x50 : 0x60, v, 0, 0);
	} else if (strcmp(what, "call") == 0) {
		uint32_t v = 0;

		(void)number(word(&p), &v);
		if (v) {
			(void)fw_send(1, 0x60, 0, 0, 0);
			(void)fw_send(1, 0x50, 2, 0, 0);
		}
		fw_call_audio(v != 0);
		if (!v) {
			(void)fw_send(1, 0x50, 0, 0, 0);
		}
	} else if (strcmp(what, "vss") == 0) {
		(void)fw_send(1, 0xA0, 0, 0, 0);
	} else if (strcmp(what, "off") == 0) {
		fw_cpu_off();
		fw_state = FW_OFF;
		fw_status();
	} else {
		say("abox> abox fw [st | log [FROM [BYTES]] | vss | mode N | type N | call 1|0 | off]\n");
	}
}
