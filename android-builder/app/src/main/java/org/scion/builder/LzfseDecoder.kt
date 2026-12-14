package org.scion.builder

/**
 * Kotlin side of the vendored LZFSE decoder. The native library is only touched
 * when a compressed chunk actually needs decoding, so JVM unit tests can run
 * without the NDK library by injecting their own decoder.
 */
internal object LzfseNative {
    init { System.loadLibrary("scionlzfse") }

    external fun decompressNative(
        src: ByteArray,
        declaredOutputBytes: Int,
        maxOutputBytes: Int,
    ): ByteArray
}

/** Functional decoder injected into [DmgReader]; the app wires [LzfseDecoder]. */
fun interface LzfseDecode {
    fun decompress(src: ByteArray, declaredOutputBytes: Int): ByteArray
}

object LzfseDecoder {
    const val MAX_CHUNK_BYTES = 64 * 1024 * 1024

    fun decode(): LzfseDecode = LzfseDecode { src, declaredOutputBytes ->
        decompress(src, declaredOutputBytes)
    }

    fun decompress(src: ByteArray, declaredOutputBytes: Int, maxOutputBytes: Int = MAX_CHUNK_BYTES): ByteArray {
        if (declaredOutputBytes < 0 || declaredOutputBytes > maxOutputBytes) {
            throw DmgException("Taille de sortie LZFSE hors limites : $declaredOutputBytes.")
        }
        if (src.isEmpty()) {
            throw DmgException("Donnees LZFSE vides.")
        }
        val out = try {
            LzfseNative.decompressNative(src, declaredOutputBytes, maxOutputBytes)
        } catch (error: Exception) {
            throw DmgException("Decompression LZFSE impossible : " +
                (error.message ?: error.javaClass.simpleName), error)
        }
        if (out.size != declaredOutputBytes) {
            throw DmgException("Sortie LZFSE incomplete : ${out.size} au lieu de $declaredOutputBytes.")
        }
        return out
    }
}
