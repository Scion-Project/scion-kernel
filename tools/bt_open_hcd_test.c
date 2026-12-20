// SPDX-License-Identifier: MIT-0
/*
 * The loader's own reading of a .hcd file, as one line: what drivers/bluetooth/bcm4361/hakios.bcm_hci.h's
 * bcm_hcd_check() answers for the file named, in the form tools/bt-open-hcd.py --check --machine prints, so that
 * tools/bt-open-hcd-test.sh can hold the tool's rules against the driver's code and not against a copy of it.
 *   RESULT records writes write_bytes others launch_address name          (one line for each file named)
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../drivers/bluetooth/bcm4361/hakios.bcm_hci.h"

static const char *
result(int r)
{
	switch (r) {
	case BCM_HCD_OK: return "OK";
	case BCM_HCD_EMPTY: return "EMPTY";
	case BCM_HCD_TRUNCATED: return "TRUNCATED";
	case BCM_HCD_NOT_VENDOR: return "NOT_VENDOR";
	case BCM_HCD_SHORT_WRITE: return "SHORT_WRITE";
	case BCM_HCD_NO_LAUNCH: return "NO_LAUNCH";
	case BCM_HCD_LAUNCH_EARLY: return "LAUNCH_EARLY";
	case BCM_HCD_BAD_LAUNCH: return "BAD_LAUNCH";
	default: return "?";
	}
}

int
main(int argc, char **argv)
{
	uint8_t *data = malloc((1u << 20) + 1);         /* never NULL-sized, so an empty file is read as one */
	int bad = 0;

	if (argc < 2 || data == NULL) {
		fprintf(stderr, "usage: bt_open_hcd_test FILE...\n");
		return 2;
	}
	for (int i = 1; i < argc; i++) {
		struct bcm_hcd_info info;
		FILE *f = fopen(argv[i], "rb");
		size_t size;
		int r;

		if (f == NULL) {
			fprintf(stderr, "bt_open_hcd_test: no %s\n", argv[i]);
			return 2;
		}
		size = fread(data, 1, (1u << 20) + 1, f);
		fclose(f);
		r = bcm_hcd_check(data, size, &info);
		printf("%s %u %u %u %u %08x %s\n", result(r), info.records, info.writes, info.write_bytes, info.others,
		    info.launch_address, info.name);
		bad |= r != BCM_HCD_OK;
	}
	free(data);
	return bad;
}
