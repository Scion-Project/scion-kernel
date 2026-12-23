/* SPDX-License-Identifier: MIT-0 */
/* hakios.overlay_dev.h: the root whose writes stay in memory, for the flash driver that is asked for the root's device */
#ifndef _HAKIOS_OVERLAY_DEV_H_
#define _HAKIOS_OVERLAY_DEV_H_

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

/* a disk to be read: its size, and any run of its bytes (0, or an errno); from several threads at once */
struct ovl_disk {
	uint64_t        size;
	int             (*read)(uint64_t offset, uint8_t *to, uint64_t len);
};

/* ufs_root=NAME is one of this driver's (ram:..., usb, loop:...): true, with its device or the error it had. Without the driver, false. */
bool hakios_overlay_root(const char *name, dev_t *dev, int *error);

/* hakios.ufs_part.c */
int hakios_ufs_read_partition(const char *name, uint64_t offset, uint8_t *dst, uint64_t len, uint64_t *bytes);

#endif /* _HAKIOS_OVERLAY_DEV_H_ */
