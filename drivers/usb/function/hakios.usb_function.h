/* SPDX-License-Identifier: MIT-0 */
/*
 * The one function this kernel's USB device has: a CDC-ACM serial port with the kernel's log going out and a line console
 * coming in. Its descriptors and requests are plain C (hakios.usb_acm.h); here is what its parts and the controller's
 * driver (drivers/usb/dwc3) need of each other.
 */
#ifndef _HAKIOS_USB_FUNCTION_H_
#define _HAKIOS_USB_FUNCTION_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.usb_acm.h"

#define RING_SIZE               (1024u * 1024u)        /* the log on its way out; a power of two */

struct usb_function {
	struct usbacm   acm;
	struct usbacm_line cline;
	uint32_t        crlf;                   /* usb_gadget_crlf= */
	char            *ring;                  /* filled by the log (under its lock), emptied by the poll */
	uint32_t        ring_head, ring_tail, ring_dropped;
	uint64_t        n_in, n_out;
};
extern struct usb_function usb_fn;

/* hakios.usb_acm.c: the serial port's endpoints and the log on them */
bool usb_acm_ring_alloc(void);          /* false: no memory */
void usb_acm_log_from_start(void);      /* the log into the ring, from its first line on; again when it is asked again */
void usb_acm_hold_log(void);            /* the log waits, for a while, for the host to have the port open */
void usb_acm_release_log(void);
void usb_acm_up(void);
void usb_acm_down(void);
void usb_acm_complete(int p);
void usb_acm_pump(void);

/* hakios.usb_disk.c: the disk's two endpoints; without that driver, or without usb_disk=1, there are none (hakios.usb_acm.c) */
bool usb_disk_on(void);
void usb_disk_up(void);                 /* the host has configured the device */
void usb_disk_down(void);
void usb_disk_complete(int p);
void usb_disk_pump(void);

/* hakios.usb_msc.c: the file-drop volume on the cable's bulk endpoints; none without that driver, or without usb_msc=1 */
bool usb_msc_on(void);
void usb_msc_up(void);                  /* the host has configured the device */
void usb_msc_down(void);
void usb_msc_complete(int p);
void usb_msc_pump(void);

/* hakios.usb_shot.c: a picture on bulk IN, framed, between two parts of the log */
enum usb_shot_phase { SHOT_OFF, SHOT_LOG, SHOT_HEAD, SHOT_PIXELS, SHOT_END, SHOT_PREP };

int usb_shot_phase(void);
uint32_t usb_shot_fill(void);            /* the next transfer's bytes, put at IN_OFF; how many */
void usb_shot_drop(int phase);          /* the link went down with the picture in this phase: the picture is given up */
uint64_t usb_shot_count(void);
void usb_shot_begin(const char *arg);
void usb_camshot_begin(const char *arg);
void usb_irshot_begin(const char *arg);
int hakios_usb_picture(uintptr_t rgb, uint32_t width, uint32_t height, const char *what);

/* hakios.usb_console.c: the line console; its answers go into the log as whole lines, not onto the screen */
void usb_con(const char *format, ...) __printflike(1, 2);
int usb_con_say(const char *format, ...);       /* the same for a longer line, as dwc3_link_say() wants it */
uint32_t usb_console_number(const char **arg, uint32_t otherwise, uint32_t least, uint32_t most);
void usb_console_line(char *line);
void usb_console_start(void);
void usb_console_configured(void);      /* a host has configured the link: what the run did before it, said once */
void usb_console_poll(void);            /* what a line asked for that is done with the controller let go */

/* hakios.usb_devsh.c and hakios.usb_swipe.c: two of its verbs */
void usb_devsh_line(const char *arg);
void usb_devsh_put(const char *arg);    /* "put N": the next N raw bytes from the host are a file for the helper */
extern volatile uint32_t usb_devsh_put_left;   /* bytes of a "put" still to come (hakios.usb_acm.c hands them over) */
void usb_devsh_put_byte(uint8_t c);
void usb_swipe_begin(const char *arg);

#endif /* _HAKIOS_USB_FUNCTION_H_ */
