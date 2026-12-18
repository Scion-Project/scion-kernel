/*
 * hakios.ufshc_sense.h: the sense data of a SCSI command's response UPIU (pure: no controller state;
 * tools/ufs-pure-test.sh runs it on this machine).
 */
#ifndef HAKIOS_UFSHC_SENSE_H
#define HAKIOS_UFSHC_SENSE_H

#include <stdint.h>

/*
 * r: the response UPIU; seg: its data segment's length, already checked to fit. The data segment is a 2-byte
 * sense length and the sense data; key, asc and ascq are taken from sense data in fixed (0x70, 0x71) or
 * descriptor (0x72, 0x73) format and left as they are otherwise. NULL, or "sense length" when the sense data
 * says it is longer than the segment holds.
 */
static inline const char *
ufshc_sense(volatile const uint8_t *r, uint32_t seg, uint32_t *key, uint32_t *asc, uint32_t *ascq)
{
	if (seg >= 2) {
		uint32_t sense_len = (uint32_t)r[32] << 8 | r[33];
		volatile const uint8_t *sense = r + 34;

		if (sense_len > seg - 2) {
			return "sense length";
		}
		if (sense_len >= 14 && ((sense[0] & 0x7f) == 0x70 || (sense[0] & 0x7f) == 0x71)) {
			*key = sense[2] & 0xf, *asc = sense[12], *ascq = sense[13];
		} else if (sense_len >= 4 && ((sense[0] & 0x7f) == 0x72 || (sense[0] & 0x7f) == 0x73)) {
			*key = sense[1] & 0xf, *asc = sense[2], *ascq = sense[3];
		}
	}
	return NULL;
}

#endif /* HAKIOS_UFSHC_SENSE_H */
