/*
 * hakios.exynos_camera_rear_internal.h: what the three files of the Galaxy S9's rear camera driver share, and nothing
 * else includes. hakios.exynos_camera_rear.c's head comment says what the driver does.
 *
 * The files, and what each owns (a variable used by one file only is static there):
 *   hakios.exynos_camera_rear.c        what the rear camera's driver does (the head comment), its supplies on the
 *                                      S2MPB03 (and the S2MPB02's OIS rails), pins, clock (CIS_CLK0), bus, power-up,
 *                                      ID and power-down, and the entry points the S9's driver calls
 *                                      (hakios_s9rear_setup, _map, _look, _up, _down, _bus)
 *   hakios.exynos_camera_rear_mode.c   the S5K2L3's register tables (its reset, global and 2016 x 1512 tables) and
 *                                      the mode written from them (hakios_s9rear_mode)
 *   hakios.exynos_camera_rear_lens.c   the rear lens's stabiliser (the OIS MCU) and two-stop iris on their bus,
 *                                      kern.hakios.ois and kern.hakios.aperture, and the entry points
 *                                      hakios_s9rear_lens_bus, _lens_up, _lens_down, _poll
 *
 * Every symbol one file gives another is linked as hakios_s9rear2l3_<name> (S9REAR_SYM), so that the short names (say,
 * sensor_bus, powered) take no name of the kernel's nor of the front camera's files. Every function's body and their
 * order are hakios.exynos_camera_rear.c's as it was one file (tools/camera-seq/split-check.py).
 */
#ifndef HAKIOS_EXYNOS_CAMERA_REAR_INTERNAL_H
#define HAKIOS_EXYNOS_CAMERA_REAR_INTERNAL_H

#define S9REAR_SYM_STR2(x)	#x
#define S9REAR_SYM_STR(x)	S9REAR_SYM_STR2(x)
#define S9REAR_SYM(name)	__asm__(S9REAR_SYM_STR(__USER_LABEL_PREFIX__) "hakios_s9rear2l3_" #name)

#define GPC0                    0x060           /* PERIC1: the sensor's bus, pins 0 and 1 */

/* the state one file keeps and others read or write (each defined in the file named) */
/* hakios.exynos_camera_rear.c */
extern struct hakios_hsi2c sensor_bus S9REAR_SYM(sensor_bus);
extern int (*say)(const char *, ...) S9REAR_SYM(say);
extern uint32_t cam_rear S9REAR_SYM(cam_rear);
extern uint32_t cam_rear_ois S9REAR_SYM(cam_rear_ois);
extern uint32_t cam_rear_ois_mode S9REAR_SYM(cam_rear_ois_mode);
extern uint32_t cam_rear_ap S9REAR_SYM(cam_rear_ap);
extern uint8_t sensor_addr S9REAR_SYM(sensor_addr);
extern bool looked S9REAR_SYM(looked);
extern bool powered S9REAR_SYM(powered);
/* hakios.exynos_camera_rear_lens.c */
extern struct hakios_hsi2c lens_bus S9REAR_SYM(lens_bus);

/* the functions one file calls in another */

#endif /* HAKIOS_EXYNOS_CAMERA_REAR_INTERNAL_H */
