/*
 * JNI bridge for the vendored LZFSE decoder (android-builder/app/src/main/cpp/lzfse).
 * The decoder runs inside a bounded output buffer: the caller states the exact
 * expected output length (the UDIF chunk's output size) and a hard cap. The
 * decode is refused unless it produces exactly the expected length.
 */
#include <jni.h>
#include <stdint.h>
#include <stdlib.h>
#include "lzfse/lzfse.h"

static void throw_dmg(JNIEnv *env, const char *message) {
    jclass cls = (*env)->FindClass(env, "org/scion/builder/DmgException");
    if (cls == NULL) cls = (*env)->FindClass(env, "java/io/IOException");
    if (cls != NULL) (*env)->ThrowNew(env, cls, message);
}

JNIEXPORT jbyteArray JNICALL
Java_org_scion_builder_LzfseNative_decompressNative(
    JNIEnv *env, jobject thiz, jbyteArray src_array,
    jint declared_output_bytes, jint max_output_bytes) {
    (void)thiz;
    if (max_output_bytes <= 0 || declared_output_bytes < 0 ||
        declared_output_bytes > max_output_bytes) {
        throw_dmg(env, "LZFSE output size out of bounds.");
        return NULL;
    }
    jsize src_size = (*env)->GetArrayLength(env, src_array);
    if (src_size <= 0) {
        throw_dmg(env, "Empty LZFSE input.");
        return NULL;
    }
    jbyte *src = (*env)->GetByteArrayElements(env, src_array, NULL);
    if (src == NULL) {
        throw_dmg(env, "Cannot access the LZFSE input bytes.");
        return NULL;
    }
    uint8_t *dst = malloc((size_t)declared_output_bytes);
    if (dst == NULL) {
        (*env)->ReleaseByteArrayElements(env, src_array, src, JNI_ABORT);
        throw_dmg(env, "LZFSE output allocation failed.");
        return NULL;
    }
    size_t written = lzfse_decode_buffer(dst, (size_t)declared_output_bytes,
        src, (size_t)src_size, NULL);
    (*env)->ReleaseByteArrayElements(env, src_array, src, JNI_ABORT);
    if (written != (size_t)declared_output_bytes) {
        free(dst);
        throw_dmg(env, "LZFSE output is incomplete or truncated.");
        return NULL;
    }
    jbyteArray out = (*env)->NewByteArray(env, declared_output_bytes);
    if (out == NULL) {
        free(dst);
        return NULL;
    }
    (*env)->SetByteArrayRegion(env, out, 0, declared_output_bytes, (jbyte *)dst);
    free(dst);
    return out;
}
