/*
 * JNI bridge for the kernel's APFS reading code (apfs/), exactly what
 * tools/apfs/apfs-tool.c runs on the build machine: a pread device, one
 * container, one volume. Two bounded commands serve the Android builder:
 *
 *   census   walk a volume and write one line per entry to a manifest file
 *            (path, d_type, mode, uid, gid, size), like apfs-tool's census
 *            with --meta and without the content hash;
 *   extract  take the paths of a census manifest and lay the chosen part of
 *            the tree out under an output directory, streaming every file
 *            through apfs_read_file (decmpfs zlib, stored and LZBITMAP files
 *            come out decompressed), with per-file, per-run and entry caps.
 *
 * Read-only by construction: the device's write pointer stays NULL, so
 * apfs_write.c would refuse outright even if something asked. Single-threaded
 * per handle, as apfs-tool's census runs without the kernel's lock.
 */
#include <jni.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "apfs/apfs_lib.h"

#define EXTRACT_CHUNK 65536
#define MAX_LIST_ENTRIES 1000000
#define MAX_PATH_BYTES 4096

struct apfs_handle {
    int fd;
    struct apfs_nx *nx;      /* large: the 8 MB metadata cache, so it is malloc'd */
    struct apfs_vol vol;
};

/* ---------------------------------------------------------------- errors */

static void throw_apfs(JNIEnv *env, const char *message) {
    jclass cls = (*env)->FindClass(env, "org/scion/builder/ApfsException");
    if (cls == NULL) cls = (*env)->FindClass(env, "java/io/IOException");
    if (cls != NULL) (*env)->ThrowNew(env, cls, message);
}

static void throw_apfs_errno(JNIEnv *env, const char *what, int error) {
    char buffer[512];
    snprintf(buffer, sizeof(buffer), "%s: %s", what, strerror(error));
    throw_apfs(env, buffer);
}

/* ---------------------------------------------------------------- device */

static int jni_read(void *ctx, uint64_t off, void *buf, size_t len) {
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

/* ---------------------------------------------------------------- handle */

JNIEXPORT jlong JNICALL
Java_org_scion_builder_ApfsNative_openNative(
    JNIEnv *env, jobject thiz, jstring image_path, jint volume_index) {
    (void)thiz;
    const char *image = NULL;
    struct apfs_handle *h = NULL;
    struct apfs_dev dev;
    int fd = -1;
    int error;
    uint32_t i;

    image = (*env)->GetStringUTFChars(env, image_path, NULL);
    if (image == NULL) {
        return 0;
    }
    fd = open(image, O_RDONLY);
    (*env)->ReleaseStringUTFChars(env, image_path, image);
    if (fd < 0) {
        throw_apfs(env, "Cannot open the APFS image.");
        return 0;
    }
    h = calloc(1, sizeof(*h));
    if (h == NULL) {
        close(fd);
        throw_apfs(env, "APFS handle allocation failed.");
        return 0;
    }
    h->fd = fd;
    h->nx = calloc(1, sizeof(*h->nx));
    if (h->nx == NULL) {
        free(h);
        close(fd);
        throw_apfs(env, "APFS container allocation failed.");
        return 0;
    }
    memset(&dev, 0, sizeof(dev));
    dev.ctx = (void *)(intptr_t)fd;
    dev.size = (uint64_t)lseek(fd, 0, SEEK_END);
    dev.read = jni_read;
    dev.read_data = jni_read; /* pread is as good without a lock as with one */
    dev.write = NULL;         /* read-only: nothing may ever write */

    error = apfs_nx_open(h->nx, &dev);
    if (error) {
        free(h->nx);
        free(h);
        close(fd);
        throw_apfs_errno(env, "Cannot read the APFS container", error);
        return 0;
    }
    for (i = 0; i < APFS_NX_MAX_FILE_SYSTEMS; i++) {
        struct apfs_inode ino;

        if (volume_index >= 0 && (jlong)i != (jlong)volume_index) {
            continue;
        }
        if (h->nx->fs_oid[i] == 0) {
            continue;
        }
        if (apfs_vol_open(h->nx, i, &h->vol) != 0) {
            continue;
        }
        if (apfs_inode_get(&h->vol, APFS_ROOT_DIR_INO_NUM, &ino) == 0) {
            return (jlong)(intptr_t)h;
        }
    }
    free(h->nx);
    free(h);
    close(fd);
    throw_apfs(env, "No readable APFS volume with a root directory.");
    return 0;
}

JNIEXPORT void JNICALL
Java_org_scion_builder_ApfsNative_closeNative(JNIEnv *env, jobject thiz, jlong handle) {
    (void)env;
    (void)thiz;
    struct apfs_handle *h = (struct apfs_handle *)(intptr_t)handle;
    if (h == NULL) {
        return;
    }
    apfs_nx_close(h->nx);
    free(h->nx);
    close(h->fd);
    free(h);
}

/* ---------------------------------------------------------------- census */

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
        char target[MAX_PATH_BYTES];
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
        if (error) {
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

JNIEXPORT jboolean JNICALL
Java_org_scion_builder_ApfsNative_censusNative(
    JNIEnv *env, jobject thiz, jlong handle, jstring manifest_path, jint max_entries) {
    (void)thiz;
    struct apfs_handle *h = (struct apfs_handle *)(intptr_t)handle;
    struct census cs;
    const char *manifest = NULL;
    jboolean ok = JNI_TRUE;
    int error;

    if (h == NULL) {
        throw_apfs(env, "APFS handle closed.");
        return JNI_FALSE;
    }
    manifest = (*env)->GetStringUTFChars(env, manifest_path, NULL);
    if (manifest == NULL) {
        return JNI_FALSE;
    }
    FILE *out = fopen(manifest, "w");
    (*env)->ReleaseStringUTFChars(env, manifest_path, manifest);
    if (out == NULL) {
        throw_apfs(env, "Cannot write the APFS census manifest.");
        return JNI_FALSE;
    }
    memset(&cs, 0, sizeof(cs));
    cs.vol = &h->vol;
    cs.out = out;
    cs.path_cap = 4096;
    cs.path = malloc(cs.path_cap);
    cs.anc_cap = 64;
    cs.anc = malloc(cs.anc_cap * sizeof(*cs.anc));
    cs.max = (uint64_t)(max_entries > 0 ? max_entries : 0);
    if (cs.path == NULL || cs.anc == NULL) {
        fclose(out);
        free(cs.path);
        free(cs.anc);
        throw_apfs(env, "APFS census allocation failed.");
        return JNI_FALSE;
    }
    cs.path[0] = '\0';
    cs.anc[cs.nanc++] = APFS_ROOT_DIR_INO_NUM;
    error = census_dir(&cs, APFS_ROOT_DIR_INO_NUM);
    if (error && error != EEXIST) {
        ok = JNI_FALSE;
    }
    if (cs.error != 0) {
        ok = JNI_FALSE;
    }
    if (fflush(out) != 0 || fsync(fileno(out)) != 0) {
        ok = JNI_FALSE;
    }
    fclose(out);
    free(cs.path);
    free(cs.anc);
    if (!ok) {
        throw_apfs_errno(env, "APFS census failed", error != 0 ? error : EIO);
        return JNI_FALSE;
    }
    return JNI_TRUE;
}

/* --------------------------------------------------------------- extract */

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

JNIEXPORT jint JNICALL
Java_org_scion_builder_ApfsNative_extractNative(
    JNIEnv *env, jobject thiz, jlong handle, jstring list_path, jstring out_dir_path,
    jlong max_file_bytes, jlong max_total_bytes) {
    (void)thiz;
    struct apfs_handle *h = (struct apfs_handle *)(intptr_t)handle;
    const char *list_name = NULL;
    const char *out_dir = NULL;
    FILE *list = NULL;
    char line[MAX_PATH_BYTES];
    char target[MAX_PATH_BYTES + 64];
    char part[MAX_PATH_BYTES + 64];
    uint8_t *buf = NULL;
    jlong total = 0;
    jint count = 0;
    jint failures = 0;
    size_t out_dir_len;

    if (h == NULL) {
        throw_apfs(env, "APFS handle closed.");
        return 0;
    }
    if (max_file_bytes <= 0 || max_total_bytes <= 0) {
        throw_apfs(env, "APFS extraction limits must be positive.");
        return 0;
    }
    list_name = (*env)->GetStringUTFChars(env, list_path, NULL);
    out_dir = (*env)->GetStringUTFChars(env, out_dir_path, NULL);
    if (list_name == NULL || out_dir == NULL) {
        if (list_name != NULL) (*env)->ReleaseStringUTFChars(env, list_path, list_name);
        if (out_dir != NULL) (*env)->ReleaseStringUTFChars(env, out_dir_path, out_dir);
        return 0;
    }
    out_dir_len = strlen(out_dir);
    if (out_dir_len == 0 || out_dir_len + MAX_PATH_BYTES + 64 > sizeof(target)) {
        (*env)->ReleaseStringUTFChars(env, list_path, list_name);
        (*env)->ReleaseStringUTFChars(env, out_dir_path, out_dir);
        throw_apfs(env, "APFS output directory path is too long.");
        return 0;
    }
    list = fopen(list_name, "r");
    buf = malloc(EXTRACT_CHUNK);
    if (list == NULL || buf == NULL) {
        if (list != NULL) fclose(list);
        free(buf);
        (*env)->ReleaseStringUTFChars(env, list_path, list_name);
        (*env)->ReleaseStringUTFChars(env, out_dir_path, out_dir);
        throw_apfs(env, "Cannot read the APFS extraction list.");
        return 0;
    }
    memcpy(target, out_dir, out_dir_len);
    target[out_dir_len] = '\0';

    while (fgets(line, sizeof(line), list) != NULL) {
        size_t len = strlen(line);
        struct apfs_inode ino;
        struct apfs_cfile cf;
        uint64_t id = 0;
        uint8_t dt = 0;
        int error;

        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0 || line[0] != '/' || !path_is_safe(line)) {
            failures++;
            break;
        }
        if (++count > MAX_LIST_ENTRIES) {
            failures++;
            break;
        }
        error = apfs_path_lookup(&h->vol, line, &id, &dt);
        if (error) {
            failures++;
            break;
        }
        if (len + 1 + out_dir_len >= sizeof(target) - 64) {
            failures++;
            break;
        }
        memcpy(target + out_dir_len, line, len + 1);
        if (dt == APFS_DT_DIR) {
            if (mkdir(target, 0755) != 0 && errno != EEXIST) {
                failures++;
                break;
            }
            continue;
        }
        error = apfs_inode_get(&h->vol, id, &ino);
        if (error) {
            failures++;
            break;
        }
        if (dt == APFS_DT_LNK) {
            char link_target[APFS_LINK_MAX];
            size_t got = 0;
            error = apfs_readlink(&h->vol, id, link_target, sizeof(link_target), &got);
            if (error) {
                failures++;
                break;
            }
            if (got >= sizeof(link_target)) {
                got = sizeof(link_target) - 1;
            }
            link_target[got] = '\0';
            unlink(target);
            if (symlink(link_target, target) != 0) {
                failures++;
                break;
            }
            continue;
        }
        if (dt != APFS_DT_REG) {
            failures++; /* devices, fifos and sockets are not part of the recipe */
            break;
        }
        {
            uint64_t size = ino.size;

            if (apfs_inode_size(&h->vol, &ino, &size) != 0) {
                size = ino.size;
            }
            if ((jlong)size > max_file_bytes || total + (jlong)size > max_total_bytes) {
                failures++;
                break;
            }
            snprintf(part, sizeof(part), "%s.apfs.part", target);
            FILE *out = fopen(part, "wb");
            if (out == NULL) {
                failures++;
                break;
            }
            memset(&cf, 0, sizeof(cf));
            cf.held = APFS_NO_PIECE;
            {
                uint64_t off = 0;
                int write_error = 0;
                while (off < size) {
                    size_t got = 0;
                    error = apfs_read_file(&h->vol, &ino, &cf, off, buf, EXTRACT_CHUNK, &got);
                    if (error) {
                        write_error = 1;
                        break;
                    }
                    if (got == 0) {
                        break;
                    }
                    if ((jlong)(total + (jlong)got) > max_total_bytes ||
                        fwrite(buf, 1, got, out) != got) {
                        write_error = 1;
                        break;
                    }
                    total += (jlong)got;
                    off += got;
                }
                apfs_cfile_fini(&cf);
                if (write_error || fflush(out) != 0 || fsync(fileno(out)) != 0) {
                    fclose(out);
                    unlink(part);
                    failures++;
                    break;
                }
            }
            if (fclose(out) != 0) {
                unlink(part);
                failures++;
                break;
            }
            unlink(target);
            if (rename(part, target) != 0) {
                unlink(part);
                failures++;
                break;
            }
        }
    }
    free(buf);
    fclose(list);
    (*env)->ReleaseStringUTFChars(env, list_path, list_name);
    (*env)->ReleaseStringUTFChars(env, out_dir_path, out_dir);
    if (failures != 0) {
        throw_apfs(env, "APFS extraction stopped on an entry it refused.");
        return 0;
    }
    return count;
}
