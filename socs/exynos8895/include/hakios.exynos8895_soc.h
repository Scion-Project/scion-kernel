/*
 * The Samsung Exynos 8895 (S5E8895): its blocks, each number with the source named in soc.conf. Compile-tested at most; never booted.
 * Only numbers the sources give; a driver whose numbers are not all here is not built for this SoC (tools/soc-check.py).
 *
 * L  linux@05441d697f7f arch/arm64/boot/dts/exynos/exynos8895.dtsi
 * B  acroreiser/android_kernel_samsung_universal8895@0288020e9751 arch/arm64/boot/dts/exynos/exynos8895.dtsi
 * D  same tree, drivers/video/fbdev/exynos/dpu/regs-decon.h
 * R  olivia-hye/scion-greatlte@63860f4 drivers/gpu/hakios.exynos_dpu.c (run on a Note8, and by S8-iOS on the S8)
 * W  WiktorWdowiak/s8-ios@ca6b895 (S8-iOS: numbers its author ran on a Galaxy S8)
 */
#ifndef _SYS_HAKIOS_EXYNOS8895_SOC_H_
#define _SYS_HAKIOS_EXYNOS8895_SOC_H_

/* The SoC */
#define EXYNOS_SOC_BASE_PA                    0x10000000UL   /* L */
#define EXYNOS_CHIPID_PA                      0x10000000UL   /* L */
#define EXYNOS_PRODUCT_ID                     0xE8895000u    /* L: exynos-chipid.c */
#define EXYNOS_PMU_PA                         0x16480000UL   /* L */

/* Interrupts, timer, watchdog */
#define EXYNOS_GIC_DIST_PA                    0x10201000UL   /* L: GIC-400 */
#define EXYNOS_GIC_CPU_PA                     0x10202000UL   /* L */
#define EXYNOS_MCT_PA                         0x10040000UL   /* L */
#define EXYNOS_WDT_CL0_PA                     0x10060000UL   /* B */

/* The power processor */
#define EXYNOS_APM_MBOX_PA                    0x16440000UL   /* B */
#define EXYNOS_APM_SRAM_PA                    0x16500000UL   /* B */
#define EXYNOS_ACPM_SRAM_SIZE                 0xB400         /* B */
#define EXYNOS_ACPM_SRAM_FIRST                0              /* guess: nothing known to fault */
#define EXYNOS_ACPM_INITDATA                  0x2850         /* B */
#define EXYNOS_ACPM_FVMAP_OFFSET              0              /* B: no fvmap_offset in the acpm node */
#define EXYNOS_ACPM_NO_BUILD_INFO             1              /* B: the firmware's header has no build_info (its framework.h) */

/* UFS */
#define EXYNOS_UFS_HCI_PA                     0x11120000UL   /* B */
#define EXYNOS_UFS_VS_PA                      0x11121100UL   /* B */
#define EXYNOS_UFS_UNIPRO_PA                  0x11110000UL   /* B */
#define EXYNOS_UFS_PMA_PA                     0x11124000UL   /* B */
#define EXYNOS_UFS_PMU_PHY_PA                 0x16480724UL   /* B */
#define EXYNOS_UFS_SYSREG_COH_PA              0x11020700UL   /* B */
#define EXYNOS_UFS_EXY_SYSREG_COH_BITS        0x300u         /* B */

/* USB */
#define EXYNOS_USB_DWC3_PA                    0x10C00000UL   /* B */

/* Display */
#define EXYNOS_DECON_PA                       0x12860000UL   /* B */
#define EXYNOS_DPP_PA                         0x12850000UL   /* B: dpp@0x12851000's first reg; R ran it */
#define EXYNOS_DPU_DMA_PA                     0x128B0000UL   /* B: the same node's second, the IDMAs; R ran it */
#define EXYNOS_DSIM0_PA                       0x12870000UL   /* B */
/* The DPU's differences from the 9810's, as hakios.exynos_dpu.c takes them (see there) */
#define EXYNOS_DPU_IDMA_C_ZERO                1              /* R: IN_BASE_ADDR_C 0 for RGB, not the Y address */
#define EXYNOS_DPU_SCALER_UNIT                128            /* R: each phase's taps sum to 128 (the 9810's to 512) */
#define EXYNOS_DPU_SCALER_MASK                0x1ffu         /* R: a tap is 9 bits (the 9810's 11) */
#define EXYNOS_DPU_VGF0_INIT                  1              /* R: VGF0 reset and set up as dpp_reg_init() does, first */
#define EXYNOS_DPU_EVEN_SIZES                 1              /* R: an odd width or height (1125, 2313) is IDMA_CFG_ERR 0x10 */
#define EXYNOS_DPU_IN_CON_KEEP                ((0x7fu << 19) | (0x1fu << 11))  /* R: IC_MAX is 7 bits */
#define EXYNOS_DPU_IDMA_OUT_CON               0xff000000u    /* R */
#define EXYNOS_DPU_IDMA_GATING                0xffu          /* R */
#define EXYNOS_DPU_NO_REQ_DEST                1              /* R: IN_REQ_DEST left alone */
#define EXYNOS_DPU_DPP_IN_CON                 0u             /* R */
#define EXYNOS_DPU_DPP_GATING                 0x5fu          /* R */
#define EXYNOS_DPU_FIXED_WIN                  5              /* R: window 5 is wired to channel 5 (G0): VGF0 goes on window 0 */
#define EXYNOS_DPU_FORCE_RECOVERY             1              /* R: the DECON stopped and started when it does not take the boot window back */

/* GPU: a Mali-G71 MP20; its power domain and clock as the boot chain left them (no DTZPC call, no CMU_G3D of ours) */
#define EXYNOS_MALI_PA                        0x13900000UL   /* B */
#define EXYNOS_MALI_GPU_ID                    0x60A0u        /* W: GPU_ID >> 16 read on the phone */
#define EXYNOS_MALI_DTZPC_G3D                 0u             /* W: none */
#define EXYNOS_CMU_G3D_PA                     0x14AA0000UL   /* W */
#define EXYNOS_PMU_G3D_CONF                   0x40E0         /* B: pd-g3d@164840e0 */
#define EXYNOS_PMU_G3D_STAT                   0x40E4         /* B */

/* Video */
#define EXYNOS_MFC_PA                         0x13CE0000UL   /* B */

/* The ALIVE GPIO block (pinctrl_alive): the keys and the touch screen's interrupt */
#define EXYNOS_GPIO_ALIVE_PA                  0x164B0000UL   /* B */
#define EXYNOS_KEYS_BANK_GPA0                 0x020          /* B */
#define EXYNOS_KEYS_BANK_GPA2                 0x060          /* B */

/* The USI blocks are v1: their mode words are not the 9810's, and an HSI2C has no USI_CON */
#define EXYNOS_USI_V1                         1              /* B */

/* The touch screen's HSI2C, hsi2c_23 of USI09, clocked and muxed by the boot chain: only the controller is described */
#define EXYNOS_TOUCH_HSI2C_PA                 0x108E0000UL   /* B */

#endif /* _SYS_HAKIOS_EXYNOS8895_SOC_H_ */
