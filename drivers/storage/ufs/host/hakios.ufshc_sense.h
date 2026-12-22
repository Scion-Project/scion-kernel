/*
 * hakios.ufshc_sense.h: the sense data of a SCSI command's response UPIU, and what to do about a status (pure: no controller state;
 * tools/ufs-pure-test.sh runs it on this machine).
 */
#ifndef HAKIOS_UFSHC_SENSE_H
#define HAKIOS_UFSHC_SENSE_H

#include <stdbool.h>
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

/* what a read, a write or a cache flush does about the status it was answered with */
enum ufshc_verdict {
	UFSHC_DONE,
	UFSHC_AGAIN,                            /* send it again: nothing is wrong with it (a unit attention, an aborted command) */
	UFSHC_AGAIN_LATER,                      /* the same, after a moment: the device is busy, its queue full, or not ready yet */
	UFSHC_PROTECTED,                        /* the device says write protected: nothing more is to be written */
	UFSHC_FAILED,
};

/* status 0x100 (UFSHC_NO_STATUS): no SCSI answer at all, which nothing is sent again after */
#define UFSHC_NO_STATUS         0x100u

static inline enum ufshc_verdict
ufshc_verdict(uint32_t status, uint32_t key, uint32_t asc, uint32_t ascq)
{
	switch (status) {
	case 0x00:
		return UFSHC_DONE;
	case 0x08:                              /* BUSY */
	case 0x28:                              /* TASK SET FULL */
		return UFSHC_AGAIN_LATER;
	case 0x02:                              /* CHECK CONDITION */
		break;
	default:
		return UFSHC_FAILED;
	}
	switch (key) {
	case 0x1:                               /* RECOVERED ERROR: done, but not said so plainly: once more */
	case 0x6:                               /* UNIT ATTENTION */
	case 0xb:                               /* ABORTED COMMAND */
		return UFSHC_AGAIN;
	case 0x2:                               /* NOT READY: only "in process of becoming ready" gets better by itself */
		return asc == 0x04 && ascq == 0x01 ? UFSHC_AGAIN_LATER : UFSHC_FAILED;
	case 0x7:                               /* DATA PROTECT */
		return UFSHC_PROTECTED;
	default:
		return UFSHC_FAILED;
	}
}

/* the device was reset (power on, reset, or bus device reset occurred): what its cache held and was not flushed is gone */
static inline bool
ufshc_cache_lost(uint32_t status, uint32_t key, uint32_t asc)
{
	return status == 0x02 && key == 0x6 && asc == 0x29;
}

#endif /* HAKIOS_UFSHC_SENSE_H */
