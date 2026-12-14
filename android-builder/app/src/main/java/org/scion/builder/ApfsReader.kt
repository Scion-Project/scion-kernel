package org.scion.builder

import java.io.File

/** An APFS census or extraction through the kernel reader refused or failed. */
class ApfsException(message: String, cause: Throwable? = null) : Exception(message, cause)

/**
 * Kotlin side of the kernel's APFS reading code (cpp/apfs, the same sources the
 * kernel and tools/apfs/apfs-tool.c run), bound over JNI with a pread device.
 * Single-threaded per handle, as the host tool's census runs.
 */
internal object ApfsNative {
    init { System.loadLibrary("scionapfs") }

    external fun openNative(imagePath: String, volumeIndex: Int): Long
    external fun closeNative(handle: Long)
    external fun censusNative(handle: Long, manifestPath: String, maxEntries: Int): Boolean
    external fun extractNative(
        handle: Long,
        listPath: String,
        outDirPath: String,
        maxFileBytes: Long,
        maxTotalBytes: Long,
    ): Int
}

/**
 * Reads a donor APFS container read-only and lays the chosen part of a volume
 * out under a directory. The extraction list is one path per line, in census
 * order (directories before their children), with paths as the census writes
 * them: absolute, without "." or ".." components.
 */
object ApfsReader {
    const val MAX_FILE_BYTES = 4L * 1024L * 1024L * 1024L
    const val MAX_TOTAL_BYTES = 8L * 1024L * 1024L * 1024L
    const val MAX_ENTRIES = 1_000_000

    /** Writes the census manifest of the volume: one line per entry. */
    fun census(image: File, manifest: File, volumeIndex: Int = -1,
               maxEntries: Int = MAX_ENTRIES.toInt()) {
        if (!image.isFile) {
            throw ApfsException("Image APFS absente : " + image.name)
        }
        var handle = 0L
        try {
            handle = ApfsNative.openNative(image.absolutePath, volumeIndex)
            val ok = ApfsNative.censusNative(handle, manifest.absolutePath, maxEntries)
            if (!ok) {
                throw ApfsException("Recensement APFS refuse.")
            }
        } catch (error: ApfsException) {
            throw error
        } catch (error: Exception) {
            throw ApfsException("Recensement APFS impossible : " +
                (error.message ?: error.javaClass.simpleName), error)
        } finally {
            if (handle != 0L) {
                ApfsNative.closeNative(handle)
            }
        }
    }

    /** Extracts the paths of [list] (one per line, census order) under [outDir]. */
    fun extract(image: File, list: File, outDir: File, volumeIndex: Int = -1,
                maxFileBytes: Long = MAX_FILE_BYTES,
                maxTotalBytes: Long = MAX_TOTAL_BYTES): Int {
        if (!image.isFile || !list.isFile) {
            throw ApfsException("Image ou liste d'extraction APFS absente.")
        }
        if (!outDir.isDirectory && !outDir.mkdirs()) {
            throw ApfsException("Repertoire de sortie APFS indisponible : " + outDir.name)
        }
        var handle = 0L
        try {
            handle = ApfsNative.openNative(image.absolutePath, volumeIndex)
            return ApfsNative.extractNative(handle, list.absolutePath,
                outDir.absolutePath, maxFileBytes, maxTotalBytes)
        } catch (error: ApfsException) {
            throw error
        } catch (error: Exception) {
            throw ApfsException("Extraction APFS impossible : " +
                (error.message ?: error.javaClass.simpleName), error)
        } finally {
            if (handle != 0L) {
                ApfsNative.closeNative(handle)
            }
        }
    }
}
