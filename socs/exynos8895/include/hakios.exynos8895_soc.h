/*
 * The Samsung Exynos 8895 (S5E8895): its blocks, each number with the source named in soc.conf. Compile-tested at most; never booted.
 * Only numbers the sources give; a driver whose numbers are not all here is not built for this SoC (tools/soc-check.py).
 *
 * L  linux@05441d697f7f arch/arm64/boot/dts/exynos/exynos8895.dtsi
 * B  acroreiser/android_kernel_samsung_universal8895@0288020e9751 arch/arm64/boot/dts/exynos/exynos8895.dtsi
 * D  same tree, drivers/video/fbdev/exynos/dpu/regs-decon.h
 * T  same tree, arch/arm64/boot/dts/exynos/exynos8895-tmu-sensor-conf.dtsi and drivers/thermal/samsung/exynos_tmu.c
 * P  same tree, drivers/soc/samsung/exynos-reboot.c
 * M  same tree, arch/arm64/boot/dts/exynos/exynos8895-dreamlte_common.dtsi, battery_data_dreamlte_common.dtsi and
 *    drivers/soc/samsung/usi.c
 * R  olivia-hye/scion-greatlte@63860f4 drivers/gpu/hakios.exynos_dpu.c (run on a Note8, and by S8-iOS on the S8)
 * W  WiktorWdowiak/s8-ios@ca6b895 (S8-iOS: numbers its author ran on a Galaxy S8)
 * S  WiktorWdowiak/s8-ios@ca6b895 drivers/audio (after scion-greatlte, Rafi Saputra's Note8): what played on an S8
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

/* Thermal: two TMU blocks of the 9810's register map; the zones' sensors as the dt's tmuctrl_0-3 "sensors" masks */
#define EXYNOS_TMU_TOP_PA                     0x10080000UL   /* B: tmuctrl_0 MNGS, tmuctrl_1 APOLLO */
#define EXYNOS_TMU_SUB_PA                     0x10084000UL   /* B: tmuctrl_2 GPU, tmuctrl_3 ISP */
#define EXYNOS_TMU_SENSORS_BIG                0x3d           /* B: MNGS sensors = <61> */
#define EXYNOS_TMU_SENSORS_LITTLE             0x02           /* B: APOLLO sensors = <2> */
#define EXYNOS_TMU_SENSORS_G3D                0x01           /* B: GPU sensors = <1> */
#define EXYNOS_TMU_SENSORS_ISP                0x06           /* B: ISP sensors = <6> */
#define EXYNOS_TMU_SENSOR_TEM1002X            1              /* T: tmu_sensor_type; exynos8895_tmu_control() */

/*
 * The PMIC, charger, fuel gauge and MUIC: a Maxim MAX77865 (the MAX77705's forerunner) at 0x66 on hsi2c_32, USI13 of
 * PERIC1, on the S8 and S8+ (drivers/power/max77705, which tells the two chips apart by this)
 */
#define EXYNOS_MAX77865                       1              /* M: max77865@66 on hsi2c@10970000 */
#define EXYNOS_MAX77865_HSI2C_PA              0x10970000UL   /* B: hsi2c_32 */
#define EXYNOS_MAX77865_USI_MODE_PA           0x1082102CUL   /* B: usi_13 */
#define EXYNOS_MAX77865_USI_MODE              0xA            /* M: usi_13's usi_mode "uart_hsi2c1", usi.c's 0xA */
#define EXYNOS_CMU_PERIC1_PA                  0x10800000UL   /* W: CMU_PERIC1 */
#define EXYNOS_MAX77865_GATE_IPCLK            0x20CC         /* W: USI13's gates in CMU_PERIC1 */
#define EXYNOS_MAX77865_GATE_PCLK             0x20D0         /* W */
#define EXYNOS_MAX77865_PINS_PA               0x109800C0UL   /* B: pinctrl@10980000's gpe5 (hsi2c32-bus: gpe5-6, gpe5-7) */
#define EXYNOS_MAX77865_IPCLK_MHZ             26             /* W: the oscillator, as the boot chain leaves USI13 */

/* Power off: PS_HOLD in the PMU, bit 8 */
#define EXYNOS_POWEROFF_PMU_PS_HOLD_CONTROL   0x330Cu        /* P: EXYNOS_PMU_PS_HOLD_CONTROL, exynos_power_off() */
#define EXYNOS_POWEROFF_HALT_DEFAULT          0u             /* guess: halt_off= when not given, 0 until run on an S8 */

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
#define EXYNOS_MALI_JOB_INTID                 (60 + 32)      /* B: mali@13900000, interrupts <0 60 0>, "JOB" */
#define EXYNOS_MALI_NOTE9_DEFAULT             0u             /* guess: mali_irq=, mali_flushred=, mali_idle_off=, mali_dvs= off until run on an S8 */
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

/* Audio: ABOX (CMU_ABOX, its SYSREG and GPIO, the PMU's ABOX registers). Its speakers' UAIF is UAIF4 (the MAX98506), the
 * codec's UAIF0; no DTZPC restore by SMC when the domain comes up */
#define EXYNOS_CMU_AUD_PA                     0x13E00000UL   /* S: CMU_ABOX */
#define EXYNOS_GPIO_AUD_PA                    0x13E60000UL   /* S: gph0..3 */
#define EXYNOS_ABOX_SYSREG_PA                 0x13E20000UL   /* S */
#define EXYNOS_ABOX_SFR_PA                    0x13E50000UL   /* S */
#define EXYNOS_ABOX_SYSMMU_PA                 0x13E30000UL   /* S */
#define EXYNOS_ABOX_RMEM_PA                   0xEA800000u    /* S: abox_rmem, the loader's keep_out (platforms/dreamlte.c) */
#define EXYNOS_ABOX_RMEM_SIZE                 0x00400000u    /* S */
#define EXYNOS_ABOX_NO_DTZPC                  1              /* S: no SMC after the AUD domain's power */
#define EXYNOS_ABOX_UAIF_SPK                  4              /* S: the speakers' UAIF, on gph3-0..3 */
#define EXYNOS_ABOX_RDMA_STATUS               0x20           /* S: a DMA's STATUS (the 9810's at 0x30) */
#define EXYNOS_ABOX_PMU_AUD_CONFIGURATION     0x4000         /* S: the 9810's, as S8-iOS left it */
#define EXYNOS_ABOX_PMU_AUD_STATUS            0x4004         /* S: the 9810's, as S8-iOS left it */
#define EXYNOS_ABOX_PMU_GPIO_MODE_ABOX        0x1308         /* S */
#define EXYNOS_ABOX_PMU_PAD_RETENTION_ABOX    0x3048         /* S: PAD_RETENTION_ABOX_OPTION */
#define EXYNOS_ABOX_PMU_PAD_RETENTION         0x1208         /* S: PAD_RETENTION_ABOX, bit 0 releases the pads too */
#define EXYNOS_ABOX_PMU_ABOX_CPU_CONFIG       0x2520         /* S */
#define EXYNOS_ABOX_PMU_ABOX_CPU_STATUS       0x2524         /* S */
#define EXYNOS_ABOX_PMU_ABOX_CPU_OPTION       0x2528         /* S */
#define EXYNOS_ABOX_PMU_ABOX_CPU_ENABLE       (1u << 15)     /* S */
#define EXYNOS_ABOX_PMU_ABOX_CPU_STANDBY      0x3804         /* S: the 9810's, as S8-iOS left it (only read) */
#define EXYNOS_ABOX_CMU_PLL_LOCKTIME          0x0000         /* S */
#define EXYNOS_ABOX_CMU_PLL_CON0              0x0120         /* S */
#define EXYNOS_ABOX_CMU_PLL_CON3              0x012C         /* S */
#define EXYNOS_ABOX_CMU_MUX_CPU               0x1000         /* S */
#define EXYNOS_ABOX_CMU_MUX_UAIF0             0x1004         /* S */
#define EXYNOS_ABOX_CMU_MUX_UAIF4             0x1014         /* S */
#define EXYNOS_ABOX_CMU_DIV_AUDIF             0x1800         /* S */
#define EXYNOS_ABOX_CMU_DIV_BUS               0x1804         /* S */
#define EXYNOS_ABOX_CMU_DIV_BUSP              0x1808         /* S */
#define EXYNOS_ABOX_CMU_DIV_PLL               0x1820         /* S */
#define EXYNOS_ABOX_CMU_DIV_UAIF0             0x1828         /* S */
#define EXYNOS_ABOX_CMU_DIV_UAIF4             0x1838         /* S */
#define EXYNOS_ABOX_CMU_DIV_UAIF_MASK         0x1F           /* S: a UAIF's DIVRATIO is 5 bits (the 9810's 9) */
#define EXYNOS_ABOX_CMU_DIV_BUSY              (1u << 16)     /* S */
#define EXYNOS_ABOX_AUD_DIV_AUDIF             23u            /* S: PLL_AUD / 24, 49.152 MHz */
#define EXYNOS_ABOX_AUD_DIV_UAIF              31u            /* S: AUDIF / 32, 1.536 MHz */
#define EXYNOS_ABOX_CMU_GATE_BCLK_UAIF0       0x2024         /* S */
#define EXYNOS_ABOX_CMU_GATE_RSTN_UAIF0       0x209C         /* S */
#define EXYNOS_ABOX_CMU_GATE_BCLK_UAIF4       0x2034         /* S */
#define EXYNOS_ABOX_CMU_GATE_RSTN_UAIF4       0x20AC         /* S */
#define EXYNOS_ABOX_CMU_QCH_DUMMY             0x3000         /* S: the 9810's, as S8-iOS left it */
#define EXYNOS_ABOX_CMU_QCH_GPIO              0x3014         /* S */
#define EXYNOS_ABOX_CMU_QCH_SYSMMU            0x302C         /* S */
#define EXYNOS_ABOX_SYSREG_DRCG_EN            0x0200         /* S: BUS_COMPONENT_DRCG_EN, all on */
#define EXYNOS_ABOX_GPIO_GPB0                 0x0000         /* S: UAIF0's bank, as S8-iOS left it */
#define EXYNOS_ABOX_GPIO_SPK                  0x0040         /* S: gph3, the speakers' UAIF4 */

/* Audio: the codec (a CS47L93 on PERIC0's USI01 SPI) and the speaker amplifier (a MAX98506 at 0x31 on hsi2c_11, USI03 of
 * PERIC0). A USI v1 block's mode word: 3 its two HSI2Cs, 4 an SPI */
#define EXYNOS_CMU_PERIC0_PA                  0x10400000UL   /* S */
#define EXYNOS_GPIO_PERIC0_PA                 0x104D0000UL   /* S: pinctrl@104D0000, the codec's reset gpe7-0 at +0xA0 */
#define EXYNOS_PERIC0_USI01_SPI_PA            0x10460000UL   /* S: spi_3 */
#define EXYNOS_PERIC0_USI01_MODE_PA           0x10421004UL   /* S: usi_1 */
#define EXYNOS_PERIC0_USI01_USI_MODE          4              /* S: USI_SPI_SINGLE_MODE */
#define EXYNOS_PERIC0_HSI2C11_PA              0x104A0000UL   /* S: hsi2c_11, of USI03 */
#define EXYNOS_PERIC0_USI03_MODE_PA           0x1042100CUL   /* S: usi_3 */
#define EXYNOS_PERIC0_USI03_USI_MODE          3              /* S: "hsi2c0_hsi2c1" */
#define EXYNOS_CS47L93_LDO_1V8                0x5D           /* S: the PMIC's LDO32 control (the S9's L33CTRL 0x6A) */
#define EXYNOS_CS47L93_LDO_1V2                0x5E           /* S: the PMIC's LDO33 control (the S9's L34CTRL 0x6B) */

#endif /* _SYS_HAKIOS_EXYNOS8895_SOC_H_ */
