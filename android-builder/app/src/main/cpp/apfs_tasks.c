/*
 * Census and extraction over one open APFS volume, with no JNI in them: the
 * same code serves the app's apfs_jni.c and, on the build machine,
 * native-tests/apfs_tasks_test.c, which validates it against tools/apfs
 * (mkapfs.py) the way tools/apfs/run-tests.sh validates apfs-tool.
 */
#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "apfs_tasks.h"

#define EXTRACT_CHUNK 65536

/* ------------------------------------------------------------------ census */

struct census {
    struct apfs_vol *vol;
    FILE   *out;
    char   *path;
    size_t  path_len;
    size_t  path_cap;
    uint64_t *anc;
    size_t  nanc;
    size_t  anc_cap;
    uint64_t seen;
    uint64_t max;
    int     error;
};

static int census_cb(void *ctx, const char *name, size_t name_len,
    uint64_t file_id, uint8_t d_type);

static int census_dir(struct census *cs, uint64_t dir_id) {
    return apfs_readdir(cs->vol, dir_id, census_cb, cs);
}

static int census_cb(void *ctx, const char *name, size_t name_len,
    uint64_t file_id, uint8_t d_type) {
    struct census *cs = ctx;
    struct apfs_inode ino;
    size_t saved = cs->path_len;
    uint64_t size = 0;
    int error;

    if (cs->max > 0 && cs->seen >= cs->max) {
        return EEXIST;
    }
    while (cs->path_len + name_len + 2 > cs->path_cap) {
        size_t cap = cs->path_cap * 2;
        char *grown = realloc(cs->path, cap);
        if (grown == NULL) {
            return ENOMEM;
        }
        cs->path = grown;
        cs->path_cap = cap;
    }
    if (memchr(name, '\n', name_len) != NULL) {
        return EINVAL; /* the manifest is line-oriented; such a name is refused */
    }
    cs->path[cs->path_len++] = '/';
    memcpy(cs->path + cs->path_len, name, name_len);
    cs->path_len += name_len;
    cs->path[cs->path_len] = '\0';

    error = apfs_inode_get(cs->vol, file_id, &ino);
    if (error) {
        cs->error = error;
        goto done;
    }
    cs->seen++;
    if (apfs_inode_size(cs->vol, &ino, &size) != 0) {
        size = ino.size;
    }
    fprintf(cs->out, "%s\t%u\t%06o\t%u\t%u\t%" PRIu64,
        cs->path, d_type, ino.mode, ino.owner, ino.group, size);
    if (d_type == APFS_DT_LNK) {
        /* the manifest carries the target, as select-system's 7z listing did:
           the manifest of the rebuilt system is written from it */
        char target[APFS_TASKS_MAX_PATH];
        size_t got = 0;
        if (apfs_readlink(cs->vol, file_id, target, sizeof(target), &got) == 0 &&
            got > 0 && got < sizeof(target) && strlen(target) == got &&
            memchr(target, '\n', got) == NULL) {
            fprintf(cs->out, "\t%s", target);
        }
        /* an unreadable target stays empty: the entry is kept in the manifest,
           and extraction of that link will fail loudly instead of silently
           pointing somewhere else */
    }
    fprintf(cs->out, "\n");

    if (d_type == APFS_DT_DIR) {
        size_t i;

        for (i = 0; i < cs->nanc; i++) {
            if (cs->anc[i] == file_id) {
                cs->error = ELOOP;
                goto done;
            }
        }
        if (cs->nanc == cs->anc_cap) {
            size_t cap = cs->anc_cap * 2;
            uint64_t *grown = realloc(cs->anc, cap * sizeof(*grown));
            if (grown == NULL) {
                cs->path_len = saved;
                cs->path[cs->path_len] = '\0';
                return ENOMEM;
            }
            cs->anc = grown;
            cs->anc_cap = cap;
        }
        cs->anc[cs->nanc++] = file_id;
        error = census_dir(cs, file_id);
        cs->nanc--;
        if (error && error != EEXIST) {
            cs->path_len = saved;
            cs->path[cs->path_len] = '\0';
            return error;
        }
    }
done:
    cs->path_len = saved;
    cs->path[cs->path_len] = '\0';
    return 0;
}

int apfs_tasks_census(struct apfs_vol *vol, FILE *out, uint64_t max_entries) {
    struct census cs;
    char *path = malloc(APFS_TASKS_MAX_PATH);
    uint64_t *anc = malloc(64 * sizeof(*anc));
    int error;

    if (path == NULL || anc == NULL) {
        free(path);
        free(anc);
        return ENOMEM;
    }
    memset(&cs, 0, sizeof(cs));
    cs.vol = vol;
    cs.out = out;
    cs.path = path;
    cs.path_cap = APFS_TASKS_MAX_PATH;
    cs.anc = anc;
    cs.anc_cap = 64;
    cs.max = max_entries;
    cs.path[0] = '\0';
    cs.anc[cs.nanc++] = APFS_ROOT_DIR_INO_NUM;
    error = census_dir(&cs, APFS_ROOT_DIR_INO_NUM);
    free(cs.path);
    free(cs.anc);
    if (cs.error != 0) {
        return cs.error;
    }
    if (error != 0 && error != EEXIST) {
        return error;
    }
    if (fflush(out) != 0) {
        return EIO;
    }
    return 0;
}

/* ----------------------------------------------------------------- extract */

static int path_is_safe(const char *path) {
    const char *p = path;
    if (path[0] != '/') {
        return 0;
    }
    while (*p != '\0') {
        if (p[0] == '/' && p[1] == '.') {
            if (p[2] == '.' && (p[3] == '/' || p[3] == '\0')) {
                return 0; /* ".." */
            }
            if (p[2] == '/' || p[2] == '\0') {
                return 0; /* "." components; the census never writes them */
            }
        }
        if (p[0] == '/' && p[1] == '/') {
            return 0;
        }
        p++;
    }
    return 1;
}

int apfs_tasks_extract(struct apfs_vol *vol, FILE *list, const char *out_dir,
                       uint64_t max_file_bytes, uint64_t max_total_bytes,
                       uint64_t *entries_out, uint64_t *bytes_out) {
    char line[APFS_TASKS_MAX_PATH];
    char target[APFS_TASKS_MAX_PATH + 64];
    char part[APFS_TASKS_MAX_PATH + 64];
    uint8_t *buf = NULL;
    uint64_t total = 0;
    uint64_t count = 0;
    int error = 0;
    size_t out_dir_len;

    if (max_file_bytes == 0 || max_total_bytes == 0) {
        return EINVAL;
    }
    out_dir_len = strlen(out_dir);
    if (out_dir_len == 0 || out_dir_len + APFS_TASKS_MAX_PATH + 64 > sizeof(target)) {
        return ENAMETOOLONG;
    }
    buf = malloc(EXTRACT_CHUNK);
    if (buf == NULL) {
        return ENOMEM;
    }
    memcpy(target, out_dir, out_dir_len);
    target[out_dir_len] = '\0';

    while (fgets(line, sizeof(line), list) != NULL) {
        size_t len = strlen(line);
        struct apfs_inode ino;
        struct apfs_cfile cf;
        uint64_t id = 0;
        uint8_t dt = 0;

        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0 || line[0] != '/' || !path_is_safe(line)) {
            error = EINVAL;
            break;
        }
        if (++count > APFS_TASKS_MAX_LIST_ENTRIES) {
            error = E2BIG;
            break;
        }
        if (apfs_path_lookup(vol, line, &id, &dt) != 0) {
            error = ENOENT;
            break;
        }
        if (len + 1 + out_dir_len >= sizeof(target) - 64) {
            error = ENAMETOOLONG;
            break;
        }
        memcpy(target + out_dir_len, line, len + 1);
        if (dt == APFS_DT_DIR) {
            if (mkdir(target, 0755) != 0 && errno != EEXIST) {
                error = errno;
                break;
            }
            continue;
        }
        if (apfs_inode_get(vol, id, &ino) != 0) {
            error = ENOENT;
            break;
        }
        if (dt == APFS_DT_LNK) {
            char link_target[APFS_LINK_MAX];
            size_t got = 0;
            if (apfs_readlink(vol, id, link_target, sizeof(link_target), &got) != 0) {
                error = EIO;
                break;
            }
            if (got >= sizeof(link_target)) {
                got = sizeof(link_target) - 1;
            }
            link_target[got] = '\0';
            unlink(target);
            if (symlink(link_target, target) != 0) {
                error = errno;
                break;
            }
            continue;
        }
        if (dt != APFS_DT_REG) {
            error = EINVAL; /* devices, fifos and sockets are not part of the recipe */
            break;
        }
        {
            uint64_t size = ino.size;

            if (apfs_inode_size(vol, &ino, &size) != 0) {
                size = ino.size;
            }
            if (size > max_file_bytes || total + size > max_total_bytes) {
                error = EFBIG;
                break;
            }
            snprintf(part, sizeof(part), "%s.apfs.part", target);
            FILE *out = fopen(part, "wb");
            if (out == NULL) {
                error = errno;
                break;
            }
            memset(&cf, 0, sizeof(cf));
            cf.held = APFS_NO_PIECE;
            {
                uint64_t off = 0;
                int write_error = 0;
                while (off < size) {
                    size_t got = 0;
                    if (apfs_read_file(vol, &ino, &cf, off, buf, EXTRACT_CHUNK, &got) != 0) {
                        write_error = 1;
                        break;
                    }
                    if (got == 0) {
                        break;
                    }
                    if (total + got > max_total_bytes ||
                        fwrite(buf, 1, got, out) != got) {
                        write_error = 1;
                        break;
                    }
                    total += got;
                    off += got;
                }
                apfs_cfile_fini(&cf);
                if (write_error || fflush(out) != 0 || fsync(fileno(out)) != 0) {
                    fclose(out);
                    unlink(part);
                    error = write_error ? EIO : errno;
                    break;
                }
            }
            if (fclose(out) != 0) {
                unlink(part);
                error = EIO;
                break;
            }
            unlink(target);
            if (rename(part, target) != 0) {
                unlink(part);
                error = errno;
                break;
            }
        }
    }
    free(buf);
    if (error == 0) {
        if (fflush(stdout) != 0) {
            error = EIO;
        }
    }
    if (error == 0 && entries_out != NULL) {
        *entries_out = count;
    }
    if (error == 0 && bytes_out != NULL) {
        *bytes_out = total;
    }
    return error;
}
