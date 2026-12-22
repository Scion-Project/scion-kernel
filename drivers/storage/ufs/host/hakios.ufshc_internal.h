/*
 * hakios.ufshc_internal.h: what the UFS host controller's files share (hakios.ufshc_*.c): the register numbers, the SoC description type, the state and the functions they share. Not an interface: hakios.ufshc.h is.
 */
#ifndef _HAKIOS_UFSHC_INTERNAL_H_
#define _HAKIOS_UFSHC_INTERNAL_H_
/*
 * The phone's UFS host controller, driven from this kernel: one driver for a standard UFS host
 * controller (UFSHCI, JESD223), what each SoC does differently behind a few hooks (struct
 * ufshc_soc below), and two ways of having the controller. hakios.ufshc.h says what it is and
 * compares it with UniXNU's ShengUfs, item by item; what was adopted from that comparison is
 * marked "(ShengUfs)" where it is done here.
 *
 * ---- shared (ufs_native=1: the POCO) ---------------------------------------------------------
 *
 * Reading the storage through the loader (hakios.ufs.c) is one request at a time: Qualcomm's
 * UFSDxe reads synchronously on core 0, and its transfer request list has room for one request
 * only (UTRLBA points at a single descriptor, with UFSDxe's command descriptor right behind it,
 * where slots 8.. would be). The controller takes 32 at once. So for the length of a run this
 * kernel puts a list of its own into the controller: with nothing in flight, the list is stopped
 * (UTRLRSR 0), UTRLBA/UTRLBAU are pointed at the new one, the list is started again; at the end
 * (hakios_ufs_quiesce, from loader_return), what is in flight is waited for, the list stopped,
 * UEFI's address written back, the list started. The list and its command descriptors are in
 * memory the loader owns (it offers it in its page, with UEFI's address); the loader checks the
 * address on every way back from a run and puts UEFI's back itself if the kernel did not
 * (xnuloader/loader.c, hc_take_back), and neither reads nor writes for the kernel or for its log
 * while another list is in. While this kernel's list is in, it asks the loader for nothing.
 *
 * Nothing else of the controller is changed: no reset, no link startup, no UIC command, no
 * interrupt enable, aggregation, clock or power setting; the task management list is not
 * touched; IS and UTRLCNR are only read. UTRLCLR is written only to clear this kernel's own
 * slots when they do not finish at the end.
 *
 * Every slot of this list holds a whitelisted command at all times: TEST UNIT READY until it is
 * used for a read. Slot 0 is kept for the proof that the controller does read this list: after
 * every switch, before any read, slot 0's TEST UNIT READY is rung and must come back in this
 * list (its status written here). Were the controller still reading UEFI's list, the doorbell
 * would run UEFI's slot 0 instead -- so first UEFI's slot 0 must hold a read too (it does: the
 * loader's last use of the storage before a run is reading back the log it wrote), and the
 * proof costs nothing either way. Reads go in slots 1..31.
 *
 * The doorbell is rung only with interrupts off, after looking that this kernel's list is the
 * one in the controller and running, that the slot is free, and that the loader is not taking
 * the controller back (it says so in its page, then waits before it does). The list and the
 * command descriptors are mapped here without caching.
 *
 * ---- own (ufs_native=4; 5 looks only) -----------------------------------------------------------
 *
 * This kernel has the controller for the run, and nothing else uses it meanwhile: the loader's
 * block service (ufs=2) is refused with it. The controller is the SoC's (ufs_native_soc=, below)
 * or the first UFSHCI on the PCI bus (QEMU's -device ufs). It is taken as UEFI left it: enabled,
 * a device present and the list ready, nothing in flight, no fatal status; then the interrupt
 * enable is saved and masked, UEFI's list stopped, this kernel's put in, read back and started
 * (ShengUfs's takeover, with UEFI's list and IE kept to be given back). On QEMU alone, a
 * controller UEFI did not enable is enabled from reset here (HCE, DME_LINKSTARTUP, fDeviceInit):
 * on a phone the PHY, its clocks and power are UEFI's to set up, and that is never done here.
 * Then NOP OUT; the device's power mode (QUERY READ ATTRIBUTE bCurrentPowerMode), and START STOP
 * UNIT to the device's well-known unit if it was left in power-down (ShengUfs); each general
 * logical unit's descriptor (QUERY READ DESCRIPTOR: enabled, boot LU, write protect, block size
 * and count), TEST UNIT READY and READ CAPACITY(16). hakios.ufs.c reads the GPTs.
 *
 * At the end (hakios_ufs_quiesce) what is in flight is waited for, the device's cache
 * synchronized if anything was written, this kernel's list stopped and UEFI's put back with its
 * interrupt enable and the vendor's registers as they were (or, on QEMU, the controller disabled
 * again if it was found so).
 *
 * The memory is this kernel's, physically contiguous and below 4 GB where the controller cannot
 * reach above (CAP's 64-bit bit clear (ShengUfs), or the SoC's DMA mask). The descriptors are
 * cached memory with the caches cleaned before every doorbell and invalidated after: so that no
 * line of the list ever holds a descriptor this kernel is writing beside one the controller is
 * writing back, own mode uses only even slots (a descriptor is 32 bytes, a cache line 64): slot 0
 * for the control commands, 2, 4 ... 30 for reads and writes.
 *
 * ---- what may be sent: the whitelist ------------------------------------------------------------
 *
 * A command is made in a buffer of its own, and only one that passes ufshc_permitted() is ever
 * written into a slot; what the slot then holds is read back and must be the same and pass again
 * before the doorbell is rung. hc_refusal() checks the transaction type, the data direction in
 * the request descriptor, the UPIU's flags, the logical unit and the SCSI operation:
 *   always       READ(10)/READ(16) of a logical unit reads may go to now, with the CDB's length the
 *                UPIU's; TEST UNIT READY, REQUEST SENSE, INQUIRY, READ CAPACITY(10/16) of one
 *   own mode     NOP OUT; QUERY REQUESTs that read (descriptor, attribute, flag); START STOP UNIT
 *                with power condition ACTIVE, to the device's well-known unit (0xD0) only; the four
 *                above to any general unit; SET FLAG fDeviceInit only while enabling QEMU's
 *                controller from reset; WRITE(10)/WRITE(16) (FUA allowed) and SYNCHRONIZE CACHE(10)
 *                only into the one window ufshc_open_window() opened -- one logical unit, one range
 *                of blocks, the partition ufs_native_write= names -- and never anything else
 *   never        any other well-known unit (REPORT LUNS, BOOT, RPMB), task management, query writes,
 *                UNMAP, FORMAT UNIT, WRITE BUFFER, SECURITY PROTOCOL, MODE SELECT, data host to
 *                device outside the window, the W flag outside it
 * It is tried at the probe on made-up commands that must pass or be refused.
 *
 * ---- the SoCs (ufs_native_soc=) ------------------------------------------------------------------
 *
 * pci (the default)  QEMU's -device ufs: Red Hat 1b36:0013, class 01/09/01, BAR0 its registers. The
 *     PCI layer (bsd/dev/hakios.pci.c) enumerates bus 0 through the ECAM window the loader describes
 *     in /pci0 (QEMU virt: 0x4010000000) and keeps the BARs edk2's PCI bus driver assigned; the
 *     controller is the function of that class, its registers BAR0 (a 64-bit memory BAR), and the
 *     probe prints the BAR as it reads it in the function's configuration space. Standard UFSHCI:
 *     offsets in dwords, PRDT entries of 16 bytes, 256 KB each at most, UTRLCLR clears with zeros.
 * sm7325  the POCO X5 Pro's: ufshc@1d84000 ("ufs_mem" in its Android device tree). Standard as
 *     far as this driver goes: nothing of Qualcomm's vendor registers is needed for a controller
 *     UEFI's UFSDxe has brought up. Used in shared mode (ufs_native=1) as before.
 * exynos9810  the Galaxy S9's, from two GPL-2.0 sources, read for facts and nothing taken: [BSP]
 *     Samsung's kernel for the S9 (the Exynos 9810), and [ML] SheroAbi/galaxy-s9plus-mainline-linux
 *     at bcee6014fc2e44a4c4f1c34bca0a880d4b543ec3, mainline Linux 7.1 on the S9+ (the same SoC) with
 *     UFS read and written, src/ufs/ufs-exynos9810.c and src/mainline-dts/exynos9810-star2lte.dts:
 *     - the registers: ufs@11120000, reg = <0x11120000 0x200> (UFSHCI), <0x11121100 0x200> (the
 *       vendor's HCI registers), <0x11110000 0x8000> (UniPro), <0x11130000 0x100> (the UFS
 *       protector); SPI 242; "dma-coherent", and no iommus property (no SysMMU in front of it)
 *       -- [BSP] arch/arm64/boot/dts/exynos/exynos9810-starlte_eur_open_26.dts, the ufs node; the
 *       same in [ML]'s ufs@11120000, which names them hci, vs_hci, unipro, ufsp, pma (0x11124000)
 *     - the request descriptor's response and PRDT offsets and lengths in bytes, not dwords
 *       (UFSHCD_QUIRK_PRDT_BYTE_GRAN: [BSP] drivers/scsi/ufs/ufs-exynos.c exynos_ufs_set_features,
 *       used in ufshcd.c ufshcd_host_memory_configure and ufshcd_map_sg; [ML] exynos_ufs_init)
 *     - command UPIU 1024 bytes, response UPIU 1024 bytes, then the PRDT (ALIGNED_UPIU_SIZE and
 *       struct utp_transfer_cmd_desc, drivers/scsi/ufs/ufshci.h)
 *     - a PRDT entry's size is the UFS protector's (FMP's) descriptor type, which only the secure
 *       world sets (SMC FMP_SECURITY): type 3 is 128 bytes -- the standard four words, then the
 *       inline encryption's IVs and keys -- type 0 the standard 16. S-Boot leaves type 3 ([ML], the
 *       comment at its SMC_CMD_FMP_SECURITY); [BSP] sets 3 too (exynos_fmp_sec_cfg, CFG_DESCTYPE_3,
 *       drivers/crypto/fmp/fmp.c; struct ufshcd_sg_entry with CONFIG_EXYNOS_FMP, which
 *       arch/arm64/configs/exynos9810-starlte_defconfig sets); [ML] sets 0. This kernel makes no
 *       SMC: it takes whichever UEFI's own reads use (below). The fourth word's bits 28-31 (FAS,
 *       DAS) 0 is no encryption (include/crypto/fmp.h; exynos_fmp_bypass)
 *     - at most 4 KB of data in one PRDT entry: the protector's data unit, in the data path even
 *       on type 0 -- [ML] measured larger segments wedging the doorbell with no error bit (its
 *       ufs_max_seg_size = 4096); [BSP] MAX_AES_XTS_TRANSFER_SIZE, include/crypto/fmp.h; the
 *       vendor's TXPRDT/RXPRDT_ENTRY_SIZE (0x00, 0x04 of its block) set to 12 by both drivers'
 *       host init (exynos_ufs_init_host) and checked here
 *     - HCI_UTRL_NEXUS_TYPE (vendor's 0x40): set to all ones at host init, then before each request
 *       the slot's bit set for a SCSI command and cleared for a query or NOP
 *       ([BSP] exynos_ufs_set_nexus_t_xfer_req, from ufshcd_queuecommand and ufshcd_exec_dev_cmd;
 *       [ML] exynos_ufs_setup_xfer_req)
 *     - UTRLCLR clears a slot with a one (BROKEN_REQ_LIST_CLR: [BSP] ufshcd_utrl_clear, [ML])
 *     - DMA below 4 GB: [BSP] exynos_ufs_dma_mask = DMA_BIT_MASK(32). [ML] runs with 64 bits (its
 *       dma_bits, "32 was a ruled-out experiment") once its entries were 4 KB; this driver keeps
 *       the BSP's 32 until the phone says otherwise. None of XNU's RAM is below 4 GB on the phone, so
 *       own mode's memory is 4 MB of the device tree's gap outside it (UFSHC_S9_MEM_PA, 0xDA000000)
 *     - an error of the device may come back as OCS 7 (UFSHCD_QUIRK_BROKEN_OCS_FATAL_ERROR, [ML]):
 *       a unit's TEST UNIT READY is tried again on it while the units are looked for
 *     - interrupt aggregation not to be used (UFSHCI_QUIRK_SKIP_INTR_AGGR): not used here anyway
 *     - the Android partitions are in LUN 0's GPT: [ML]'s BOOT is /dev/sda10 and USERDATA
 *       /dev/sda25 (docs/03-installing.md); [BSP]'s FMP node names its block "sda". The general
 *       units are 0-7, the well-known ones REPORT LUNS 0x81, BOOT 0xB0, RPMB 0xC4 and the device
 *       0xD0 ([BSP] drivers/scsi/ufs/ufs.h); which general units are enabled, and which are boot
 *       units, is read from each one's unit descriptor on the phone, not assumed
 *     - for a controller UEFI has brought up nothing else of the vendor's is needed for transfers:
 *       the rest of host init (data reorder, AXI burst, clock gating, the 1 us counter, the
 *       protector's descriptor type and SMU, by SMC) is set up once and is UEFI's (and S-Boot's);
 *       HCI_SW_RST (vendor's 0x50) resets UniPro and the link, and is never written here. [ML]
 *       found transfers stalling with the controller's clock gating on and leaves it off; this
 *       driver writes neither HCI_CLKSTOP_CTRL nor HCI_FORCE_HCS, it prints what UEFI left
 *     Before its list goes out, UEFI's own descriptors are read: a read UEFI left in its list must be
 *     laid out as these facts allow (offsets in bytes; entries of 128 or 16 bytes whose lengths add
 *     up to the UPIU's expected length, the size then taken for this driver's), or the S9 is not
 *     taken. Only a slot holding a UFS storage command (command type 1, or 0 as Silicium's UfsDxe
 *     leaves it) is followed, and only to a command descriptor in DRAM below 4 GB: Silicium's
 *     UfsDxe uses two slots (UFS_NUTRS 2, its UfsDxe.h) and leaves the rest of its page as it found
 *     it, which is no descriptor to map and read. UEFI reuses its slots, so there may be no read of
 *     its left: then the entries are 16 bytes, the size that is harmless if wrong. Either way the
 *     layout is proven before anything else carrying data is sent: after NOP OUT, ONE READ(10) of
 *     LUN 0's blocks 0-1 (two 4 KB PRDT entries) through this driver's own descriptor, into a page
 *     filled with a pattern, must be byte for byte the loader's reads of the same blocks (ufs=3's
 *     references); otherwise UEFI's list is put back and the run goes through the loader.
 *     ufs_native=5 shows all of it and changes nothing.
 *   The blocks beside the controller, which this kernel reads in the look and the link look and never writes:
 *     - UniPro is at 0x11110000 (32 KB): the ufs node's third reg in [BSP]'s device tree (reg =
 *       <... 0x11110000 0x8000 ...>), mapped as reg_unipro by ufs-exynos.c exynos_ufs_probe
 *       (platform_get_resource index 2); 0x11130000 is the fourth, the protector (UFSP, 0x100).
 *       Silicium's PlatformUfsLib BoardInit.c puts UniPro at the controller's base + 0x10000, i.e.
 *       0x11130000, and its calibration writes the UNIPRO_DBG_APB rows (the L2 timers, 0x7888 ...
 *       0x78C0) there: this file takes [BSP]'s address, and reads only the results UniPro keeps
 *       of its last link startup, hibernate and power mode change (0x7854, 0x7868, 0x7878, 0x78EC:
 *       ufs-exynos.h; dumped the same way by ufs-exynos-dbg.c), with its version (0x0, 0x4)
 *     - the M-PHY's PMA at 0x11124000 (2 KB, the ufs-phy child), lanes 0x140 apart
 *       (ufs-cal-9810.c PHY_PMA_TRSV_ADDR): after a power mode change to HS-G3 on two lanes the
 *       calibration leaves TRSV 0xC8 = 0xBC, 0x120 = 0xC0, 0x128 = 0x00, 0x134 = 0x63 on each lane
 *       (calib_of_hs_rate_a/_b; PWM leaves 0xC8 = 0x40) and waits for bit 6 of 0x1FC, the CDR's
 *       lock (post_calib_of_hs_rate_*, ufs_cal_wait_cdr_afc_check). Silicium's UfsCal.c has the same
 *       tables. Read only if CLKSTOP_CTRL's MPHY_APBCLK_STOP (bit 3) is clear: the S9's kernel
 *       clears it around every PMA access (ufs-exynos.h phy_pma_readl/writel) and this one does not
 *     - the PHY's power: PMU UFS_PHY_CONTROL at 0x14060724 (the ufs-phy-sys child), bit 0 set is
 *       the isolation bypassed (exynos_ufs_ctrl_phy_pwr; Silicium's UfsDxe sets it the same way)
 *     - IO coherency: SYSREG_FSYS0 0x11010700, bits 8-9 (ufs-io-coherency, mask = bits = 0x300;
 *       exynos_ufs_init_system; Silicium sets them in BoardInit.c). This driver cleans and
 *       invalidates its descriptors and buffers either way
 *     - the device's reset: HCI_GPIO_OUT (vendor 0x70) bit 0, 1 out of reset (exynos_ufs_dev_hw_reset)
 *     - the clocks: GATE_UFS_EMBD and UFS_EMBD from the CMU ([BSP] device tree clocks), the UniPro
 *       clock 166 MHz on Silicium (MclkRate; HCI_1US_TO_CNT_VAL 166, vendor 0x0C), and the
 *       vendor's gating: CLKSTOP_CTRL (0xB0; UniPro PCLK bit 0, MCLK 1, REFCLK 2, MPHY APB 3,
 *       REFCLKOUT 4) and FORCE_HCS (0xB4, the gating enables; Silicium writes 0x0DE0). UniPro's
 *       main clock and the reference clock stopped is a refusal; the CMU itself is not read
 *     - the protector (FMP): bypassed by clearing FAS and DAS, bits 28-31 of a PRDT entry's
 *       fourth word (include/crypto/fmp.h SET_FAS/SET_DAS for the non-CMDQ table,
 *       drivers/crypto/fmp/fmp.c fmplib_bypass, used by ufs-exynos-fmp.c for every request without
 *       a key): this driver always does. Its SMU and descriptor type are the secure world's (SMC
 *       FMP_SECURITY, SMU_INIT, include/linux/smc.h) and are not touched
 *   Reused, not reset. UEFI has brought all of it up, and bringing it up again is not this kernel's
 *   to do: [BSP]'s host reset is HCI_SW_RST, then the vendor's host init, the device's reset line,
 *   and its link startup runs the calibration's pre-link table (UniPro debug MIBs, PCS and PMA
 *   writes), DME_LINKSTARTUP, the post-link table, then a power mode change to HS-G3 with its own
 *   tables and the CDR waits (ufs-exynos.c exynos_ufs_host_reset, link_startup_notify,
 *   pwr_change_notify; ufs-cal-9810.c) -- dozens of writes to UniPro and the PHY besides the
 *   controller, timing-dependent, none of which can be read back to prove it right before the
 *   flash is spoken to; Silicium's UfsDxe did exactly that sequence already, and the loader and
 *   UEFI go on using the controller after a run, so a reset here would leave UEFI a controller
 *   it no longer knows. The S9 is taken as UEFI left it, read back at steps 1 and 2 against the
 *   facts above, and given back as it was.
 *
 * ---- own mode in steps (ufs_native_step=) ---------------------------------------------------------
 *
 * Each step says what it found before the next is taken; each stops on its own, and a step that
 * stops gives the controller back as it was found:
 *   1  look: the registers, the vendor's, the blocks beside (the SoC's look), UEFI's descriptors;
 *      nothing written (as ufs_native=5)
 *   2  the link: the host's PA attributes by DME_GET (lanes, gears, power mode, series) and, on the
 *      S9, UniPro's results and the PHY's calibration read back; nothing written but DME_GET's
 *      own registers (UICCMD and its arguments, IS's UCCS)
 *   3  NOP OUT: this kernel's list in, NOP OUT answered by NOP IN, the list given back
 *   4  READ CAPACITY: the device's power mode, each unit's descriptor, TEST UNIT READY and READ
 *      CAPACITY(16), the list given back
 *   5  all: LBA 0 and each unit's GPT read (hakios.ufs.c), /dev/ufs_NAME made, reads served
 * The S9's default is 1; QEMU's and the POCO's 5.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <os/atomic_private.h>
#include <libkern/libkern.h>
#include <stdarg.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/proc.h>
#include <sys/systm.h>
#include <sys/sysctl.h>
#include <sys/hakios.pci.h>
#include <sys/hakios.exynos9810_mem.h>
#include <sys/hakios.physmap.h>
#include <vm/vm_kern.h>
#if __has_include(<vm/vm_kern_xnu.h>)
#include <vm/vm_kern_xnu.h>          /* kmem_alloc_contig() on the iOS 27 base, for the files the fork builds without -include */
#endif
#include <vm/memory_types.h>
#include "hakios.ufshc.h"
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.xnu.h>
extern boolean_t pmap_valid_address(uint64_t addr);
extern boolean_t ml_set_interrupts_enabled(boolean_t enable);
extern unsigned int cpu_broadcast_xcall(uint32_t *synch, boolean_t self_xcall, void (*func)(void *), void *parm);

#define UFSHC_SIZE          0x3000

/* UFSHCI registers (JESD223). 0x38..0x48, the UIC error codes, clear when read: never read here. */
#define UFSHC_CAP           0x00
#define UFSHC_VER           0x08
#define UFSHC_HCDDID        0x10
#define UFSHC_HCPMID        0x14
#define UFSHC_AHIT          0x18
#define UFSHC_IS            0x20
#define UFSHC_IE            0x24
#define UFSHC_HCS           0x30
#define UFSHC_HCE           0x34
#define UFSHC_UTRIACR       0x4c
#define UFSHC_UTRLBA        0x50
#define UFSHC_UTRLBAU       0x54
#define UFSHC_UTRLDBR       0x58
#define UFSHC_UTRLCLR       0x5c
#define UFSHC_UTRLRSR       0x60
#define UFSHC_UTRLCNR       0x64
#define UFSHC_UTMRLBA       0x70
#define UFSHC_UTMRLBAU      0x74
#define UFSHC_UTMRLDBR      0x78
#define UFSHC_UTMRLRSR      0x80
#define UFSHC_UICCMD        0x90
#define UFSHC_UICCMDARG1    0x94
#define UFSHC_UICCMDARG2    0x98
#define UFSHC_UICCMDARG3    0x9c

#define CAP_NUTRS(c)        (((c) & 0x1f) + 1)
#define CAP_64AS            (1u << 24)
#define HCS_DP              (1u << 0)
#define HCS_UTRLRDY         (1u << 1)
#define HCS_UTMRLRDY        (1u << 2)
#define HCS_UCRDY           (1u << 3)
#define IS_UTRCS            (1u << 0)
#define IS_UE               (1u << 2)
#define IS_UCCS             (1u << 10)
/* ULLS, DFES, UTPES, HCFES, SBFES, CEFES (ShengUfs: link lost and the crypto engine are fatal, a UIC error not) */
#define IS_FATAL            ((1u << 7) | (1u << 11) | (1u << 12) | (1u << 16) | (1u << 17) | (1u << 18))
#define UIC_LINK_STARTUP    0x16
#define UIC_DME_GET         0x01                /* a local attribute read */
#define UIC_DME_HIBERNATE_EXIT 0x18             /* and, with ufs_native_h8exit=1, the link out of Hibern8 */

#include "hakios.ufshc_upiu.h"
#include "hakios.ufshc_sense.h"

#define SLOTS               32                  /* this kernel's list */
#define SLOT_CONTROL        0                   /* shared: the proof; own: the control commands */
#define SLOT_BUFFER_DEFAULT (256u << 10)

#define TIMEOUT_MS          10000
#define TIMEOUT_WRITE_MS    30000               /* a write; Linux's sd gives it as long */
#define TIMEOUT_FLUSH_MS    60000               /* SYNCHRONIZE CACHE: a whole write cache onto the medium */

/* ---- the SoCs ---- */

/*
 * The S9's own-mode memory (the list, the command descriptors, the slots' buffers): none of XNU's RAM is below
 * 4 GB on the phone (the loader gives XNU the bank from 0x880000000), and the controller is kept to 32-bit
 * addresses (the BSP's DMA mask). So it is physical memory of the lower bank that XNU does not manage: 4 MB from
 * 0xDA000000, UFS's range in the table of that bank, sys/hakios.exynos9810_mem.h (the payload, the display's and the
 * camera's below it). Mapped once, write-combined, through IOKit (hakios_physmap_wc(), sys/hakios.physmap.h), never
 * ml_io_map() (io_submap is 8 MB).
 */
#define UFSHC_S9_MEM_PA     EXYNOS9810_MEM_UFS_PA
#define UFSHC_S9_MEM_BYTES  EXYNOS9810_MEM_SIZE(UFS)

struct ufshc_soc {
	const char *name;
	uint64_t pa, size;                      /* the UFSHCI registers; 0: the first UFSHCI on the PCI bus */
	uint64_t vs_pa, vs_size;                /* the vendor's registers beside them; 0: none used */
	bool may_enable;                        /* this kernel may enable it from reset (QEMU's alone) */
	bool prdt_bytes;                        /* the descriptor's offsets and lengths in bytes, not dwords */
	uint32_t prd_entry, prd_max;            /* bytes of a PRDT entry; the most data one describes */
	uint32_t rsp_offset, rsp_length, prdt_offset;   /* in the command descriptor */
	bool clear_with_ones;                   /* UTRLCLR: a one clears the slot */
	bool dma32;                             /* the controller reaches the first 4 GB only */
	uint32_t slot_buffer;                   /* own mode: bytes a slot reads or writes at a time */
	uint32_t default_step;                  /* own mode: ufs_native_step= when none is given (1 look ... 5 all) */
	uint64_t dma_lo, dma_hi;                /* where UEFI's descriptors can be (followed only there); 0, 0: anywhere */
	uint64_t carve_pa, carve_size;          /* own mode's memory: physical memory XNU does not manage; 0: XNU's own */
	uint32_t default_slots;                 /* own mode: requests in flight at once unless ufs_native_slots= says; 0: 15 */
	uint32_t carve_wc;                      /* carve_size: its first bytes are the list's and the descriptors', write-combined;
	                                         * the slots' buffers after them cached (hc_carve_cached), or all of it write-combined with 0 */
	bool cnr;                               /* has UTRLCNR below UFSHCI 3.0 (cleared per slot as 3.0's) */
	bool read_only;                         /* read only: no window is opened on it; only what its guard, if it has one, lets through is written */
	uint32_t dma_bits;                      /* the controller's DMA address width where CAP's 64-bit bit does not say; 0: CAP's */
	const struct ufs_guard_device *guard;   /* its flash holds another system: the write guard's list (hakios.ufshc_guard.c); NULL: none */
	uint32_t retries;                       /* how often a read, a write or a flush the device could not take just then is sent again */
	bool crypto_look;                       /* its inline encryption capabilities are read and said (hakios.ufshc_crypto.c) */
	const char *(*encrypt_ready)(void);     /* why its encryption engine is not to be used; NULL: nothing to ask, or it is */
	bool h8_exit;                           /* ufs_native_h8exit=1 may take the link out of Hibern8 before NOP OUT */
	const char *(*look)(bool link);         /* own mode: the blocks beside the controller, read only; why not */
	const char *(*adopt)(void);             /* own mode: the vendor's registers looked at and kept; why not */
	const char *(*cold)(void);              /* ufs_native_cold=1: the host from nothing, before any register is read; why not */
	void (*nexus)(uint32_t slot, bool scsi);        /* before every doorbell */
	void (*give_back)(void);                /* at the end: what adopt kept */
};

const char *exynos_look(bool link);
const char *exynos_adopt(void);
void exynos_nexus(uint32_t slot, bool scsi);
void exynos_give_back(void);
const char *lga_look(bool link);
const char *lga_encrypt_ready(void);
void lga_nexus(uint32_t slot, bool scsi);

#if HAKIOS_SOC_RUNTIME
#define UFSHC_EXY_HCI       0ull        /* filled from the SoC's table when the mode is chosen */
#define UFSHC_EXY_VS        0ull
#else
#define UFSHC_EXY_HCI       EXYNOS_UFS_HCI_PA
#define UFSHC_EXY_VS        EXYNOS_UFS_VS_PA
#endif

#define SOC_SHARED          (&hc_socs[1])       /* the one shared mode knows: the POCO's */

struct hc_slot {
	uint32_t number;                        /* in this kernel's list */
	volatile uint32_t *utrd;                /* its descriptor */
	volatile uint32_t *ucd;                 /* its command descriptor */
	uint64_t ucd_pa;
	uint8_t *data;                          /* this kernel's memory, cached */
	uint64_t data_pa;
	uint32_t data_size;
	uint64_t rung, done_at;                 /* mach_absolute_time at its doorbell, and when seen done */
	uint32_t status, key, asc, ascq;        /* its last SCSI answer (hc_scsi_result); UFSHC_NO_STATUS: none */
	uint32_t cnr_rung[2];                   /* UTRLCNR before and after its bit was cleared at the doorbell */
};

#define HC_DENY_MAX         96

enum { HC_NONE, HC_SHARED, HC_OWN };

/* where the time goes: doorbell reads while waiting, waits for a free slot, taking hc_lock, how many in flight */
/* own mode */



/*
 * What this file says goes to the kernel's log, and the last lines are kept: the start of a long
 * run's log does not come back to the loader (the buffer wraps), so they are said again at the
 * end, into the loader's log directly (hakios_ufs_quiesce; printf is not for that moment).
 */
#define KEPT_LINES          64
#define LINE                320

void
hc_say(const char *format, ...) __printflike(1, 2);

#define EXY_UTRL_NEXUS_TYPE     0x40

enum { HC_BY_DB, HC_BY_CNR, HC_BY_OCS, HC_BY_N };

struct hc_put_back_result {
	uint32_t db_before, db_after_clear, lo, hi, rsr, db, is, cnr, cnr_ours, is_ours, iacr;
	bool cleared, ok;
};

/* state shared between the files */
extern const struct ufshc_soc hc_socs[];
extern vm_offset_t hc_base;
extern vm_offset_t hc_vs_base;
extern const struct ufshc_soc *hc_soc;
extern struct ufshc_soc hc_soc_own;
extern bool hc_qemu_ufs;
extern int hc_mode;
extern struct ufshc_loader hc_loader;
extern uint32_t hc_list_lo, hc_list_hi;
extern struct hc_slot hc_slots[SLOTS];
extern uint32_t hc_ucd_size;
extern uint32_t hc_nslots;
extern uint32_t hc_free;
extern uint32_t hc_slot_buffer;
extern struct hc_policy hc_pol;
extern bool hc_direct;
extern volatile uint32_t *hc_own_list_in;
extern bool hc_usable;
extern uint32_t hc_leave;
extern volatile bool hc_in, hc_closed, hc_dead;
extern uint32_t hc_is_in, hc_cnr_in, hc_iacr_in;
extern uint64_t hc_requests, hc_errors, hc_bytes, hc_wait_us, hc_refused, hc_most_in_flight, hc_proofs;
extern uint64_t hc_switch_in_count, hc_switch_out_count;
extern uint32_t hc_in_flight;
extern uint64_t hc_polls, hc_slot_waits, hc_slot_wait_ticks, hc_lock_ticks, hc_flight_hist[6];
extern uint32_t hc_nutrs, hc_ver;
extern bool hc_enabled_here, hc_dirty;
extern uint32_t hc_uefi_ie, hc_uefi_rsr;
extern struct ufshc_unit hc_units[UFSHC_LUNS];
extern uint32_t hc_step, hc_stopped_at;
extern uint64_t hc_writes, hc_write_bytes, hc_protocol_errors, hc_retried;
extern char hc_take_why[160];
extern const uint8_t *hc_layout_ref;
extern uint32_t hc_layout_ref_blocks;
extern lck_grp_t hc_lck_grp;
extern lck_mtx_t hc_lock;
extern char hc_kept[KEPT_LINES][LINE];
extern uint32_t hc_kept_count;
extern bool hc_cnr_broken;
extern uint32_t hc_hang_after;
extern volatile uint32_t hc_hanging;
extern uint32_t hc_spin_us;
extern bool hc_carve_cached;
extern uint64_t hc_copy_ticks, hc_flush_ticks;
extern uint64_t hc_sleeps, hc_cleared, hc_finish_failed;
extern uint64_t hc_done_by[HC_BY_N];

/* functions shared between the files */
void
hc_say_late(const char *format, ...) __printflike(1, 2);
bool ufshc_permitted(const struct hc_cmd *c);
void hc_encrypt_refused(const struct hc_cmd *c);
void hc_encrypt_end(void);
bool hc_hold(struct hc_slot *held[SLOTS]);
void hc_unhold(struct hc_slot *held[SLOTS]);
int hc_read_clear(uint8_t lun, uint64_t offset, uint8_t *dst, uint64_t len);
bool hc_whitelist_selftest(void);
void hc_guard_start(const struct ufs_guard_device *device, bool read_only);
bool hc_guard_open(uint8_t *lun);
void hc_guard_refused(const uint8_t *upiu);
bool hc_write_unit(uint8_t *lun);
void hc_put(volatile uint32_t *to, const void *from, uint32_t bytes);
int hc_place(struct hc_slot *s, const struct hc_cmd *c, uint32_t bytes);
bool hc_cnr_on(void);
int hc_ring(struct hc_slot *s, bool scsi);
void hc_hang(uint32_t slot);
void hc_off(void);
int hc_wait(struct hc_slot *s, const char *what, bool count);
void hc_speed_add(struct hc_slot *s, bool write, uint64_t bytes);
int hc_protocol(struct hc_slot *s, const char *what, const char *why);
int hc_scsi_result(struct hc_slot *s, uint8_t lun, const char *what, bool quiet);
int hc_complete(struct hc_slot *s, uint8_t lun, const char *what, bool tur);
struct hc_slot * hc_take(bool wait);
void hc_give(struct hc_slot *s);
int hc_nop(void);
int hc_query(uint8_t function, uint8_t opcode, uint8_t idn, uint8_t index, uint32_t *value, uint8_t *desc, uint32_t *desc_len);
int hc_scsi0(uint8_t lun, const uint8_t *cdb, uint32_t cdb_len, uint32_t data_in, uint8_t *out, const char *what, bool quiet);
void hc_put_back(struct hc_put_back_result *r);
void hc_put_back_print(const char *why, const struct hc_put_back_result *r, bool late);
const struct ufshc_unit * ufshc_unit(uint8_t lun);
bool hc_own_probe(const char *name, uint32_t mode, uint32_t step);
void hc_report(const char *when, bool late);
void hc_boot_args(void);
uint64_t hc_pci_find(void);
bool hc_poll(uint32_t reg, uint32_t mask, uint32_t want, uint32_t ms);
int hc_h8_exit(void);
const char * hc_link_look(void);
void hc_crypto_look(uint32_t cap);
const struct ufshc_crypto_caps *hc_crypto_caps(void);
const char * hc_enable_from_reset(void);
int hc_look_uefi(uint64_t list_pa, uint32_t nutrs);
vm_offset_t hc_dma_alloc(vm_size_t size, uint64_t *pa, bool dma32, bool data);
void hc_find_units(void);
bool hc_stop_here(uint32_t step, const char *next);
void hc_not_used(const char *why);
const char * hc_layout_read(void);



static inline uint32_t
hc_read(uint32_t reg)
{
	return *(volatile uint32_t *)(hc_base + reg);
}



static inline void
hc_write(uint32_t reg, uint32_t value)
{
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(hc_base + reg) = value;
	__asm__ volatile ("dsb sy" ::: "memory");
}



static inline uint32_t
vs_read(uint32_t reg)
{
	return *(volatile uint32_t *)(hc_vs_base + reg);
}



static inline void
vs_write(uint32_t reg, uint32_t value)
{
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(hc_vs_base + reg) = value;
	__asm__ volatile ("dsb sy" ::: "memory");
}



static inline uint64_t
hc_us_since(uint64_t start)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time() - start, &ns);
	return ns / 1000;
}



/* own mode's descriptors are cached memory: out to the controller before a doorbell, in again after */

static inline void
hc_dma_sync(const volatile void *p, size_t bytes)
{
	if (hc_mode == HC_OWN) {
		FlushPoC_DcacheRegion((vm_offset_t)p, bytes);
	}
}

#endif /* _HAKIOS_UFSHC_INTERNAL_H_ */
