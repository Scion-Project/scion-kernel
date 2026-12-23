/*
 * Files of the phone's own /vendor for the drivers whose chips run the vendor's firmware (hakios.vendor_file.c): read at run
 * time from the logical partition Android boots with, never written, never in an image.
 */
#ifndef _HAKIOS_VENDOR_FILE_H_
#define _HAKIOS_VENDOR_FILE_H_

#include <stdint.h>

struct hakios_vendor;

/*
 * vendor_a or vendor_b opened: slot 'a' or 'b' (which half Android runs from), or 0 when nobody knows: the first of the two
 * that can be read, said in the log. 0, or an errno: ENXIO while there is no storage yet (it may be asked again), ENOENT with
 * no such partition, EINVAL when its tables or its file system are not what they should be. On a thread that may block.
 */
int hakios_vendor_open(char slot, struct hakios_vendor **vendor);
/*
 * The file at path (as below /vendor: "/firmware/x") whole, if it is no larger than most: 0 and memory that is the caller's
 * for good; or an errno. Said in the log by name and size, never by what is in it.
 */
int hakios_vendor_file(struct hakios_vendor *vendor, const char *path, uint64_t most, const uint8_t **data, uint64_t *size);
/*
 * A piece of a file too big to be read whole: its size into *size and, with length not 0, `length` bytes from byte `at` on
 * into dst. All of them have to be inside the file, and `at` a multiple of HAKIOS_VENDOR_PART. Not said in the log.
 */
#define HAKIOS_VENDOR_PART      (64u << 10)
int hakios_vendor_part(struct hakios_vendor *vendor, const char *path, uint64_t at, void *dst, uint32_t length, uint64_t *size);
void hakios_vendor_close(struct hakios_vendor *vendor);

#endif /* _HAKIOS_VENDOR_FILE_H_ */
