/*
 * hakios.ufs_filevol.h: what the UFS driver (hakios.ufs.c) and the file-backed volume (hakios.filevol.c) call in each other,
 * for Frankel's opt-in filevol route (system_apfs=filevol ufs_native=4 ufs_native_ro=0; docs/no-wipe-filevol.md). The
 * partition reader and hakios_image_file() are the shared drivers' interface, <sys/hakios.input.h>.
 */
#ifndef HAKIOS_UFS_FILEVOL_H
#define HAKIOS_UFS_FILEVOL_H

#include <stdbool.h>
#include <stdint.h>
#include "hakios.ufshc.h"

/* hakios.ufs.c */
int  hakios_ufs_partition_info(const char *name, uint64_t *start_lba, uint64_t *blocks, uint32_t *block_size);
int  hakios_ufs_filevol_write_enable(const struct hc_write_range *ranges, uint32_t count);
int  hakios_ufs_write_filevol(uint64_t offset, const uint8_t *src, uint64_t len);
int  hakios_ufs_sync_filevol(void);
bool hakios_ufs_filevol_writable(void);
int  hakios_ufs_filevol_test_refusal(uint64_t lba);

/* hakios.filevol.c */
void hakios_filevol_init(void);

#endif /* HAKIOS_UFS_FILEVOL_H */
