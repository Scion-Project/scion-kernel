package org.scion.builder

import java.io.File

internal object LzBitmapNative {
    init { System.loadLibrary("scionlzbitmap") }

    external fun expandNative(
        headerPath: String,
        resourceForkPath: String,
        outputPath: String,
        maxOutputBytes: Long,
    ): Long
}

/** Expands one 7z-style decmpfs/ResourceFork sidecar pair in the app-private workspace. */
object LzBitmapExpander {
    fun expandFile(file: File, maxOutputBytes: Long): Long {
        if (!file.isFile || file.length() != 0L) {
            throw IpswExtractionException("Le fichier cible LZBITMAP doit exister et être vide : " + file.name)
        }
        val header = File(file.parentFile, file.name + ":com.apple.decmpfs")
        val fork = File(file.parentFile, file.name + ":com.apple.ResourceFork")
        if (!header.isFile || !fork.isFile) {
            throw IpswExtractionException("Attributs LZBITMAP absents pour " + file.name)
        }
        val part = File(file.parentFile, file.name + ".lzbitmap.part")
        if (part.exists() && !part.delete()) {
            throw IpswExtractionException("Impossible de supprimer l'ancien fichier temporaire LZBITMAP.")
        }
        val bytes = try {
            LzBitmapNative.expandNative(header.absolutePath, fork.absolutePath, part.absolutePath, maxOutputBytes)
        } catch (error: Exception) {
            part.delete()
            throw IpswExtractionException("Décompression LZBITMAP impossible : " +
                (error.message ?: error.javaClass.simpleName), error)
        }
        if (bytes <= 0L || part.length() != bytes) {
            part.delete()
            throw IpswExtractionException("La taille du résultat LZBITMAP ne correspond pas à l'en-tête.")
        }
        if (!file.delete()) {
            part.delete()
            throw IpswExtractionException("Impossible de remplacer le fichier vide " + file.name)
        }
        if (!part.renameTo(file)) {
            throw IpswExtractionException("Impossible de finaliser le fichier décompressé " + file.name)
        }
        if (!header.delete() || !fork.delete()) {
            throw IpswExtractionException("Le fichier est décompressé mais les attributs temporaires n'ont pas pu être supprimés.")
        }
        return bytes
    }
}
