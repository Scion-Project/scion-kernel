/* SPDX-License-Identifier: MIT-0 */
/* What camera_tuning.h says. */
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "camera_factory.h"
#include "camera_fast.h"
#include "camera_say.h"
#include "camera_sensor.h"
#include "camera_tuning.h"
#include "scion_bootline.h"

#define say hakios_camera_say

/*
 * The scene's light as the cameras' tuning measures it (Qualcomm's lux index, higher is darker): about
 * 46 a doubling of exposure times gain, 197 at a 33 ms exposure and 1x -- the black level's ranges in
 * the tuning of the wide camera pair lux indexes with gains, 195-200 with 1-1.1x and 380-385 with
 * 15.9-16x, at the longest exposure a frame at 30 a second allows.
 */
float
camera_lux_index(const struct isp *isp, const struct hakios_camera_frame *f)
{
	double exposure = f->exposure_lines * (double)f->line_ns / 1e9 * f->gain / f->gain_unity * isp->digital;

	return (float)((isp->loops != NULL ? isp->loops : &isp_loops_usual)->lux_first + 46 * log2(exposure > 1e-6 ? exposure / 0.0333 : 1e-6 / 0.0333));
}

/*
 * The light's colour temperature: where the white balance is on the line of the tuning's reference
 * lights; without them, guessed from how much more the blue is raised than the red, by what is typical of a phone's sensor --
 * blue's gain over red's about 0.8 in daylight (6500 K), 1.3 under a fluorescent tube (4000 K), 2 under
 * a filament lamp (2850 K) -- between those on the logarithm of the ratio, and no further.
 */
float
camera_colour_temperature(const struct isp *isp)
{
	static const float ratio[3] = { 0.8f, 1.3f, 2.0f }, kelvin[3] = { 6500, 4000, 2850 };
	float r = isp->wb[0] > 0 ? isp->wb[2] / isp->wb[0] : 1, cct = isp_cct(isp);

	if (cct > 0) {
		return cct;     /* (by the tuning's reference lights) */
	}

	if (r <= ratio[0]) {
		return kelvin[0];
	}
	for (int i = 1; i < 3; i++) {
		if (r <= ratio[i]) {
			float t = logf(r / ratio[i - 1]) / logf(ratio[i] / ratio[i - 1]);

			return kelvin[i - 1] + t * (kelvin[i] - kelvin[i - 1]);
		}
	}
	return kelvin[2];
}

/*
 * the sensor's colour tuning, when the image has one (fw/camera-<sensor>.isp, tools/camtuning.py): /redwood/fw on iOS 16.5,
 * HAKIOS_CAMERA_FW where the build says (iOS 27: tools/ios27/camera/build.sh)
 */
#ifndef HAKIOS_CAMERA_FW
#define HAKIOS_CAMERA_FW "/redwood/fw"
#endif
static void
load_numbered(struct isp *isp, uint32_t sensor)
{
	static const char *const names[] = { "ov02b10", "s5khm2sd", "ov16a1q", "s5k4h7", "s5k3m3" };
	/*
	 * The same numbers on the Galaxy S9 / S9+ (hakios.exynos_camera.c: 1 the rear S5K2L3, 2 the front S5K3H1, 4 Star2's
	 * telephoto S5K3M3): their tunings are made from Samsung's own setfiles and RTA (tools/camtuning-exynos.py), tried when
	 * the POCO's name has none.
	 */
	static const char *const s9_names[] = { NULL, "s5k2l3", "s5k3h1", NULL, "s5k3m3" };
	char path[96];

	if (sensor >= sizeof(names) / sizeof(names[0])) {
		return;
	}
	snprintf(path, sizeof(path), HAKIOS_CAMERA_FW "/camera-%s.isp", names[sensor]);
	if (access(path, R_OK) != 0 && s9_names[sensor] != NULL) {
		char s9[96];

		snprintf(s9, sizeof(s9), HAKIOS_CAMERA_FW "/camera-%s.isp", s9_names[sensor]);
		if (access(s9, R_OK) == 0) {
			memcpy(path, s9, sizeof(path));
		}
	}
	if (isp_load_tuning(isp, path)) {
		say("the %s's colour tuning from %s: %u colour matrices' lights, %u lens shadings'", names[sensor], path,
		    isp->tuning->ccm.lights, isp->tuning->lsc.lights);
	} else {
		say("no colour tuning for the %s (%s): no colour matrix, no lens shading", names[sensor], path);
		isp_set_ccm(isp, (const float[9]){ 1, 0, 0, 0, 1, 0, 0, 0, 1 });
		isp->lsc.on = false;
	}
}

/* what the raw frames say of each camera's shading: for as long as the program runs, whichever stream they were for */
static struct camera_shading shadings[5];
static pthread_mutex_t shadings_lock = PTHREAD_MUTEX_INITIALIZER;        /* (each stream has a thread of its own) */

/* the module's own lights and shading, where the kernel has them: which of them were taken is said, none of the numbers */
static void
load_factory(struct isp *isp, const struct camera_sensor *s, const struct hakios_camera_frame *f)
{
	struct camera_factory c;
	unsigned taken = 0;

	if (camera_factory_read(f, &c)) {
		taken = camera_factory_tune(isp->tuning, &c, f);
		say("the %s's factory measurements: its lights %s, its shading %s", s->name, taken & 1 ? "taken" : c.white_good ?
		    "too far from the model's, not taken" : "none", taken & 2 ? "taken" : c.grid_is ? "not taken" : "none");
	}
	pthread_mutex_lock(&shadings_lock);
	if ((taken & 2) != 0 && shadings[s->sensor].judged && shadings[s->sensor].sum / shadings[s->sensor].weight < CAMERA_SHADING_LEAST) {
		isp->tuning->lsc.lights = 0;            /* (known from before) */
	}
	pthread_mutex_unlock(&shadings_lock);
}

static void
check_shading(struct isp *isp, const struct hakios_camera_frame *f, const uint8_t *raw)
{
	const struct camera_sensor *s = camera_sensor_find(f);
	unsigned views = 0;
	float part;

	if (s == NULL) {
		return;
	}
	pthread_mutex_lock(&shadings_lock);
	struct camera_shading *is = &shadings[s->sensor];

	/* four times a second: a view that is no other than the last does not count anyway */
	if (is->frames++ % 8 == 0 && camera_shading_see(is, isp->tuning, f, raw) && camera_shading_judge(is, &part)) {
		views = is->views;
	}
	pthread_mutex_unlock(&shadings_lock);
	if (views == 0) {
		return;
	}
	say("the %s's raw frames have %.2f of the module's shading, after %u views: %s", s->name, part, views,
	    part < CAMERA_SHADING_LEAST ? "not corrected any more" : "corrected");
	if (part < CAMERA_SHADING_LEAST) {
		isp->tuning->lsc.lights = 0;
		isp->lsc.on = false;
	}
}

void
camera_tune(struct isp *isp, const struct hakios_camera_frame *f, const uint8_t *raw, float lux, float cct)
{
	check_shading(isp, f, raw);
	isp_tune(isp, lux, cct);
}

/*
 * A sensor that says its number: its own file (tools/camtuning-dng.py makes one from a DNG of the same phone), else its row of
 * the table. cam_colour= says otherwise: 0 no colour matrix, as before the table; 2 the guess that is no sensor's own.
 */
static void
load_modelled(struct isp *isp, const struct hakios_camera_frame *f)
{
	const struct camera_sensor *s = camera_sensor_find(f);
	const long colour = scion_boot_arg_number("cam_colour", 1);
	/* cam_clean=0: the pictures with their noise and as soft as they come; 1: camera_clean.c's; 2: only the noise out */
	const long clean = scion_boot_arg_number("cam_clean", 1);
	const float was = isp_cct(isp), light = was > 0 ? was : 5000;   /* another camera's a moment ago, of the same scene; else a cloudy noon */
	char path[96];

	isp->lsc.on = false;
	isp->loops = s != NULL ? &s->loops : NULL;
	isp->noise = s != NULL && clean != 0 ? s->noise : NULL;
	isp->soft = clean == 2;
	isp->asked = false;                     /* (it was another camera's) */
	isp->digital = 1;
	if (s != NULL && colour == 1) {
		snprintf(path, sizeof(path), HAKIOS_CAMERA_FW "/camera-%s.isp", s->name);
		if (isp_load_tuning(isp, path)) {
			say("the %s's colour tuning from %s: %u colour matrices' lights, %u lens shadings'", s->name, path,
			    isp->tuning->ccm.lights, isp->tuning->lsc.lights);
			load_factory(isp, s, f);
			isp_awb_start(isp, light);
			return;
		}
		if ((isp->tuning = camera_sensor_tuning(s)) != NULL) {
			say("the %s's colours from its published matrices (no %s), not measured on this phone", s->name, path);
			load_factory(isp, s, f);
			isp_awb_start(isp, light);
			return;
		}
	}
	isp_drop_tuning(isp);
	if (colour == 0) {
		say("sensor %x, camera %u: no colour matrix (cam_colour=0)", f->reserved[CAMERA_MODEL], f->sensor);
		isp_set_ccm(isp, (const float[9]){ 1, 0, 0, 0, 1, 0, 0, 0, 1 });
	} else {
		say("sensor %x, camera %u: a guessed colour matrix, no sensor's own", f->reserved[CAMERA_MODEL], f->sensor);
		isp_set_ccm(isp, camera_sensor_guess);
	}
}

void
camera_load_tuning(struct isp *isp, const struct hakios_camera_frame *f)
{
	/* cam_fast=0: camera_isp.c's pictures on every phone; 1: camera_fast.c's from a sensor that says its number; 2: from any */
	const long fast = scion_boot_arg_number("cam_fast", 1);

	isp->fast = fast == 2 || (fast == 1 && f->reserved[CAMERA_MODEL] != 0) ? isp_fast_nv12 : NULL;
	if (f->reserved[CAMERA_MODEL] != 0) {
		load_modelled(isp, f);
	} else {
		isp->loops = NULL;
		isp->noise = NULL;
		load_numbered(isp, f->sensor);
	}
}
