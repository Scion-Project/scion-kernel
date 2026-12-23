/* SPDX-License-Identifier: MIT-0 */
/* What camera_sensor.h says. The arithmetic is the DNG specification's (Adobe, 1.7: "Mapping Camera Color Space to CIE XYZ Space"). */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "camera_sensor.h"

const struct camera_sensor *
camera_sensor_find(const struct hakios_camera_frame *f)
{
	for (size_t i = 0; i < sizeof(camera_sensors) / sizeof(camera_sensors[0]); i++) {
		if (f->reserved[CAMERA_MODEL] == camera_sensors[i].model && f->sensor == camera_sensors[i].sensor) {
			return &camera_sensors[i];
		}
	}
	return NULL;
}

/* a = b x c, all 3 x 3 by rows, a another place */
static void
times(float a[9], const float b[9], const float c[9])
{
	for (int i = 0; i < 9; i++) {
		a[i] = b[i / 3 * 3] * c[i % 3] + b[i / 3 * 3 + 1] * c[3 + i % 3] + b[i / 3 * 3 + 2] * c[6 + i % 3];
	}
}

static void
times_colour(float out[3], const float m[9], const float v[3])
{
	for (int i = 0; i < 3; i++) {
		out[i] = m[3 * i] * v[0] + m[3 * i + 1] * v[1] + m[3 * i + 2] * v[2];
	}
}

/* by its cofactors; false when it has no inverse worth using */
static bool
inverse(float out[9], const float m[9])
{
	const float c0 = m[4] * m[8] - m[5] * m[7], c1 = m[5] * m[6] - m[3] * m[8], c2 = m[3] * m[7] - m[4] * m[6];
	const float d = m[0] * c0 + m[1] * c1 + m[2] * c2;

	if (!(fabsf(d) > 1e-4f)) {
		return false;
	}
	out[0] = c0 / d;
	out[1] = (m[2] * m[7] - m[1] * m[8]) / d;
	out[2] = (m[1] * m[5] - m[2] * m[4]) / d;
	out[3] = c1 / d;
	out[4] = (m[0] * m[8] - m[2] * m[6]) / d;
	out[5] = (m[2] * m[3] - m[0] * m[5]) / d;
	out[6] = c2 / d;
	out[7] = (m[1] * m[6] - m[0] * m[7]) / d;
	out[8] = (m[0] * m[4] - m[1] * m[3]) / d;
	return true;
}

/*
 * A glowing body to 4000 K (Kim and others' cubics for the Planckian line, 1667 to 25000 K), daylight from 5000 K (CIE 15's
 * D series), between them a mix of the two: lamps are on the first, the sky is on the second.
 */
void
camera_light(float kelvin, float xyz[3])
{
	const float t = kelvin < 1700 ? 1700 : kelvin > 20000 ? 20000 : kelvin, i = 1000 / t;
	const float day = t <= 4000 ? 0 : t >= 5000 ? 1 : (t - 4000) / 1000;
	float px, py, dx, dy, x, y;

	px = t <= 4000 ? ((-0.2661239f * i - 0.2343589f) * i + 0.8776956f) * i + 0.179910f :
	    ((-3.0258469f * i + 2.1070379f) * i + 0.2226347f) * i + 0.240390f;
	py = t <= 2222 ? ((-1.1063814f * px - 1.34811020f) * px + 2.18555832f) * px - 0.20219683f :
	    t <= 4000 ? ((-0.9549476f * px - 1.37418593f) * px + 2.09137015f) * px - 0.16748867f :
	    ((3.0817580f * px - 5.87338670f) * px + 3.75112997f) * px - 0.37001483f;
	dx = t <= 7000 ? ((-4.6070f * i + 2.9678f) * i + 0.09911f) * i + 0.244063f :
	    ((-2.0064f * i + 1.9018f) * i + 0.24748f) * i + 0.237040f;
	dy = (-3 * dx + 2.870f) * dx - 0.275f;
	x = px + day * (dx - px);
	y = py + day * (dy - py);
	xyz[0] = x / y;
	xyz[1] = 1;
	xyz[2] = (1 - x - y) / y;
}

/* XYZ to the camera's RGB under this light: the two measured, mixed by one over the temperature; beyond them, the nearer one */
static void
seen_by(const struct camera_sensor *s, float kelvin, float m[9])
{
	float lamp = (1 / kelvin - 1 / CAMERA_DAY_K) / (1 / CAMERA_LAMP_K - 1 / CAMERA_DAY_K);

	lamp = lamp < 0 ? 0 : lamp > 1 ? 1 : lamp;
	for (int i = 0; i < 9; i++) {
		m[i] = lamp * s->lamp[i] + (1 - lamp) * s->day[i];
	}
}

void
camera_sensor_sees(const struct camera_sensor *s, float kelvin, float *red, float *blue)
{
	float m[9], light[3], rgb[3];

	seen_by(s, kelvin, m);
	camera_light(kelvin, light);
	times_colour(rgb, m, light);
	*red = rgb[0] / rgb[1];
	*blue = rgb[2] / rgb[1];
}

/*
 * White-balanced RGB back to the sensor's own, to XYZ, the light's white to D65's (Bradford's way: each kind of the eye's
 * cones by itself), to linear sRGB. White goes to white, which is each row's sum being 1.
 */
bool
camera_sensor_matrix(const struct camera_sensor *s, float kelvin, float out[9])
{
	static const float cones[9] = { 0.8951f, 0.2664f, -0.1614f, -0.7502f, 1.7135f, 0.0367f, 0.0389f, -0.0685f, 1.0296f };
	/* IEC 61966-2-1's primaries, to XYZ: its rows' sums are D65 */
	static const float srgb[9] = { 0.4123908f, 0.3575843f, 0.1804808f, 0.2126390f, 0.7151687f, 0.0721923f, 0.0193308f, 0.1191948f,
		0.9505322f };
	static const float ones[3] = { 1, 1, 1 };
	float to_camera[9], from_camera[9], from_cones[9], to_srgb[9], a[9], b[9], light[3], white[3], rgb[3], was[3], is[3];

	seen_by(s, kelvin, to_camera);
	camera_light(kelvin, light);
	times_colour(rgb, to_camera, light);
	if (!inverse(from_camera, to_camera) || !inverse(from_cones, cones) || !inverse(to_srgb, srgb) ||
	    !(rgb[0] > 0 && rgb[1] > 0 && rgb[2] > 0)) {
		return false;
	}
	times_colour(white, srgb, ones);
	times_colour(was, cones, light);
	times_colour(is, cones, white);
	for (int i = 0; i < 9; i++) {
		from_camera[i] *= rgb[i % 3];           /* the white balance undone */
	}
	times(a, cones, from_camera);
	for (int i = 0; i < 9; i++) {
		a[i] *= is[i / 3] / was[i / 3];
	}
	times(b, from_cones, a);
	times(out, to_srgb, b);
	return true;
}

struct isp_tuning *
camera_sensor_tuning(const struct camera_sensor *s)
{
	/* the bluest first, as the white balance has them; beyond 7500 and under 2856 K the matrix is the nearest one's */
	static const float lights[] = { 12000, 9000, 7500, 6504, 5500, 5000, 4500, 4000, 3400, 2856, 2300 };
	static const float matrices[TUNE_CCTS] = { 2856, 3400, 4000, 5000, 6504, 7500 };
	struct isp_tuning *t = calloc(1, sizeof(*t));
	float *m = calloc(TUNE_CCTS, 9 * sizeof(float));

	if (t == NULL || m == NULL) {
		free(m);
		free(t);
		return NULL;
	}
	t->file = m;
	t->refs = sizeof(lights) / sizeof(lights[0]);
	for (uint32_t i = 0; i < t->refs; i++) {
		camera_sensor_sees(s, lights[i], &t->ref[i][0], &t->ref[i][1]);
		t->ref[i][2] = lights[i];
	}
	t->ccm.lights = 1;                      /* the same however dark the scene is */
	t->ccm.light[0].lux_to = 1000;
	t->ccm.light[0].ccts = TUNE_CCTS;
	for (int i = 0; i < TUNE_CCTS; i++) {
		if (!camera_sensor_matrix(s, matrices[i], m + 9 * i)) {
			free(m);
			free(t);
			return NULL;
		}
		t->ccm.light[0].cct_from[i] = t->ccm.light[0].cct_to[i] = matrices[i];
		t->ccm.light[0].v[i] = m + 9 * i;
	}
	return t;
}
