/* SPDX-License-Identifier: MIT-0 */
/*
 * What the USB link calls in other drivers and in the forks and that no header it may include declares: the log's tap, the
 * console's verbs in the drivers they are about, what is stopped before the run ends.
 */
#ifndef _HAKIOS_USB_PEERS_H_
#define _HAKIOS_USB_PEERS_H_

#include <stdbool.h>
#include <stdint.h>
#include <kern/kern_types.h>
#include <console/video_console.h>

uint32_t loader_log_tap_set(void (*tap)(char c), void (*history)(const char *text, uint32_t len));
void hakios_var_save_on_return(void);
void hakios_ufs_summary(const char *when, int how);     /* hakios.ufs.c (or the stub): ufs=3's summary */
void hakios_sta_console_scan(void);
void hakios_warm_console(const char *arg);    /* the warm restart: the iOS 27 fork's bsd/dev/starlte_warm.c */
void hakios_net_console_ip(void);            /* hakios.net.c */
void hakios_net_console_ping(const char *arg);
void hakios_net_console_dns(const char *arg);
void hakios_net_console_tcp(const char *arg);
void hakios_net_console_stat(void);
void hakios_net_console_names(const char *arg);
void hakios_input_console_touch(const char *arg);  /* hakios.input.c */
void hakios_input_console_button(const char *arg);
void hakios_abox_console(const char *arg);  /* sys/hakios.exynos_abox.h */
void hakios_cs47l93_console(const char *arg);       /* sys/hakios.cs47l93.h */
void hakios_ssp_console(const char *arg);    /* sys/hakios.sensors.h: the S9's sensor hub (shub=N) */
void hakios_adsp_stop(void);
void hakios_exynos_cpufreq_touch(void);  /* the governor's touch boost, as the touch screen's driver asks it */
kern_return_t kernel_thread_start(thread_continue_t continuation, void *parameter, thread_t *new_thread);
void thread_deallocate(thread_t thread);
extern struct vc_info vinfo;            /* the boot framebuffer: the panel's memory, as the display driver draws on it */
/* the presenter's buffer scanned out now (MiniIOMobileFramebuffer.cpp): 2 fb_dpp, 1 fb_flip, 0 the boot framebuffer */
int hakios_fb_scanned(uintptr_t *base, uint32_t *width, uint32_t *height, uint32_t *rowbytes, unsigned *index);

/* the cameras: NULL when the picture will come, else why not */
const char *hakios_exynos_camera_shot(uint32_t n, int pattern);         /* hakios.exynos_camera.c (or the stub) */
const char *hakios_exynos_iris_shot(uint32_t n);                         /* hakios.exynos_iris.c (or the stub) */

#endif /* _HAKIOS_USB_PEERS_H_ */
