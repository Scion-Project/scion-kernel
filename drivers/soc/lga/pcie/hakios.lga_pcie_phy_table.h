/*
 * Google's corrections for the PHY of the Pixel 10's PCIe ports, as the phone's own Android has them (laguna_pcie_phy_fw.bin in
 * the vendor partition's firmware/): the whole of the PHY's program RAM, half-word by half-word. Plain C, checked by
 * tools/lga_pcie_test.c on a made-up file (tools/lga-pcie-test.sh); the file itself is Google's and is not in this repository.
 * It is read at run time, handed to lga_pcie_phy_start(), and taken only if every row is what is expected of it: a file of
 * another shape is refused whole, and the PHY then runs on what its ROM copied.
 *
 * A row is 6 bytes, little-endian: a 32-bit offset into the RAM, then the 16-bit value for it. The rows go through the RAM in
 * order, so row i is for offset 2 * i.
 *
 * Sources: the row and where it is written are facts read from Google's GPL-2.0 driver for the port (pcie-google.c); that the
 * rows are in order and as many as the RAM has half-words, from the MIT port of iOS to the Pixel 10 Pro, which read the same
 * file on that phone.
 */
#ifndef _HAKIOS_LGA_PCIE_PHY_TABLE_H_
#define _HAKIOS_LGA_PCIE_PHY_TABLE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LGA_PCIE_PHY_RAM_SIZE   0xa000u
#define LGA_PCIE_PHY_ROW        6u
#define LGA_PCIE_PHY_ROWS       (LGA_PCIE_PHY_RAM_SIZE / 2)
#define LGA_PCIE_PHY_FILE       (LGA_PCIE_PHY_ROWS * LGA_PCIE_PHY_ROW)

static inline uint32_t
lga_pcie_phy_row_offset(const uint8_t *file, uint32_t row)
{
	const uint8_t *r = file + (size_t)row * LGA_PCIE_PHY_ROW;
	return (uint32_t)r[0] | (uint32_t)r[1] << 8 | (uint32_t)r[2] << 16 | (uint32_t)r[3] << 24;
}

static inline uint16_t
lga_pcie_phy_row_value(const uint8_t *file, uint32_t row)
{
	const uint8_t *r = file + (size_t)row * LGA_PCIE_PHY_ROW;
	return (uint16_t)(r[4] | r[5] << 8);
}

static inline bool
lga_pcie_phy_table_ok(const uint8_t *file, size_t length)
{
	if (file == NULL || length != LGA_PCIE_PHY_FILE) {
		return false;
	}
	for (uint32_t row = 0; row < LGA_PCIE_PHY_ROWS; row++) {
		if (lga_pcie_phy_row_offset(file, row) != 2 * row) {
			return false;
		}
	}
	return true;
}

#endif /* _HAKIOS_LGA_PCIE_PHY_TABLE_H_ */
