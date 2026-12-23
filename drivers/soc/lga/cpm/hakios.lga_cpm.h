/*
 * The Tensor G5's power-management processor (the CPM), as the kernel's other drivers ask it (hakios.lga_cpm.c): a
 * subsystem's power, and the resets and clocks of the blocks inside one. Each returns NULL when the CPM has done it,
 * else why not, as a sentence for the log; without lga_cpm=3 on the command line nothing is asked and the sentence
 * says so. They sleep: not for interrupt context.
 */
#ifndef _HAKIOS_LGA_CPM_H_
#define _HAKIOS_LGA_CPM_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.cpm_pmic.h"
#include "hakios.cpm_speed.h"

/* subsystem: hakios.cpm_msg.h's CPM_SS_*; state: the CPM's own word (see hakios.cpm_ops.h) */
const char *hakios_lga_cpm_power_get(uint8_t subsystem, uint32_t *state);
const char *hakios_lga_cpm_power_set(uint8_t subsystem, bool on);
/* group: CPM_PD_*; id: the domain's number in it (the device tree's subdomain-id) */
const char *hakios_lga_cpm_domain(uint8_t group, uint8_t id, bool on);
/* block: the device tree's lpcm-id; id: the reset's or clock's number in it */
const char *hakios_lga_cpm_reset(uint8_t block, uint8_t id, bool released);
const char *hakios_lga_cpm_clock(uint8_t block, uint8_t id, bool running);
/* the cameras' front end at its fastest */
const char *hakios_lga_cpm_ispfe_fast(void);
/* whether the CPM may stop the clock by itself while nothing needs it */
const char *hakios_lga_cpm_clock_auto(uint8_t block, uint8_t id, bool allowed);

/* the power-management chips, reading only (hakios.cpm_pmic.h): is a supply on, how is one of their pads */
const char *hakios_lga_cpm_rail_is_on(uint16_t rail, bool *on);
const char *hakios_lga_cpm_pmic_pad(uint16_t pad, struct cpm_pmic_pad *state);
/* ... and those that may be set. Bluetooth's two pads (hakios.cpm_bt_pad.h's CPM_BT_PAD_*), with lga_bt_power=1 besides */
const char *hakios_lga_cpm_bt_pad(uint16_t pad, bool high);
/* the USB repeater's two supplies (hakios.cpm_rail_on.h) turned on, if they are off and set to their stock voltage. A write to
 * the PMIC: the caller has an argument of its own for it (lga_usbc=3) */
const char *hakios_lga_cpm_usb_rails_on(void);
/* the sensors' two supplies (the same file), reading only */
const char *hakios_lga_cpm_sensor_rails(bool *on_1v8, bool *on_3v3);
/*
 * ... and turned on, if they are off and set to their stock voltage. A write to the PMIC: a caller has an argument of its
 * own on the command line for it (lga_sensors_power=1). There is no way to turn them off: they have two users
 */
const char *hakios_lga_cpm_sensor_rails_on(void);
/* the cameras' (hakios.cpm_cam.h), with lga_cam_power=1 besides: a pad (CPM_CAM_PAD_*), the 1.85 V supply, a sensor's clock */
const char *hakios_lga_cpm_cam_pad(uint16_t pad, bool high);
const char *hakios_lga_cpm_cam_io(bool on);
const char *hakios_lga_cpm_cam_mclk(unsigned mclk, bool running);

/* temperatures, reading only (hakios.cpm_thermal.h): a zone of the chip in whole degrees (*off: refused because that part
 * of the chip is off or its sensor sleeps, which is no failure), a thermistor of the board as a share of 65536; how often the CPM
 * has said, since the start, that it changed the CPU's highest clocks by itself */
const char *hakios_lga_cpm_temperature(uint8_t zone, uint16_t *celsius, bool *off);
uint32_t hakios_lga_cpm_caps(void);
const char *hakios_lga_cpm_thermistor(uint8_t ntc, uint16_t *share);
/* ... and the two things that may be told (hakios.cpm_thermal_set.h): have the thermistors measured, with lga_thermal=3 besides;
 * a zone's stock settings, with lga_thermal=4 */
const char *hakios_lga_cpm_thermistors_on(void);
const char *hakios_lga_cpm_thermal_stock(uint8_t zone);

/* the speeds of the clock domains named in t[] (hakios.cpm_speed.h), reading only; found says which of them the CPM has */
const char *hakios_lga_cpm_speed_tables(struct cpm_speed_table *t, uint32_t n);

#endif /* _HAKIOS_LGA_CPM_H_ */
