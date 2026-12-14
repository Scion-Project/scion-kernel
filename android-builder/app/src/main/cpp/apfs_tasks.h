/*
 * The census and extraction tasks of the Android APFS reader, with no JNI in
 * them: the same code serves the app's apfs_jni.c and, on the build machine,
 * native-tests/apfs_tasks_test.c, which validates it against tools/apfs
 * (mkapfs.py) the way tools/apfs/run-tests.sh validates apfs-tool.
 *
 * Read-only by construction: the caller opens the volume with a device whose
 * write pointer is NULL, so apfs_write.c would refuse outright even if
 * something asked. Single-threaded per volume, as apfs-tool's census runs
 * without the kernel's lock.
 */
#ifndef APFS_TASKS_H
#define APFS_TASKS_H

#include <stdint.h>
#include <stdio.h>

#include "apfs/apfs_lib.h"

#define APFS_TASKS_MAX_PATH 4096
#define APFS_TASKS_MAX_LIST_ENTRIES 1000000

/*
 * Walk the whole volume and write one line per entry to out, tab separated:
 *   path  d_type  mode(octal)  uid  gid  size [link target]
 * Paths are absolute and start with '/'; a name that contains a newline is
 * refused (the manifest is line-oriented). The walk stops cleanly at
 * max_entries entries when max_entries is not zero.
 *
 * Returns 0 on success, an errno-style error otherwise. Stopping at the entry
 * cap is success (the manifest is complete up to the cap).
 */
int apfs_tasks_census(struct apfs_vol *vol, FILE *out, uint64_t max_entries);

/*
 * Take the paths of list (one absolute path per line, in census order) and lay
 * them out under out_dir: directories with mkdir, symbolic links with their
 * target, regular files streamed through apfs_read_file (decmpfs zlib, stored
 * and LZBITMAP files come out decompressed) into a .apfs.part that is fsynced
 * and renamed into place. A path that is not absolute, contains "." or ".."
 * components or a double slash, a device/fifo/socket, a file over
 * max_file_bytes or a run over max_total_bytes stops the extraction.
 *
 * Returns 0 on success, an errno-style error otherwise. On success
 * *entries_out and *bytes_out carry what was written.
 */
int apfs_tasks_extract(struct apfs_vol *vol, FILE *list, const char *out_dir,
                       uint64_t max_file_bytes, uint64_t max_total_bytes,
                       uint64_t *entries_out, uint64_t *bytes_out);

#endif /* APFS_TASKS_H */
