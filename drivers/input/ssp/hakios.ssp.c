#define HAKIOS_SOC_FIXED
/*
 * Sensor hub driver for the Galaxy S9 (starlte, Exynos 9810).
 *
 * The accelerometer, gyroscope, magnetometer, barometer, light and proximity sensors sit behind one sensor hub: the MCU
 * of the Broadcom BCM4775 B0 GNSS chip ("ssp,BCM4773" in Samsung's device tree), reached over one SPI bus and four
 * GPIOs. On Android the proprietary lhd daemon powers the chip, loads the hub firmware into its RAM through the chip's
 * ROM and carries Samsung's sensor protocol (SSP) to the kernel. This file does all three.
 *
 * Depends on: the Exynos SPI driver (sys/hakios.exynos_spi.h), PMIC access through ACPM (sys/hakios.exynos_acpm.h),
 * the protocol layers in hakios.bcm_shub.h (tested on a host by tools/bcm_shub_test.c) and the hub firmware patch
 * fw/bcm_sensorhub_a1.bin, which travels with the kernel (devices/starlte/firmware/sensorhub/ says where it comes from):
 * in the small image's fw/ on the trees with a RAM disk, in the device tree's /scion-firmware node on the ios-27 tree
 * (tools/ios27/adt-firmware.py puts it there; the fork's bsd/dev/starlte_fw.c answers hakios_image_file() from it).
 * Runs only when the SoC base address is the Exynos 9810's (0x10000000).
 *
 * Boot args. Nothing is touched without shub=N; the others apply only to the levels that use them.
 *   shub=N   bring the hub up to level N (capped at 6), each with the ones below it (SHUB_LOOK .. SHUB_SENSORS):
 *            1  look, read only: CHUB power domain and clocks (nothing of CHUB is read unless both are on, since a block
 *               whose domain or clock is off can stop the bus), LDO37, the SPI's clocks and pins, the hub's five pins
 *            2  power: power up: LDO37 on if off, SPI set up, AP_SLEEP high, NSTDBY low 20 ms then high (the chip leaves
 *               standby and starts in its ROM); MCU_REQ / MCU_RESP tried once; read what the chip sends
 *            3  ROM: autobaud burst, transport layer sync, version request (RPC 0x00, answered by RPC 0x03): the
 *               chip's ASIC and ROM versions
 *            4  firmware: read and check the patch, write it record by record (RPC 0x05, reliable packets, each
 *               acknowledged), start it (RPC 0x2E at PatchAddress 0x00800161), sync again, read the application's
 *               version
 *            5  protocol (SSP): wait for the hub's "sensor init done", WHOAMI (0x55), send the sensor formation (from the device
 *               tree), read the sensors found (SENSOR_SCANNING), the firmware revision and the accelerometer range
 *            6  sensors: enable the sensors in shub_sensors and read samples for as long as the phone runs. The USB console's
 *               "sensors" shows the last of each; /dev/hakios-sensors hands them to user space (sys/hakios.sensors.h;
 *               the reader is userland/src/inject.c in backboardd, which turns them into HID events; on the ios-27 tree
 *               the kernel's own HID services take them (hakios_ssp_tap()) and tools/ios27/sensors/orientation.c in
 *               backboardd reads the device for the orientation). A line of text written to the device is logged.
 *   shub_sensors=<mask>  sensors shub=6 enables, a bitmap of Samsung's sensor numbers (sensor_list.h: 0 accel, 1 gyro,
 *            4 magnetometer, 5 pressure, 7 proximity, 9 light). Default 0x2b3, those six. Only sensors the hub
 *            found are enabled.
 *   shub_ms=<n>          sample period in ms (default 20; light, proximity and pressure use 200)
 *   shub_div=<n>         USI_CHUB00 clock divider ratio, 0-15 (default 15: at most 1/16 of CHUB's bus clock, divided
 *            by 4 again in the SPI, about 5.5 MHz; Samsung runs it up to 25 MHz). 255 leaves it as found.
 *   shub_chub_on=1       when powering up, power the CHUB domain on if the look found it off, using the PMU's chub_on sequence
 *            from Samsung's flexpmu tables. Default: stop.
 *   shub_ap_awake=0      do not tell the hub that the AP is awake (default 1 on the S9+: WAKEUP and RESUME after the
 *                        setup, as Samsung's sensor HAL and resume path do; a hub that thinks the AP asleep keeps parts
 *                        down). On another phone the default is 0 (the S9 has not run it); shub_ap_awake=1 asks for it
 *   shub_lcd=N           tell the hub when the screen goes off and comes on (hakios_ssp_screen(), the fork's
 *                        starlte_display_power.c; hakios.ssp_lcd.h has the rules): 1 its own messages, SLEEP after 2 s
 *                        of the screen off and WAKEUP when it is on; 2 also the enabled sensors outside shub_off_keep=
 *                        read every shub_off_ms= while it is told SLEEP. 0, or none: nothing.
 *   shub_off_ms=<ms>     with shub_lcd=2: the period while the screen is off (1000; 200 to 1000; never shorter than a
 *                        sensor's own)
 *   shub_off_keep=<mask> with shub_lcd=2: sensors left at their own period (0x80: proximity)
 *   shub_mag=N           the magnetometer's PDC matrix of the S9+'s board (Samsung's ssp-mag-array): 1 the SM-G965F
 *                        (eur_open_26), 2 the Korean SM-G965N (kor_26); 0 (default): none sent
 *   shub_cold=0          leave LDO37 on at a warm start (default 1 on the S9+: off for 100 ms, so a hub that stopped
 *                        answering starts again from cold); shub_cold=1 does the same on another phone, where the
 *                        default is 0 (the S9 has not run it)
 *   shub_keep=0          power the hub off again (NSTDBY low) when the bring-up ends or fails. Default 1: leave it
 *            running, which the sensors need.
 *   shub_log=1           log the first bytes of every SPI frame (very loud). The first 40 frames are always logged.
 *   shub_hello=1         wait for MCU_RESP before every exchange, as Samsung's driver does. Default: raise MCU_REQ,
 *            wait 1 ms, then transfer: on the S9 MCU_RESP reads 0 whatever the chip does, and the chip answers
 *            without it.
 *   shub_say=<n>         with shub=6: every n seconds two lines, the accelerometer's and the gyroscope's: the mean over
 *            those seconds (counts; mm/s2 and thousandths of a degree a second), how many samples came, the longest
 *            step between two by the hub's own clock, how many steps were late (over two and a half periods), and how
 *            far the gyroscope says the phone has turned about each axis since the start (its samples summed)
 *   shub_selfread=<n>    with shub=6: thirty seconds after the boot, /dev/hakios-sensors opened and read for n seconds
 *            from inside the kernel, as a program would (vnode_open, vn_rdwr); says each sensor's samples a second,
 *            the longest step between two and how many the queue lost. For a kernel whose user space has no reader
 *            yet. sysctl kern.hakios.sensors_selfread=n reads for n more.
 *   shub_req_rpc=<n>     RPC that carries SSP to the hub. Default 0x20: inferred from the hub's answers in RPC 0x21,
 *            not observed (lhd builds it). shub_req_len=0 sends the SSP bytes without the u16 length before them.
 *   shub_acc_pos=<0-7>   the accelerometer's (and gyroscope's) position in the sensor formation sent when SSP starts. Default: the device
 *            tree's, 4 on the S9 (starlte), 7 on the S9+ (star2lte).
 *   shub_acc_cal=X,Y,Z   the accelerometer's factory offsets, sent to the hub before the sensors go on, as Samsung does
 *            (factory/accel_lsm6dsl.c set_accel_cal(): SSP 0xCE, s16 x, y, z). The numbers are the three little-endian
 *            s32 of /efs/FactoryApp/calibration_data, in counts at the 8 g range (4096 = 1 g), in the hub's output axes
 *            (so taken with the right shub_acc_pos). Default: none.
 *   shub_peek=1          GNSS bring-up: add a memory reader to the hub's firmware as it is loaded (SSP READ of 0xEC,
 *            data = address: the hub's bytes there; see load_patch() and docs/gnss.md). /dev/hakios-gnss (made at
 *            shub=6 whatever this says) carries raw RPCs and SSP transactions for user space (userland/src/gnsstool.c).
 *   shub_gnss_probe=1    with shub=6: a minute after the hub runs, ask the chip's GNSS engine for its state, once, and say
 *            what came ("shub: GNSS probe: ..."): the navigation stream on (RPC 0x1C), one CONTROL(report your state)
 *            (RPC 0x1E), two seconds for the STATE_REPORT, the stream off again. No state is asked for, nothing is
 *            loaded or configured, no time, position or orbit data is given (hakios.gnss_meif.h; docs/gnss.md).
 *            Not sent while a program has /dev/hakios-gnss open. sysctl kern.hakios.gnss_probe=1 asks again;
 *            kern.hakios.gnss_probe_result has the result, and the two states of an answer. Default 0: nothing sent.
 *   shub_gyro_cal=X,Y,Z  the same for the gyroscope (gyro_lsm6dsl.c set_gyro_cal(): SSP 0xCD, s32 x, y, z), the three
 *            little-endian s32 of /efs/FactoryApp/gyro_cal_data. Default: none.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/hakios.exynos_acpm.h>
#include <sys/hakios.exynos_spi.h>
#include <sys/hakios.input.h>
#include <sys/hakios.sensors.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/vnode.h>          /* IO_NDELAY */
#include <sys/fcntl.h>
#include <miscfs/devfs/devfs.h>
#include <sys/hakios.exynos_soc.h>
#include "hakios.bcm_shub.h"
#include "hakios.gnss_meif.h"
#include "hakios.ssp_lcd.h"
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.dev_strict.h"
#include "hakios.exynos_gpio.h"

/*
 * The phone this kernel is configured for: the generated configuration's (tools/hakios-config.py, the 16.5 line). The ios-27
 * tree takes this file as it is (profiles/ios-27.copy) and has no generated configuration; its one machine is the Galaxy S9.
 */
#ifndef HAKIOS_DEVICE
#define HAKIOS_DEVICE           "starlte"
#endif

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

static struct hakios_exynos_spi bus = {
	.name = "shub-spi",
	.regs_pa = EXYNOS_CHUB_USI00_SPI_PA,                  /* spi@13AC0000: USI_CHUB00 */
	.usi_mode_pa = EXYNOS_CHUB_USI00_MODE_PA,              /* usi@13A13000, usi_00_chub */
	.cmu_pa = CMU_CHUB_PA, .cmu_size = 0x4000,
	.gates = { 0x2010, 0x2090, 0x20A8 }, .ngates = 3,
	.qch = 0x305C, .div = CHUB_USI00_DIV, .mux = CHUB_USI00_MUX,
	.div_ratio = 15, .ipclk_mhz = 355,
	.pins_pa = GPIO_CHUB_PA + BANK_GPH0,    /* gph0-0..3: function 2; -2 (MISO) pull-down */
	.pins_mask = 0xffffu, .pins_want = 0x2222u,
	.pud_mask = 0xffffu, .pud_want = 0x0100u,
	.fifo_bytes = 64,
	.mode = 3,                              /* CPOL 1, CPHA 1 */
};

static vm_offset_t pmu, cmu_top, cmu_chub, gpio_chub, alive, peric0;
/* shub=N: how far the hub is brought up; each level includes the ones below it */
#define SHUB_LOOK               1       /* read only: CHUB's power and clocks, LDO37, the SPI's and the hub's pins */
#define SHUB_POWER              2       /* the hub powered and out of standby; what it sends read */
#define SHUB_ROM                3       /* the ROM's transport synced, its version read */
#define SHUB_FIRMWARE           4       /* the firmware patch written and started */
#define SHUB_PROTOCOL           5       /* SSP: the hub's sensors set up and listed */
#define SHUB_SENSORS            6       /* the sensors on and read for as long as the phone runs */

static uint32_t level, keep = 1, log_frames, div_ratio = 15, chub_on_ok;
static uint32_t cold_start;                     /* shub_cold: LDO37 off and on at a warm start (hakios_ssp_init(): 1 on
                                                 * the S9+, where it was run; 0 elsewhere unless asked) */
static uint32_t ap_awake;                       /* shub_ap_awake: WAKEUP and RESUME after the setup (hakios_ssp_init(): 1 on the S9+) */
static uint32_t mag_board;                      /* shub_mag: 1 G965F, 2 G965N: which PDC matrix */
static uint32_t want_sensors = 0x2b3, period_ms = 20, req_rpc = SHUB_RPC_SENSOR_REQ, req_len = 1;
static uint32_t acc_position = ACC_POSITION_S9; /* hakios_ssp_init(): by HAKIOS_DEVICE, or shub_acc_pos= */
static bool acc_cal_given, gyro_cal_given;      /* shub_acc_cal=, shub_gyro_cal= */
static int32_t acc_cal[3], gyro_cal[3];
static bool acc_cal_subtract;                   /* the hub took no 0xCE: the offsets are taken off here instead */
static bool powered;
static const char *state = "off";

static inline uint32_t
rd(vm_offset_t base, uint32_t off)
{
	return *(volatile uint32_t *)(base + off);
}

static inline void
wr(vm_offset_t base, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(base + off) = v;
}

static void
sleep_ms(uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

static uint64_t
deadline_ms(uint32_t ms)
{
	uint64_t interval;

	nanoseconds_to_absolutetime((uint64_t)ms * NSEC_PER_MSEC, &interval);
	return mach_absolute_time() + interval;
}

static uint64_t
now_ns(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns;
}

static uint32_t
pin_con(vm_offset_t gpio, uint32_t bank, unsigned pin)
{
	return (rd(gpio, bank) >> (4 * pin)) & 0xf;
}

static uint32_t
pin_dat(vm_offset_t gpio, uint32_t bank, unsigned pin)
{
	return (rd(gpio, bank + 4) >> pin) & 1;
}

/*
 * The pins are changed through hakios.exynos_gpio.h (a bank by its physical address, under the bank's lock): a bank has
 * no set or clear register, and the standby's (GPG0 of PERIC0) is the Wi-Fi chip's power's and the iris camera's enable's
 * too. hakios_exynos_gpio_out() sets the level before it makes the pin an output, so it never drives the opposite level.
 * The mappings (gpio_chub, alive, peric0) are for reading the pins.
 */

static bool
host_req(void)
{
	return pin_dat(alive, BANK_GPA1, PIN_HOST_REQ) != 0;
}

static bool
mcu_resp(void)
{
	return pin_dat(gpio_chub, BANK_GPH0, PIN_MCU_RESP) != 0;
}

static void
mcu_req(bool high)
{
	(void)hakios_exynos_gpio_set(GPIO_CHUB_PA + BANK_GPH0, PIN_MCU_REQ, high);
}

static void
look_pins(const char *when)
{
	say("shub: %s: gph0 CON %08x PUD %08x DAT %02x (SPI on -0..-3: CON [15:0] 2222); MCU_RESP gph0-4 function %x level "
	    "%u, MCU_REQ gph0-5 function %x level %u\n", when, rd(gpio_chub, BANK_GPH0), rd(gpio_chub, BANK_GPH0 + 8),
	    rd(gpio_chub, BANK_GPH0 + 4), pin_con(gpio_chub, BANK_GPH0, PIN_MCU_RESP), pin_dat(gpio_chub, BANK_GPH0,
	    PIN_MCU_RESP), pin_con(gpio_chub, BANK_GPH0, PIN_MCU_REQ), pin_dat(gpio_chub, BANK_GPH0, PIN_MCU_REQ));
	say("shub: %s: HOST_REQ gpa1-7 function %x level %u; AP_SLEEP gpa0-5 function %x level %u; SHUB_INT gpa4-0 function "
	    "%x level %u; NSTDBY gpg0-2 function %x level %u\n", when, pin_con(alive, BANK_GPA1, PIN_HOST_REQ),
	    pin_dat(alive, BANK_GPA1, PIN_HOST_REQ), pin_con(alive, BANK_GPA0, PIN_AP_SLEEP),
	    pin_dat(alive, BANK_GPA0, PIN_AP_SLEEP), pin_con(alive, BANK_GPA4, PIN_SHUB_INT),
	    pin_dat(alive, BANK_GPA4, PIN_SHUB_INT), pin_con(peric0, BANK_GPG0, PIN_NSTDBY),
	    pin_dat(peric0, BANK_GPG0, PIN_NSTDBY));
}

static bool
chub_clocked(void)
{
	uint32_t g = rd(cmu_top, TOP_CHUB_GATE);

	return (rd(pmu, CHUB_STATUS) & 0xf) == 0xf && (!(g & GATE_MANUAL) || (g & GATE_ON));
}

/* Read only. Returns false, having read nothing of CHUB, when its domain is off or not clocked. */
static bool
look(void)
{
	uint32_t status = rd(pmu, CHUB_STATUS) & 0xf;
	uint8_t ldo = 0;
	int e;

	say("shub: 1: CHUB's power domain: CONFIGURATION %x STATUS %x (0xf: on); CMU_TOP's clock for CHUB's bus: mux %08x "
	    "divider %08x gate %08x\n", rd(pmu, CHUB_CONFIGURATION), status, rd(cmu_top, TOP_CHUB_MUX),
	    rd(cmu_top, TOP_CHUB_DIV), rd(cmu_top, TOP_CHUB_GATE));
	e = hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, &ldo);
	say("shub: 1: the hub's supply, LDO37 (vdd_mcu_1p8): CTRL %02x%s\n", ldo, e ? " (not read: ACPM)" :
	    (ldo & LDO_ON) == LDO_ON ? " (on)" : " (off)");
	say("shub: 1: NSTDBY gpg0-2 function %x level %u; HOST_REQ gpa1-7 function %x level %u; AP_SLEEP gpa0-5 function %x "
	    "level %u\n", pin_con(peric0, BANK_GPG0, PIN_NSTDBY), pin_dat(peric0, BANK_GPG0, PIN_NSTDBY),
	    pin_con(alive, BANK_GPA1, PIN_HOST_REQ), pin_dat(alive, BANK_GPA1, PIN_HOST_REQ),
	    pin_con(alive, BANK_GPA0, PIN_AP_SLEEP), pin_dat(alive, BANK_GPA0, PIN_AP_SLEEP));
	if (!chub_clocked()) {
		say("shub: 1: CHUB is %s: nothing of it is read%s\n", status != 0xf ? "unpowered" : "not clocked by CMU_TOP",
		    status != 0xf ? " (shub_chub_on=1 lets step 2 power it)" : "");
		return false;
	}
	say("shub: 1: CMU_CHUB: bus user mux %08x, USI00 mux %08x divider %08x, GPIO Q-channel %08x\n",
	    rd(cmu_chub, CHUB_BUS_USER_MUX), rd(cmu_chub, CHUB_USI00_MUX), rd(cmu_chub, CHUB_USI00_DIV),
	    rd(cmu_chub, CHUB_GPIO_QCH));
	if (!hakios_exynos_spi_map(&bus, say)) {
		return false;
	}
	look_pins("1");
	return true;
}

/* The PMU's chub_on sequence (flexpmu_cal_local_exynos9810.h): domain on, then resets, clamps, sweeper in order. */
static bool
chub_power_on(void)
{
	static const struct { uint16_t off; uint8_t v; } seq[] = {
		{ 0x4b98, 1 }, { 0x4b38, 1 }, { 0x4c10, 1 }, { 0x4b54, 1 }, { 0x4c30, 0 }, { 0x4b54, 0 },
		{ 0x4b38, 0 }, { 0x4c10, 0 }, { 0x4c30, 1 },
	};
	uint64_t deadline = deadline_ms(100);

	wr(pmu, CHUB_CONFIGURATION, (rd(pmu, CHUB_CONFIGURATION) & ~0xfu) | 0xf);
	while ((rd(pmu, CHUB_STATUS) & 0xf) != 0xf) {
		if (mach_absolute_time() > deadline) {
			say("shub: 2: CHUB's domain did not come on (STATUS %x)\n", rd(pmu, CHUB_STATUS));
			return false;
		}
	}
	for (unsigned i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
		/* the CM4's own reset (0x4b98) stays asserted: nothing runs on CHUB's core */
		if (seq[i].off == 0x4b98 && seq[i].v == 0) {
			continue;
		}
		wr(pmu, seq[i].off, (rd(pmu, seq[i].off) & ~1u) | seq[i].v);
		delay(10);
	}
	say("shub: 2: CHUB's domain powered on (STATUS %x)\n", rd(pmu, CHUB_STATUS));
	return true;
}

static void
power_off(const char *why)
{
	if (!powered) {
		return;
	}
	(void)hakios_exynos_gpio_set(GPIO_PERIC0_PA + BANK_GPG0, PIN_NSTDBY, false);
	mcu_req(false);
	powered = false;
	state = "off";
	say("shub: the hub in standby again (NSTDBY low): %s\n", why);
}

/*
 * Order: LDO37, SPI, pin directions, then NSTDBY low for NSTDBY_LOW_MS and high; the chip starts in its ROM.
 */
static bool
power_on(void)
{
	uint8_t ldo = 0;

	if (!chub_clocked()) {
		if (!chub_on_ok || (rd(pmu, CHUB_STATUS) & 0xf) == 0xf || !chub_power_on() || !chub_clocked()) {
			say("shub: 2: CHUB is off; stopping\n");
			return false;
		}
		if (!hakios_exynos_spi_map(&bus, say)) {
			return false;
		}
	}
	/* A warm restart leaves LDO37 on and the chip running whatever it last ran: a hub that has stopped answering (an
	 * assert in its ROM) stays that way through NSTDBY, which is only standby. Its supply off and on again starts it
	 * from cold, as a power-up does (shub_cold=0: not). */
	if (cold_start && hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, &ldo) == 0 && (ldo & LDO_ON) == LDO_ON) {
		(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + BANK_GPG0, PIN_NSTDBY, false);
		(void)hakios_acpm_pmic_update(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, LDO_ON, 0);
		sleep_ms(LDO_OFF_MS);
		(void)hakios_acpm_pmic_update(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, LDO_ON, LDO_ON);
		say("shub: 2: LDO37 off for %u ms and on again: the chip starts from cold (shub_cold)\n", LDO_OFF_MS);
		sleep_ms(20);
	}
	if (hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, &ldo) == 0 && (ldo & LDO_ON) != LDO_ON) {
		uint8_t back = 0;

		(void)hakios_acpm_pmic_update(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, LDO_ON, LDO_ON);
		(void)hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, &back);
		say("shub: 2: LDO37 was off (%02x): on now (%02x); 20 ms\n", ldo, back);
		sleep_ms(20);
	}
	bus.div_ratio = div_ratio;
	hakios_exynos_spi_power(&bus);
	hakios_exynos_spi_reset(&bus);
	say("shub: 2: SPI set up: USI00 divider %08x (ratio %u)\n", rd(cmu_chub, CHUB_USI00_DIV),
	    (rd(cmu_chub, CHUB_USI00_DIV) & 0xf) + 1);
	(void)hakios_exynos_gpio_in(GPIO_CHUB_PA + BANK_GPH0, PIN_MCU_RESP);
	(void)hakios_exynos_gpio_out(GPIO_CHUB_PA + BANK_GPH0, PIN_MCU_REQ, false);
	(void)hakios_exynos_gpio_in(GPIO_ALIVE_PA + BANK_GPA1, PIN_HOST_REQ);
	(void)hakios_exynos_gpio_out(GPIO_ALIVE_PA + BANK_GPA0, PIN_AP_SLEEP, true);
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + BANK_GPG0, PIN_NSTDBY, false);
	powered = true;
	state = "powered";
	sleep_ms(NSTDBY_LOW_MS);
	(void)hakios_exynos_gpio_set(GPIO_PERIC0_PA + BANK_GPG0, PIN_NSTDBY, true);
	sleep_ms(AFTER_POWER_MS);
	look_pins("2");
	return true;
}

static uint8_t txf[SHUB_SSI_FRAME + 8], rxf[SHUB_SSI_FRAME + 8];
static struct shub_tl_rx tlrx;
static uint8_t last_status;
static uint32_t frames_logged, hello_fails, spi_errors, fc_retries;
static uint64_t bytes_in, bytes_out;

static void handle_packet(const uint8_t *raw, size_t len);
static bool pay_ack(void);

static void
log_frame(const char *dir, const uint8_t *p, size_t n)
{
	char line[3 * 24 + 1];
	size_t k = 0;

	if (frames_logged >= 40 && log_frames == 0) {
		return;
	}
	frames_logged++;
	for (size_t i = 0; i < n && i < 24; i++) {
		k += (size_t)snprintf(line + k, sizeof(line) - k, "%02x ", p[i]);
	}
	line[k] = 0;
	say("shub: spi %s %zu: %s%s\n", dir, n, line, n > 24 ? "..." : "");
}

static bool
xfer(uint32_t len)
{
	uint32_t e;

	hakios_exynos_spi_select(&bus, true);
	e = hakios_exynos_spi_transfer(&bus, txf, rxf, len);
	hakios_exynos_spi_select(&bus, false);
	if (e != 0) {
		spi_errors++;
		return false;
	}
	return true;
}

static void
feed(const uint8_t *p, size_t n)
{
	bytes_in += n;
	for (size_t i = 0; i < n; i++) {
		if (shub_tl_byte(&tlrx, p[i]) == SHUB_TL_PACKET) {
			handle_packet(tlrx.buf, tlrx.len);
		}
	}
}

/*
 * MCU_RESP is not waited for unless shub_hello=1: on the S9 it reads 0 whatever the chip does (pulled up or down, hub
 * running or not), while everything else works when MCU_REQ is raised and the transfer follows 1 ms later. The
 * console's "nohello 0|1" changes it at run time.
 */
static uint32_t no_hello = 1;

static bool
hello(void)
{
	mcu_req(true);
	if (no_hello) {
		/*
		 * 1 ms, asleep, not spinning: this runs for every frame the hub has (about fifty a second with the sensors on),
		 * on a kernel thread that any user thread would have to wait for; a spin here took a millisecond of a
		 * processor each time, away from the compositor.
		 */
		sleep_ms(1);
		return true;
	}
	for (int count = 0; !mcu_resp(); count++) {
		if (count > HELLO_POLLS) {
			mcu_req(false);
			hello_fails++;
			return false;
		}
		sleep_ms(1);
		if (count % 20 == 19) {
			mcu_req(false);
			delay(1000);
			mcu_req(true);
			delay(1000);
		}
	}
	return true;
}

/* Read one frame and feed it to the transport layer. */
static bool
ssi_rx(void)
{
	uint16_t len, len2;

	memset(txf, 0, 3);
	txf[0] = SHUB_SSI_RX;
	if (!xfer(3)) {
		return false;
	}
	last_status = rxf[0];
	len = shub_le16(rxf + 1);
	if (len == 0) {
		len = 254;      /* zero length: read anyway, as bcm_ssi_rx() does */
	}
	if (len > SHUB_SSI_FRAME - 3) {
		len = SHUB_SSI_FRAME - 3;
	}
	memset(txf, 0, (size_t)len + 3);
	txf[0] = SHUB_SSI_RX;
	if (!xfer((uint32_t)len + 3)) {
		return false;
	}
	last_status = rxf[0];
	len2 = shub_le16(rxf + 1);
	if (len2 < len) {
		len = len2;
	}
	log_frame("rx", rxf, (size_t)len + 3);
	feed(rxf + 3, len);
	return true;
}

/* Send m bytes in a write frame, resending the remainder until the chip has taken all of it (three tries). Bytes the
 * chip returns meanwhile go to the transport layer. */
static bool
ssi_tx(const uint8_t *p, size_t m)
{
	uint8_t pending[SHUB_SSI_PAYLOAD];
	size_t left = m;

	if (m > sizeof(pending)) {
		return false;
	}
	memcpy(pending, p, m);
	if (shub_ssi_room(last_status) != 0 && m > shub_ssi_room(last_status)) {
		delay(1000);    /* as bcm_rxtx_work_func(): chip short of buffer room; wait 1 ms, then send anyway */
	}
	for (int tries = 0; tries < 3 && left > 0; tries++) {
		uint16_t nread, taken;

		txf[0] = SHUB_SSI_TX;
		txf[1] = (uint8_t)left;
		txf[2] = (uint8_t)(left >> 8);
		memcpy(txf + 3, pending, left);
		txf[3 + left] = 0;
		txf[4 + left] = 0;
		if (!xfer((uint32_t)left + 5)) {
			return false;
		}
		log_frame("tx", txf, left + 5);
		last_status = rxf[0];
		nread = shub_le16(rxf + 1);
		taken = shub_le16(rxf + 3 + left);
		if (nread > 0) {
			feed(rxf + 3, nread < left ? nread : left);
		}
		bytes_out += taken <= left ? taken : 0;
		if (taken >= left) {
			left = 0;
			break;
		}
		fc_retries++;
		memmove(pending, pending + taken, left - taken);
		left -= taken;
	}
	return left == 0;
}

/*
 * One SSI exchange: raise MCU_REQ and, with shub_hello=1, wait for MCU_RESP (up to 100 ms, pulsing MCU_REQ every 20
 * polls). While HOST_REQ is high read one frame at a time ([0x50][0 0] -> [status][len], then len + 3 bytes). Send
 * the bytes in write frames ([0x58][len][bytes][0 0]); the chip returns in the last two how many it took. Then drop
 * MCU_REQ. After bcm_gps_spi.c: bcm477x_hello/_bye, bcm_ssi_rx/_tx.
 */
static bool
exchange(const uint8_t *p, size_t n)
{
	bool ok = true;
	int frames = 0;

	if (!hello()) {
		return false;
	}
	while (ok && host_req() && frames++ < 64) {
		ok = ssi_rx() && pay_ack();
	}
	for (size_t at = 0; ok && at < n;) {
		size_t chunk = n - at > SHUB_SSI_PAYLOAD - 8 ? SHUB_SSI_PAYLOAD - 8 : n - at;

		ok = ssi_tx(p + at, chunk) && pay_ack();
		at += chunk;
		while (ok && host_req() && frames++ < 64) {
			ok = ssi_rx() && pay_ack();
		}
	}
	mcu_req(false);
	return ok;
}

/*
 * Read what the chip has for `ms`, or until done() is true, checking HOST_REQ every idle_us: 0.5 ms while the firmware
 * loads and answers are awaited, 4 ms once the sensors run (samples come every 20 ms or slower).
 */
static uint32_t idle_us = 500;

static void
pump(uint32_t ms, bool (*done)(void))
{
	uint64_t deadline = deadline_ms(ms);

	do {
		if (done != NULL && done()) {
			return;
		}
		if (host_req()) {
			(void)exchange(NULL, 0);
		} else if (idle_us >= 1000) {
			delay_for_interval(idle_us, NSEC_PER_USEC);
		} else {
			delay(idle_us);
		}
	} while (mach_absolute_time() < deadline);
}

static struct {
	uint8_t tx_seq, tx_rel;                 /* next to send */
	uint8_t rx_seq, rx_rel;                 /* last received */
	bool rx_rel_any;
	uint32_t unacked;                       /* payload packets received and not yet acknowledged */
	uint8_t rel_acked;                      /* last RELIABLE_ACK from the hub */
	bool rel_ack_seen, rel_nacked;
	bool synced;
	uint32_t packets, bad, internal, dup, out_of_order, rpcs, unknown_rpcs;
} tl;

static struct {
	bool seen;
	uint32_t asic, rom, patch;
} hubver;

static uint8_t sbuf[2 * SHUB_TL_MAX + 64];

static bool
send_packet(uint16_t flags, const uint8_t *payload, uint16_t size, bool reliable)
{
	struct shub_pkt p = { .seq = tl.tx_seq, .flags = flags, .payload = payload, .size = size };
	size_t n;

	if (!(flags & SHUB_F_INTERNAL)) {
		if (tl.unacked > 0) {
			p.flags |= SHUB_F_ACK;
			p.detail[0] = tl.rx_seq;
			tl.unacked = 0;
		}
		if (reliable) {
			p.flags |= SHUB_F_RELIABLE;
			p.detail[1] = tl.tx_rel;
		}
	}
	n = shub_tl_build(sbuf, sizeof(sbuf), &p);
	if (n == 0) {
		return false;
	}
	tl.tx_seq++;
	return exchange(sbuf, n);
}

/*
 * Acknowledgement owed to the hub. Recorded while a frame is parsed, because the frame buffer is still in use, and
 * sent by exchange() once the read is done. A later one replaces an earlier one: each acknowledges the latest packet.
 */
static struct {
	bool want;
	uint16_t flags;
	uint8_t rel;
} owed;

static void
send_ack(uint16_t flags, uint8_t rel)
{
	owed.want = true;
	owed.flags = flags;
	owed.rel = rel;
}

static bool
pay_ack(void)
{
	struct shub_pkt p = { .seq = tl.tx_seq, .flags = (uint16_t)(SHUB_F_ACK | owed.flags) };
	uint8_t b[32];
	size_t n;

	if (!owed.want) {
		return true;
	}
	owed.want = false;
	p.detail[0] = tl.rx_seq;
	p.detail[2] = owed.rel;
	p.detail[3] = owed.rel;
	tl.unacked = 0;
	n = shub_tl_build(b, sizeof(b), &p);
	if (n == 0) {
		return false;
	}
	tl.tx_seq++;
	return ssi_tx(b, n);
}

static void deliver_rpcs(const uint8_t *p, size_t n);

static void
handle_internal(const struct shub_pkt *p)
{
	tl.internal++;
	if (p->size >= 8 && p->payload[0] == SHUB_TLI_SEQ_RESPONSE) {
		tl.tx_seq = (uint8_t)(p->payload[2] + 1);
		tl.tx_rel = (uint8_t)(p->payload[4] + 1);
		tl.rx_seq = p->payload[5];
		tl.rx_rel = (uint8_t)(p->payload[6] - 1);
		tl.rx_rel_any = true;
		tl.synced = true;
		say("shub: sync answered: %02x %02x %02x %02x %02x %02x %02x %02x (next seq %u, next reliable %u)\n",
		    p->payload[0], p->payload[1], p->payload[2], p->payload[3], p->payload[4], p->payload[5], p->payload[6],
		    p->payload[7], tl.tx_seq, tl.tx_rel);
	} else if (tl.internal <= 8) {
		say("shub: an internal packet, type %u, %u bytes\n", p->size ? p->payload[0] : 0xff, p->size);
	}
}

static void
handle_packet(const uint8_t *raw, size_t len)
{
	struct shub_pkt p;
	int r = shub_tl_parse(raw, len, &p);

	if (r != SHUB_TL_OK) {
		if (tl.bad++ < 8) {
			say("shub: a packet refused (%s, %zu bytes)\n", r == SHUB_TL_CRC ? "CRC" : r == SHUB_TL_LENGTH ? "length" :
			    "short", len);
		}
		return;
	}
	tl.packets++;
	if (p.flags & SHUB_F_RELIABLE_ACK) {
		tl.rel_acked = p.detail[2];
		tl.rel_ack_seen = true;
	}
	if (p.flags & SHUB_F_RELIABLE_NACK) {
		tl.rel_nacked = true;
	}
	if (p.flags & SHUB_F_INTERNAL) {
		handle_internal(&p);
		return;
	}
	tl.rx_seq = p.seq;
	if (p.flags & SHUB_F_RELIABLE) {
		uint8_t rel = p.detail[1];

		if (tl.rx_rel_any && rel == tl.rx_rel) {
			tl.dup++;
			send_ack(SHUB_F_RELIABLE_ACK, rel);
			return;
		}
		if (tl.rx_rel_any && rel != (uint8_t)(tl.rx_rel + 1)) {
			tl.out_of_order++;
			send_ack(SHUB_F_RELIABLE_NACK, tl.rx_rel);
			return;
		}
		tl.rx_rel = rel;
		tl.rx_rel_any = true;
		send_ack(SHUB_F_RELIABLE_ACK, rel);
	} else if (p.size > 0 && ++tl.unacked >= ACK_EVERY) {
		send_ack(0, 0);
	}
	if (p.size > 0) {
		deliver_rpcs(p.payload, p.size);
	}
}

static bool
synced(void)
{
	return tl.synced;
}

/*
 * ROM entry: 36 bytes of 0x80 (autobaud), 100 ms, then the transport layer's sync: an INTERNAL "sequence request"
 * every 100 ms, six times, the whole thing up to five times. The version is a reliable RPC 0x00, answered by RPC 0x03
 * [u32 ASIC][u32 ROM][u32 patch level] (the Tab Active3's notes on lhd, section 6.3).
 */
static bool
autobaud_and_sync(const char *who)
{
	uint8_t burst[AUTOBAUD_BYTES];

	memset(burst, 0x80, sizeof(burst));
	tl.synced = false;
	for (int a = 0; a < AUTOBAUD_TRIES; a++) {
		if (!exchange(burst, sizeof(burst))) {
			say("shub: %s: the autobaud burst not sent (MCU_RESP %s)\n", who, hello_fails ? "never came" : "came");
		}
		pump(AUTOBAUD_MS, NULL);
		for (int s = 1; s <= SYNC_TRIES; s++) {
			uint8_t req[2] = { SHUB_TLI_SEQ_REQUEST, (uint8_t)s };

			(void)send_packet(SHUB_F_INTERNAL | SHUB_F_IGNORE_SEQID, req, 2, false);
			pump(SYNC_EVERY_MS, synced);
			if (tl.synced) {
				return true;
			}
		}
		say("shub: %s: no answer to the sync (try %d of %d; %llu bytes read, %u packets, %u refused, %llu garbage; "
		    "status %02x, HOST_REQ %u, MCU_RESP %u)\n", who, a + 1, AUTOBAUD_TRIES, bytes_in, tl.packets, tl.bad,
		    (unsigned long long)tlrx.garbage, last_status, host_req(), mcu_resp());
	}
	return false;
}

/* Send a reliable packet, resending until it is acknowledged or the tries run out. */
static bool
send_reliable(const uint8_t *payload, uint16_t size)
{
	uint8_t rel = tl.tx_rel;

	for (int t = 0; t < RELIABLE_TRIES; t++) {
		uint64_t deadline = deadline_ms(RELIABLE_MS);

		tl.rel_ack_seen = false;
		tl.rel_nacked = false;
		tl.tx_rel = rel;
		if (!send_packet(0, payload, size, true)) {
			continue;
		}
		while (mach_absolute_time() < deadline) {
			if (tl.rel_ack_seen && tl.rel_acked == rel) {
				tl.tx_rel = (uint8_t)(rel + 1);
				return true;
			}
			if (tl.rel_nacked) {
				break;
			}
			if (host_req()) {
				(void)exchange(NULL, 0);
			} else {
				delay(200);
			}
		}
	}
	tl.tx_rel = (uint8_t)(rel + 1);
	return false;
}

static struct shub_ssp_rx ssprx;
static void ssp_stream(void);
static void gnss_post(uint8_t kind, uint8_t flags, uint16_t id, const uint8_t *d, uint16_t len);
#define GNSS_REC_RPC            'R'     /* an RPC from the hub that is not SSP: [id][data] */
#define GNSS_REC_SSP            'S'     /* the answer to a raw SSP request: id = the command, flags 1 = answered */
#define GNSS_REC_SENT           'A'     /* a raw RPC sent: id = the RPC, flags 1 = acknowledged (or sent, if plain) */
static struct gnss_probe gprobe;        /* shub_gnss_probe=1 (gnss_probe_run()) */

static void
text_rpc(const char *what, const uint8_t *d, uint16_t n)
{
	char text[160];
	size_t k = 0;

	for (uint16_t i = 0; i < n && k + 1 < sizeof(text); i++) {
		text[k++] = d[i] >= 0x20 && d[i] < 0x7f ? (char)d[i] : '.';
	}
	text[k] = 0;
	say("shub: hub %s: %s\n", what, text);
}

static void
deliver_rpcs(const uint8_t *p, size_t n)
{
	size_t at = 0;
	uint16_t id, len;
	const uint8_t *d;
	int r;

	while ((r = shub_rpc_next(p, n, &at, &id, &d, &len)) == 1) {
		tl.rpcs++;
		if (id != SHUB_RPC_SENSOR_RSP) {
			gnss_post(GNSS_REC_RPC, 0, id, d, len);  /* everything but SSP, for /dev/hakios-gnss's readers */
			if (gprobe.result == GNSS_PROBE_WAITING) {
				(void)gnss_probe_rpc(&gprobe, id, d, len);
			}
		}
		switch (id) {
		case SHUB_RPC_VERSION:
			if (len >= 12) {
				hubver.asic = shub_le32(d);
				hubver.rom = shub_le32(d + 4);
				hubver.patch = shub_le32(d + 8);
				hubver.seen = true;
			}
			break;
		case SHUB_RPC_SENSOR_RSP:
			if (len >= 2 && shub_le16(d) <= len - 2) {
				shub_ssp_rx_add(&ssprx, d + 2, shub_le16(d));
				ssp_stream();
			}
			break;
		case SHUB_RPC_LOG:
		case SHUB_RPC_LOG2:
			if (len >= 2) {
				text_rpc("log", d + 2, (uint16_t)(len - 2));
			}
			break;
		case SHUB_RPC_EXCEPTION:
		case SHUB_RPC_EXCEPTION_TEXT:
			text_rpc("EXCEPTION", d, len);
			break;
		default:
			if (tl.unknown_rpcs++ < 16) {
				say("shub: RPC %x, %u bytes: %02x %02x %02x %02x\n", id, len, len > 0 ? d[0] : 0, len > 1 ? d[1] : 0,
				    len > 2 ? d[2] : 0, len > 3 ? d[3] : 0);
			}
			break;
		}
	}
	if (r < 0 && tl.bad++ < 8) {
		say("shub: a packet's RPCs cut short (%zu bytes)\n", n);
	}
}

static bool
version_seen(void)
{
	return hubver.seen;
}

static bool
ask_version(const char *who)
{
	static const uint8_t req[2] = { SHUB_RPC_VERSION_REQ, 0 };

	hubver.seen = false;
	for (int t = 0; t < VERSION_TRIES; t++) {
		if (!send_reliable(req, sizeof(req))) {
			say("shub: %s: the version request not acknowledged (try %d)\n", who, t + 1);
		}
		pump(VERSION_MS, version_seen);
		if (hubver.seen) {
			say("shub: %s: ASIC %08x, ROM %08x, patch level %08x\n", who, hubver.asic, hubver.rom, hubver.patch);
			return true;
		}
	}
	say("shub: %s: no version\n", who);
	return false;
}

/*
 * Each write record goes as RPC 0x05 [u32 address][u16 n][data] in a reliable packet, acknowledged (RELIABLE_ACK)
 * before the next. Then RPC 0x2E [u32 PatchAddress] as a plain packet, 40 ms, autobaud and sync again, and the version
 * request again: it now returns the application's.
 */
/*
 * shub_peek=1: a memory reader added to the hub's firmware as it is sent, for the GNSS bring-up (docs/gnss.md), which
 * needs the chip's ROM: the firmware's RPC interfaces for the GNSS engine are decoded by ROM code. SSP command 0xEC
 * (SH_MSG2SSP_GLASS_TYPE, which nothing here sends) is pointed at 22 bytes of our own Thumb code, put over that
 * command's own log text (printed only by the handler it no longer reaches):
 *     push {r4, lr}; mov r3, r1; ldr.w r1, [r0, #5]; ldrh.w r2, [r0, #1]; mov r0, r3; bl memcpy; movs r0, #1; pop {r4, pc}
 * so an SSP READ of 0xEC with data = an address and length = n answers with the hub's n bytes there. The handler
 * table's entry is { u32 0xEC, u32 handler } at 0x0082681c (the hub's SSP dispatcher at 0x008263f2 calls
 * handler(msg, buffer, ...); msg is [cmd][u16 length][u16 options][u32 data]); memcpy is the firmware's veneer at
 * 0x008062dc. Applied only if the bytes it replaces are exactly the expected ones (this build of bcm_sensorhub_a1).
 */
struct hub_fix {
	uint32_t addr;
	uint16_t n;
	const uint8_t *was, *now;
};
static const char peek_code_was[] = "[SSP] %s (%d) SH_MSG2S";        /* 22 bytes and its NUL, not compared */
static const uint8_t peek_code_now[22] = {
	0x10, 0xb5, 0x0b, 0x46, 0xd0, 0xf8, 0x05, 0x10, 0xb0, 0xf8, 0x01, 0x20, 0x18, 0x46, 0xdf, 0xf7, 0x7b, 0xfe,
	0x01, 0x20, 0x10, 0xbd
};
static const uint8_t peek_entry_was[4] = { 0xa1, 0x5e, 0x82, 0x00 };   /* 0x00825ea1, the AP-write handler */
static const uint8_t peek_entry_now[4] = { 0xd5, 0x65, 0x82, 0x00 };   /* 0x008265d4 | 1 (Thumb) */
static const struct hub_fix peek_fixes[] = {
	{ 0x008265d4, sizeof(peek_code_now), (const uint8_t *)peek_code_was, peek_code_now },
	{ 0x00826820, sizeof(peek_entry_now), peek_entry_was, peek_entry_now },
};
static uint32_t peek;                   /* shub_peek= */

/*
 * For one patch record [addr, addr + n) of `data`: count the bytes of the fixes it holds that match `was`, and if `out`
 * (a copy of the record) is given, put `now` there.
 */
static uint32_t
hub_fixes(uint32_t addr, const uint8_t *data, uint16_t n, uint8_t *out)
{
	uint32_t matched = 0;

	for (unsigned f = 0; f < sizeof(peek_fixes) / sizeof(peek_fixes[0]); f++) {
		const struct hub_fix *x = &peek_fixes[f];

		for (uint16_t i = 0; i < x->n; i++) {
			uint32_t a = x->addr + i;

			if (a < addr || a >= addr + n) {
				continue;
			}
			if (data[a - addr] == x->was[i]) {
				matched++;
			}
			if (out != NULL) {
				out[a - addr] = x->now[i];
			}
		}
	}
	return matched;
}

static bool
load_patch(void)
{
	const uint8_t *data, *patch = NULL;
	uint64_t size = 0;
	struct shub_patch_info info;
	size_t at = 0;
	uint32_t addr, sent = 0;
	uint16_t n;
	uint8_t pay[SHUB_TL_MAX];
	uint64_t t0 = now_ns();

	for (int tries = 0; tries < 20 && patch == NULL; tries++) {
		patch = hakios_image_file("fw", PATCH_FILE, &size, NULL);
		if (patch == NULL) {
			sleep_ms(500);
		}
	}
	if (patch == NULL) {
		say("shub: 4: no fw/%s came with the kernel (devices/starlte/firmware/sensorhub/; the small image's fw/, "
		    "or the device tree's /scion-firmware on the ios-27 tree)\n", PATCH_FILE);
		return false;
	}
	if (!shub_patch_check(patch, (size_t)size, &info)) {
		say("shub: 4: fw/%s (%llu bytes) is not a patch of writes only\n", PATCH_FILE, size);
		return false;
	}
	say("shub: 4: fw/%s: %u writes, %u bytes, %08x-%08x; sending\n", PATCH_FILE, info.records, info.bytes, info.lo,
	    info.hi);
	if (peek) {
		uint32_t matched = 0, want = 0;

		for (unsigned f = 0; f < sizeof(peek_fixes) / sizeof(peek_fixes[0]); f++) {
			want += peek_fixes[f].n;
		}
		while (shub_patch_next(patch, (size_t)size, &at, &addr, &data, &n) == 1) {
			matched += hub_fixes(addr, data, n, NULL);
		}
		at = 0;
		if (matched != want) {
			peek = 0;
		}
		say("shub: 4: shub_peek: the memory reader (SSP 0xEC) %s (%u of %u bytes as expected)\n",
		    peek ? "added" : "NOT added: another build of the firmware", matched, want);
	}
	state = "loading";
	while (shub_patch_next(patch, (size_t)size, &at, &addr, &data, &n) == 1) {
		uint8_t body[4 + 2 + SHUB_PATCH_MAX_RECORD];
		size_t k;

		shub_put32(body, addr);
		body[4] = (uint8_t)n;
		body[5] = (uint8_t)(n >> 8);
		memcpy(body + 6, data, n);
		if (peek) {
			(void)hub_fixes(addr, data, n, body + 6);
		}
		k = shub_rpc_put(pay, SHUB_RPC_WRITE_MEM, body, (uint16_t)(6 + n));
		if (!send_reliable(pay, (uint16_t)k)) {
			say("shub: 4: write %u of %u (%08x, %u bytes) not acknowledged; stopping\n", sent + 1, info.records, addr,
			    n);
			return false;
		}
		sent++;
		if (sent % 100 == 0) {
			say("shub: 4: %u of %u written\n", sent, info.records);
		}
	}
	say("shub: 4: all %u written in %llu ms; starting it at %08x\n", sent, (now_ns() - t0) / NSEC_PER_MSEC, PATCH_ENTRY);
	{
		uint8_t entry[4];

		shub_put32(entry, PATCH_ENTRY);
		at = shub_rpc_put(pay, SHUB_RPC_START_APP, entry, 4);
		(void)send_packet(0, pay, (uint16_t)at, false);
	}
	sleep_ms(START_MS);
	memset(&tl, 0, sizeof(tl));
	memset(&tlrx, 0, sizeof(tlrx));
	if (!autobaud_and_sync("4 (the application)")) {
		return false;
	}
	return ask_version("4 (the application)");
}

/*
 * SSP: 9-byte instructions go in RPC 0x20 [u16 n][bytes]; the hub's answers and data frames come in RPC 0x21
 * (ssp_bbd.c, ssp_i2c.c, ssp_data.c). Reliable packets from the hub are acknowledged at once, plain ones every
 * ACK_EVERY packets.
 */
static struct {
	uint32_t init_done, frames, frame_errors, unexpected;
	bool answered;
	uint16_t answer_opts;
	uint8_t answer[2048];           /* large for /dev/hakios-gnss's raw reads (shub_peek) */
	uint16_t answer_len;
	uint64_t found;                 /* SENSOR_SCANNING's bitmap */
	uint32_t fw_rev;
	uint8_t accel_range;
	uint64_t enabled;
} ssp;

static LCK_GRP_DECLARE(shub_lck_grp, "hakios_ssp");
static LCK_MTX_DECLARE(shub_lock, &shub_lck_grp);       /* last[], the queue: hub thread and readers */

static struct {
	uint8_t data[24];
	uint8_t size;
	uint64_t count, hub_time, at_ns;
} last[SSP_SENSORS];

static void post_sample(const struct shub_sample *s);

/*
 * shub_say: the accelerometer's (0) and the gyroscope's (1) samples since the last line, and since the start. Under
 * shub_lock. `turn` is the gyroscope's sum of counts x ms by the hub's clock: a rotation's angle in the hub's units.
 */
static struct tally {
	int64_t sum[3];
	uint32_t n;
	uint64_t last_hub, longest_ns;  /* the longest step between two samples since the last line */
	int64_t turn[3];
	uint64_t all, late;             /* since the start: samples, and steps longer than two and a half periods */
} tally[2];
static uint32_t say_s;

static void
tally_sample(const struct shub_sample *s)
{
	struct tally *t = &tally[s->sensor == SSP_GYRO];
	const uint8_t *d = s->data;
	int32_t v[3];
	uint64_t step = t->last_hub != 0 && s->time > t->last_hub ? s->time - t->last_hub : 0;

	if (s->sensor == SSP_GYRO) {
		v[0] = (int32_t)shub_le32(d);
		v[1] = (int32_t)shub_le32(d + 4);
		v[2] = (int32_t)shub_le32(d + 8);
	} else {
		v[0] = (int16_t)shub_le16(d);
		v[1] = (int16_t)shub_le16(d + 2);
		v[2] = (int16_t)shub_le16(d + 4);
	}
	for (int i = 0; i < 3; i++) {
		t->sum[i] += v[i];
		if (s->sensor == SSP_GYRO && step != 0 && step < NSEC_PER_SEC) {
			t->turn[i] += (int64_t)v[i] * (int64_t)(step / 1000) / 1000;
		}
	}
	t->n++;
	t->all++;
	if (step > t->longest_ns) {
		t->longest_ns = step;
	}
	if (step > (uint64_t)period_ms * NSEC_PER_MSEC * 5 / 2) {
		t->late++;
	}
	t->last_hub = s->time;
}

/* One line for shub_say, from the hub's thread. */
static void
tally_say(uint32_t seconds)
{
	struct tally a, g;
	int32_t range = ssp.accel_range ? ssp.accel_range : 8;
	int64_t ac[3] = { 0, 0, 0 }, mm[3], gc[3] = { 0, 0, 0 };
	int big = 0;

	lck_mtx_lock(&shub_lock);
	a = tally[0];
	g = tally[1];
	for (int k = 0; k < 2; k++) {
		memset(tally[k].sum, 0, sizeof(tally[k].sum));
		tally[k].n = 0;
		tally[k].longest_ns = 0;
	}
	lck_mtx_unlock(&shub_lock);
	for (int i = 0; i < 3; i++) {
		ac[i] = a.n ? a.sum[i] / (int64_t)a.n : 0;
		gc[i] = g.n ? g.sum[i] / (int64_t)g.n : 0;
		mm[i] = ac[i] * 9807 * range / 32768;         /* 32768 counts are `range` g; 1 g = 9807 mm/s2 */
		if ((ac[i] < 0 ? -ac[i] : ac[i]) > (ac[big] < 0 ? -ac[big] : ac[big])) {
			big = i;
		}
	}
	say("shub: accelerometer: %u samples in %u s, longest step %llu ms, %llu late of %llu: mean x %lld y %lld z %lld "
	    "counts = %lld %lld %lld mm/s2 (gravity 9807), most on %c%c\n", a.n, seconds, a.longest_ns / NSEC_PER_MSEC, a.late,
	    a.all, ac[0], ac[1], ac[2], mm[0], mm[1], mm[2], ac[big] < 0 ? '-' : '+', "xyz"[big]);
	/* the gyroscope: a count is a thousandth of the chip's 35 mdps step at its 1000 dps range (the hub's own log lines
	 * give both: "Sensor_Gyro" in steps and rad/s, "SSP Gyro Send" in counts), so 28571 counts are a degree a second */
	say("shub: gyroscope: %u samples, longest step %llu ms, %llu late of %llu: mean x %lld y %lld z %lld counts = %lld "
	    "%lld %lld mdps; turned since the start x %lld y %lld z %lld mdeg\n", g.n, g.longest_ns / NSEC_PER_MSEC, g.late,
	    g.all, gc[0], gc[1], gc[2], gc[0] * 35 / 1000, gc[1] * 35 / 1000, gc[2] * 35 / 1000, g.turn[0] * 35 / 1000000,
	    g.turn[1] * 35 / 1000000, g.turn[2] * 35 / 1000000);
}

static void
on_sample(void *ctx, const struct shub_sample *s)
{
	(void)ctx;
	lck_mtx_lock(&shub_lock);
	if (s->sensor == SSP_ACCEL || s->sensor == SSP_GYRO) {
		tally_sample(s);
	}
	memcpy(last[s->sensor].data, s->data, s->size);
	last[s->sensor].size = s->size;
	last[s->sensor].count++;
	last[s->sensor].hub_time = s->time;
	last[s->sensor].at_ns = now_ns();
	lck_mtx_unlock(&shub_lock);
	post_sample(s);
}

static void
on_text(void *ctx, const uint8_t *p, size_t n)
{
	(void)ctx;
	text_rpc("says", p, (uint16_t)(n > 150 ? 150 : n));
}

static void
ssp_stream(void)
{
	uint16_t opts;
	const uint8_t *d;
	size_t n, used;
	int k;

	while ((k = shub_ssp_rx_peek(&ssprx, &opts, &d, &n, &used)) != SSP_RX_NONE) {
		if (k == SSP_RX_DATA) {
			struct shub_frame_counts c = { 0 };
			int r = shub_ssp_frame(d, n, &c, NULL, on_sample, on_text);

			ssp.frames++;
			ssp.init_done += c.init_done;
			if (r != SSP_FRAME_OK && ssp.frame_errors++ < 8) {
				size_t at = c.stopped_at;

				char hex[3 * 64 + 1];
				size_t k = 0;

				for (size_t i = 0; i < n && i < 64; i++) {
					k += (size_t)snprintf(hex + k, sizeof(hex) - k, "%02x ", d[i]);
				}
				hex[k] = 0;
				say("shub: a data frame of %zu bytes stopped at byte %zu (%s): %s\n", n, at,
				    r == SSP_FRAME_SHORT ? "cut short" : "a record or sensor it does not know", hex);
			}
		} else {
			ssp.answered = true;
			ssp.answer_opts = opts;
			ssp.answer_len = (uint16_t)(n < sizeof(ssp.answer) ? n : sizeof(ssp.answer));
			memcpy(ssp.answer, d, ssp.answer_len);
			ssprx.want_read = 0;
		}
		shub_ssp_rx_consume(&ssprx, used);
	}
}

static bool
ssp_answered(void)
{
	return ssp.answered;
}

static bool
ssp_send(const uint8_t *p, uint16_t n)
{
	uint8_t pay[16 + 2 + 64];
	uint8_t body[2 + 64];
	size_t k;

	if (n > 64) {
		return false;
	}
	if (req_len) {
		body[0] = (uint8_t)n;
		body[1] = (uint8_t)(n >> 8);
		memcpy(body + 2, p, n);
		k = shub_rpc_put(pay, (uint16_t)req_rpc, body, (uint16_t)(n + 2));
	} else {
		k = shub_rpc_put(pay, (uint16_t)req_rpc, p, n);
	}
	return send_packet(0, pay, (uint16_t)k, false);
}

/*
 * One SSP transaction, after ssp_spi_sync() in ssp_i2c.c. Send the 9-byte header. READ: wait for the answer and copy
 * len bytes into buf. WRITE: wait for the hub's answer, then send len bytes from buf. With len 0 only the header
 * is sent.
 */
static bool
ssp_cmd(uint8_t cmd, uint16_t type, uint32_t arg, uint8_t *buf, uint16_t len)
{
	uint8_t h[9];

	shub_ssp_header(h, cmd, len, type, arg);
	ssp.answered = false;
	ssprx.want_read = type == SSP_AP2HUB_READ ? len : 0;
	if (!ssp_send(h, sizeof(h))) {
		return false;
	}
	if (len == 0) {
		return true;
	}
	pump(SSP_MS, ssp_answered);
	if (!ssp.answered || ssp.answer_opts != type) {
		say("shub: SSP %02x: %s (options %x)\n", cmd, ssp.answered ? "another answer" : "no answer",
		    ssp.answered ? ssp.answer_opts : 0);
		ssprx.want_read = 0;
		return false;
	}
	if (type == SSP_AP2HUB_READ) {
		memcpy(buf, ssp.answer, len < ssp.answer_len ? len : ssp.answer_len);
		return true;
	}
	return ssp_send(buf, len);
}

static bool
init_seen(void)
{
	return ssp.init_done > 0;
}

/* Send the AP's time to the hub: header and 8 bytes in one packet, no go-ahead awaited (as bbd_send_timestamp()). */
static void
send_time(void)
{
	uint8_t m[9 + 8];
	uint64_t ns = now_ns();

	shub_ssp_header(m, SSP_CURRENT_TIMESTAMP, 8, SSP_AP2HUB_WRITE, 0);
	for (int i = 0; i < 8; i++) {
		m[9 + i] = (uint8_t)(ns >> (8 * i));
	}
	(void)ssp_send(m, sizeof(m));
}

static bool
ssp_init(void)
{
	uint8_t b[8] = { 0 };

	pump(INIT_DONE_MS, init_seen);
	say("shub: 5: %s\n", ssp.init_done ? "the hub's sensors are set up (record 0x0A)" :
	    "no \"sensor init done\" in 1 s (Samsung's driver goes on too)");
	if (!ssp_cmd(SSP_WHOAMI, SSP_AP2HUB_READ, 0, b, 1) || b[0] != SSP_WHOAMI_ANSWER) {
		say("shub: 5: WHOAMI: %02x (not 0x55): stopping\n", b[0]);
		return false;
	}
	say("shub: 5: WHOAMI 0x55\n");
	b[0] = (uint8_t)acc_position;
	b[1] = (uint8_t)acc_position;
	b[2] = MAG_POSITION;
	if (!ssp_cmd(SSP_SENSOR_FORMATION, SSP_AP2HUB_WRITE, 0, b, 3)) {
		say("shub: 5: the formation not taken\n");
	} else {
		say("shub: 5: the formation: accelerometer and gyroscope at %u, magnetometer at %u (%s)\n", acc_position,
		    MAG_POSITION, HAKIOS_DEVICE);
	}
	memset(b, 0, sizeof(b));
	if (ssp_cmd(SSP_SENSOR_SCANNING, SSP_AP2HUB_READ, 0, b, 8)) {
		ssp.found = (uint64_t)shub_le32(b) | (uint64_t)shub_le32(b + 4) << 32;
	}
	if (ssp_cmd(SSP_FIRMWARE_REV, SSP_AP2HUB_READ, 0, b, 4)) {
		ssp.fw_rev = shub_le32(b);
	}
	if (ssp_cmd(SSP_GET_ACCEL_RANGE, SSP_AP2HUB_READ, 0, b, 1)) {
		ssp.accel_range = b[0];
	}
	say("shub: 5: the sensors found: %016llx; firmware revision %u; accelerometer range %u\n", ssp.found, ssp.fw_rev,
	    ssp.accel_range);
	send_time();
	return ssp.found != 0;
}

static bool
sensor_on(uint8_t id, uint32_t ms)
{
	uint8_t b[10];

	shub_put32(b + 1, ms);
	b[0] = id;
	shub_put32(b + 5, 0);           /* no batching: every sample as it comes */
	b[9] = 0;
	if (!ssp_cmd(SSP_SENSOR_ADD, SSP_AP2HUB_WRITE, 0, b, sizeof(b))) {
		return false;
	}
	ssp.enabled |= 1ull << id;
	return true;
}

/*
 * The factory calibration, as Samsung's sync_sensor_state() (ssp_debug.c) sends it once the hub is up and before any
 * sensor is added: the gyroscope's (SSP 0xCD, 12 bytes: s32 x, y, z), then the accelerometer's (SSP 0xCE, 6 bytes: s16
 * x, y, z; the hub takes them off its samples). Only what shub_acc_cal= / shub_gyro_cal= give. If the hub does not take
 * the accelerometer's, convert() takes them off the samples to user space instead.
 */
static void
send_calibration(void)
{
	uint8_t b[12];

	if (gyro_cal_given) {
		if (!(ssp.found & (1ull << SSP_GYRO))) {
			say("shub: 6: no gyroscope found: its calibration not sent\n");
		} else {
			for (int i = 0; i < 3; i++) {
				shub_put32(b + 4 * i, (uint32_t)gyro_cal[i]);
			}
			say("shub: 6: gyroscope calibration %d %d %d: %s\n", gyro_cal[0], gyro_cal[1], gyro_cal[2],
			    ssp_cmd(SSP_SET_GYRO_CAL, SSP_AP2HUB_WRITE, 0, b, 12) ? "taken" : "NOT taken (not applied)");
		}
	}
	if (acc_cal_given) {
		bool taken;

		for (int i = 0; i < 3; i++) {
			b[2 * i] = (uint8_t)acc_cal[i];
			b[2 * i + 1] = (uint8_t)((uint32_t)acc_cal[i] >> 8);
		}
		taken = (ssp.found & (1ull << SSP_ACCEL)) && ssp_cmd(SSP_SET_ACCEL_CAL, SSP_AP2HUB_WRITE, 0, b, 6);
		acc_cal_subtract = !taken;
		say("shub: 6: accelerometer calibration %d %d %d: %s\n", acc_cal[0], acc_cal[1], acc_cal[2],
		    taken ? "taken by the hub" : "NOT taken: subtracted from the samples to user space instead");
	}
}

/* "X,Y,Z" (a boot-arg's text, empty if absent) into v[3]; false if absent or not three numbers */
static bool
parse_triple(const char *name, const char *text, int32_t v[3])
{
	const char *p = text;

	if (text[0] == 0) {
		return false;
	}
	for (int i = 0; i < 3; i++) {
		int sign = 1;
		int32_t n = 0;
		bool digits = false;

		if (*p == '-') {
			sign = -1;
			p++;
		} else if (*p == '+') {
			p++;
		}
		while (*p >= '0' && *p <= '9' && n < 100000000) {
			n = n * 10 + (*p++ - '0');
			digits = true;
		}
		if (!digits || (i < 2 && *p++ != ',') || (i == 2 && *p != 0)) {
			say("shub: %s=%s: not X,Y,Z: ignored\n", name, text);
			return false;
		}
		v[i] = sign * n;
	}
	return true;
}

#define QUEUE 256
static struct hakios_sensor_sample queue[QUEUE];
static uint32_t q_head, q_tail, q_lost;
static bool q_waiting;
static int q_readers;

/*
 * Set by the console's "sensors fake X Y Z S": for S seconds the accelerometer samples handed to user space read X, Y,
 * Z (counts, Android's axes and sign; 4096 is 1 g at the 8 g range) instead of the hub's, to try iOS's rotation on a
 * phone nobody is holding. The console's "sensors" still shows the hub's own samples.
 */
static volatile int32_t fake_v[3];
static volatile uint64_t fake_until_ns;

/* Convert a sample to the units of sys/hakios.sensors.h. False for sensors that are not passed to user space. */
static bool
convert(const struct shub_sample *s, struct hakios_sensor_sample *o)
{
	const uint8_t *d = s->data;

	memset(o, 0, sizeof(*o));
	o->time = mach_absolute_time();
	o->hub_ns = s->time;
	switch (s->sensor) {
	case SSP_ACCEL:
		/* Samsung's HAL: 4096 LSB per g at the 8 g range. scale is the range read in ssp_init(), 8 if not read. */
		o->type = HAKIOS_SENSOR_ACCEL;
		o->v[0] = (int16_t)shub_le16(d);
		o->v[1] = (int16_t)shub_le16(d + 2);
		o->v[2] = (int16_t)shub_le16(d + 4);
		o->scale = ssp.accel_range ? ssp.accel_range : 8;
		if (acc_cal_subtract) {
			o->v[0] -= acc_cal[0];
			o->v[1] -= acc_cal[1];
			o->v[2] -= acc_cal[2];
		}
		if (now_ns() < fake_until_ns) {
			o->v[0] = fake_v[0];
			o->v[1] = fake_v[1];
			o->v[2] = fake_v[2];
		}
		return true;
	case SSP_GYRO:
		o->type = HAKIOS_SENSOR_GYRO;
		o->v[0] = (int32_t)shub_le32(d);
		o->v[1] = (int32_t)shub_le32(d + 4);
		o->v[2] = (int32_t)shub_le32(d + 8);
		return true;
	case SSP_MAG:
		o->type = HAKIOS_SENSOR_MAG;
		o->v[0] = (int16_t)shub_le16(d);
		o->v[1] = (int16_t)shub_le16(d + 2);
		o->v[2] = (int16_t)shub_le16(d + 4);
		o->v[3] = d[6];
		return true;
	case SSP_PRESSURE:
		o->type = HAKIOS_SENSOR_PRESSURE;
		o->v[0] = (int32_t)shub_le32(d);
		o->v[1] = (int16_t)shub_le16(d + 4);
		return true;
	case SSP_LIGHT:
		o->type = HAKIOS_SENSOR_LIGHT;
		o->v[0] = (int32_t)shub_le32(d);      /* lux */
		o->v[1] = (int32_t)shub_le32(d + 4);  /* colour temperature */
		return true;
	case SSP_PROXIMITY:
		o->type = HAKIOS_SENSOR_PROXIMITY;
		o->v[0] = d[0];                         /* 1: something near */
		o->v[1] = shub_le16(d + 1);
		return true;
	default:
		return false;
	}
}

/*
 * A consumer inside the kernel: `tap` is called on the hub's thread with every sample that is also queued for
 * /dev/hakios-sensors, readers or not. One consumer; the ios-27 tree's HID services take the accelerometer and the
 * gyroscope this way (the fork's iokit/Kernel/arm/hid/SweetHIDSensors.cpp, boot-arg shub_hid=N). It must not block.
 */
void hakios_ssp_tap(void (*tap)(const struct hakios_sensor_sample *));
static void (*volatile sample_tap)(const struct hakios_sensor_sample *);

void
hakios_ssp_tap(void (*tap)(const struct hakios_sensor_sample *))
{
	sample_tap = tap;
}

static void
post_sample(const struct shub_sample *s)
{
	struct hakios_sensor_sample o;
	void (*tap)(const struct hakios_sensor_sample *) = sample_tap;

	if (!convert(s, &o)) {
		return;
	}
	if (tap != NULL) {
		tap(&o);
	}
	lck_mtx_lock(&shub_lock);
	if (q_readers > 0) {
		if (q_head - q_tail >= QUEUE) {
			q_tail++;
			q_lost++;
		}
		queue[q_head++ % QUEUE] = o;
		if (q_waiting) {
			q_waiting = false;
			wakeup(&q_head);
		}
	}
	lck_mtx_unlock(&shub_lock);
}

/*
 * The rate each sensor is read at, as user space asks for it (write() below): what iOS's clients of the sensor want,
 * so that the hub does not stream the accelerometer, the gyroscope and the magnetometer at 50 Hz to a backboardd
 * that throws the samples away (backboardd used 12% of a core with the screen off doing that).
 * RATE_BOOT is the boot's rate (shub_ms, or 200 ms for light, proximity and pressure); 0 is off. run() carries the
 * changes out between its reads (apply_rates()); the last close puts every sensor back to the boot's rate, so a
 * reader that dies leaves nothing switched off.
 */
#ifndef HAKIOS_SENSOR_RATE_OFF
struct hakios_sensor_rate {             /* one write() record; the same in userland/src/hakios.sensors.h */
	uint32_t type;                  /* HAKIOS_SENSOR_* */
	uint32_t period_ms;             /* HAKIOS_SENSOR_RATE_OFF, HAKIOS_SENSOR_RATE_BOOT, or 5-1000 */
};
#define HAKIOS_SENSOR_RATE_OFF  0
#define HAKIOS_SENSOR_RATE_BOOT 0xffffffffu
#endif
#define RATE_MS_LEAST           5
#define RATE_MS_MOST            1000

static uint32_t rate_ms[SSP_SENSORS];           /* 0 = off, HAKIOS_SENSOR_RATE_BOOT = the boot's; under shub_lock */
static volatile uint64_t rate_pending;          /* the sensors whose rate_ms run() has still to carry out */
static bool rates_made;

/* Samsung's number of the sensor behind a HAKIOS_SENSOR_* type; -1 if none */
static int
ssp_id_of(uint32_t type)
{
	switch (type) {
	case HAKIOS_SENSOR_ACCEL: return SSP_ACCEL;
	case HAKIOS_SENSOR_GYRO: return SSP_GYRO;
	case HAKIOS_SENSOR_MAG: return SSP_MAG;
	case HAKIOS_SENSOR_PRESSURE: return SSP_PRESSURE;
	case HAKIOS_SENSOR_LIGHT: return SSP_LIGHT;
	case HAKIOS_SENSOR_PROXIMITY: return SSP_PROXIMITY;
	default: return -1;
	}
}

/* every sensor back to the boot's rate (called with shub_lock held) */
static void
rates_to_boot_locked(void)
{
	for (uint32_t id = 0; id < SSP_SENSORS; id++) {
		if (rates_made && rate_ms[id] != HAKIOS_SENSOR_RATE_BOOT) {
			rate_pending |= 1ull << id;
		}
		rate_ms[id] = HAKIOS_SENSOR_RATE_BOOT;
	}
	rates_made = true;
}

/*
 * One struct hakios_sensor_rate record of a write() (sensors_write() below): the period a sensor is to be read at from
 * now on. A record of an unknown type or of a period outside 5-1000 ms (other than off and the boot's) fails the write
 * with EINVAL; the records before it stand.
 */
static int
sensors_rate(const struct hakios_sensor_rate *r)
{
	int id = ssp_id_of(r->type);

	if (id < 0 || (r->period_ms != HAKIOS_SENSOR_RATE_OFF && r->period_ms != HAKIOS_SENSOR_RATE_BOOT &&
	    (r->period_ms < RATE_MS_LEAST || r->period_ms > RATE_MS_MOST))) {
		return EINVAL;
	}
	lck_mtx_lock(&shub_lock);
	if (!rates_made) {
		rates_to_boot_locked();
	}
	if (rate_ms[id] != r->period_ms) {
		rate_ms[id] = r->period_ms;
		rate_pending |= 1ull << id;
	}
	lck_mtx_unlock(&shub_lock);
	return 0;
}

static int
sensors_open(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	lck_mtx_lock(&shub_lock);
	q_readers++;
	q_tail = q_head;
	lck_mtx_unlock(&shub_lock);
	return 0;
}

static int
sensors_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	lck_mtx_lock(&shub_lock);
	if (q_readers > 0) {
		q_readers--;
	}
	if (q_readers == 0 && rates_made) {
		rates_to_boot_locked();
	}
	lck_mtx_unlock(&shub_lock);
	return 0;
}

static int
sensors_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int error = 0;

	lck_mtx_lock(&shub_lock);
	while (q_head == q_tail) {
		q_waiting = true;
		error = msleep(&q_head, &shub_lock, PZERO | PCATCH, HAKIOS_SENSORS_NAME, NULL);
		if (error != 0) {
			lck_mtx_unlock(&shub_lock);
			return error;
		}
	}
	while (q_head != q_tail && uio_resid(uio) >= (user_ssize_t)sizeof(struct hakios_sensor_sample)) {
		struct hakios_sensor_sample o = queue[q_tail++ % QUEUE];

		lck_mtx_unlock(&shub_lock);
		error = uiomove((caddr_t)&o, sizeof(o), uio);
		lck_mtx_lock(&shub_lock);
		if (error != 0) {
			break;
		}
	}
	lck_mtx_unlock(&shub_lock);
	return error;
}

/*
 * write() takes two things, told apart by their first bytes:
 *  - struct hakios_sensor_rate records (userland/src/inject.c on iOS 16.5): a whole number of them, the first one's
 *    type a HAKIOS_SENSOR_* (1-6) as a little-endian word, so its second to fourth bytes are zero. Each is carried out
 *    by sensors_rate();
 *  - a line of text (tools/ios27/sensors/orientation.c on iOS 27), which goes to the kernel's log with the writer's
 *    name: what the reader in user space has to say (it found the device, which orientation it worked out) is then
 *    on the USB console beside the hub's own lines, on systems whose user space has no other way there. At most 200
 *    characters a write. Text has no zero byte, so no line is taken for a record.
 */
static int
sensors_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	char text[201], name[32] = "?";
	size_t n = (size_t)uio_resid(uio);
	int error;

	if (n >= sizeof(struct hakios_sensor_rate) && n % sizeof(struct hakios_sensor_rate) == 0) {
		struct hakios_sensor_rate r;

		error = uiomove((caddr_t)&r, sizeof(r), uio);
		if (error != 0) {
			return error;
		}
		if (ssp_id_of(r.type) >= 0) {
			for (;;) {
				error = sensors_rate(&r);
				if (error != 0 || uio_resid(uio) < (user_ssize_t)sizeof(r)) {
					return error;
				}
				error = uiomove((caddr_t)&r, sizeof(r), uio);
				if (error != 0) {
					return error;
				}
			}
		}
		/* not a record: the first bytes are a line of text's */
		memcpy(text, &r, sizeof(r));
		n -= sizeof(r);
		if (n > sizeof(text) - 1 - sizeof(r)) {
			n = sizeof(text) - 1 - sizeof(r);
		}
		error = uiomove(text + sizeof(r), (int)n, uio);
		n += sizeof(r);
	} else {
		if (n > sizeof(text) - 1) {
			n = sizeof(text) - 1;
		}
		error = uiomove(text, (int)n, uio);
	}
	if (error != 0) {
		return error;
	}
	uio_setresid(uio, 0);           /* the rest of a longer write is dropped, not an error */
	while (n > 0 && (text[n - 1] == '\n' || text[n - 1] == '\r')) {
		n--;
	}
	text[n] = 0;
	for (size_t i = 0; i < n; i++) {
		if (text[i] < 0x20 || text[i] > 0x7e) {
			text[i] = '.';
		}
	}
	proc_selfname(name, (int)sizeof(name));
	say("sensors: %s[%d] says: %s\n", name, proc_selfpid(), text);
	return 0;
}

/*
 * hakios_dev_strict=1 (drivers/core/hakios.platform.c): /dev/hakios-sensors is opened only by root and by
 * backboardd (the screen's rotation: o.dylib)
 */
static const char *const sensors_open_programs[] = { "/usr/libexec/backboardd", NULL };

static int
sensors_open_strict(dev_t dev, int flags, int type, proc_t p)
{
	if (hakios_dev_open_check("/dev/hakios-sensors", sensors_open_programs) != 0) {
		return EPERM;
	}
	return sensors_open(dev, flags, type, p);
}

static const struct cdevsw sensors_cdevsw = {
	.d_open = sensors_open_strict,
	.d_close = sensors_close,
	.d_read = sensors_read,
	.d_write = sensors_write,
	.d_ioctl = eno_ioctl,
	.d_stop = eno_stop,
	.d_reset = eno_reset,
	.d_select = eno_select,
	.d_mmap = eno_mmap,
	.d_strategy = eno_strat,
	.d_type = 0,
};

static void
make_device(void)
{
	int major = cdevsw_add(-1, &sensors_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666,
	    HAKIOS_SENSORS_NAME) == NULL) {
		say("shub: /dev/%s could not be made\n", HAKIOS_SENSORS_NAME);
		return;
	}
	say("shub: /dev/%s made\n", HAKIOS_SENSORS_NAME);
}

/*
 * ---- shub_selfread=N: the device read from inside the kernel, as a program would read it ----
 *
 * /dev/hakios-sensors opened by its path and read through VFS (vnode_open, vn_rdwr into kernel memory, vnode_close):
 * the same open(), read() and close() of this file as a process's. For a kernel whose user space has no reader yet,
 * and to see that the queue hands every sample over at the hub's rate.
 */
static int selfread_ask;        /* seconds asked for (the boot-arg's, then the sysctl's) */
SYSCTL_DECL(_kern_hakios);
SYSCTL_INT(_kern_hakios, OID_AUTO, sensors_selfread, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &selfread_ask, 0,
    "set to N in a run with shub_selfread=: /dev/hakios-sensors read for N seconds from inside the kernel (hakios.ssp.c)");

static void
selfread_run(uint32_t seconds)
{
	static const char *const names[] = { "", "accelerometer", "gyroscope", "magnetometer", "barometer", "light",
		                             "proximity" };
	struct { uint64_t n, last_hub, longest_ns, last_mach, backwards; struct hakios_sensor_sample last; } per[7];
	struct hakios_sensor_sample buf[16];
	vfs_context_t ctx = vfs_context_kernel();
	uint64_t start = now_ns(), end = start + (uint64_t)seconds * NSEC_PER_SEC, total = 0, reads = 0, ms, most = 0;
	uint32_t lost0;
	vnode_t vp = NULLVP;
	int error;

	memset(per, 0, sizeof(per));
	error = vnode_open(HAKIOS_SENSORS_DEVICE, FREAD, 0, 0, &vp, ctx);
	if (error != 0) {
		say("shub: selfread: %s cannot be opened (%d)\n", HAKIOS_SENSORS_DEVICE, error);
		return;
	}
	lost0 = q_lost;
	say("shub: selfread: %s opened from inside the kernel; reading for %u s, %zu bytes a sample\n", HAKIOS_SENSORS_DEVICE,
	    seconds, sizeof(buf[0]));
	while (now_ns() < end) {
		int resid = (int)sizeof(buf), got;

		error = vn_rdwr(UIO_READ, vp, (caddr_t)buf, (int)sizeof(buf), 0, UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid,
		    vfs_context_proc(ctx));
		if (error != 0) {
			say("shub: selfread: read failed (%d) after %llu samples\n", error, total);
			break;
		}
		got = (int)(sizeof(buf) - (size_t)resid) / (int)sizeof(buf[0]);
		reads++;
		if ((uint64_t)got > most) {
			most = (uint64_t)got;
		}
		for (int i = 0; i < got; i++) {
			const struct hakios_sensor_sample *o = &buf[i];
			uint32_t t = o->type < 7 ? o->type : 0;

			if (per[t].n != 0 && o->hub_ns > per[t].last_hub && o->hub_ns - per[t].last_hub > per[t].longest_ns) {
				per[t].longest_ns = o->hub_ns - per[t].last_hub;
			}
			per[t].backwards += per[t].n != 0 && (o->hub_ns <= per[t].last_hub || o->time < per[t].last_mach);
			per[t].last_hub = o->hub_ns;
			per[t].last_mach = o->time;
			per[t].last = *o;
			per[t].n++;
			total++;
		}
	}
	ms = (now_ns() - start) / NSEC_PER_MSEC;
	(void)vnode_close(vp, FREAD, ctx);
	say("shub: selfread: %llu SAMPLES READ THROUGH %s in %llu ms, %llu reads (at most %llu samples in one), %u lost in the "
	    "queue, %llu of a type the header does not name\n", total, HAKIOS_SENSORS_DEVICE, ms, reads, most, q_lost - lost0,
	    per[0].n);
	for (uint32_t t = 1; t < 7; t++) {
		uint64_t tenths = ms ? per[t].n * 10000 / ms : 0;

		if (per[t].n == 0) {
			continue;
		}
		say("shub: selfread: %-13s %llu samples, %llu.%llu a second, the longest step between two %llu ms by the hub's "
		    "clock, %llu out of order; the last: %d %d %d %d (scale %d)\n", names[t], per[t].n, tenths / 10, tenths % 10,
		    per[t].longest_ns / NSEC_PER_MSEC, per[t].backwards, per[t].last.v[0], per[t].last.v[1], per[t].last.v[2],
		    per[t].last.v[3], per[t].last.scale);
	}
}

static void
selfread_thread(void *arg, __unused wait_result_t result)
{
	sleep_ms(30000);                /* the root and /dev are there by then */
	__atomic_store_n(&selfread_ask, (int)(uintptr_t)arg, __ATOMIC_RELEASE);
	for (;;) {
		int n = __atomic_exchange_n(&selfread_ask, 0, __ATOMIC_ACQ_REL);

		if (n > 0) {
			selfread_run(n > 3600 ? 3600 : (uint32_t)n);
		}
		sleep_ms(500);
	}
}

/*
 * /dev/hakios-gnss: the hub's link for user space, for the GNSS bring-up (docs/gnss.md; the reader and prober is
 * userland/src/gnsstool.c). Root only. Made at shub=6; requests are carried out by the hub thread between its reads.
 *
 * write(): one request per call, little-endian:
 *   'R' [u16 id][data]       an RPC to the hub in a reliable packet (data up to 1000 bytes); answered by an 'A' record
 *   'P' [u16 id][data]       the same in a plain packet
 *   'S' [u8 cmd][u16 options][u32 arg][u16 len][data]   one SSP transaction (ssp_cmd): options 0 READs len bytes
 *                            (up to 2000) and answers with an 'S' record of them; 1 WRITEs data (up to 64 bytes)
 *   A write while a request is outstanding fails with EBUSY.
 * read(): a stream of records [u8 kind][u8 flags][u16 id][u16 len][len bytes]: 'R' every RPC from the hub except SSP's
 * (0x21) as it arrives, 'A' and 'S' the outcome of requests. Records that do not fit the 64 KB ring are dropped.
 */
#define GNSS_DEV_NAME           "hakios-gnss"
#define GNSS_RING               (64 * 1024)
#define GNSS_REQ_MAX            (1 + 2 + 1000)
static uint8_t gnss_ring[GNSS_RING];
static uint32_t gnss_head, gnss_tail, gnss_lost;
static int gnss_readers;
static bool gnss_waiting;
static uint8_t gnss_req[GNSS_REQ_MAX];
static uint16_t gnss_req_len;
static volatile bool gnss_req_pending;  /* written, for the hub thread */
static volatile bool gnss_req_busy;     /* from a write's start to the hub thread's end of it */
static volatile bool gnss_live;         /* the hub thread is in run(), where requests are taken */

static void
gnss_post(uint8_t kind, uint8_t flags, uint16_t id, const uint8_t *d, uint16_t len)
{
	uint8_t h[6] = { kind, flags, (uint8_t)id, (uint8_t)(id >> 8), (uint8_t)len, (uint8_t)(len >> 8) };

	lck_mtx_lock(&shub_lock);
	if (gnss_readers > 0) {
		if (GNSS_RING - (gnss_head - gnss_tail) < sizeof(h) + len) {
			gnss_lost++;
		} else {
			for (unsigned i = 0; i < sizeof(h); i++) {
				gnss_ring[gnss_head++ % GNSS_RING] = h[i];
			}
			for (uint16_t i = 0; i < len; i++) {
				gnss_ring[gnss_head++ % GNSS_RING] = d[i];
			}
			if (gnss_waiting) {
				gnss_waiting = false;
				wakeup(&gnss_head);
			}
		}
	}
	lck_mtx_unlock(&shub_lock);
}

static bool
gnss_pending(void)
{
	return gnss_req_pending;
}

/* On the hub thread: carry out the request user space wrote */
static void
gnss_do(void)
{
	static uint8_t pay[SHUB_TL_MAX];
	const uint8_t *r = gnss_req;
	uint16_t n = gnss_req_len;

	if (n >= 3 && (r[0] == 'R' || r[0] == 'P')) {
		uint16_t id = (uint16_t)(r[1] | r[2] << 8);
		size_t k = shub_rpc_put(pay, id, r + 3, (uint16_t)(n - 3));
		bool ok = r[0] == 'R' ? send_reliable(pay, (uint16_t)k) : send_packet(0, pay, (uint16_t)k, false);

		gnss_post(GNSS_REC_SENT, ok, id, NULL, 0);
	} else if (n >= 10 && r[0] == 'S') {
		uint8_t cmd = r[1];
		uint16_t opts = (uint16_t)(r[2] | r[3] << 8), len = (uint16_t)(r[8] | r[9] << 8);
		uint32_t arg = shub_le32(r + 4);
		static uint8_t buf[2048];
		bool ok;

		if (SSP_TYPE(opts) == SSP_AP2HUB_READ) {
			len = len > 2000 ? 2000 : len;
			memset(buf, 0, len);
			ok = ssp_cmd(cmd, opts, arg, buf, len);
			gnss_post(GNSS_REC_SSP, ok, cmd, buf, ok ? len : 0);
		} else {
			len = len > 64 ? 64 : len;
			len = len > n - 10 ? (uint16_t)(n - 10) : len;
			memcpy(buf, r + 10, len);
			ok = ssp_cmd(cmd, opts, arg, buf, len);
			gnss_post(GNSS_REC_SSP, ok, cmd, NULL, 0);
		}
	} else {
		gnss_post(GNSS_REC_SENT, 0, 0xffff, NULL, 0);
	}
	gnss_req_pending = false;
	gnss_req_busy = false;
}

static int
gnss_open(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	lck_mtx_lock(&shub_lock);
	gnss_readers++;
	lck_mtx_unlock(&shub_lock);
	return 0;
}

static int
gnss_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	lck_mtx_lock(&shub_lock);
	if (gnss_readers > 0 && --gnss_readers == 0) {
		gnss_tail = gnss_head;
	}
	lck_mtx_unlock(&shub_lock);
	return 0;
}

static int
gnss_read(__unused dev_t dev, struct uio *uio, int ioflag)
{
	uint8_t chunk[512];
	int error = 0;

	lck_mtx_lock(&shub_lock);
	while (gnss_head == gnss_tail) {
		if (ioflag & IO_NDELAY) {
			lck_mtx_unlock(&shub_lock);
			return EWOULDBLOCK;
		}
		gnss_waiting = true;
		error = msleep(&gnss_head, &shub_lock, PZERO | PCATCH, GNSS_DEV_NAME, NULL);
		if (error != 0) {
			lck_mtx_unlock(&shub_lock);
			return error;
		}
	}
	while (gnss_head != gnss_tail && uio_resid(uio) > 0) {
		uint32_t k = 0;

		while (k < sizeof(chunk) && gnss_head != gnss_tail && (user_ssize_t)k < uio_resid(uio)) {
			chunk[k++] = gnss_ring[gnss_tail++ % GNSS_RING];
		}
		lck_mtx_unlock(&shub_lock);
		error = uiomove((caddr_t)chunk, (int)k, uio);
		lck_mtx_lock(&shub_lock);
		if (error != 0) {
			break;
		}
	}
	lck_mtx_unlock(&shub_lock);
	return error;
}

static int
gnss_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	user_ssize_t n = uio_resid(uio);
	int error;

	if (n < 1 || n > GNSS_REQ_MAX) {
		return EINVAL;
	}
	lck_mtx_lock(&shub_lock);
	if (gnss_req_busy || !gnss_live) {
		lck_mtx_unlock(&shub_lock);
		return EBUSY;
	}
	gnss_req_busy = true;
	lck_mtx_unlock(&shub_lock);
	error = uiomove((caddr_t)gnss_req, (int)n, uio);
	if (error == 0) {
		gnss_req_len = (uint16_t)n;
		gnss_req_pending = true;
	} else {
		gnss_req_busy = false;
	}
	return error;
}

static const struct cdevsw gnss_cdevsw = {
	.d_open = gnss_open,
	.d_close = gnss_close,
	.d_read = gnss_read,
	.d_write = gnss_write,
	.d_ioctl = eno_ioctl,
	.d_stop = eno_stop,
	.d_reset = eno_reset,
	.d_select = eno_select,
	.d_mmap = eno_mmap,
	.d_strategy = eno_strat,
	.d_type = 0,
};

/*
 * shub_gnss_probe=1: is the chip's GNSS engine there, and in which state (hakios.gnss_meif.h has the bytes and the
 * rules). On the hub thread. It changes nothing in the engine and leaves the navigation stream off, as it found it.
 */
static uint32_t gnss_probe_want;        /* the boot-arg */
static int gnss_probe_ask;              /* the sysctl: set to run it again */
static int gnss_probe_result;           /* gnss_probe_word() of the last run */
SYSCTL_INT(_kern_hakios, OID_AUTO, gnss_probe, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &gnss_probe_ask, 0,
    "set to 1 in a run with shub_gnss_probe=1: ask the GNSS engine for its state again (hakios.ssp.c)");
SYSCTL_INT(_kern_hakios, OID_AUTO, gnss_probe_result, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &gnss_probe_result, 0,
    "the last GNSS probe: result (hakios.gnss_meif.h GNSS_PROBE_*), the state left << 8, the state entered << 16");

static bool
gnss_probe_done(void)
{
	return gprobe.result != GNSS_PROBE_WAITING;
}

static void
gnss_probe_run(void)
{
	uint8_t pay[32], q[24], on = 1, off = 0;
	size_t n;
	bool busy;

	lck_mtx_lock(&shub_lock);
	busy = gnss_readers > 0 || gnss_req_busy;
	lck_mtx_unlock(&shub_lock);
	gprobe = (struct gnss_probe){ .result = GNSS_PROBE_BUSY, .old_state = GNSS_STATE_NONE, .new_state = GNSS_STATE_NONE };
	if (!busy) {
		n = shub_rpc_put(pay, GNSS_RPC_NAV_START, &on, 1);
		if (!send_reliable(pay, (uint16_t)n)) {
			gprobe.result = GNSS_PROBE_START_LOST;
		} else {
			size_t qn = gnss_probe_query(q, sizeof(q));

			gnss_probe_begin(&gprobe);
			n = shub_rpc_put(pay, GNSS_RPC_NAV_TX, q, (uint16_t)qn);
			if (qn == 0 || !send_reliable(pay, (uint16_t)n)) {      /* never an RPC 0x1E without its bytes */
				gprobe.result = GNSS_PROBE_QUERY_LOST;
			} else {
				pump(2000, gnss_probe_done);
				gnss_probe_end(&gprobe);
			}
			n = shub_rpc_put(pay, GNSS_RPC_NAV_START, &off, 1);
			if (!send_reliable(pay, (uint16_t)n)) {
				say("shub: GNSS probe: the navigation stream's off (RPC 0x1C 0) was not acknowledged\n");
			}
		}
	}
	gnss_probe_result = (int)gnss_probe_word(&gprobe);
	say("shub: GNSS probe: %s (result %u), state %u -> %u, %u bytes, %u good and %u bad messages, %u refused, %u asserts\n",
	    gnss_probe_text(gprobe.result), gprobe.result, gprobe.old_state, gprobe.new_state, gprobe.bytes, gprobe.good,
	    gprobe.bad, gprobe.refused, gprobe.asserts);
}

static void
make_gnss_device(void)
{
	int major = cdevsw_add(-1, &gnss_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0600, GNSS_DEV_NAME) == NULL) {
		say("shub: /dev/%s could not be made\n", GNSS_DEV_NAME);
		return;
	}
	say("shub: /dev/%s made\n", GNSS_DEV_NAME);
}

static volatile uint64_t console_want_on, console_want_off;
static volatile bool console_cmd_pending;
/*
 * What Samsung's driver tells the hub after its own setup that ours had not (initialize_mcu(), ssp_late_resume() and
 * the sensor HAL's notices, Apollo drivers/sensorhub/brcm): the board's thermistor thresholds, the magnetometer's PDC
 * matrix of the board, and that the AP is awake. Values from Samsung's star2lte device trees.
 */
static const uint8_t mag_matrix_g965f[27] = { 0xc6, 0x52, 0x7a, 0xd0, 0x93, 0x80, 0xff, 0x29, 0xd1, 0x37, 0xe9, 0x30, 0x68,
	                                      0x1e, 0xff, 0xaa, 0xff, 0xbd, 0x02, 0xfc, 0xbd, 0xfc, 0x7c, 0xb1, 0x0a, 0x97,
	                                      0x94 };
static const uint8_t mag_matrix_g965n[27] = { 0x97, 0x57, 0xf2, 0xd6, 0xd5, 0x7c, 0x00, 0xf7, 0xd4, 0x37, 0xc2, 0x4b, 0x34,
	                                      0xe2, 0xff, 0x83, 0x00, 0xf1, 0x1d, 0x3e, 0xbf, 0x01, 0x61, 0x6f, 0x09, 0x2f,
	                                      0xdc };

static void
send_board_setup(void)
{
	uint8_t b[27];

	if (strcmp(HAKIOS_DEVICE, "star2lte") == 0) {
		/* ssp-thermi-up[18] 0x03eb and ssp-thermi-sub[18] 0x03ec, the same in both S9+ trees; thermistor.c sends them as is */
		b[0] = 0xeb;
		b[1] = 0x03;
		b[2] = 0xec;
		b[3] = 0x03;
		say("shub: 6: the thermistor thresholds (up 0x03eb, sub 0x03ec): %s\n",
		    ssp_cmd(SSP_SET_THERMISTOR, SSP_AP2HUB_WRITE, 0, b, 4) ? "taken" : "NOT taken");
		if (mag_board == 1 || mag_board == 2) {
			/* only with a magnetometer found, as set_pdc_matrix() (uSensorState & 0x04) */
			memcpy(b, mag_board == 1 ? mag_matrix_g965f : mag_matrix_g965n, sizeof(b));
			say("shub: 6: the magnetometer's matrix of the %s: %s\n", mag_board == 1 ? "SM-G965F" : "SM-G965N",
			    !(ssp.found & 0x04) ? "no magnetometer found, not sent" :
			    ssp_cmd(SSP_SET_MAG_MATRIX, SSP_AP2HUB_WRITE, 0, b, sizeof(b)) ? "taken" : "NOT taken");
		}
	}
	if (ap_awake) {
		bool w = ssp_cmd(SSP_AP_STATUS_WAKEUP, SSP_AP2HUB_WRITE, 0, NULL, 0);
		bool r = ssp_cmd(SSP_AP_STATUS_RESUME, SSP_AP2HUB_WRITE, 0, NULL, 0);

		say("shub: 6: the AP is awake: WAKEUP %s, RESUME %s\n", w ? "taken" : "NOT taken", r ? "taken" : "NOT taken");
	}
}

/*
 * shub_lcd= (hakios.ssp_lcd.h has the rules; 0, or none: nothing): the hub told when the screen goes off and comes on.
 * hakios_ssp_screen() only stamps the time, from any thread; the hub thread sends on its next turn.
 */
static uint32_t lcd_mode, lcd_off_ms = SLCD_OFF_MS_DEFAULT, lcd_keep = SLCD_KEEP_DEFAULT;
static volatile uint64_t lcd_off_at_ns;         /* when the screen went off (0: it is on) */
static struct slcd lcd;                         /* the hub thread's */
static uint32_t lcd_n_sleep, lcd_n_wake, lcd_n_refused;

void hakios_ssp_screen(bool on);        /* (declared for callers in the iOS 27 fork's sys/hakios.sensors.h) */

void
hakios_ssp_screen(bool on)
{
	uint64_t ns = on ? 0 : now_ns();

	__atomic_store_n(&lcd_off_at_ns, on || ns != 0 ? ns : 1, __ATOMIC_RELEASE);
}

static uint32_t boot_ms(uint8_t id);

/* shub_lcd=2, the hub thread: the enabled sensors outside shub_off_keep= slower while the hub is told SLEEP, their own
 * period again (what user space asked for, or the boot's) once it is told WAKEUP */
static void
lcd_rates(bool off)
{
	for (uint8_t id = 0; id < 32 && id < SSP_SENSORS; id++) {
		uint32_t own, slow;
		uint8_t b[10] = { id };

		if (!(want_sensors & (1u << id)) || !(ssp.enabled & (1ull << id))) {
			continue;
		}
		lck_mtx_lock(&shub_lock);
		own = rates_made ? rate_ms[id] : HAKIOS_SENSOR_RATE_BOOT;
		lck_mtx_unlock(&shub_lock);
		own = own == HAKIOS_SENSOR_RATE_BOOT ? boot_ms(id) : own;
		slow = slcd_off_period(lcd_mode, id, lcd_keep, own, lcd_off_ms);
		if (slow == own) {
			continue;
		}
		shub_put32(b + 1, off ? slow : own);
		say("shub: the screen %s: sensor %u every %u ms (%s %u): %s\n", off ? "off" : "on", id, off ? slow : own,
		    off ? "its own is" : "it was", off ? own : slow,
		    ssp_cmd(SSP_CHANGE_DELAY, SSP_AP2HUB_WRITE, 0, b, sizeof(b)) ? "taken" : "NOT taken");
	}
}

/* shub_lcd=, every turn of the hub thread */
static void
lcd_turn(void)
{
	uint64_t off_at = __atomic_load_n(&lcd_off_at_ns, __ATOMIC_ACQUIRE), now = now_ns();
	uint8_t msg = slcd_step(&lcd, lcd_mode, off_at != 0, off_at != 0 && now > off_at ? (now - off_at) / NSEC_PER_MSEC : 0,
	    now / NSEC_PER_MSEC);
	bool taken;

	if (msg == 0) {
		return;
	}
	taken = ssp_cmd(msg, SSP_AP2HUB_WRITE, 0, NULL, 0);
	slcd_result(&lcd, msg, taken, now / NSEC_PER_MSEC);
	if (!taken) {
		lcd_n_refused++;
	} else if (msg == SLCD_MSG_SLEEP) {
		lcd_n_sleep++;
	} else {
		lcd_n_wake++;
	}
	say("shub: the screen %s: %s %s (%u SLEEP, %u WAKEUP, %u not taken)\n", msg == SLCD_MSG_SLEEP ? "off" : "on",
	    msg == SLCD_MSG_SLEEP ? "SLEEP" : "WAKEUP", taken ? "taken" : "NOT taken", lcd_n_sleep, lcd_n_wake, lcd_n_refused);
	if (taken && lcd_mode >= 2) {
		lcd_rates(msg == SLCD_MSG_SLEEP);
	}
}

static char console_cmd[64];
static void console_do(void);

/* the rate a sensor is switched on at: shub_ms, but 200 ms for light, proximity and pressure */
static uint32_t
boot_ms(uint8_t id)
{
	return id == SSP_LIGHT || id == SSP_PROXIMITY || id == SSP_PRESSURE ? 200 : period_ms;
}

/*
 * Carry out the rates user space asked for (sensors_write()): off is the hub's SENSOR_REMOVE, a new period of a sensor
 * that is on its CHANGE_DELAY (as Samsung's driver does; REMOVE and ADD if the hub does not take it), on is ADD. Only
 * the sensors switched on at the start (shub_sensors and found) are touched.
 */
static void
apply_rates(void)
{
	uint64_t pending;
	uint32_t want[SSP_SENSORS];

	lck_mtx_lock(&shub_lock);
	pending = rate_pending;
	rate_pending = 0;
	memcpy(want, rate_ms, sizeof(want));
	lck_mtx_unlock(&shub_lock);
	for (uint8_t id = 0; pending != 0 && id < SSP_SENSORS; id++) {
		uint32_t ms;
		uint8_t b[10] = { id };

		if (!(pending & (1ull << id))) {
			continue;
		}
		pending &= ~(1ull << id);
		if (id >= 32 || !(want_sensors & (1u << id)) || !(ssp.found & (1ull << id))) {
			continue;
		}
		ms = want[id] == HAKIOS_SENSOR_RATE_BOOT ? boot_ms(id) : want[id];
		if (ms == 0) {
			if ((ssp.enabled & (1ull << id)) && ssp_cmd(SSP_SENSOR_REMOVE, SSP_AP2HUB_WRITE, 0, b, 5)) {
				ssp.enabled &= ~(1ull << id);
			}
			say("shub: sensor %u off (asked by user space)%s\n", id, (ssp.enabled & (1ull << id)) ? ": NOT taken" : "");
			continue;
		}
		if (ssp.enabled & (1ull << id)) {
			shub_put32(b + 1, ms);
			if (ssp_cmd(SSP_CHANGE_DELAY, SSP_AP2HUB_WRITE, 0, b, sizeof(b))) {
				say("shub: sensor %u every %u ms (asked by user space)\n", id, ms);
				continue;
			}
			if (ssp_cmd(SSP_SENSOR_REMOVE, SSP_AP2HUB_WRITE, 0, b, 5)) {
				ssp.enabled &= ~(1ull << id);
			}
		}
		say("shub: sensor %u every %u ms (asked by user space): %s\n", id, ms, sensor_on(id, ms) ? "on" : "NOT taken");
	}
}

static void
run(void)
{
	uint32_t frames_at_time = 0;
	uint64_t said_ns = now_ns(), probe_ns = now_ns() + 60 * NSEC_PER_SEC;

	send_calibration();
	send_board_setup();
	for (uint8_t id = 0; id < SSP_SENSORS; id++) {
		uint32_t ms = boot_ms(id);

		if (id >= 32 || !(want_sensors & (1u << id)) || !(ssp.found & (1ull << id))) {
			continue;
		}
		say("shub: 6: sensor %u on, every %u ms: %s\n", id, ms, sensor_on(id, ms) ? "taken" : "NOT taken");
	}
	state = "running";
	idle_us = 4000;
	gnss_live = true;
	for (;;) {
		uint64_t on = console_want_on, off = console_want_off;

		if (on | off) {
			console_want_on = 0;
			console_want_off = 0;
			for (uint8_t id = 0; id < SSP_SENSORS; id++) {
				uint8_t b[5] = { id, 0, 0, 0, 0 };

				if (on & (1ull << id)) {
					say("shub: sensor %u on: %s\n", id, sensor_on(id, period_ms) ? "taken" : "NOT taken");
				}
				if ((off & (1ull << id)) && ssp_cmd(SSP_SENSOR_REMOVE, SSP_AP2HUB_WRITE, 0, b, 5)) {
					ssp.enabled &= ~(1ull << id);
					say("shub: sensor %u off\n", id);
				}
			}
		}
		if (lcd_mode != 0) {
			lcd_turn();
		}
		if (rate_pending) {
			apply_rates();
		}
		if (console_cmd_pending) {
			console_do();
		}
		if (gnss_req_pending) {
			gnss_do();
		}
		if (gnss_probe_want != 0 && (gnss_probe_ask != 0 || (probe_ns != 0 && now_ns() >= probe_ns))) {
			probe_ns = 0;
			gnss_probe_ask = 0;
			gnss_probe_run();
		}
		pump(100, gnss_pending);
		if (say_s != 0 && now_ns() - said_ns >= (uint64_t)say_s * NSEC_PER_SEC) {
			tally_say((uint32_t)((now_ns() - said_ns) / NSEC_PER_SEC));
			said_ns = now_ns();
		}
		if (ssp.frames - frames_at_time >= 3000) {
			frames_at_time = ssp.frames;
			send_time();
		}
	}
}

/* Bring the hub from off up to `level`; also used again by the console's "retry". False if it stopped short. */
static bool
bring_up(void)
{
	if (!power_on()) {
		return false;
	}
	if (!hello()) {
		say("shub: 2: MCU_RESP did not answer MCU_REQ in 100 ms (HOST_REQ %u)\n", host_req());
	} else {
		say("shub: 2: MCU_RESP answered; HOST_REQ %u\n", host_req());
		mcu_req(false);
	}
	(void)exchange(NULL, 0);
	say("shub: 2: %llu bytes read from the chip, status %02x\n", bytes_in, last_status);
	if (level < SHUB_ROM) {
		return true;
	}
	state = "ROM";
	memset(&tl, 0, sizeof(tl));
	memset(&tlrx, 0, sizeof(tlrx));
	if (!autobaud_and_sync("3") || !ask_version("3")) {
		return false;
	}
	if (level < SHUB_FIRMWARE || !load_patch()) {
		return level < SHUB_FIRMWARE;
	}
	state = "application";
	if (level < SHUB_PROTOCOL || !ssp_init()) {
		return level < SHUB_PROTOCOL;
	}
	state = "SSP";
	if (level >= SHUB_SENSORS) {
		run();
	}
	return true;
}

static void
shub_thread(void *param, __unused wait_result_t wr)
{
	level = (uint32_t)(uintptr_t)param;
	say("shub: the S9's sensor hub, %u steps\n", level);
	pmu = ml_io_map(PMU_PA, 0x5000);
	cmu_top = ml_io_map(CMU_TOP_PA, 0x4000);
	cmu_chub = ml_io_map(CMU_CHUB_PA, 0x4000);
	gpio_chub = ml_io_map(GPIO_CHUB_PA, 0x1000);
	alive = ml_io_map(GPIO_ALIVE_PA, 0x1000);
	peric0 = ml_io_map(GPIO_PERIC0_PA, 0x1000);
	if (!pmu || !cmu_top || !cmu_chub || !gpio_chub || !alive || !peric0) {
		say("shub: a block could not be mapped\n");
		goto out;
	}
	if (!hakios_acpm_init(say)) {
		say("shub: no ACPM: the hub's supply cannot be read\n");
	}
	if (!look() && !chub_on_ok) {
		goto out;
	}
	if (level < SHUB_POWER) {
		goto done;
	}
	(void)bring_up();
done:
	if (keep == 0) {
		power_off("the steps are done (shub_keep=0)");
	}
out:
	say("shub: done: %llu bytes read, %llu sent, %u packets, %u refused, %u SPI errors, %u flow-control retries, %u "
	    "times MCU_RESP did not come; the console's \"sensors\" can look and try again\n", bytes_in, bytes_out,
	    tl.packets, tl.bad, spi_errors, fc_retries, hello_fails);
	if (!pmu || !alive) {
		thread_terminate(current_thread());
	}
	for (;;) {
		if (console_cmd_pending) {
			console_do();
		}
		sleep_ms(100);
	}
}

/*
 * Bring-up experiments from the console, run on the hub thread because ACPM and the SPI belong to it. The commands are
 * listed above hakios_ssp_console().
 */
static void
console_do(void)
{
	char a[sizeof(console_cmd)];
	uint8_t v = 0;

	strlcpy(a, console_cmd, sizeof(a));
	console_cmd_pending = false;    /* clear first: "retry" can end in run(), which also polls console_cmd_pending */

	if (strncmp(a, "pins", 4) == 0) {
		(void)look();
		say("sensors: MCU_RESP %u HOST_REQ %u now\n", mcu_resp(), host_req());
	} else if (strcmp(a, "ldos") == 0) {
		char line[200];
		size_t k = 0;

		/* S2MPS18 LDOn CTRL is 0x49 + n for n >= 3; LDO1 is 0x49, LDO2 0x4A (second one, 0x4B, not read). Read only. */
		for (unsigned n = 1; n <= 45; n++) {
			uint8_t reg = (uint8_t)(n == 1 ? 0x49 : n == 2 ? 0x4A : 0x49 + n);

			v = 0;
			(void)hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, reg, &v);
			k += (size_t)snprintf(line + k, sizeof(line) - k, " %u:%02x", n, v);
			if (n % 15 == 0) {
				say("sensors: LDO CTRL%s\n", line);
				k = 0;
			}
		}
	} else if (strncmp(a, "ldo ", 4) == 0) {
		/* "ldo 0|1" is LDO37; "ldo N 0|1" is one of the LDOs that Samsung's tree keeps always-on and no other consumer
		 * uses (30, 32, 37, 42). Linux turns them on at boot; this boot may not have. */
		unsigned n = 37;
		bool on;
		const char *p = a + 4;

		if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
			n = (unsigned)(p[0] - '0') * 10 + (unsigned)(p[1] - '0');
			p += 2;
			while (*p == ' ') {
				p++;
			}
		}
		on = *p == '1';
		if (n != 30 && n != 32 && n != 37 && n != 42) {
			say("sensors: LDO%u is not one this may switch (30, 32, 37, 42)\n", n);
		} else {
			(void)hakios_acpm_pmic_update(HAKIOS_ACPM_PMIC_PMIC, (uint8_t)(0x49 + n), on ? LDO_ON : 0, LDO_ON);
			(void)hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, (uint8_t)(0x49 + n), &v);
			say("sensors: LDO%u CTRL %02x; MCU_RESP %u HOST_REQ %u\n", n, v, mcu_resp(), host_req());
		}
	} else if (strncmp(a, "nstdby ", 7) == 0) {
		(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + BANK_GPG0, PIN_NSTDBY, a[7] == '1');
		say("sensors: NSTDBY %u; MCU_RESP %u HOST_REQ %u\n", pin_dat(peric0, BANK_GPG0, PIN_NSTDBY), mcu_resp(),
		    host_req());
	} else if (strncmp(a, "req ", 4) == 0) {
		(void)hakios_exynos_gpio_out(GPIO_CHUB_PA + BANK_GPH0, PIN_MCU_REQ, a[4] == '1');
		delay(2000);
		say("sensors: MCU_REQ %u; MCU_RESP %u HOST_REQ %u\n", pin_dat(gpio_chub, BANK_GPH0, PIN_MCU_REQ), mcu_resp(),
		    host_req());
	} else if (strcmp(a, "hello") == 0) {
		bool ok = hello();

		say("sensors: hello %s; MCU_RESP %u HOST_REQ %u\n", ok ? "answered" : "NOT answered", mcu_resp(), host_req());
		mcu_req(false);
	} else if (strncmp(a, "r ", 2) == 0 || strncmp(a, "w ", 2) == 0) {
		/* "r BLOCK OFF", "w BLOCK OFF VALUE": BLOCK is gpio (CHUB's GPIO), alive or peric0 (their GPIO blocks), all
		 * writable, or cmu (CMU_CHUB) or pmu, read only */
		char block[12] = "";
		const char *p = a + 2;
		size_t k = 0;
		uint32_t off = 0, val = 0;
		vm_offset_t regs = 0;
		uint64_t regs_pa = 0;
		bool writable = false;

		while (*p != ' ' && *p != 0 && k + 1 < sizeof(block)) {
			block[k++] = *p++;
		}
		block[k] = 0;
		while (*p == ' ') {
			p++;
		}
		off = (uint32_t)strtoul(p, (char **)&p, 16);
		while (*p == ' ') {
			p++;
		}
		val = (uint32_t)strtoul(p, NULL, 16);
		if (strcmp(block, "gpio") == 0) {
			regs = gpio_chub, regs_pa = GPIO_CHUB_PA, writable = true;
		} else if (strcmp(block, "alive") == 0) {
			regs = alive, regs_pa = GPIO_ALIVE_PA, writable = true;
		} else if (strcmp(block, "peric0") == 0) {
			regs = peric0, regs_pa = GPIO_PERIC0_PA, writable = true;
		} else if (strcmp(block, "cmu") == 0) {
			regs = cmu_chub;
		} else if (strcmp(block, "pmu") == 0) {
			regs = pmu;
		}
		if (regs == 0 || off >= 0x1000 || (off & 3)) {
			say("sensors: r/w gpio|alive|peric0|cmu|pmu OFF(hex, under 0x1000) [VALUE]\n");
		} else {
			/* a whole register of a GPIO bank as asked, but under the bank's lock (hakios.exynos_gpio.h) */
			if (a[0] == 'w' && writable &&
			    !hakios_exynos_gpio_field(regs_pa + (off & ~0x1fu), off & 0x1fu, ~0u, val)) {
				say("sensors: +%03x is not a register of a pin bank: not written\n", off);
			}
			say("sensors: %s +%03x = %08x%s; MCU_RESP %u HOST_REQ %u\n", block, off, rd(regs, off),
			    a[0] == 'w' && !writable ? " (read only)" : "", mcu_resp(), host_req());
		}
	} else if (strncmp(a, "tap ", 4) == 0 || strncmp(a, "swipe ", 6) == 0) {
		/*
		 * "tap X Y", "swipe X1 Y1 X2 Y2": inject a finger into the touch queue (hakios_touch_post), positions in
		 * thousandths of the screen's width and height. For opening an app to look at its rotation with nobody at
		 * the phone.
		 */
		long v[4] = { 0, 0, 0, 0 };
		const char *p = a + (a[0] == 't' ? 4 : 6);
		int steps = a[0] == 't' ? 1 : 12;

		for (int i = 0; i < 4 && *p != 0; i++) {
			v[i] = strtol(p, (char **)&p, 10);
			while (*p == ' ') {
				p++;
			}
		}
		if (a[0] == 't') {
			v[2] = v[0];
			v[3] = v[1];
		}
		for (int i = 0; i < 4; i++) {
			v[i] = v[i] < 0 ? 0 : v[i] > 1000 ? 65535 : v[i] * 65535 / 1000;
		}
		hakios_touch_post(HAKIOS_TOUCH_DOWN, 0, (uint32_t)v[0], (uint32_t)v[1]);
		for (int i = 1; i <= steps; i++) {
			sleep_ms(16);
			hakios_touch_post(HAKIOS_TOUCH_MOVE, 0, (uint32_t)(v[0] + (v[2] - v[0]) * i / steps),
			    (uint32_t)(v[1] + (v[3] - v[1]) * i / steps));
		}
		sleep_ms(a[0] == 't' ? 60 : 16);
		hakios_touch_post(HAKIOS_TOUCH_UP, 0, (uint32_t)v[2], (uint32_t)v[3]);
		say("sensors: %s done\n", a[0] == 't' ? "tap" : "swipe");
	} else if (strncmp(a, "nohello ", 8) == 0) {
		no_hello = a[8] == '1';
		say("sensors: MCU_RESP %s\n", no_hello ? "not waited for" : "waited for");
	} else if (strcmp(a, "raw") == 0) {
		/* read one frame with MCU_REQ raised, whatever MCU_RESP says, to see what the chip clocks out */
		mcu_req(true);
		delay(2000);
		memset(txf, 0, 8);
		txf[0] = SHUB_SSI_RX;
		(void)xfer(8);
		mcu_req(false);
		say("sensors: raw read: %02x %02x %02x %02x %02x %02x %02x %02x (MCU_RESP %u)\n", rxf[0], rxf[1], rxf[2], rxf[3],
		    rxf[4], rxf[5], rxf[6], rxf[7], mcu_resp());
	} else if (strcmp(a, "retry") == 0) {
		if (level < SHUB_POWER) {
			level = SHUB_SENSORS;
		}
		say("sensors: steps 2 to %u again\n", level);
		(void)bring_up();
	}
}

void
hakios_ssp_init(void)
{
	uint32_t n = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("shub", &n, sizeof(n)) || n == 0) {
		return;
	}
	if (pe_arm_get_soc_base_phys() != EXYNOS_SOC_BASE_PA) {
		return;                 /* Exynos 9810 only */
	}
	if (n > SHUB_SENSORS) {
		n = SHUB_SENSORS;
	}
	PE_parse_boot_argn("shub_keep", &keep, sizeof(keep));
	cold_start = strcmp(HAKIOS_DEVICE, "star2lte") == 0;
	PE_parse_boot_argn("shub_cold", &cold_start, sizeof(cold_start));
	ap_awake = strcmp(HAKIOS_DEVICE, "star2lte") == 0;
	PE_parse_boot_argn("shub_ap_awake", &ap_awake, sizeof(ap_awake));
	PE_parse_boot_argn("shub_mag", &mag_board, sizeof(mag_board));
	PE_parse_boot_argn("shub_lcd", &lcd_mode, sizeof(lcd_mode));
	PE_parse_boot_argn("shub_off_ms", &lcd_off_ms, sizeof(lcd_off_ms));
	PE_parse_boot_argn("shub_off_keep", &lcd_keep, sizeof(lcd_keep));
	PE_parse_boot_argn("shub_log", &log_frames, sizeof(log_frames));
	PE_parse_boot_argn("shub_div", &div_ratio, sizeof(div_ratio));
	PE_parse_boot_argn("shub_chub_on", &chub_on_ok, sizeof(chub_on_ok));
	PE_parse_boot_argn("shub_sensors", &want_sensors, sizeof(want_sensors));
	PE_parse_boot_argn("shub_ms", &period_ms, sizeof(period_ms));
	PE_parse_boot_argn("shub_req_rpc", &req_rpc, sizeof(req_rpc));
	PE_parse_boot_argn("shub_req_len", &req_len, sizeof(req_len));
	PE_parse_boot_argn("shub_peek", &peek, sizeof(peek));
	PE_parse_boot_argn("shub_gnss_probe", &gnss_probe_want, sizeof(gnss_probe_want));
	acc_position = strcmp(HAKIOS_DEVICE, "star2lte") == 0 ? ACC_POSITION_S9PLUS : ACC_POSITION_S9;
	PE_parse_boot_argn("shub_acc_pos", &acc_position, sizeof(acc_position));
	{
		char text[48] = "";

		if (PE_parse_boot_arg_str("shub_acc_cal", text, sizeof(text))) {
			acc_cal_given = parse_triple("shub_acc_cal", text, acc_cal);
		}
		text[0] = 0;
		if (PE_parse_boot_arg_str("shub_gyro_cal", text, sizeof(text))) {
			gyro_cal_given = parse_triple("shub_gyro_cal", text, gyro_cal);
		}
	}
	if (acc_position > 7) {
		acc_position = strcmp(HAKIOS_DEVICE, "star2lte") == 0 ? ACC_POSITION_S9PLUS : ACC_POSITION_S9;
	}
	{
		uint32_t h = 0;

		if (PE_parse_boot_argn("shub_hello", &h, sizeof(h))) {
			no_hello = h == 0;
		}
	}
	if (period_ms < 5) {
		period_ms = 5;
	}
	PE_parse_boot_argn("shub_say", &say_s, sizeof(say_s));
	if (n >= SHUB_SENSORS) {
		uint32_t selfread = 0;

		make_device();          /* before the hub thread starts, so backboardd finds it at launch */
		if (PE_parse_boot_argn("shub_selfread", &selfread, sizeof(selfread)) && selfread != 0 &&
		    kernel_thread_start(selfread_thread, (void *)(uintptr_t)selfread, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
		make_gnss_device();
	}
	if (kernel_thread_start(shub_thread, (void *)(uintptr_t)n, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

static const char *
sensor_name(uint8_t id)
{
	switch (id) {
	case SSP_ACCEL: return "accelerometer";
	case SSP_GYRO: return "gyroscope";
	case SSP_MAG_UNCAL: return "magnetometer (uncalibrated)";
	case SSP_MAG_RAW: return "magnetometer (raw)";
	case SSP_MAG: return "magnetometer";
	case SSP_PRESSURE: return "barometer";
	case SSP_PROXIMITY: return "proximity";
	case SSP_LIGHT: return "light";
	case SSP_PROXIMITY_RAW: return "proximity (raw)";
	case SSP_LIGHT_CCT: return "light (CCT)";
	default: return "sensor";
	}
}

/*
 * USB console "sensors" command (called from hakios.dwc3.c):
 *   sensors                the hub's state, the sensors found and on, and the last sample of each
 *   sensors on N | off N   turn sensor N (Samsung's number) on, at shub_ms, or off
 *   sensors fake X Y Z S   for S seconds, accelerometer samples to user space read X Y Z (counts, Android's axes;
 *                          4096 = 1 g); S outside 1..3599 means 10
 *   sensors tap X Y | swipe X1 Y1 X2 Y2
 *                          synthetic touch, run on the hub thread
 *   sensors pins | ldos | ldo [N] 0|1 | nstdby 0|1 | req 0|1 | hello | nohello 0|1 | raw | r BLOCK OFF |
 *           w BLOCK OFF V | retry
 *                          bring-up experiments, run on the hub thread (console_do())
 */
void
hakios_ssp_console(const char *arg)
{
	uint64_t t = now_ns();

	if (level == 0) {
		say("sensors: the sensor hub is not started (shub=N)\n");
		return;
	}
	if (strncmp(arg, "tap ", 4) == 0 || strncmp(arg, "swipe ", 6) == 0 || strncmp(arg, "pins", 4) == 0 ||
	    strncmp(arg, "ldo", 3) == 0 || strncmp(arg, "r ", 2) == 0 ||
	    strncmp(arg, "w ", 2) == 0 || strncmp(arg, "nohello ", 8) == 0 || strcmp(arg, "raw") == 0 || strncmp(arg, "nstdby ", 7) == 0 ||
	    strncmp(arg, "req ", 4) == 0 || strcmp(arg, "hello") == 0 || strcmp(arg, "retry") == 0) {
		if (console_cmd_pending) {
			say("sensors: busy with \"%s\"\n", console_cmd);
			return;
		}
		strlcpy(console_cmd, arg, sizeof(console_cmd));
		console_cmd_pending = true;
		return;
	}
	if (strncmp(arg, "fake ", 5) == 0) {
		long v[4] = { 0, 0, 0, 10 };
		const char *p = arg + 5;

		for (int i = 0; i < 4 && *p != 0; i++) {
			v[i] = strtol(p, (char **)&p, 10);
			while (*p == ' ') {
				p++;
			}
		}
		fake_v[0] = (int32_t)v[0];
		fake_v[1] = (int32_t)v[1];
		fake_v[2] = (int32_t)v[2];
		fake_until_ns = now_ns() + (uint64_t)(v[3] > 0 && v[3] < 3600 ? v[3] : 10) * NSEC_PER_SEC;
		say("sensors: the accelerometer says %d %d %d to user space for %ld s\n", fake_v[0], fake_v[1], fake_v[2],
		    v[3]);
		return;
	}
	if (strncmp(arg, "on ", 3) == 0 || strncmp(arg, "off ", 4) == 0) {
		bool on = arg[1] == 'n';
		uint32_t id = 0;
		const char *p = arg + (on ? 3 : 4);

		while (*p >= '0' && *p <= '9') {
			id = id * 10 + (uint32_t)(*p++ - '0');
		}
		if (id >= SSP_SENSORS) {
			say("sensors: no sensor %u\n", id);
			return;
		}
		if (on) {
			console_want_on |= 1ull << id;
		} else {
			console_want_off |= 1ull << id;
		}
		say("sensors: sensor %u %s asked\n", id, on ? "on" : "off");
		return;
	}
	say("sensors: hub %s; ROM %08x/%08x, application's version %08x; found %016llx, on %016llx; %u data frames (%u "
	    "bad), %llu bytes in, %llu out, %u SPI errors, %u queued to user space lost\n", state, hubver.asic, hubver.rom,
	    hubver.patch, ssp.found, ssp.enabled, ssp.frames, ssp.frame_errors, bytes_in, bytes_out, spi_errors, q_lost);
	lck_mtx_lock(&shub_lock);
	for (uint8_t id = 0; id < SSP_SENSORS; id++) {
		char vals[96];
		const uint8_t *d = last[id].data;
		uint64_t age = last[id].count ? (t - last[id].at_ns) / NSEC_PER_MSEC : 0;

		if (last[id].count == 0) {
			continue;
		}
		switch (id) {
		case SSP_ACCEL:
		case SSP_MAG_RAW:
			snprintf(vals, sizeof(vals), "x %d y %d z %d", (int16_t)shub_le16(d), (int16_t)shub_le16(d + 2),
			    (int16_t)shub_le16(d + 4));
			break;
		case SSP_MAG:
			snprintf(vals, sizeof(vals), "x %d y %d z %d accuracy %u", (int16_t)shub_le16(d),
			    (int16_t)shub_le16(d + 2), (int16_t)shub_le16(d + 4), d[6]);
			break;
		case SSP_GYRO:
			snprintf(vals, sizeof(vals), "x %d y %d z %d", (int32_t)shub_le32(d), (int32_t)shub_le32(d + 4),
			    (int32_t)shub_le32(d + 8));
			break;
		case SSP_PRESSURE:
			snprintf(vals, sizeof(vals), "pressure %d temperature %d", (int32_t)shub_le32(d),
			    (int16_t)shub_le16(d + 4));
			break;
		case SSP_LIGHT:
		case SSP_LIGHT_CCT:
			snprintf(vals, sizeof(vals), "lux %u cct %d r %u g %u b %u w %u", shub_le32(d), (int32_t)shub_le32(d + 4),
			    shub_le16(d + 8), shub_le16(d + 10), shub_le16(d + 12), shub_le16(d + 14));
			break;
		case SSP_PROXIMITY:
			snprintf(vals, sizeof(vals), "%s adc %u", d[0] ? "NEAR" : "far", shub_le16(d + 1));
			break;
		default:
			snprintf(vals, sizeof(vals), "%u bytes: %02x %02x %02x %02x", last[id].size, d[0], d[1], d[2], d[3]);
			break;
		}
		say("sensors: %2u %-14s %s (%llu samples, the last %llu ms ago, hub time %llu)\n", id, sensor_name(id), vals,
		    last[id].count, age, last[id].hub_time);
	}
	lck_mtx_unlock(&shub_lock);
}
