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
 * Boot args. Nothing is touched without shub=on; the others apply only to the levels that use them.
 *   shub=on  the hub brought up and its sensors read. off, 0 or unset: nothing.
 *   shub_stop=N  debugging the bring-up: with shub=on, stop after level N of the six below (0 or unset: no stop).
 *            Deprecated, still taken: shub=6 (or more) for shub=on, shub=N below 6 for shub=on shub_stop=N
 *            (hakios.bringup_arg.h). The levels, each with the ones below it (SHUB_LOOK .. SHUB_SENSORS):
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
 *   shub_peek=1          a memory reader added to the hub's firmware as it is loaded, for the GNSS bring-up.
 *            SSP READ of 0xEC, with an address as its data, answers the hub's bytes there (load_patch(); docs/gnss.md).
 *            /dev/hakios-gnss (made at shub=6 whatever this says) carries raw RPCs and SSP transactions for user space
 *            (userland/src/gnsstool.c).
 *   shub_gnss_probe=1    with shub=6: a minute after the hub runs, ask the chip's GNSS engine for its state, once, and say
 *            what came ("shub: GNSS probe: ..."): the navigation stream on (RPC 0x1C), one CONTROL(report your state)
 *            (RPC 0x1E), two seconds for the STATE_REPORT, the stream off again. No state is asked for, nothing is
 *            loaded or configured, no time, position or orbit data is given (hakios.gnss_meif.h; docs/gnss.md).
 *            Not sent while a program has /dev/hakios-gnss open. sysctl kern.hakios.gnss_probe=1 asks again;
 *            kern.hakios.gnss_probe_result has the result, and the two states of an answer. Default 0: nothing sent.
 *   shub_logtext=1       print the hub's log text on the console even after a program has used the GNSS engine
 *            through /dev/hakios-gnss (hakios.ssp_logmask.h: from then on it holds positions, so by default the console
 *            only says how many records were held back). For bring-up on a desk, never with sky.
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
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.dev_strict.h"
#include "hakios.exynos_gpio.h"
#include "hakios.ssp_internal.h"
#include "hakios.bringup_arg.h"

/* what the boot-args ask for (hakios_ssp_init() reads them; the head comment above says what each does) */
uint32_t level, keep = 1, log_frames, div_ratio = 15, chub_on_ok;
uint32_t cold_start;                            /* shub_cold: LDO37 off and on at a warm start (hakios_ssp_init(): 1 on
                                                 * the S9+, where it was run; 0 elsewhere unless asked) */
uint32_t ap_awake;                              /* shub_ap_awake: WAKEUP and RESUME after the setup (hakios_ssp_init(): 1 on the S9+) */
uint32_t mag_board;                             /* shub_mag: 1 G965F, 2 G965N: which PDC matrix */
uint32_t want_sensors = 0x2b3, period_ms = 20, req_rpc = SHUB_RPC_SENSOR_REQ, req_len = 1;
uint32_t acc_position = ACC_POSITION_S9; /* hakios_ssp_init(): by HAKIOS_DEVICE, or shub_acc_pos= */
bool acc_cal_given, gyro_cal_given;             /* shub_acc_cal=, shub_gyro_cal= */
int32_t acc_cal[3], gyro_cal[3];
bool acc_cal_subtract;                          /* the hub took no 0xCE: the offsets are taken off here instead */
bool powered;
const char *state = "off";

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
bool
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

void
hakios_ssp_init(void)
{
	uint32_t n = 0, n_logtext = 0;
	bool old_spelling = false;
	thread_t thread;

	{
		char text[16] = "";
		uint32_t stop = 0;
		bool named = PE_parse_boot_arg_str("shub", text, sizeof(text));

		PE_parse_boot_argn("shub_stop", &stop, sizeof(stop));
		n = hakios_bringup_steps(named ? text : NULL, stop, SHUB_SENSORS, &old_spelling);
		if (n == 0) {
			return;
		}
	}
	if (pe_arm_get_soc_base_phys() != EXYNOS_SOC_BASE_PA) {
		return;                 /* Exynos 9810 only */
	}
	if (old_spelling) {
		say("shub: a number below 6 given to shub= is the old way to stop after a level: shub=on shub_stop=%u says the same\n", n);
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
	if (PE_parse_boot_argn("shub_logtext", &n_logtext, sizeof(n_logtext))) {
		logmask.print_all = n_logtext != 0;
	}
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
