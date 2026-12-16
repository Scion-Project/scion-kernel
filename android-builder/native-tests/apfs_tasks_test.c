/*
 * Host validation of the Android APFS task core (apfs_tasks.c) against the
 * tools/apfs standard: the image under test is built by tools/apfs/mkapfs.py,
 * and the runner script compares the census and the extracted tree with what
 * went into it. usage:
 *
 *   apfs_tasks_test IMAGE MANIFEST OUTDIR
 *
 * MANIFEST receives the census (path, d_type, mode, uid, gid, size, target);
 * OUTDIR receives the extraction of every census entry.
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "apfs/apfs_lib.h"
#include "apfs_tasks.h"

static int pread_read(void *ctx, uint64_t off, void *buf, size_t len) {
    int fd = (int)(intptr_t)ctx;
    uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = pread(fd, p, len, (off_t)off);
        if (n <= 0) {
            return EIO;
        }
        p += n;
        off += (uint64_t)n;
        len -= (size_t)n;
    }
    return 0;
}

int main(int argc, char **argv) {
    const char *image_path, *manifest_path, *out_dir;
    struct apfs_dev dev;
    struct apfs_nx *nx = NULL;
    struct apfs_vol vol;
    FILE *out = NULL, *list = NULL;
    char line[APFS_TASKS_MAX_PATH];
    int fd = -1, error = 1;
    uint32_t i;
    int have_vol = 0;

    if (argc != 4) {
        fprintf(stderr, "usage: apfs_tasks_test IMAGE MANIFEST OUTDIR\n");
        return 2;
    }
    image_path = argv[1];
    manifest_path = argv[2];
    out_dir = argv[3];

    fd = open(image_path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "apfs_tasks_test: cannot open %s\n", image_path);
        return 1;
    }
    nx = calloc(1, sizeof(*nx)); /* the 8 MB metadata cache: never on the stack */
    if (nx == NULL) {
        fprintf(stderr, "apfs_tasks_test: allocation failed\n");
        goto done;
    }
    memset(&dev, 0, sizeof(dev));
    dev.ctx = (void *)(intptr_t)fd;
    dev.size = (uint64_t)lseek(fd, 0, SEEK_END);
    dev.read = pread_read;
    dev.read_data = pread_read;
    dev.write = NULL; /* read-only, like the Android bridge */

    if (apfs_nx_open(nx, &dev) != 0) {
        fprintf(stderr, "apfs_tasks_test: apfs_nx_open failed\n");
        goto done;
    }
    for (i = 0; i < APFS_NX_MAX_FILE_SYSTEMS && !have_vol; i++) {
        struct apfs_inode ino;

        if (nx->fs_oid[i] == 0) {
            continue;
        }
        if (apfs_vol_open(nx, i, &vol) != 0) {
            continue;
        }
        if (apfs_inode_get(&vol, APFS_ROOT_DIR_INO_NUM, &ino) == 0) {
            have_vol = 1;
        }
    }
    if (!have_vol) {
        fprintf(stderr, "apfs_tasks_test: no readable volume with a root directory\n");
        goto done;
    }

    out = fopen(manifest_path, "w");
    if (out == NULL) {
        fprintf(stderr, "apfs_tasks_test: cannot write %s\n", manifest_path);
        goto done;
    }
    if (apfs_tasks_census(&vol, out, 0) != 0) {
        fprintf(stderr, "apfs_tasks_test: census failed\n");
        goto done;
    }
    if (fflush(out) != 0 || fsync(fileno(out)) != 0) {
        fprintf(stderr, "apfs_tasks_test: census manifest not written\n");
        goto done;
    }
    fclose(out);
    out = NULL;

    /* extract every census entry, in census order */
    {
        FILE *in = fopen(manifest_path, "r");
        char keep[APFS_TASKS_MAX_PATH];

        if (in == NULL) {
            fprintf(stderr, "apfs_tasks_test: cannot reread the census\n");
            goto done;
        }
        list = fopen("/tmp/apfs-tasks-list.txt", "w");
        if (list == NULL) {
            fclose(in);
            fprintf(stderr, "apfs_tasks_test: cannot write the extraction list\n");
            goto done;
        }
        while (fgets(line, sizeof(line), in) != NULL) {
            char *tab = strchr(line, '\t');
            if (tab == NULL) {
                continue;
            }
            *tab = '\0';
            if (snprintf(keep, sizeof(keep), "%s\n", line) >= (int)sizeof(keep)) {
                fclose(in);
                fprintf(stderr, "apfs_tasks_test: census path too long\n");
                goto done;
            }
            fputs(keep, list);
        }
        fclose(in);
        if (fflush(list) != 0) {
            fprintf(stderr, "apfs_tasks_test: extraction list not written\n");
            goto done;
        }
    }
    fclose(list);
    list = fopen("/tmp/apfs-tasks-list.txt", "r");
    if (list == NULL) {
        fprintf(stderr, "apfs_tasks_test: cannot reread the extraction list\n");
        goto done;
    }
    {
        uint64_t entries = 0, bytes = 0;
        if (apfs_tasks_extract(&vol, list, out_dir,
                (uint64_t)8 << 30, (uint64_t)16 << 30, &entries, &bytes) != 0) {
            fprintf(stderr, "apfs_tasks_test: extraction failed\n");
            goto done;
        }
        printf("apfs_tasks_test: %" PRIu64 " entries, %" PRIu64 " bytes extracted\n",
            entries, bytes);
    }
    error = 0;
done:
    if (out != NULL) fclose(out);
    if (list != NULL) fclose(list);
    if (nx != NULL) apfs_nx_close(nx);
    free(nx);
    if (fd >= 0) close(fd);
    return error;
}
