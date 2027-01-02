/*
 * libhakios.motion.dylib: CMMotionManager's device motion (attitude, gravity, heading) for an application on a phone
 * without Apple's motion coprocessor.
 *
 * iOS 16.5 takes this phone for an iPhone X, whose coprocessor does the fusion: CoreMotion waits for its results and an
 * application's deviceMotion stays nil, while the raw accelerometer, gyroscope and magnetometer arrive (inject.c's
 * services). Compass turns its dial by deviceMotion.heading and nothing else: the dial stood at 0 degrees.
 *
 * So the device-motion methods of CMMotionManager are replaced by ours, over a CMMotionManager of our own that reads the
 * raw three; motion_filter.h makes the attitude of them. The sensors run only while a manager's updates are on.
 * XTrueNorth gets the magnetic north too: the declination is not known here.
 */
#import <CoreMotion/CoreMotion.h>
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <os/lock.h>
#import "motion_filter.h"

#define RAW_INTERVAL    0.01    /* s; the hub's shortest for these is 5 ms */

static os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;        /* motion_filter.h's `now` is read and written under it */
static CMMotionManager *raw;
static NSOperationQueue *queue;
static NSHashTable *running;    /* the managers whose updates are on */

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
- (double)heading { return heading_told(_north, _q); }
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

/* what hangs on a manager while its updates are on: its timer, if it has a handler. Gone with the manager, released without a
 * stop: then the timer ends and the sensors too, if nobody else wants them */
@interface HakiosUpdates : NSObject {
@public
	dispatch_source_t timer;
}
@end

@implementation HakiosUpdates
- (void)dealloc
{
	if (timer != nil) {
		dispatch_source_cancel(timer);
	}
	/* (later: the manager may not have left `running` yet, and updates() may hold it) */
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
		@synchronized (running) {
			sensors(running.allObjects.count != 0);
		}
	});
}
@end

/* a manager's updates on (with a handler: every interval, on its queue) or off; at most one timer a manager */
static const void *UPDATES = &UPDATES;

static void
updates(CMMotionManager *self, bool on, NSOperationQueue *to, CMDeviceMotionHandler handler)
{
	@synchronized (running) {
		HakiosUpdates *u = on ? [HakiosUpdates new] : nil;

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

			u->timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0));
			dispatch_source_set_timer(u->timer, dispatch_time(DISPATCH_TIME_NOW, (int64_t)ns), ns, ns / 10);
			dispatch_source_set_event_handler(u->timer, ^{
				CMDeviceMotion *m = latest();

				if (m != nil) {
					[to addOperationWithBlock:^{ call(m, nil); }];
				}
			});
			dispatch_resume(u->timer);
		}
		objc_setAssociatedObject(self, UPDATES, u, OBJC_ASSOCIATION_RETAIN);    /* (the one before goes, and its timer) */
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
