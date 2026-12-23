/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/camera_sensor_test.c: the table of sensors (userland/src/camera_sensor.c) and the way it gets into a picture, on this
 * machine: no phone, no sensor. What it holds them to:
 *
 *   rows      a frame of each of the Pixel 10's cameras finds its row; one whose header gives no number, or another, none
 *   lights    D65's and CIE A's colours are the published ones
 *   white     each matrix takes white to white; it has no wild number; a grey under each light is the picture's grey
 *   scene     six colours under three lights, through the published matrices to raw samples and through the library's own
 *             measuring, white balance and developing: the picture shows them again
 *   temper    the white balance finds the light's temperature by itself
 *   files     the tuning files of tools/camtuning-dng.py (argv[1]/camera-<name>.isp) say the same as the table
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "camera_sensor.h"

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

#define ROWS (sizeof(camera_sensors) / sizeof(camera_sensors[0]))
#define W 64u
#define H 48u
#define STRIDE (W / 4 * 5)

static struct hakios_camera_frame
frame_of(const struct camera_sensor *s)
{
	return (struct hakios_camera_frame){ .header_bytes = sizeof(struct hakios_camera_frame), .width = W, .height = H, .stride = STRIDE,
		.format = 1, .black = 64, .sensor = s->sensor, .reserved = { s->model } };
}

static void
test_rows(void)
{
	static const struct { uint32_t model, sensor; const char *name; } want[] = { { 0x08e8, 1, "gn8" }, { 0x30a1, 2, "3j1-front" },
		{ 0x0712, 3, "imx712" }, { 0x30a1, 4, "3j1-tele" }, { 0, 1, NULL }, { 0, 2, NULL }, { 0, 4, NULL }, { 0x08e8, 2, NULL },
		{ 0x1234, 1, NULL } };

	for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
		struct hakios_camera_frame f = { .sensor = want[i].sensor, .reserved = { want[i].model } };
		const struct camera_sensor *s = camera_sensor_find(&f);

		CHECK((s == NULL) == (want[i].name == NULL) && (s == NULL || strcmp(s->name, want[i].name) == 0),
		    "rows: sensor %x, camera %u: %s", want[i].model, want[i].sensor, s ? s->name : "none");
	}
}

static void
test_lights(void)
{
	/* CIE 15: D65 0.3127, 0.3290; A 0.4476, 0.4074; D50 0.3457, 0.3585; D75 0.2990, 0.3149 */
	static const float want[4][3] = { { 6504, 0.3127f, 0.3290f }, { 2856, 0.4476f, 0.4074f }, { 5003, 0.3457f, 0.3585f }, { 7504, 0.2990f, 0.3149f } };
	float before = 0;

	for (int i = 0; i < 4; i++) {
		float v[3], sum;

		camera_light(want[i][0], v);
		sum = v[0] + v[1] + v[2];
		CHECK(fabsf(v[0] / sum - want[i][1]) < 0.0008f && fabsf(v[1] / sum - want[i][2]) < 0.0008f,
		    "lights: %.0f K is at %.4f, %.4f", want[i][0], v[0] / sum, v[1] / sum);
	}
	for (float t = 1500; t < 25000; t *= 1.01f) {   /* bluer all the way, and no step in it */
		float v[3];

		camera_light(t, v);
		CHECK(v[2] >= before && (before == 0 || v[2] < before * 1.04f), "lights: a step at %.0f K: %.4f after %.4f", t, v[2], before);
		before = v[2];
	}
}

static void
test_white(void)
{
	for (size_t i = 0; i < ROWS; i++) {
		for (float t = 2000; t <= 12000; t += 250) {
			float m[9];

			CHECK(camera_sensor_matrix(&camera_sensors[i], t, m), "white: %s has none at %.0f K", camera_sensors[i].name, t);
			for (int r = 0; r < 3; r++) {
				CHECK(fabsf(m[3 * r] + m[3 * r + 1] + m[3 * r + 2] - 1) < 2e-4f, "white: %s at %.0f K, row %d: %f",
				    camera_sensors[i].name, t, r, m[3 * r] + m[3 * r + 1] + m[3 * r + 2]);
				CHECK(m[4 * r] > 1 && m[4 * r] < 4.5f, "white: %s at %.0f K: %f on the diagonal", camera_sensors[i].name, t, m[4 * r]);
			}
		}
	}
	for (int r = 0; r < 3; r++) {
		CHECK(fabsf(camera_sensor_guess[3 * r] + camera_sensor_guess[3 * r + 1] + camera_sensor_guess[3 * r + 2] - 1) < 1e-6f,
		    "white: the guess's row %d", r);
	}
}

/* a colour (linear sRGB, as it looks in daylight) under this light, as the sensor gives it, 1 the brightest it can */
static void
raw_colour(const struct camera_sensor *s, float kelvin, const float srgb[3], float raw[3])
{
	float m[9], red, blue, a[3][4];

	/* the matrix the other way round: solved here, by elimination */
	camera_sensor_matrix(s, kelvin, m);
	camera_sensor_sees(s, kelvin, &red, &blue);
	for (int r = 0; r < 3; r++) {
		for (int c = 0; c < 3; c++) {
			a[r][c] = m[3 * r + c];
		}
		a[r][3] = srgb[r];
	}
	for (int c = 0; c < 3; c++) {
		for (int r = 0; r < 3; r++) {
			const float k = r == c ? 0 : a[r][c] / a[c][c];

			for (int j = 0; j < 4 && r != c; j++) {
				a[r][j] -= k * a[c][j];
			}
		}
	}
	raw[0] = a[0][3] / a[0][0] * red;
	raw[1] = a[1][3] / a[1][1];
	raw[2] = a[2][3] / a[2][2] * blue;
}

static void
raw_fill(uint8_t *bytes, const float colour[3])
{
	memset(bytes, 0, STRIDE * H);
	for (uint32_t y = 0; y < H; y++) {
		for (uint32_t x = 0; x < W; x++) {
			const int c = (y & 1) + (x & 1);
			int v = (int)lrintf(colour[c] * 959) + 64;
			uint8_t *g = bytes + y * STRIDE + (x >> 2) * 5;

			v = v < 0 ? 0 : v > 1023 ? 1023 : v;
			g[x & 3] = (uint8_t)(v >> 2);
			g[4] = (uint8_t)(g[4] | (v & 3) << ((x & 3) * 2));
		}
	}
}

static int
srgb8(float v)
{
	v = v < 0 ? 0 : v > 1 ? 1 : v;
	return (int)lrintf(255 * (v <= 0.0031308f ? 12.92f * v : 1.055f * powf(v, 1 / 2.4f) - 0.055f));
}

static void
test_scene(const struct camera_sensor *s, float kelvin)
{
	static const float colours[][3] = { { 0.18f, 0.18f, 0.18f }, { 0.40f, 0.18f, 0.12f }, { 0.12f, 0.30f, 0.12f }, { 0.12f, 0.16f, 0.35f },
		{ 0.35f, 0.32f, 0.10f }, { 0.60f, 0.60f, 0.60f } };
	const struct hakios_camera_frame f = frame_of(s);
	uint8_t bytes[STRIDE * H], out[16 * 12 * 4];
	struct isp isp;

	isp_init(&isp);
	isp.tuning = camera_sensor_tuning(s);
	CHECK(isp.tuning != NULL && isp.tuning->refs >= 2, "scene: %s has no tuning", s->name);
	for (int i = 0; i < 300; i++) {         /* the white balance sees a grey wall first */
		struct isp_stats st;
		float raw[3];

		raw_colour(s, kelvin, colours[0], raw);
		raw_fill(bytes, raw);
		isp_measure(&isp, &f, bytes, &st);
		isp_awb(&isp, &st);
		isp_tune(&isp, 200, isp_cct(&isp));
	}
	CHECK(fabsf(isp_cct(&isp) / kelvin - 1) < 0.04f, "temper: %s under %.0f K: %.0f K", s->name, kelvin, isp_cct(&isp));
	for (size_t i = 0; i < sizeof(colours) / sizeof(colours[0]); i++) {
		float raw[3];

		raw_colour(s, kelvin, colours[i], raw);
		raw_fill(bytes, raw);
		isp_render_bgra(&isp, &f, bytes, out, 16 * 4, 16, 12, 0, 12);
		for (int c = 0; c < 3; c++) {
			const int is = out[6 * 16 * 4 + 8 * 4 + (2 - c)], want = srgb8(colours[i][c]);

			CHECK(abs(is - want) <= 3, "scene: %s, %.0f K, colour %zu, %c: %d, not %d", s->name, kelvin, i, "RGB"[c], is, want);
		}
	}
	isp_drop_tuning(&isp);
	CHECK(isp.tuning == NULL, "scene: the tuning is still there");
}

static void
test_file(const struct camera_sensor *s, const char *folder)
{
	struct isp_tuning *t = camera_sensor_tuning(s);
	struct isp isp;
	char path[512];

	isp_init(&isp);
	snprintf(path, sizeof(path), "%s/camera-%s.isp", folder, s->name);
	CHECK(isp_load_tuning(&isp, path), "files: %s was not taken", path);
	if (isp.tuning == NULL || t == NULL) {
		return;
	}
	CHECK(isp.tuning->refs == t->refs && isp.tuning->ccm.light[0].ccts == t->ccm.light[0].ccts && isp.tuning->lsc.lights == 0,
	    "files: %s is of another shape", path);
	for (uint32_t i = 0; i < t->refs; i++) {
		CHECK(fabsf(isp.tuning->ref[i][0] - t->ref[i][0]) < 2e-4f && fabsf(isp.tuning->ref[i][1] - t->ref[i][1]) < 2e-4f &&
		    isp.tuning->ref[i][2] == t->ref[i][2], "files: %s, light %u: %.4f %.4f, not %.4f %.4f", s->name, i, isp.tuning->ref[i][0],
		    isp.tuning->ref[i][1], t->ref[i][0], t->ref[i][1]);
	}
	for (uint32_t j = 0; j < t->ccm.light[0].ccts; j++) {
		for (int i = 0; i < 9; i++) {
			CHECK(fabsf(isp.tuning->ccm.light[0].v[j][i] - t->ccm.light[0].v[j][i]) < 5e-4f, "files: %s, %.0f K, %d: %.4f, not %.4f",
			    s->name, t->ccm.light[0].cct_from[j], i, isp.tuning->ccm.light[0].v[j][i], t->ccm.light[0].v[j][i]);
		}
	}
	isp.lsc.on = false;
	isp_tune(&isp, 200, 5000);
	CHECK(!isp.lsc.on && isp.ccm[0][0] > 1, "files: %s: a lens shading nobody gave", s->name);
	isp_drop_tuning(&isp);
	free(t->file);
	free(t);
}

int
main(int argc, char **argv)
{
	test_rows();
	test_lights();
	test_white();
	for (size_t i = 0; i < ROWS; i++) {
		test_scene(&camera_sensors[i], 2856);
		test_scene(&camera_sensors[i], 4200);
		test_scene(&camera_sensors[i], 6504);
		if (argc > 1) {
			test_file(&camera_sensors[i], argv[1]);
		}
	}
	printf("camera_sensor_test: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
