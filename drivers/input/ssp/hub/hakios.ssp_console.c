#define HAKIOS_SOC_FIXED
/*
 * hakios.ssp_console.c: the USB console's `sensors` command: the hub's state, sensors on and off, synthetic samples
 * and touches, and bring-up experiments run on the hub thread.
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

volatile uint64_t console_want_on, console_want_off;
volatile bool console_cmd_pending;
static char console_cmd[64];

/*
 * Bring-up experiments from the console, run on the hub thread because ACPM and the SPI belong to it. The commands are
 * listed above hakios_ssp_console().
 */
void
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
