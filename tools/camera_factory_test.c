/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/camera_factory_test.c: a module's factory measurements on their way into the picture (userland/src/camera_factory.c),
 * on this machine, with modules, walls and streets made up here. What it holds them to:
 *
 *   layout    the structure is the kernel's
 *   lights    the white balance's line goes through what the module sees, keeps its temperatures, and is left alone when the
 *             module's lights are too far from the model's to be believed
 *   shading   a white wall as this module darkens it comes out even, whichever way up the grid is, half size and cut
 *   raw       the raw frames' answer: all, none, or the wrong way, from walls and from streets; never from one view alone
 */
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "camera_factory.h"
#include "camera_sensor.h"
#include "hakios.lga_factory.h"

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

#define SAME(theirs, ours) _Static_assert(offsetof(struct lga_factory_facts, theirs) == offsetof(struct camera_factory, ours) && \
	sizeof(((struct lga_factory_facts *)0)->theirs) == sizeof(((struct camera_factory *)0)->ours), #theirs)
SAME(bytes, bytes);
SAME(model, model);
SAME(sensor, sensor);
SAME(whole_width, whole_width);
SAME(whole_height, whole_height);
SAME(white_good, white_good);
SAME(grid_is, grid_is);
SAME(white, white);
SAME(grid, grid);
_Static_assert(sizeof(struct lga_factory_facts) == sizeof(struct camera_factory), "their size");
_Static_assert(LGA_FACTORY_BRIGHTNESS == 1 && LGA_FACTORY_GAIN == 2, "what a grid is");

/* the light left at a place of the whole picture, -0.5 to 0.5 each way */
static double
fall(int colour, double x, double y)
{
	const double r = (x * 16 / 12 - 0.02) * (x * 16 / 12 - 0.02) + (y + 0.03) * (y + 0.03);

	return 1 / (1 + (colour == 0 ? 1.5 : colour == 3 ? 1.0 : 1.2) * r);
}

static struct camera_factory
module(const struct camera_sensor *s, uint32_t width, uint32_t height, bool gain, const float by[3][2])
{
	static const float kelvin[3] = { 5800, 4000, 3100 };
	struct camera_factory c = { .bytes = sizeof(c), .model = s->model, .sensor = s->sensor, .whole_width = width, .whole_height = height,
		.white_good = 1, .grid_is = gain ? 2 : 1 };

	for (int k = 0; k < 3; k++) {
		float red, blue;

		camera_sensor_sees(s, kelvin[k], &red, &blue);
		c.white[k][0] = (uint16_t)lrintf(1024 * red * by[k][0]);
		c.white[k][1] = (uint16_t)lrintf(1024 * blue * by[k][1]);
	}
	for (int i = 0; i < 4 * LSC_W * LSC_H; i++) {
		const int at = i % (LSC_W * LSC_H), colour = i / (LSC_W * LSC_H);
		const double v = fall(colour, at % LSC_W / 16.0 - 0.5, at / LSC_W / 12.0 - 0.5);

		c.grid[colour][at / LSC_W][at % LSC_W] = (uint16_t)lrint(gain ? 1000 / v : (colour == 1 ? 9000 : 8800) * v);
	}
	return c;
}

typedef double (*scene_fn)(double x, double y, unsigned seed);

static double
wall(double x, double y, unsigned seed)
{
	(void)x, (void)y;
	return seed % 2 ? 0.35 : 0.7;
}

/* squares, each its own brightness, 4 to 1, and a window's side */
static double
street(double x, double y, unsigned seed)
{
	const unsigned at = (unsigned)((x + 0.5) * 7) + 8 * (unsigned)((y + 0.5) * 5) + seed * 97;

	return 0.2 + 0.6 * (at * 2654435761u >> 24) / 255 + 0.1 * (x + 0.5) * (seed % 3);
}

/* a frame of the sensor's middle part; power: how the module's fall-off is in it, 1 as it is, 0 not at all */
static struct hakios_camera_frame
take(const struct camera_sensor *s, uint8_t **raw, uint32_t width, uint32_t height, double part_x, double part_y, scene_fn scene, unsigned seed, double power)
{
	struct hakios_camera_frame f = { .header_bytes = sizeof(f), .width = width, .height = height, .stride = width / 4 * 5, .format = 1, .black = 64,
		.bayer = seed & 3, .sensor = s->sensor, .reserved = { s->model } };
	float red, blue;

	camera_sensor_sees(s, 5000, &red, &blue);
	*raw = calloc(height, f.stride);
	for (uint32_t y = 0; y < height; y++) {
		for (uint32_t x = 0; x < width; x++) {
			const unsigned site = ((y & 1) * 2 + (x & 1)) ^ f.bayer;        /* 0 red, 1 its green, 2 blue's, 3 blue */
			const double u = ((x + 0.5) / width - 0.5), v = ((y + 0.5) / height - 0.5);
			const double is = scene(u, v, seed) * (power < 0 ? 0.35 : 1) * pow(fall((int)site, u * part_x, v * part_y), power) * (site == 0 ? red : site == 3 ? blue : 1);
			int n = (int)lrint(is * 959) + 64;
			uint8_t *four = *raw + (size_t)y * f.stride + x / 4 * 5;

			n = n > 1023 ? 1023 : n;
			four[x % 4] = (uint8_t)(n >> 2);
			four[4] = (uint8_t)(four[4] | (n & 3) << (x % 4 * 2));
		}
	}
	return f;
}

static const float plain[3][2] = { { 1, 1 }, { 1, 1 }, { 1, 1 } };

static void
test_lights(const struct camera_sensor *s)
{
	static const float kinds[][3][2] = { { { 1, 1 }, { 1, 1 }, { 1, 1 } }, { { 1.1f, 0.9f }, { 1.1f, 0.9f }, { 1.1f, 0.9f } },
		{ { 0.95f, 1.05f }, { 1.02f, 1 }, { 1.08f, 0.94f } } };
	static const float kelvin[3] = { 5800, 4000, 3100 };
	const struct hakios_camera_frame f = { .width = 2000, .height = 1500 };

	for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
		struct isp isp = { .wb = { 1, 1, 1 }, .tuning = camera_sensor_tuning(s) };
		struct camera_factory c = module(s, 4000, 3000, false, kinds[k]);
		const struct isp_tuning was = *isp.tuning;

		CHECK((camera_factory_tune(isp.tuning, &c, &f) & 1) == 1, "lights: %s, kind %zu not taken", s->name, k);
		for (int i = 0; i < 3; i++) {
			isp.wb[0] = 1024.0f / c.white[i][0];
			isp.wb[2] = 1024.0f / c.white[i][1];
			CHECK(fabsf(isp_cct(&isp) / kelvin[i] - 1) < 0.02f, "lights: %s, kind %zu: the module's %.0f K is %.0f K", s->name, k, kelvin[i],
			    isp_cct(&isp));
		}
		for (uint32_t i = 0; i < was.refs; i++) {
			const float at = was.ref[i][2], r = isp.tuning->ref[i][0] / was.ref[i][0], b = isp.tuning->ref[i][1] / was.ref[i][1];

			CHECK(isp.tuning->ref[i][2] == at, "lights: %s: a temperature moved", s->name);
			if (at > 5800 || at < 3100) {
				CHECK(fabsf(r - kinds[k][at < 3100 ? 2 : 0][0]) < 0.004f && fabsf(b - kinds[k][at < 3100 ? 2 : 0][1]) < 0.004f,
				    "lights: %s, kind %zu, %.0f K: %.3f %.3f of the model's", s->name, k, at, r, b);
			}
		}
		isp_drop_tuning(&isp);
	}
	for (int k = 0; k < 12; k++) {          /* one of the six numbers wrong, up or down */
		float by[3][2] = { { 1, 1 }, { 1, 1 }, { 1, 1 } };
		struct isp isp = { .tuning = camera_sensor_tuning(s) };
		const struct isp_tuning was = *isp.tuning;

		by[k / 4][k / 2 % 2] = k & 1 ? 1.4f : 0.7f;
		struct camera_factory c = module(s, 4000, 3000, false, by);
		CHECK((camera_factory_tune(isp.tuning, &c, &f) & 1) == 0 && memcmp(was.ref, isp.tuning->ref, sizeof(was.ref)) == 0,
		    "lights: %s: number %d far off, and believed", s->name, k);
		isp_drop_tuning(&isp);
	}
}

static void
test_shading(const struct camera_sensor *s, uint32_t whole_w, uint32_t whole_h, uint32_t width, uint32_t height, uint32_t half, bool gain)
{
	const struct camera_factory c = module(s, whole_w, whole_h, gain, plain);
	uint8_t *raw, out[34 * 26 * 4];
	const struct hakios_camera_frame f = take(s, &raw, width, height, (double)width * half / whole_w, (double)height * half / whole_h, wall, 1, 1);
	struct isp isp;
	int least[2] = { 255, 255 }, most[2] = { 0, 0 };

	isp_init(&isp);
	isp.tuning = camera_sensor_tuning(s);
	float red, blue;
	camera_sensor_sees(s, 5000, &red, &blue);
	isp.wb[0] = 1 / red;
	isp.wb[2] = 1 / blue;
	CHECK(camera_factory_tune(isp.tuning, &c, &f) == 3 && isp.tuning->lsc.lights == 1, "shading: %s not taken", s->name);
	isp_tune(&isp, 200, 5000);
	for (int on = 0; on < 2; on++) {
		isp.lsc.on = on != 0;
		isp_render_bgra(&isp, &f, raw, out, 34 * 4, 34, 26, 0, 26);
		for (int i = 0; i < 34 * 26; i++) {
			for (int k = 0; k < 3; k++) {
				least[on] = out[4 * i + k] < least[on] ? out[4 * i + k] : least[on];
				most[on] = out[4 * i + k] > most[on] ? out[4 * i + k] : most[on];
			}
		}
	}
	CHECK(most[0] - least[0] > 30, "shading: %s, %ux%u: there was none: %d to %d", s->name, width, height, least[0], most[0]);
	CHECK(most[1] - least[1] <= 4 && abs(most[1] - 160) <= 3, "shading: %s, %ux%u, %s: a wall is %d to %d", s->name, width, height,
	    gain ? "a gain" : "brightness", least[1], most[1]);
	isp_drop_tuning(&isp);
	free(raw);
}

static void
test_raw(const struct camera_sensor *s, scene_fn scene, double power, unsigned most_views)
{
	const struct camera_factory c = module(s, 1024, 768, false, plain);
	struct camera_shading seen = { 0 };
	struct isp_tuning *t = camera_sensor_tuning(s);
	bool known = false;
	float part = -9;
	unsigned n;

	CHECK(t != NULL, "raw: no tuning");
	for (n = 0; n < most_views && !known; n++) {
		uint8_t *raw;
		const struct hakios_camera_frame f = take(s, &raw, 512, 384, 1, 1, scene, n + 1, power);

		if (n == 0) {
			CHECK((camera_factory_tune(t, &c, &f) & 2) == 2, "raw: no grid");
		}
		CHECK(camera_shading_see(&seen, t, &f, raw) || scene == street, "raw: view %u does not count", n);
		CHECK(!camera_shading_see(&seen, t, &f, raw), "raw: the same view twice");
		known = camera_shading_judge(&seen, &part);
		CHECK(!known || !camera_shading_judge(&seen, &part), "raw: said twice");
		free(raw);
	}
	CHECK(known && n >= 3 && fabs(part - power) < 0.25, "raw: %s, %s with %.1f of it: %.2f after %u views", s->name, scene == wall ? "walls" : "streets",
	    power, part, n);
	free(t->file);
	free(t);
}

/* half of it white, or black: no answer */
static double
window(double x, double y, unsigned seed)
{
	return y < 0 ? 0.5 : seed == 1 ? 3 : 0.002 * (1 + x);
}

int
main(void)
{
	for (size_t i = 0; i < sizeof(camera_sensors) / sizeof(camera_sensors[0]); i++) {
		const struct camera_sensor *s = &camera_sensors[i];

		test_lights(s);
		test_shading(s, 1024, 768, 512, 384, 2, i & 1);
		test_shading(s, 1024, 768, 512, 384, 2, !(i & 1));
	}
	test_shading(&camera_sensors[2], 1052, 780, 1008, 756, 1, false);
	test_shading(&camera_sensors[2], 700, 600, 512, 384, 1, true);       /* cut to much less */
	for (int i = 0; i <= 2; i++) {
		test_raw(&camera_sensors[0], wall, 1 - i, 4);
		test_raw(&camera_sensors[3], street, 1 - i, 120);
	}
	for (unsigned seed = 1; seed <= 2; seed++) {
		const struct camera_factory c = module(&camera_sensors[0], 1024, 768, false, plain);
		struct camera_shading seen = { 0 };
		struct isp_tuning *t = camera_sensor_tuning(&camera_sensors[0]);
		uint8_t *raw;
		const struct hakios_camera_frame f = take(&camera_sensors[0], &raw, 512, 384, 1, 1, window, seed, 1);

		CHECK(!camera_shading_see(&seen, t, &f, raw), "raw: a tuning without a grid");
		(void)camera_factory_tune(t, &c, &f);
		CHECK(!camera_shading_see(&seen, t, &f, raw) && seen.views == 0, "raw: half a frame counts");
		free(raw);
		free(t->file);
		free(t);
	}
	for (unsigned order = 0; order < 4; order++) {          /* red and blue as white as can be: only green is asked */
		const struct camera_factory c = module(&camera_sensors[0], 1024, 768, false, plain);
		struct camera_shading seen = { 0 };
		struct isp_tuning *t = camera_sensor_tuning(&camera_sensors[0]);
		uint8_t *raw;
		const struct hakios_camera_frame f = take(&camera_sensors[0], &raw, 512, 384, 1, 1, wall, order, 1);

		for (uint32_t i = 0; i < f.width * f.height; i++) {
			const uint32_t x = i % f.width, y = i / f.width, site = ((y & 1) * 2 + (x & 1)) ^ f.bayer;

			if (site == 0 || site == 3) {
				raw[y * f.stride + x / 4 * 5 + x % 4] = 255;
			}
		}
		(void)camera_factory_tune(t, &c, &f);
		CHECK(f.bayer == order && camera_shading_see(&seen, t, &f, raw) && fabs(seen.sum / seen.weight - 1) < 0.1, "raw: order %u: not green", order);
		free(raw);
		free(t->file);
		free(t);
	}
	struct camera_factory none = { .bytes = sizeof(none) };
	struct isp_tuning *t = camera_sensor_tuning(&camera_sensors[0]);
	const struct hakios_camera_frame f = { .width = 2000, .height = 1500, .reserved = { 0x8e8 } };
	CHECK(camera_factory_tune(t, &none, &f) == 0 && t->lsc.lights == 0, "a module with nothing in it");
	CHECK(!camera_factory_read(&f, &none), "a kernel with nothing to say");
	none = module(&camera_sensors[0], 9000, 7000, false, plain);
	CHECK(camera_factory_tune(t, &none, &f) == 1, "a grid over a picture much larger than the frame");
	free(t->file);
	free(t);
	printf("camera_factory_test: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
