/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/camera_loops_test.c: the software ISP's exposure and white balance (userland/src/camera_loops.c) and each sensor's
 * limits for them (camera_sensor.h), on this machine. What it holds them to:
 *
 *   usual     without a sensor's own limits, what they ask for in 200 000 made-up frames is what they asked for before they were
 *             taken out of camera_isp.c: a fingerprint of that, taken from the file as it was (built with -DBEFORE)
 *   table     each row follows from the sensor's noise, its matrices and its mode in the kernel's driver
 *   settle    a sensor as the Pixel 10's driver runs it (its own arithmetic: hakios.lga_cam_run.h), three frames late, before
 *             scenes from starlight to snow: the picture gets to its brightness and stays there, whatever the gain's steps do
 *   stuck     an exposure that never comes is not waited for longer than the row says, and with the usual limits for ever
 *   start     the white balance begins where a grey is grey
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "camera_isp.h"
#ifndef BEFORE
#include "camera_sensor.h"
#include "hakios.lga_cam_run.h"
#endif

#define WHITE           959

static uint32_t seed = 1;

static uint32_t
any(uint32_t below)
{
	seed = seed * 1664525u + 1013904223u;
	return (uint32_t)(((uint64_t)seed * below) >> 32);
}

/* everything the two loops have to say about frames made up of anything, in one number */
static uint64_t
fingerprint(void)
{
	static struct isp_tuning lights = { .refs = 4, .ref = { { 0.45f, 0.90f, 7500 }, { 0.52f, 0.70f, 5000 }, { 0.66f, 0.52f, 3800 }, { 0.85f, 0.40f, 2700 } } };
	uint64_t h = 14695981039346656037u;
	struct isp isp;

	isp_init(&isp);
	for (int i = 0; i < 200000; i++) {
		struct hakios_camera_frame f = { .frame_lines_min = 1000 + any(4000), .margin = any(50), .gain_unity = i & 1 ? 32 : 0x100 };
		struct isp_stats s = { .cells = 10000, .grey_cells = any(3000), .neutral_cells = any(1500), .bright = any(60) * 16 + 8 };
		struct hakios_camera_command c = { 0 };

		f.gain_max = f.gain_unity * (15 + any(50));
		f.exposure_lines = any(4) ? isp.asked_lines : 1 + any(f.frame_lines_min);
		f.gain = any(4) ? isp.asked_gain : f.gain_unity + any(f.gain_max);
		isp.max_frame_lines = any(2) ? 0 : f.frame_lines_min * (1 + any(4)) + 60;
		for (int k = 0; k < 3; k++) {
			s.mean[k] = any(6000) / 10.0 * (any(3) ? 1 : 0.02);
		}
		for (int k = 0; k < 2; k++) {
			s.grey[k] = any(300) / 100.0;
			s.neutral[k] = any(200) / 100.0;
		}
		isp.tuning = i / 100 & 1 ? &lights : NULL;
		isp_awb(&isp, &s);
		const bool now = isp_ae(&isp, &f, &s, &c);
		const uint32_t said[] = { now, (uint32_t)c.command, c.a, c.b, c.c, (uint32_t)lrintf(isp.wb[0] * 1e4f), (uint32_t)lrintf(isp.wb[2] * 1e4f),
			(uint32_t)lrintf(isp.digital * 1e4f), (uint32_t)lrintf(isp_cct(&isp)) };

		for (size_t k = 0; k < sizeof(said) / sizeof(said[0]); k++) {
			h = (h ^ said[k]) * 1099511628211u;
		}
	}
	return h;
}

#ifdef BEFORE
int
main(void)
{
	printf("0x%016llx\n", (unsigned long long)fingerprint());
	return 0;
}
#else

/* camera_isp.c at c7b7ab38, built with -DBEFORE on each: logf, expf and pow round their last bit another way on macOS */
#ifdef __APPLE__
#define USUAL           0xf0c4ffd0a7c89bccu
#else
#define USUAL           0x828f05480a8afa8cu
#endif

static int failures, checks;

#define CHECK(ok, ...) do { \
	checks++; \
	if (!(ok)) { \
		failures++; \
		printf("FAIL: "); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)

static unsigned
driver_cam(const struct camera_sensor *s)
{
	return s->sensor == 1 ? LGA_CAM_MAIN : s->sensor == 2 ? LGA_CAM_FRONT : s->sensor == 3 ? LGA_CAM_ULTRAWIDE : LGA_CAM_TELE;
}

static double
grey_over_noise(const struct camera_sensor *s, double gain)
{
	return 0.15 / sqrt(s->noise[0] * 0.15 * gain + s->noise[1] * gain * gain);
}

static void
test_table(const struct camera_sensor *s)
{
	const struct lga_cam_mode *m = lga_cam_mode(driver_cam(s));
	const struct isp_loops *l = &s->loops;
	float red[2] = { 9, 0 }, blue[2] = { 9, 0 };

	CHECK(l->lines_least == m->least_lines, "table: %s: %u lines, the driver %u", s->name, l->lines_least, m->least_lines);
	CHECK(fabs(grey_over_noise(s, l->gain_first) - 8) < 0.3, "table: %s: grey over noise %.2f where frames get longer", s->name,
	    grey_over_noise(s, l->gain_first));
	CHECK(l->gain_first * 0x100 <= m->again_most, "table: %s: more gain than the sensor has", s->name);
	CHECK(grey_over_noise(s, m->again_most / 256.0 * l->digital_most) > 3 && grey_over_noise(s, m->again_most / 256.0 * l->digital_most) < 4,
	    "table: %s: grey over noise %.2f at the most", s->name, grey_over_noise(s, m->again_most / 256.0 * l->digital_most));
	for (float k = 2300; k <= 12000; k += 100) {
		float r, b;

		camera_sensor_sees(s, k, &r, &b);
		red[0] = fminf(red[0], 1 / r), red[1] = fmaxf(red[1], 1 / r);
		blue[0] = fminf(blue[0], 1 / b), blue[1] = fmaxf(blue[1], 1 / b);
	}
	const float want[4] = { red[0] * 0.8f, red[1] * 1.25f, blue[0] * 0.8f, blue[1] * 1.25f };
	const float have[4] = { l->red_least, l->red_most, l->blue_least, l->blue_most };
	for (int i = 0; i < 4; i++) {
		CHECK(fabsf(have[i] - want[i]) < 0.02f, "table: %s: limit %d is %.2f, not %.2f", s->name, i, have[i], want[i]);
	}
}

/* the sensor before a scene: what a frame's green is, for so much light in a line at 1x */
struct rig {
	struct isp isp;
	const struct lga_cam_mode *mode;
	struct lga_cam_exposure line[4];                /* [0] this frame's, [3] the one asked for last */
	double green;
};

static void
rig_start(struct rig *r, const struct camera_sensor *s)
{
	isp_init(&r->isp);
	r->isp.loops = s != NULL ? &s->loops : NULL;
	r->mode = lga_cam_mode(s != NULL ? driver_cam(s) : LGA_CAM_MAIN);
	for (int i = 0; i < 4; i++) {
		r->line[i] = lga_cam_exposure_for(r->mode, r->mode->frame_lines / 2, 0x400);
	}
}

static bool
rig_frame(struct rig *r, double light)
{
	const struct lga_cam_mode *m = r->mode;
	const uint32_t gain = r->line[0].again * r->line[0].dgain / 0x100;
	const struct hakios_camera_frame f = { .exposure_lines = r->line[0].lines, .gain = gain, .gain_unity = 0x100, .gain_max = m->again_most,
		.frame_lines_min = m->frame_lines, .margin = m->margin };
	struct isp_stats s = { .cells = 1000 };
	struct hakios_camera_command c;
	bool asked;

	r->green = fmin(light * r->line[0].lines * gain / 256.0, WHITE);
	s.mean[1] = r->green;
	s.bright = fmin(r->green * 2, WHITE);
	asked = isp_ae(&r->isp, &f, &s, &c);
	memmove(&r->line[0], &r->line[1], 3 * sizeof(r->line[0]));
	if (asked) {
		CHECK(c.command == HAKIOS_CAMERA_EXPOSURE && c.a >= m->least_lines && c.a <= 2 * m->frame_lines - m->margin && c.b >= 0x100 && c.b <= m->again_most,
		    "settle: %u lines at %x asked", c.a, c.b);
		r->line[3] = lga_cam_exposure_for(m, c.a, c.b);
	}
	r->green *= r->isp.digital;
	return asked;
}

static void
test_settle(const struct camera_sensor *s)
{
	const struct lga_cam_mode *m = lga_cam_mode(driver_cam(s));
	const double most = (2.0 * m->frame_lines - m->margin) * m->again_most / 256 * s->loops.digital_most, target = 0.15 * WHITE;
	struct rig r;

	rig_start(&r, s);
	for (int i = 0; i < 400; i++) {
		/* the exposure that would be right, from the shortest to the longest and past it, in any order */
		const double right = m->least_lines * 0.5 * pow(most * 3 / (m->least_lines * 0.5), any(1001) / 1000.0);
		double now[2];

		for (int k = 0; k < 120; k++) {
			(void)rig_frame(&r, target / right);
			now[k & 1] = r.green;
		}
		if (right < m->least_lines * 8) {
			continue;               /* a few lines more or less are too much; that nothing impossible was asked is seen above */
		}
		const double want = right > most ? target * most / right : target;
		CHECK(now[0] > want * 0.85 && now[0] < want * 1.18 && now[1] > want * 0.85 && now[1] < want * 1.18,
		    "settle: %s, scene %d (%.0f lines at 1x): %.0f and %.0f, not %.0f", s->name, i, right, now[0], now[1], want);
		if (right > m->frame_lines * 1.2 && right < m->frame_lines * s->loops.gain_first * 0.8) {
			CHECK(r.line[0].frame_lines == m->frame_lines, "settle: %s: longer frames at a gain of %.1f", s->name, r.line[0].again / 256.0);
		}
		if (right > m->frame_lines * s->loops.gain_first * 1.15) {
			CHECK(r.line[0].frame_lines > m->frame_lines, "settle: %s: no longer frames at a gain of %.1f", s->name, r.line[0].again / 256.0);
		}
	}
	/* every gain the loop may ask for is one the frame's gain is taken for */
	for (uint32_t gain = 0x100; gain <= m->again_most; gain++) {
		const struct lga_cam_exposure e = lga_cam_exposure_for(m, 100, gain);
		const double is = e.again * e.dgain / 0x100;

		if (fabs(is - gain) > gain * s->loops.near) {
			CHECK(false, "settle: %s: gain %x comes back as %x", s->name, gain, (unsigned)is);
			break;
		}
	}
}

static void
test_stuck(const struct camera_sensor *s)
{
	struct isp isp;
	struct hakios_camera_frame f = { .exposure_lines = 500, .gain = 0x100, .gain_unity = 0x100, .gain_max = 0x1000, .frame_lines_min = 3000, .margin = 6 };
	const struct isp_stats st = { .cells = 1000, .mean = { 40, 40, 40 }, .bright = 80 };
	struct hakios_camera_command c;
	unsigned asked = 0;

	isp_init(&isp);
	isp.loops = s != NULL ? &s->loops : NULL;
	CHECK(isp_ae(&isp, &f, &st, &c), "stuck: nothing asked");
	for (int i = 0; i < 100; i++) {         /* it never changes */
		asked += isp_ae(&isp, &f, &st, &c);
	}
	CHECK(asked == (s != NULL ? 100 / s->loops.patience : 0), "stuck: %s: asked %u times", s != NULL ? s->name : "the usual", asked);
}

static void
test_start(const struct camera_sensor *s)
{
	struct isp isp;

	isp_init(&isp);
	isp_awb_start(&isp, 5000);
	CHECK(isp.wb[0] == 1 && isp.wb[2] == 1, "start: %s: from no lights", s->name);
	isp.tuning = camera_sensor_tuning(s);
	for (float k = 2300; k <= 12000; k += 370) {
		float red, blue;

		isp_awb_start(&isp, k);
		camera_sensor_sees(s, k, &red, &blue);
		CHECK(fabsf(isp_cct(&isp) - k) < k * 0.002f, "start: %s: %.0f K, not %.0f", s->name, isp_cct(&isp), k);
		CHECK(fabsf(isp.wb[0] * red - 1) < 0.03f && fabsf(isp.wb[2] * blue - 1) < 0.03f && isp.wb[1] == 1, "start: %s: at %.0f K a grey is %.3f 1 %.3f",
		    s->name, k, isp.wb[0] * red, isp.wb[2] * blue);
	}
	const float was = isp.wb[0];
	isp_awb_start(&isp, 40000);
	CHECK(isp.wb[0] == was, "start: %s: a light that is none of its", s->name);
	isp_drop_tuning(&isp);
}

/* a grey card far from the start: the limits let the white balance get there, and stop it at nonsense */
static void
test_limits(const struct camera_sensor *s)
{
	for (int far = 0; far < 2; far++) {
		struct isp isp;
		struct isp_stats st = { .cells = 1000, .grey_cells = 900, .neutral_cells = 900 };
		float red, blue;

		isp_init(&isp);
		isp.loops = &s->loops;
		camera_sensor_sees(s, far ? 12000 : 2300, &red, &blue);
		st.neutral[0] = red, st.neutral[1] = blue;
		for (int i = 0; i < 200; i++) {
			isp_awb(&isp, &st);
		}
		CHECK(fabsf(isp.wb[0] * red - 1) < 0.01f && fabsf(isp.wb[2] * blue - 1) < 0.01f, "limits: %s: a grey is %.2f 1 %.2f", s->name, isp.wb[0] * red,
		    isp.wb[2] * blue);
		st.neutral[0] = far ? 0.1 : 5, st.neutral[1] = far ? 5 : 0.1;
		for (int i = 0; i < 200; i++) {
			isp_awb(&isp, &st);
		}
		CHECK(fabsf(isp.wb[0] - (far ? s->loops.red_most : s->loops.red_least)) < 0.01f &&
		    fabsf(isp.wb[2] - (far ? s->loops.blue_least : s->loops.blue_most)) < 0.01f, "limits: %s: %.2f and %.2f", s->name, isp.wb[0], isp.wb[2]);
	}
}

int
main(void)
{
	const uint64_t is = fingerprint();

	CHECK(is == USUAL, "usual: the fingerprint is 0x%016llx", (unsigned long long)is);
	test_stuck(NULL);
	for (size_t i = 0; i < sizeof(camera_sensors) / sizeof(camera_sensors[0]); i++) {
		test_table(&camera_sensors[i]);
		test_settle(&camera_sensors[i]);
		test_stuck(&camera_sensors[i]);
		test_start(&camera_sensors[i]);
		test_limits(&camera_sensors[i]);
	}
	printf("camera_loops_test: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
#endif
