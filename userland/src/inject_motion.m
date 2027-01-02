/*
 * libhakios.motion.dylib: CMMotionManager's device motion (attitude, gravity, heading) for an application on a phone
 * without Apple's motion coprocessor.
 *
 * iOS 16.5 takes this phone for an iPhone X, whose coprocessor does the fusion: CoreMotion waits for its results and an
 * application's deviceMotion stays nil, while the raw accelerometer, gyroscope and magnetometer arrive (inject.c's
 * services). Compass turns its dial by deviceMotion.heading and nothing else: the dial stood at 0 degrees.
 *
 * So the device-motion methods of CMMotionManager are replaced by ours, over a CMMotionManager of our own that reads the
 * raw three. The filter is a complementary one: the gyroscope turns the attitude, the accelerometer pulls it upright and
 * the magnetometer pulls it to the north, both slowly. The sensors run only while a manager's updates are on.
 *
 * Frames: body is iOS's (x right, y to the top, z out of the glass); the reference has z up and x to the magnetic north
 * (y is west). XTrueNorth gets the magnetic north too: the declination is not known here.
 */
#import <CoreMotion/CoreMotion.h>
#import <Foundation/Foundation.h>
#import <math.h>
#import <objc/runtime.h>
#import <os/lock.h>

#define RAW_INTERVAL    0.01    /* s; the hub's shortest for these is 5 ms */
#define UPRIGHT_GAIN    2.0     /* 1/s */
#define NORTH_GAIN      1.0     /* 1/s */
#define NORTH_FAST      6.0     /* 1/s, in the first FAST_S seconds: the hub's own calibration is still moving */
#define FAST_S          2.0
#define FIELD_MIN_UT    2.0     /* a horizontal field below this says nothing about the north */

typedef struct { double x, y, z; } vec;
typedef struct { double x, y, z, w; } quat;

static vec cross(vec a, vec b) { return (vec){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
static double dot(vec a, vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static vec scale(vec a, double k) { return (vec){ a.x * k, a.y * k, a.z * k }; }
static vec unit(vec a) { double n = sqrt(dot(a, a)); return n > 1e-9 ? scale(a, 1 / n) : (vec){ 0, 0, 1 }; }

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

static os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;
static struct {
	bool made, north;       /* q has its first value; and its first north */
	quat q;
	vec acc, rate, field;
	double at, since;
} now;

static CMMotionManager *raw;
static NSOperationQueue *queue;
static NSHashTable *running;    /* the managers whose updates are on */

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
	if (!now.made || now.north) {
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
	now.at = at;
	if (!now.made || dt <= 0 || dt > 0.25) {
		return;
	}
	if (n > 0.8 && n < 1.2) {
		vec e = cross(scale(now.acc, -1 / n), turned_back(now.q, (vec){ 0, 0, 1 }));

		w = (vec){ w.x + e.x * UPRIGHT_GAIN, w.y + e.y * UPRIGHT_GAIN, w.z + e.z * UPRIGHT_GAIN };
	}
	now.q = normed(times(now.q, (quat){ w.x * dt / 2, w.y * dt / 2, w.z * dt / 2, 1 }));
	if (now.north) {
		vec r = turned(now.q, now.field);

		if (hypot(r.x, r.y) >= FIELD_MIN_UT) {
			double gain = at - now.since < FAST_S ? NORTH_FAST : NORTH_GAIN;

			now.q = about_up(now.q, -atan2(r.y, r.x) * gain * dt);
		}
	}
}

static void
sensors(bool on)
{
	if (on == (raw.gyroActive != NO)) {
		return;
	}
	if (!on) {
		[raw stopGyroUpdates];
		[raw stopAccelerometerUpdates];
		[raw stopMagnetometerUpdates];
		return;
	}
	os_unfair_lock_lock(&lock);
	now = (typeof(now)){ .q = { 0, 0, 0, 1 } };
	os_unfair_lock_unlock(&lock);
	raw.accelerometerUpdateInterval = raw.gyroUpdateInterval = raw.magnetometerUpdateInterval = RAW_INTERVAL;
	[raw startAccelerometerUpdatesToQueue:queue withHandler:^(CMAccelerometerData *d, NSError *e) {
		if (d != nil) {
			CMAcceleration a = d.acceleration;

			os_unfair_lock_lock(&lock);
			on_acc((vec){ a.x, a.y, a.z });
			os_unfair_lock_unlock(&lock);
		}
	}];
	[raw startMagnetometerUpdatesToQueue:queue withHandler:^(CMMagnetometerData *d, NSError *e) {
		if (d != nil) {
			CMMagneticField m = d.magneticField;

			os_unfair_lock_lock(&lock);
			on_field((vec){ m.x, m.y, m.z });
			os_unfair_lock_unlock(&lock);
		}
	}];
	[raw startGyroUpdatesToQueue:queue withHandler:^(CMGyroData *d, NSError *e) {
		if (d != nil) {
			CMRotationRate w = d.rotationRate;

			os_unfair_lock_lock(&lock);
			on_rate((vec){ w.x, w.y, w.z }, d.timestamp);
			os_unfair_lock_unlock(&lock);
		}
	}];
}

@interface CMAttitude (Private)
- (id)initWithQuaternion:(CMQuaternion)q;
@end

@interface HakiosDeviceMotion : CMDeviceMotion {
@public
	quat _q;
	vec _acc, _rate, _field;
	double _at;
	bool _north;
}
@end

@implementation HakiosDeviceMotion
- (CMAttitude *)attitude
{
	CMQuaternion q = { _q.w, _q.x, _q.y, _q.z };    /* this initializer's order: w first */

	return [CMAttitude instancesRespondToSelector:@selector(initWithQuaternion:)] ?
	    [[CMAttitude alloc] initWithQuaternion:q] : nil;
}
- (CMRotationRate)rotationRate { return (CMRotationRate){ _rate.x, _rate.y, _rate.z }; }
- (CMAcceleration)gravity
{
	vec g = turned_back(_q, (vec){ 0, 0, -1 });

	return (CMAcceleration){ g.x, g.y, g.z };
}
- (CMAcceleration)userAcceleration
{
	vec g = turned_back(_q, (vec){ 0, 0, -1 });

	return (CMAcceleration){ _acc.x - g.x, _acc.y - g.y, _acc.z - g.z };
}
- (CMCalibratedMagneticField)magneticField
{
	return (CMCalibratedMagneticField){ { _field.x, _field.y, _field.z },
	    _north ? CMMagneticFieldCalibrationAccuracyMedium : CMMagneticFieldCalibrationAccuracyUncalibrated };
}
- (int)magneticFieldCalibrationLevel { return _north ? 1 : 0; }
- (double)heading { return _north ? heading_of(_q) : 0; }
- (CMDeviceMotionSensorLocation)sensorLocation { return CMDeviceMotionSensorLocationDefault; }
- (NSTimeInterval)timestamp { return _at; }
- (id)copyWithZone:(NSZone *)zone { return self; }
- (NSString *)description
{
	return [NSString stringWithFormat:@"HakiosDeviceMotion heading %.1f quaternion %.3f %.3f %.3f %.3f @ %.3f", self.heading, _q.x,
	    _q.y, _q.z, _q.w, _at];
}
@end

static CMDeviceMotion *
latest(void)
{
	HakiosDeviceMotion *m = nil;

	os_unfair_lock_lock(&lock);
	if (now.made && now.at != 0) {
		m = [HakiosDeviceMotion new];
		m->_q = now.q;
		m->_acc = now.acc;
		m->_rate = now.rate;
		m->_field = now.field;
		m->_at = now.at;
		m->_north = now.north;
	}
	os_unfair_lock_unlock(&lock);
	return m;
}

/* a manager's updates on (with a handler: every interval, on its queue) or off; at most one timer a manager */
static const void *TIMER = &TIMER;

static void
updates(CMMotionManager *self, bool on, NSOperationQueue *to, CMDeviceMotionHandler handler)
{
	@synchronized (running) {
		dispatch_source_t timer = objc_getAssociatedObject(self, TIMER);

		if (timer != nil) {
			dispatch_source_cancel(timer);
			objc_setAssociatedObject(self, TIMER, nil, OBJC_ASSOCIATION_RETAIN);
		}
		if (on) {
			[running addObject:self];
		} else {
			[running removeObject:self];
		}
		sensors(running.allObjects.count != 0);
		if (on && to != nil && handler != nil) {
			double every = self.deviceMotionUpdateInterval;
			uint64_t ns = (uint64_t)((every < 0.01 ? 0.01 : every) * NSEC_PER_SEC);
			CMDeviceMotionHandler call = [handler copy];

			timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0));
			dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, (int64_t)ns), ns, ns / 10);
			dispatch_source_set_event_handler(timer, ^{
				CMDeviceMotion *m = latest();

				if (m != nil) {
					[to addOperationWithBlock:^{ call(m, nil); }];
				}
			});
			objc_setAssociatedObject(self, TIMER, timer, OBJC_ASSOCIATION_RETAIN);
			dispatch_resume(timer);
		}
	}
}

static BOOL
is_on(CMMotionManager *self)
{
	@synchronized (running) {
		return [running containsObject:self];
	}
}

static void
replace(NSString *name, id block)
{
	Method m = class_getInstanceMethod([CMMotionManager class], NSSelectorFromString(name));

	if (m != NULL) {
		method_setImplementation(m, imp_implementationWithBlock(block));
	}
}

__attribute__((constructor)) static void
motion_start(void)
{
	@autoreleasepool {
		running = [NSHashTable weakObjectsHashTable];
		queue = [NSOperationQueue new];
		queue.maxConcurrentOperationCount = 1;
		queue.qualityOfService = NSQualityOfServiceUserInteractive;
		raw = [CMMotionManager new];
		replace(@"isDeviceMotionAvailable", ^BOOL(CMMotionManager *s) { return YES; });
		replace(@"isDeviceMotionActive", ^BOOL(CMMotionManager *s) { return is_on(s); });
		replace(@"deviceMotion", ^id(CMMotionManager *s) { return is_on(s) ? latest() : nil; });
		replace(@"startDeviceMotionUpdates", ^(CMMotionManager *s) { updates(s, true, nil, nil); });
		replace(@"startDeviceMotionUpdatesToQueue:withHandler:", ^(CMMotionManager *s, NSOperationQueue *q, CMDeviceMotionHandler h) {
			updates(s, true, q, h); });
		replace(@"startDeviceMotionUpdatesUsingReferenceFrame:", ^(CMMotionManager *s, CMAttitudeReferenceFrame f) {
			updates(s, true, nil, nil); });
		replace(@"startDeviceMotionUpdatesUsingReferenceFrame:toQueue:withHandler:", ^(CMMotionManager *s, CMAttitudeReferenceFrame f,
		    NSOperationQueue *q, CMDeviceMotionHandler h) { updates(s, true, q, h); });
		replace(@"stopDeviceMotionUpdates", ^(CMMotionManager *s) { updates(s, false, nil, nil); });
	}
}
