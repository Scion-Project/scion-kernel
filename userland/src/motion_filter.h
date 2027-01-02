/* SPDX-License-Identifier: MIT-0 */
/*
 * motion_filter.h: the attitude and the heading from the raw accelerometer, gyroscope and magnetometer; inject_motion.m's
 * filter, in plain C so that it is tested on a computer (tools/motion-filter-test.sh). The caller holds the lock.
 *
 * A complementary filter: the gyroscope turns the attitude, the accelerometer pulls it upright and the magnetometer pulls it
 * to the north, both slowly.
 *
 * Frames: body is iOS's (x right, y to the top, z out of the glass); the reference has z up and x to the magnetic north
 * (y is west).
 */
#ifndef HAKIOS_MOTION_FILTER_H
#define HAKIOS_MOTION_FILTER_H
#include <math.h>
#include <stdbool.h>

#define UPRIGHT_GAIN    2.0     /* 1/s */
#define NORTH_GAIN      1.0     /* 1/s */
#define NORTH_FAST      6.0     /* 1/s, in the first FAST_S seconds: the hub's own calibration is still moving */
#define FAST_S          2.0
#define FIELD_MIN_UT    2.0     /* a horizontal field below this says nothing about the north */
#define FIELD_OLD_S     0.5     /* a field older than this pulls no more: the magnetometer has stopped */
#define GAP_S           0.25    /* no turn for so long (the application was suspended): the attitude is taken anew */

typedef struct { double x, y, z; } vec;
typedef struct { double x, y, z, w; } quat;

static vec cross(vec a, vec b) { return (vec){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
static double dot(vec a, vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static vec scale(vec a, double k) { return (vec){ a.x * k, a.y * k, a.z * k }; }

static quat
times(quat a, quat b)
{
	return (quat){ a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
	    a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}

static quat
normed(quat q)
{
	double n = sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);

	return n > 1e-9 ? (quat){ q.x / n, q.y / n, q.z / n, q.w / n } : (quat){ 0, 0, 0, 1 };
}

/* v of the body in the reference frame */
static vec
turned(quat q, vec v)
{
	vec u = { q.x, q.y, q.z }, t = scale(cross(u, v), 2), c = cross(u, t);

	return (vec){ v.x + q.w * t.x + c.x, v.y + q.w * t.y + c.y, v.z + q.w * t.z + c.z };
}

static vec turned_back(quat q, vec v) { return turned((quat){ -q.x, -q.y, -q.z, q.w }, v); }

/* the turn by `angle` about the reference's z, after q */
static quat about_up(quat q, double angle) { return normed(times((quat){ 0, 0, sin(angle / 2), cos(angle / 2) }, q)); }

/* the attitude whose up (in the body) is `up`, turned about it by nothing in particular */
static quat
upright(vec up)
{
	vec axis = cross(up, (vec){ 0, 0, 1 });
	double c = up.z;

	if (c < -0.9999) {
		return (quat){ 1, 0, 0, 0 };
	}
	return normed((quat){ axis.x, axis.y, axis.z, 1 + c });
}

/* degrees clockwise from the reference's x, of where the top points; held up, where the back looks */
static double
heading_of(quat q)
{
	vec top = turned(q, (vec){ 0, 1, 0 }), back = turned(q, (vec){ 0, 0, -1 });
	double w = (top.z - 0.5) / 0.35, h;

	w = w < 0 ? 0 : w > 1 ? 1 : w;
	h = -atan2(top.y * (1 - w) + back.y * w, top.x * (1 - w) + back.x * w) * 180 / M_PI;
	return h < 0 ? h + 360 : h;
}

static struct {
	bool made, north;       /* q has its first value; and its first north */
	quat q;
	vec acc, rate, field;
	double at, since, field_at;     /* the gyroscope's clock: its last turn, the first north, the last field; 0: none */
} now;

static void
on_acc(vec a)
{
	double n = sqrt(dot(a, a));

	now.acc = a;
	if (!now.made && n > 0.5 && n < 1.5) {
		now.q = upright(scale(a, -1 / n));
		now.made = true;
	}
}

static void
on_field(vec m)
{
	vec r;

	now.field = m;
	now.field_at = now.at;
	/* (the magnetometer may speak before the gyroscope: without a time FAST_S could not be counted) */
	if (!now.made || now.north || now.at == 0) {
		return;
	}
	r = turned(now.q, m);
	if (hypot(r.x, r.y) >= FIELD_MIN_UT) {
		now.q = about_up(now.q, -atan2(r.y, r.x));
		now.north = true;
		now.since = now.at;
	}
}

static void
on_rate(vec w, double at)
{
	double dt = at - now.at, n = sqrt(dot(now.acc, now.acc));

	now.rate = w;
	if (now.at != 0 && dt > GAP_S) {
		now.made = now.north = false;
	}
	now.at = at;
	if (!now.made || dt <= 0 || dt > GAP_S) {
		return;
	}
	if (n > 0.8 && n < 1.2) {
		vec e = cross(scale(now.acc, -1 / n), turned_back(now.q, (vec){ 0, 0, 1 }));

		w = (vec){ w.x + e.x * UPRIGHT_GAIN, w.y + e.y * UPRIGHT_GAIN, w.z + e.z * UPRIGHT_GAIN };
	}
	now.q = normed(times(now.q, (quat){ w.x * dt / 2, w.y * dt / 2, w.z * dt / 2, 1 }));
	if (now.north && at - now.field_at < FIELD_OLD_S) {
		vec r = turned(now.q, now.field);

		if (hypot(r.x, r.y) >= FIELD_MIN_UT) {
			double gain = at - now.since < FAST_S ? NORTH_FAST : NORTH_GAIN;

			now.q = about_up(now.q, -atan2(r.y, r.x) * gain * dt);
		}
	}
}

/* what `heading` says: negative without a north, as Apple's documentation has it for a heading that is not valid */
static double heading_told(bool north, quat q) { return north ? heading_of(q) : -1; }

#endif
