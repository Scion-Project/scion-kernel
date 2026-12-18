/*
 * SPDX-License-Identifier: MIT-0
 * cl-probe: asks CoreLocation for locations the way an app does and says what locationd gave, without the position:
 * for each location its accuracy, its age and whether it is scion-gnssd -T's test point; at the end the counts.
 * It shows whether a fix the provider sent got through locationd to apps.
 *
 *   cl-probe [-t SECONDS] (default 60)
 */
#import <CoreLocation/CoreLocation.h>
#import <Foundation/Foundation.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define TEST_LAT 0.5                    /* scion-gnssd.c's TEST_LAT, TEST_LON */
#define TEST_LON 0.5

static unsigned n_loc, n_test, n_err;
static double best = -1;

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
	int c;

	while ((c = getopt(argc, argv, "t:")) != -1) {
		if (c == 't') secs = atof(optarg);
		else { fprintf(stderr, "usage: cl-probe [-t SECONDS]\n"); return 2; }
	}
	@autoreleasepool {
		Probe *p = [Probe new];
		CLLocationManager *m = [CLLocationManager new];

		printf("location services %s\n", [CLLocationManager locationServicesEnabled] ? "on" : "OFF");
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
