/*
 * JNI bridge for the kernel's APFS reading code (apfs/), exactly what
 * tools/apfs/apfs-tool.c runs on the build machine: a pread device, one
 * container, one volume. Two bounded commands serve the Android builder:
 *
 *   census   walk a volume and write one line per entry to a manifest file
 *            (path, d_type, mode, uid, gid, size, symlink target), like
 *            apfs-tool's census with --meta and without the content hash;
 *   extract  take the paths of a census manifest and lay the chosen part of
 *            the tree out under an output directory, streaming every file
 *            through apfs_read_file (decmpfs zlib, stored and LZBITMAP files
 *            come out decompressed), with per-file, per-run and entry caps.
 *
 * The tasks themselves live in apfs_tasks.c, with no JNI in them, so the same
 * code is compiled and validated on the build machine by
 * native-tests/apfs_tasks_test.c against tools/apfs (mkapfs.py).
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
#include "apfs_tasks.h"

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

JNIEXPORT jboolean JNICALL
Java_org_scion_builder_ApfsNative_censusNative(
    JNIEnv *env, jobject thiz, jlong handle, jstring manifest_path, jint max_entries) {
    (void)thiz;
    struct apfs_handle *h = (struct apfs_handle *)(intptr_t)handle;
    const char *manifest = NULL;
    FILE *out = NULL;
    int error;

    if (h == NULL) {
        throw_apfs(env, "APFS handle closed.");
        return JNI_FALSE;
    }
    manifest = (*env)->GetStringUTFChars(env, manifest_path, NULL);
    if (manifest == NULL) {
        return JNI_FALSE;
    }
    out = fopen(manifest, "w");
    (*env)->ReleaseStringUTFChars(env, manifest_path, manifest);
    if (out == NULL) {
        throw_apfs(env, "Cannot write the APFS census manifest.");
        return JNI_FALSE;
    }
    error = apfs_tasks_census(&h->vol, out,
        (uint64_t)(max_entries > 0 ? max_entries : 0));
    if (error == 0 && (fflush(out) != 0 || fsync(fileno(out)) != 0)) {
        error = EIO;
    }
    fclose(out);
    if (error != 0) {
        throw_apfs_errno(env, "APFS census failed", error);
        return JNI_FALSE;
    }
    return JNI_TRUE;
}

/* --------------------------------------------------------------- extract */

JNIEXPORT jint JNICALL
Java_org_scion_builder_ApfsNative_extractNative(
    JNIEnv *env, jobject thiz, jlong handle, jstring list_path, jstring out_dir_path,
    jlong max_file_bytes, jlong max_total_bytes) {
    (void)thiz;
    struct apfs_handle *h = (struct apfs_handle *)(intptr_t)handle;
    const char *list_name = NULL;
    const char *out_dir = NULL;
    FILE *list = NULL;
    uint64_t entries = 0;
    uint64_t bytes = 0;
    int error;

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
    list = fopen(list_name, "r");
    if (list == NULL) {
        (*env)->ReleaseStringUTFChars(env, list_path, list_name);
        (*env)->ReleaseStringUTFChars(env, out_dir_path, out_dir);
        throw_apfs(env, "Cannot read the APFS extraction list.");
        return 0;
    }
    error = apfs_tasks_extract(&h->vol, list, out_dir,
        (uint64_t)max_file_bytes, (uint64_t)max_total_bytes, &entries, &bytes);
    fclose(list);
    (*env)->ReleaseStringUTFChars(env, list_path, list_name);
    (*env)->ReleaseStringUTFChars(env, out_dir_path, out_dir);
    if (error != 0) {
        throw_apfs_errno(env, "APFS extraction stopped on an entry it refused", error);
        return 0;
    }
    if (entries > INT32_MAX) {
        throw_apfs(env, "APFS extraction wrote more entries than the JNI range holds.");
        return 0;
    }
    return (jint)entries;
}
