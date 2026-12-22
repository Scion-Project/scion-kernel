/*
 * hakios.ssp_hw.h: the Galaxy S9's sensor hub as hardware: the registers, pins, supply and clocks the driver touches,
 * the sensors' mounting, the firmware's entry, and the transport's timings. Numbers only, no code.
 * Part of the sensor hub's driver (drivers/input/ssp/); hakios.ssp.c's head comment says what the driver does.
 * The physical addresses are names from sys/hakios.exynos_soc.h, which the includer includes first.
 */
#ifndef HAKIOS_SSP_HW_H
#define HAKIOS_SSP_HW_H

/*
 * Hardware, from Samsung's device tree for the S9 (exynos9810-starlte_eur_open_26.dts, nodes spi@13AC0000 and
 * BCM4773@0) and its drivers:
 *
 * SPI      spi@13AC0000 = USI_CHUB00, "samsung,exynos-spi", 64-byte FIFO, mode 3 (spi-cpol, spi-cpha), at most 25 MHz,
 *          one chip select (gph0-3: the controller's own nSS, function 2). Its USI mode word usi@13A13000
 *          (usi_00_chub): 2 = SPI. Driven by drivers/soc/exynos/hakios.exynos_spi.c.
 * pins     gph0 of CHUB's GPIO block (pinctrl@13A80000, bank +0x00): -0 SCLK, -1 MOSI, -3 nSS (function 2), -2 MISO
 *          (function 2, pull-down) ("sensorhub_mosi_sck_ssn", "sensorhub_miso"); -4 MCU_RESP input (the chip's
 *          "awake"), -5 MCU_REQ output (the AP's "wake up"). -7 belongs to the MST driver: its bits are never written.
 *          HOST_REQ: gpa1-7 of ALIVE's GPIO block (0x14050000, bank +0x40), the chip's "I have data". Samsung uses a
 *          level-high interrupt; here it is polled.
 *          AP_SLEEP: gpa0-5 (bank +0x20, "ssp-batch-wake-irq"), an output, high while the AP runs (ssp_dev.c).
 *          SHUB_INT: gpa4-0 (bank +0xC0), gyro time stamps for the camera. Unused here.
 *          NSTDBY: gpg0-2 of PERIC0's GPIO block (0x10430000, bank +0x80), the "gps" node's pin (ssp-gps-pwr-en).
 *          Low holds the chip in standby. Samsung's kernel leaves it low; lhd drives it.
 * supply   vdd_mcu_1p8 = LDO37 of the S2MPS18 (CTRL 0x6E, on = bits 7:6 set), reached through ACPM. Always-on in
 *          Samsung's tree. The sensors' own supplies are the hub's business.
 * clocks   CMU_CHUB 0x13A00000: GATE_CLK_CHUB_USI00 +0x2010, RSTNSYNC_CLK_CHUB_USI00 +0x2090, USI_CHUB00 IPCLK +0x20A8,
 *          Q-channel +0x305C, DIV_CLK_CHUB_USI00 +0x1808, MUX_CLK_CHUB_USI00 +0x100C (cmucal-sfr.c). Samsung's table
 *          runs the IP clock at 177.666 MHz (DIV 1 from CHUB's bus clock, cmucal-vclk.c). CHUB's bus clock comes from
 *          CMU_TOP (0x1A240000): GATE_CLKCMU_CHUB_BUS +0x2014, DIV +0x1810, MUX +0x1014.
 * CHUB domain  PMU 0x14060000: CHUB_CONFIGURATION +0x4080, CHUB_STATUS +0x4084 ([3:0] 0xF = on). Samsung's S9 never
 *          switches it (its tree has no power domain for it), so it is on as the boot left it; if it is off, this
 *          driver stops unless shub_chub_on=1.
 *
 * Sources: Samsung's GPL kernel for the S9, Scion-Project/android_kernel_samsung_exynos9810 at e5906667068e, read for
 * these facts, not copied: drivers/sensorhub/brcm/ (ssp.h, ssp_dev.c, ssp_bbd.c, ssp_i2c.c, ssp_data.c, ssp_sysfs.c,
 * sensor_list.h, bbdpl/bcm_gps_spi.c and .h, bbd.c, bbd_rpc_lh.c, bcm_gps_regs.c, q_os/bbd_patch_file_star.h),
 * drivers/spi/spi-s3c64xx.c, drivers/pinctrl/samsung/pinctrl-exynos.c, drivers/soc/samsung/cal-if/exynos9810/
 * (cmucal-sfr.c, cmucal-vclk.c, cmucal-vclklut.c, cmucal-node.c, flexpmu_cal_local_exynos9810.h),
 * include/linux/mfd/samsung/s2mps18-private.h, arch/arm64/boot/dts/exynos/exynos9810-starlte_eur_open_26.dts;
 * exynos-linux/samsung-gtactive3wifi docs/re/sensorhub.md (facts only).
 *
 * The ROM half of the firmware download is known only from the Tab Active3's description of lhd (same chip family,
 * same SoC; its patch is a different build of the same firmware).
 */

#define PMU_PA                  EXYNOS_PMU_PA
#define  CHUB_CONFIGURATION     0x4080
#define  CHUB_STATUS            0x4084
#define CMU_TOP_PA              EXYNOS_CMU_TOP_PA
#define  TOP_CHUB_MUX           0x1014
#define  TOP_CHUB_DIV           0x1810
#define  TOP_CHUB_GATE          0x2014
#define CMU_CHUB_PA             EXYNOS_CMU_CHUB_PA
#define  CHUB_BUS_USER_MUX      0x0100  /* PLL_CON0_MUX_CLKCMU_CHUB_BUS_USER: bit 4: CMU_TOP's clock, else oscillator */
#define  CHUB_USI00_MUX         0x100C
#define  CHUB_USI00_DIV         0x1808
#define  CHUB_GPIO_QCH          0x3028
#define GPIO_CHUB_PA            EXYNOS_GPIO_CHUB_PA
#define  BANK_GPH0              0x00
#define  PIN_MCU_RESP           4
#define  PIN_MCU_REQ            5
#define GPIO_ALIVE_PA           EXYNOS_GPIO_ALIVE_PA
#define  BANK_GPA0              0x20
#define  BANK_GPA1              0x40
#define  BANK_GPA4              0xC0
#define  PIN_AP_SLEEP           5       /* gpa0 */
#define  PIN_HOST_REQ           7       /* gpa1 */
#define  PIN_SHUB_INT           0       /* gpa4 */
#define GPIO_PERIC0_PA          EXYNOS_GPIO_PERIC0_PA
#define  BANK_GPG0              0x80
#define  PIN_NSTDBY             2       /* gpg0 */
#define LDO37_CTRL              0x6E
#define LDO_ON                  0xC0

#define GATE_MANUAL             (1u << 20)
#define GATE_ON                 (1u << 21)

/*
 * Sensor formation values sent when SSP starts, from the device tree (ssp-acc-position, ssp-mag-position; Samsung's
 * set_sensor_position() sends the accelerometer's twice, for the gyroscope of the same LSM6DSL). The hub turns the
 * chips' axes into Android's with them, so a wrong one turns every motion sample (and iOS's orientation) by 90 degrees
 * or mirrors it. The S9 (exynos9810-starlte_*_26.dts) mounts the LSM6DSL at position 4, the S9+
 * (exynos9810-star2lte_kor_26.dts and _eur_open_26.dts) at 7; the magnetometer is at 5 on both.
 * shub_acc_pos=<0-7> overrides the accelerometer's.
 */
#define ACC_POSITION_S9         4
#define ACC_POSITION_S9PLUS     7
#define MAG_POSITION            5
#define PATCH_ENTRY             0x00800161u     /* <PatchAddress=> of bbd_patch_file_star.h */
#define PATCH_FILE              "bcm_sensorhub_a1.bin"

/* Timings: from bcm_gps_spi.c and ssp_*.c, and for lhd from the Tab Active3's notes */
#define HELLO_POLLS             100
#define NSTDBY_LOW_MS           20
#define AFTER_POWER_MS          50
#define LDO_OFF_MS              100     /* LDO37 off at a warm start, for the chip to start from cold */
#define AUTOBAUD_BYTES          36
#define AUTOBAUD_MS             100
#define SYNC_TRIES              6
#define SYNC_EVERY_MS           100
#define AUTOBAUD_TRIES          5
#define VERSION_MS              250
#define VERSION_TRIES           5
#define RELIABLE_MS             500
#define RELIABLE_TRIES          10
#define START_MS                40
#define SSP_MS                  400
#define INIT_DONE_MS            1000
#define ACK_EVERY               100

#endif /* HAKIOS_SSP_HW_H */
