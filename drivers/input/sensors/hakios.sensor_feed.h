/* SPDX-License-Identifier: MIT-0 */
/*
 * From a phone's sensors to iOS: what every phone's driver does with a sample once it has one (hakios.sensor_feed.c). The
 * driver behind the samples is the "source": the Galaxy S9's sensor hub (drivers/input/ssp) or the Pixel 10's chips
 * (drivers/input/sensors/lga). A kernel can hold both; the phone it runs on has one.
 *
 * A sample goes two ways: to the kernel's own consumer, the HID services iOS reads (the fork's SweetHIDSensors.cpp, which
 * asks for it through hakios_ssp_tap()), and into /dev/hakios-sensors, which the screen's rotation reads. The units are
 * sys/hakios.sensors.h's, whichever phone it is.
 */
#ifndef _HAKIOS_SENSOR_FEED_H_
#define _HAKIOS_SENSOR_FEED_H_

#include <stdbool.h>
#include <stdint.h>
#include <sys/hakios.sensors.h>

#ifndef HAKIOS_SENSOR_RATE_OFF          /* the iOS 27 tree's sys/hakios.sensors.h does not have these yet */
struct hakios_sensor_rate {             /* one write() record; the same in userland/src/hakios.sensors.h */
	uint32_t type;                  /* HAKIOS_SENSOR_* */
	uint32_t period_ms;             /* HAKIOS_SENSOR_RATE_OFF, HAKIOS_SENSOR_RATE_BOOT, or 5-1000 */
};
#define HAKIOS_SENSOR_RATE_OFF  0
#define HAKIOS_SENSOR_RATE_BOOT 0xffffffffu
#endif

struct hakios_sensor_source {
	const char *who;                        /* what its lines in the log begin with */
	/*
	 * A program wants this HAKIOS_SENSOR_* (1 to 6) every period_ms from now on: 5 to 1000, HAKIOS_SENSOR_RATE_OFF or
	 * HAKIOS_SENSOR_RATE_BOOT, checked before. No lock of the feed's is held
	 */
	void (*rate)(uint32_t type, uint32_t period_ms);
	/* the last program closed the device: what programs asked for is over. The feed's lock is held: call nothing here */
	void (*rates_over)(void);
};

/* /dev/hakios-sensors, for this source. `source` has to stay where it is. Once */
void hakios_sensor_feed_make_device(const struct hakios_sensor_source *source);
/* one sample, to both; from one thread, with no lock held that the source's functions take */
void hakios_sensor_feed_post(const struct hakios_sensor_sample *sample);
/* samples the device's readers were too slow for, since the start */
uint32_t hakios_sensor_feed_lost(void);
/* who takes samples: the kernel's own consumer is there; a program has the device open */
bool hakios_sensor_feed_tapped(void);
bool hakios_sensor_feed_open(void);

#endif /* _HAKIOS_SENSOR_FEED_H_ */
