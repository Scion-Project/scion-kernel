#define HAKIOS_SOC_FIXED
/*
 * hakios.ssp_proto.c: Samsung's sensor protocol (SSP) on the transport: the hub's answers and data frames,
 * commands, the protocol's start, the sensors switched on, their calibration, and the board's setup.
 * Part of the sensor hub's driver; hakios.ssp.c's head comment says what it does and why.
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

/*
 * SSP: 9-byte instructions go in RPC 0x20 [u16 n][bytes]; the hub's answers and data frames come in RPC 0x21
 * (ssp_bbd.c, ssp_i2c.c, ssp_data.c). Reliable packets from the hub are acknowledged at once, plain ones every
 * ACK_EVERY packets.
 */
struct ssp_state ssp;

void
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
	/* RPC 0x20, [u16 n][bytes]: the shape of the hub's own RPC 0x21 (it was shub_req_rpc= and shub_req_len=) */
	body[0] = (uint8_t)n;
	body[1] = (uint8_t)(n >> 8);
	memcpy(body + 2, p, n);
	k = shub_rpc_put(pay, SHUB_RPC_SENSOR_REQ, body, (uint16_t)(n + 2));
	return send_packet(0, pay, (uint16_t)k, false);
}

/*
 * One SSP transaction, after ssp_spi_sync() in ssp_i2c.c. Send the 9-byte header. READ: wait for the answer and copy
 * len bytes into buf. WRITE: wait for the hub's answer, then send len bytes from buf. With len 0 only the header
 * is sent.
 */
bool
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
void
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

bool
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

bool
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
void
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

void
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
