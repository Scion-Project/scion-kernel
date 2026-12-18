/*
 * SPDX-License-Identifier: MIT-0
 * cl-probe: asks CoreLocation for locations the way an app does and says what locationd gave, without the position:
 * for each location its accuracy, its age and whether it is scion-gnssd -T's test point; at the end the counts.
 * It shows whether a fix the provider sent got through locationd to apps.
 *
 *   cl-probe [-t SECONDS] [-E] [-A] [-C]
 *     -t   how long to listen (default 60; 0: not at all)
 *     -E   first turn Location Services on, as Settings' switch does (CLLocationManager's setLocationServicesEnabled:,
 *          which locationd allows to a holder of com.apple.locationd.bigswitch); if locationd still says off, its
 *          LocationServicesEnabledIn8.0 preference is set (com.apple.locationd, for root and mobile), which it reads
 *          at its next start
 *     -A   authorize its own bundle id, com.scion.cl-probe, as Settings' per-app switch does (CLLocationManager's
 *          setAuthorizationStatus:forBundleIdentifier:, allowed to com.apple.locationd.authorizeapplications): a tool has
 *          no app to answer the prompt
 *     -C   look through locationd's cache (CACHE_PLIST, where it keeps its last locations) for entries with a latitude
 *          and a longitude and say, for each, its key path and whether it is the test point; nothing else of it
 */
#import <CoreLocation/CoreLocation.h>
#import <Foundation/Foundation.h>
#import <objc/message.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define TEST_LAT 0.5                    /* scion-gnssd.c's TEST_LAT, TEST_LON */
#define TEST_LON 0.5
#define BUNDLE_ID @"com.scion.cl-probe"
#define CACHE_PLIST @"/private/var/root/Library/Caches/locationd/cache.plist"

static unsigned n_loc, n_test, n_err;
static double best = -1;

static unsigned n_cached, n_cached_test;

static NSNumber *
number_for(NSDictionary *d, NSString *part)
{
	for (id k in d)
		if ([k isKindOfClass:[NSString class]] && [k rangeOfString:part options:NSCaseInsensitiveSearch].location != NSNotFound &&
		    [d[k] isKindOfClass:[NSNumber class]])
			return d[k];
	return nil;
}

static void
walk_cache(id o, NSString *path)
{
	if ([o isKindOfClass:[NSDictionary class]]) {
		NSNumber *la = number_for(o, @"lat"), *lo = number_for(o, @"lon");

		if (la != nil && lo != nil) {
			bool at_test = fabs(la.doubleValue - TEST_LAT) < 0.001 && fabs(lo.doubleValue - TEST_LON) < 0.001;

			n_cached++;
			n_cached_test += at_test;
			printf("cached location at %s: at the test point: %s\n", path.UTF8String, at_test ? "yes" : "no");
		}
		for (id k in o) walk_cache(o[k], [path stringByAppendingFormat:@"/%@", k]);
	} else if ([o isKindOfClass:[NSArray class]]) {
		NSUInteger i = 0;

		for (id x in o) walk_cache(x, [path stringByAppendingFormat:@"[%lu]", (unsigned long)i++]);
	}
}

@interface Probe : NSObject <CLLocationManagerDelegate>
@end

@implementation Probe
- (void)locationManager:(CLLocationManager *)m didUpdateLocations:(NSArray<CLLocation *> *)locs
{
	(void)m;
	for (CLLocation *l in locs) {
		bool at_test = fabs(l.coordinate.latitude - TEST_LAT) < 0.001 && fabs(l.coordinate.longitude - TEST_LON) < 0.001;

		n_loc++;
		n_test += at_test;
		if (l.horizontalAccuracy > 0 && (best < 0 || l.horizontalAccuracy < best)) best = l.horizontalAccuracy;
		printf("location %u: accuracy %.0f m, vertical %.0f m, age %.1f s, at the test point: %s\n", n_loc,
		    l.horizontalAccuracy, l.verticalAccuracy, -l.timestamp.timeIntervalSinceNow, at_test ? "yes" : "no");
		fflush(stdout);
	}
}

- (void)locationManager:(CLLocationManager *)m didFailWithError:(NSError *)e
{
	(void)m;
	n_err++;
	printf("error: %s %ld\n", e.domain.UTF8String, (long)e.code);
	fflush(stdout);
}

- (void)locationManagerDidChangeAuthorization:(CLLocationManager *)m
{
	printf("authorization %d\n", (int)m.authorizationStatus);
	fflush(stdout);
}
@end

int
main(int argc, char **argv)
{
	double secs = 60;
	bool enable = false, authorize = false, cache = false;
	int c;

	setvbuf(stdout, NULL, _IOLBF, 0);
	while ((c = getopt(argc, argv, "t:EAC")) != -1) {
		if (c == 't') secs = atof(optarg);
		else if (c == 'E') enable = true;
		else if (c == 'A') authorize = true;
		else if (c == 'C') cache = true;
		else { fprintf(stderr, "usage: cl-probe [-t SECONDS] [-E] [-A] [-C]\n"); return 2; }
	}
	@autoreleasepool {
		Probe *p = [Probe new];
		CLLocationManager *m = nil;
		SEL eff = NSSelectorFromString(@"initWithEffectiveBundleIdentifier:");

		printf("location services %s\n", [CLLocationManager locationServicesEnabled] ? "on" : "OFF");
		if (enable) {
			SEL set = NSSelectorFromString(@"setLocationServicesEnabled:");

			if (![CLLocationManager respondsToSelector:set]) { printf("no setLocationServicesEnabled:\n"); return 1; }
			((void (*)(id, SEL, BOOL))objc_msgSend)([CLLocationManager class], set, YES);
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 2, false);
			printf("location services after -E: %s\n", [CLLocationManager locationServicesEnabled] ? "on" : "OFF");
			if (![CLLocationManager locationServicesEnabled]) {
				CFStringRef key = CFSTR("LocationServicesEnabledIn8.0"), dom = CFSTR("com.apple.locationd");

				for (int u = 0; u < 2; u++) {
					CFStringRef user = u == 0 ? CFSTR("root") : CFSTR("mobile");

					CFPreferencesSetValue(key, kCFBooleanTrue, dom, user, kCFPreferencesAnyHost);
					printf("%s: preference %s\n", u == 0 ? "root" : "mobile",
					    CFPreferencesSynchronize(dom, user, kCFPreferencesAnyHost) ? "set" : "NOT set");
				}
				printf("locationd reads it at its next start\n");
			}
		}
		if (authorize) {
			SEL set = NSSelectorFromString(@"setAuthorizationStatus:forBundleIdentifier:");

			if (![CLLocationManager respondsToSelector:set]) { printf("no setAuthorizationStatus:forBundleIdentifier:\n"); return 1; }
			((void (*)(id, SEL, BOOL, NSString *))objc_msgSend)([CLLocationManager class], set, YES, BUNDLE_ID);
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 2, false);
			printf("authorized %s\n", BUNDLE_ID.UTF8String);
		}
		if (cache) {
			NSDictionary *d = [NSDictionary dictionaryWithContentsOfFile:CACHE_PLIST];

			if (d == nil) printf("no cache at %s\n", CACHE_PLIST.UTF8String);
			walk_cache(d, @"");
			printf("cache: %u locations, %u at the test point\n", n_cached, n_cached_test);
		}
		if (secs <= 0) return 0;
		/* a command line tool has no bundle: it names its own (com.apple.locationd.effective_bundle) */
		if ([CLLocationManager instancesRespondToSelector:eff])
			m = ((id (*)(id, SEL, NSString *))objc_msgSend)([CLLocationManager alloc], eff, BUNDLE_ID);
		else
			m = [CLLocationManager new];
		printf("authorization %d at the start\n", (int)m.authorizationStatus);
		m.delegate = p;
		m.desiredAccuracy = kCLLocationAccuracyBest;
		m.distanceFilter = kCLDistanceFilterNone;
		[m startUpdatingLocation];
		CFRunLoopRunInMode(kCFRunLoopDefaultMode, secs, false);
		[m stopUpdatingLocation];
		printf("cl-probe: %u locations, %u at the test point, best accuracy %.0f m, %u errors\n", n_loc, n_test, best, n_err);
	}
	return n_loc > 0 ? 0 : 1;
}
