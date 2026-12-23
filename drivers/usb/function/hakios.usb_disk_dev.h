/* SPDX-License-Identifier: MIT-0 */
/* hakios.usb_disk_dev.h: the disk on the USB cable, for the root that is laid over it (hakios.overlay_dev.c) */
#ifndef _HAKIOS_USB_DISK_DEV_H_
#define _HAKIOS_USB_DISK_DEV_H_

struct ovl_disk;

/* waits for the computer and its image (loop: a partition of the flash instead of a computer; NULL: the cable); 0 or an errno */
int usb_disk_find(const char *loop, const struct ovl_disk **disk);

#endif /* _HAKIOS_USB_DISK_DEV_H_ */
