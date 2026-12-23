/* SPDX-License-Identifier: MIT-0 */
/*
 * The display core: the one interface between what draws (the display service: IOMobileFramebuffer's stand-ins) and what
 * puts a picture on a panel (a display controller's driver and a panel's driver), whichever SoC. A controller's driver
 * registers a table (struct hakios_disp_ops), a panel's driver another (struct hakios_disp_panel_ops); the display
 * service calls hakios_disp_*() and does not know which phone it is on. What differs between phones is in the tables:
 *
 *   the Galaxy S9's DECON (hakios.exynos_disp.c over hakios.exynos_dpu.c): the controller sends frames by itself at the
 *       panel's refresh; show() is a flip latched at the next one, frames() its count of them. No frame_start.
 *   the Pixel 10's DC9x00 (hakios.lga_dpu.c over hakios.dc9x00.h): a command-mode panel behind a controller whose
 *       frames software starts. frame_start() starts one; events() says what the controller saw since last asked. The
 *       core paces them (hakios.disp_pacing.h): one frame a refresh, on the panel's tearing-effect pulse when the
 *       controller reports it, on a timer when not.
 *
 * Plain C types only, so that the C++ display service includes it as it is.
 */
#ifndef HAKIOS_DISP_CORE_H
#define HAKIOS_DISP_CORE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* a display controller, as its driver gives it to the core. `ctx` is the driver's own. */
struct hakios_disp_ops {
	const char *name;
	/* frames the controller has sent to the panel so far (a counter that wraps) */
	uint32_t (*frames)(void *ctx);
	/* another buffer on the panel from the next frame on: `phys` physical and contiguous, `rowbytes` a row, laid out as
	 * the picture already there. 0, or not 0 and nothing changed */
	int (*show)(void *ctx, uint64_t phys, uint32_t rowbytes);
	/* is the buffer last shown the one the controller reads now? For a controller that sends frames by itself; NULL
	 * where the core starts them (it then knows) */
	int (*latched)(void *ctx);
	/* what the controller reported since last asked, as DISP_EV_* (hakios.disp_pacing.h); NULL: nothing is */
	uint32_t (*events)(void *ctx);
	/* start one frame; NULL where the controller sends frames by itself */
	void (*frame_start)(void *ctx);
};

/* a panel, as its driver gives it to the core. Either may be NULL. Both answer 0 or an errno. */
struct hakios_disp_panel_ops {
	const char *name;
	int (*power)(void *ctx, bool on);               /* the panel asleep, or awake and showing */
	int (*set_hz)(void *ctx, uint32_t hz);          /* the panel's refresh rate */
};

/* hakios_disp_register()'s flags */
#define HAKIOS_DISP_PLAIN       (1u << 0)       /* the timer alone, a frame every refresh (disp_pacing_plain) */

/* the drivers' side. One controller and one panel: the first of each to register (EBUSY after) */
int hakios_disp_register(const struct hakios_disp_ops *ops, void *ctx, uint32_t hz, uint32_t flags);
int hakios_disp_panel_register(const struct hakios_disp_panel_ops *ops, void *ctx);
/* the panel's driver, at startup: it is about to ask its panel who it is and set its rate; and once that is over, however
 * it went (hakios_disp_wait_settled) */
void hakios_disp_panel_coming(void);
void hakios_disp_panel_settled(void);
/* the panel's driver: the panel is now at this rate (it was told so by something other than hakios_disp_set_hz) */
void hakios_disp_mode_changed(uint32_t hz);

/* the display service's side. Each answers ENODEV (or 0 for a count) while no controller has registered. */
const char *hakios_disp_name(void);             /* the controller's name; NULL: none */
/* a frame was drawn. `phys` 0: into the buffer the panel already shows. Else that buffer is shown (show(), above). On a
 * controller whose frames the core starts, one is started at the next refresh, and from the first call on only frames
 * presented are (until then every refresh is a frame, so that a display service that never calls this still shows) */
int hakios_disp_present(uint64_t phys, uint32_t rowbytes);
int hakios_disp_latched(void);                  /* 1: the frame last presented is on its way to the glass or there */
uint32_t hakios_disp_refreshes(void);           /* the panel's refreshes so far: the display service's vsync count */
uint32_t hakios_disp_hz(void);                  /* the refresh rate: measured where it can be, else as asked for */
/* wait, at most `ms`, until the panel's driver is through with its panel and the rate has been measured: hakios_disp_hz()
 * is the rate the display will have from then on. False: the time was up first. Thread context */
bool hakios_disp_wait_settled(uint32_t ms);
/* `fn(arg)` right after every refresh, once the frame due at it has been started: the moment to draw the next one. Called
 * from a thread, without a lock; not while the panel sleeps. One listener. ENOTSUP where the controller sends its frames by
 * itself: nothing here runs at its refreshes */
int hakios_disp_on_refresh(void (*fn)(void *arg), void *arg);
int hakios_disp_power(bool on);                 /* the panel asleep (no frame is started meanwhile), or awake */
int hakios_disp_set_hz(uint32_t hz);            /* the panel's refresh rate, where its driver can set one */

#ifdef __cplusplus
}
#endif

#endif /* HAKIOS_DISP_CORE_H */
